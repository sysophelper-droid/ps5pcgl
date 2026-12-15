/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_GOG_INSTALL_H
#define PS5PCGL_GOG_INSTALL_H
/* GOG install orchestration (docs/GOG_INSTALL.md, GOG_DESIGN §3): newest public build (generation 2; generation 1 is
 * refused with GOG_INSTALL_E_LEGACY, depot.failed 4252), build meta, owned products (embed.gog.com/user/data/games: owned
 * DLC), depot selection (language with en-US fallback, 64 bit preferred, Galaxy depots always), the dependency repository
 * (dependencies outside __redist go into the game folder as their own package; __redist installers are skipped like
 * Epic prerequisites), the depot manifests of one package merged into the shared engine's model (EpicManifest,
 * format EPIC_MANIFEST_GOG: one chunk per compressedMd5, chunk group = product slot of gog_cdn's source, later depots win a
 * name, case-insensitively as gogdl), and goggame-<id>.info -> GogInstallInfo (primary FileTask). Packages of one game
 * folder "gog-<n>": the game (its game id: base product + owned DLC + Galaxy depots) and GOG_DEPENDENCY_PACKAGE.
 * Every network call blocks (download thread). Tokens, product ids, client secrets, URLs, file names: never logged. */
#include "epic_install.h"
#include "gog_cdn.h"
#include "gog_launch.h"
#include "gog_manifest.h"
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define GOG_DEPENDENCY_PACKAGE 0x2fffffffu      /* GAME_ID(PROVIDER_GOG, GAME_ID_LOCAL_MAX): never a registry number */
#define GOG_OWNED_MAX 20000u
#define GOG_OWNED_LIMIT (4u*1024u*1024u)
#define GOG_INFO_FILE_MAX (256u*1024u)           /* goggame-<id>.info */
#define GOG_DEP_REPO_MAX (1024u*1024u)           /* dependency repository manifest after inflate */
#define GOG_DEP_REPO_DEPOTS 512u
#define GOG_DEP_EXE_MAX 260
#define GOG_EMBED_HOST_INSTALL "embed.gog.com"
#define GOG_META_HOSTS {"gog-cdn-fastly.gog.com","cdn.gog.com"}
/* Codes beyond EPIC_INSTALL_E_* (gog_install_* return EPIC_INSTALL_* or these). */
enum {GOG_INSTALL_E_LEGACY=40 /* only a generation 1 build: "starszy format GOG" (4252) */,
      GOG_INSTALL_E_GENERATION=41 /* unknown generation (4251) */,
      GOG_INSTALL_E_NO_BUILD=42 /* no build for Windows (offline installers only) */};
typedef struct {char id[GOG_DEPENDENCY_MAX];char manifest[33];uint64_t size,compressed_size;} GogDependency;
typedef struct {
    uint64_t product;                            /* base product */
    char language[GOG_LANGUAGE_MAX];             /* wanted (BCP-47) / chosen after gog_install_select */
    GogBuild build;GogMeta meta;                 /* meta: client secret inside (gog_plan_free wipes) */
    uint64_t *owned;unsigned owned_count;        /* managed */
    uint64_t products[GOG_SOURCE_SLOTS];unsigned product_count;   /* of the selected depots, base first (= chunk slot) */
    unsigned char digest[16];                    /* MD5 of the selected depot manifest ids (record gid) */
    GogDependency deps[GOG_DEPENDENCIES_MAX];unsigned dep_count,redist_skipped;
    unsigned char dep_digest[16];
} GogPlan;
void gog_plan_free(GogPlan *plan);
/* First 8 bytes of a digest, little endian, never 0 (InstallDepot gid). */
uint64_t gog_install_gid(const unsigned char digest[16]);
/* builds -> generation check -> meta -> owned -> selection (language from plan->language, "" = en-US). On 0 the plan is
 * ready for secure links and manifests. *status: last HTTP status; *stage: 1 builds, 2 meta, 3 owned (for depot.failed).
 * Optional retry_after for CDN 429/503 is in seconds (0 if unavailable or already waited before another mirror). */
int gog_install_resolve(const char *token,uint64_t product,const char *language,atomic_int *cancel,GogPlan *plan,int *status,int *stage,unsigned *retry_after);
/* Drops an owned product (a DLC whose secure link was refused) and selects again. 0 or EPIC_INSTALL_E_*. */
int gog_install_drop_product(GogPlan *plan,uint64_t product);
/* Dependency repository (public): the meta's dependencies outside __redist (dep_count, dep_digest); 0 or EPIC_INSTALL_E_*. */
int gog_install_dependencies(GogPlan *plan,atomic_int *cancel,int *status,unsigned *retry_after);
/* Manifests of the game package (dependencies 0) or of the dependency package (1), merged; dirs (may be NULL) gets the
 * DepotDirectory names ("a\0b\0", managed: memory_free) for gog_install_create_dirs. EPIC_INSTALL_* (E_MANIFEST,
 * E_MEMORY, E_NETWORK, E_CANCELLED); *status = last HTTP status, *parse = last GOG_MANIFEST_E_* (0 none). */
int gog_install_fetch_package(const GogPlan *plan,int dependencies,atomic_int *cancel,EpicManifest *out,char **dirs,size_t *dirs_size,int *status,int *parse,unsigned *retry_after);
/* Empty folders of the package (DepotDirectory) inside game_dir; 0 or -1 errno. */
int gog_install_create_dirs(const char *game_dir,const char *dirs,size_t size);
/* Pure (tests): depot manifests -> engine model. slot[i] = product slot of depot i (chunk group). digest = plan digest. */
int gog_install_model(const GogDepotManifest *const *depots,const uint8_t *slot,unsigned count,const unsigned char digest[16],EpicManifest *out);
/* ---- goggame-<id>.info (GOG_DESIGN §4.1) ---- */
/* root: 2 base game (gameId == rootGameId), 1 unknown (no rootGameId), 0 DLC (rootGameId differs or dependsOn set). */
typedef struct {char path[GOG_INFO_PATH],working_dir[GOG_INFO_PATH],arguments[GOG_INFO_ARGS];int found,rule,args_dropped,root;} GogTask;
/* Pure (tests): primary FileTask (rule 1), else the first visible FileTask of category "game" (2), else the first FileTask
 * (3); URLTask and supportTasks never. Paths '\' -> '/', checked relative; arguments kept only when printable with balanced
 * quotes (< GOG_INFO_ARGS: else args_dropped). 0 (found 0 = no task: the launch falls back to the .exe heuristic) or -1. */
int gog_parse_info(const char *json,size_t size,GogTask *out);
/* Launch facts after a commit: goggame-<base>.info of the installed files (any case) -> exe matched to the manifests'
 * spelling, working dir, arguments; build, version, client id, language, install directory, DLC from the plan.
 * deps may be NULL. 0 (info filled, GOG_INFO_TASK when a task was found) or -1 errno (only for IO of a present file). */
int gog_install_info_build(const char *game_dir,const GogPlan *plan,uint32_t id,const EpicManifest *game,const EpicManifest *deps,GogInstallInfo *out);
#endif
