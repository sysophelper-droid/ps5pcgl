/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_REDIST_POOL_H
#define PS5PCGL_REDIST_POOL_H
#include <stddef.h>

/* M1 redistributable pool (night plan 2026-11-15, docs/RUNTIME_19.md section 0.6, docs/RUNTIME_INTEGRATION_19.md): Visual
 * C++/MFC and PhysX DLLs that vc_redist.c / physx_redist.c take from the installers of games the player owns are also put
 * into one shared folder, <prospero>/redist/windows/{system32 (x64), syswow64 (x86)}/, which every game's profile names as
 * a read-only Windows base layer ([prefix] base, capability base_layers; Wine 1083 serves a name its prefix lacks). Nothing
 * is downloaded and nothing of Microsoft's is shipped: the pool holds only what owned games' installers contained.
 * Rules: a plain DLL name ([A-Za-z0-9_.-], ends ".dll", at most REDIST_POOL_NAME-1 bytes) stored in lower case; the folder
 * follows the PE machine (i386 -> syswow64, x86-64 -> system32; anything else is refused); a name Wine has as a builtin of
 * that architecture is not added (Wine would load its own from system32 anyway); an existing file stays (first one wins);
 * written atomically (temporary name, fsync, rename), files 0666 and folders 0777 (the runtime title reads them). */
#define REDIST_POOL_NAME 64u
#define REDIST_POOL_FILE_MAX (64u<<20)
enum {REDIST_POOL_ADDED=0,REDIST_POOL_PRESENT=1,REDIST_POOL_BUILTIN=2};
/* pool_root = <prospero>/redist/windows; src = the DLL just extracted; name = its file name; builtin_dir = Wine's PE builtins
 * of the DLL's architecture (NULL: not checked). REDIST_POOL_* or -1 errno (EINVAL name/not a PE DLL, EFBIG). */
int redist_pool_add(const char *pool_root,const char *src,const char *name,const char *builtin_dir);
/* The pool has name (any case) for arch 32/64: 1 yes, 0 no. */
int redist_pool_has(const char *pool_root,int arch,const char *name);
/* Machine of a PE file: 32 (i386), 64 (x86-64), 0 not a PE / other, -1 errno. Exposed for tests. */
int redist_pool_machine(const char *path);
#endif
