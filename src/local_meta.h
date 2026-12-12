/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_LOCAL_META_H
#define PS5PCGL_LOCAL_META_H
/* Local games, stage 2 (docs/LOCAL_GAMES.md section 11): the player's and the automatic metadata of local games, keyed by
 * the registry key of local-ids.bin ("data/<folder>", "usb/<folder>"): Steam AppID match (automatic search, steam_appid.txt
 * name, manual pick), "Zmień nazwę" and "Usuń dopasowanie". File local-meta.bin in the private directory (PrivateStore,
 * 0600, atomic write): "LCMD", version 1, count, entries, CRC-32 of everything before it. Bounded by LOCAL_META_MAX
 * entries (entries without the player's choices are evicted first). Not thread-safe (one owner: local_library.c).
 * Names and keys are never logged. */
#include "local_games.h"
#include <stdint.h>
#define LOCAL_META_FILE "local-meta.bin"
#define LOCAL_META_LOCK "local-meta.lock"
#define LOCAL_META_MAX LOCAL_GAMES_MAX
#define LOCAL_META_FILE_MAX (1024u*1024u)
#define LOCAL_META_RETRY_S (7u*86400u)  /* an automatic lookup without a result is tried again after 7 days */
/* Source of a Steam AppID (LocalMetaEntry.source; LocalGame.match). */
enum {LOCAL_MATCH_NONE=0,LOCAL_MATCH_FILE=1 /* steam_appid.txt */,LOCAL_MATCH_AUTO=2 /* unique exact store search */,
      LOCAL_MATCH_MANUAL=3 /* "Wyszukaj dane gry…" */,LOCAL_MATCH_COUNT};
#define LOCAL_META_NO_MATCH 1u          /* "Usuń dopasowanie": no AppID for this game (no file, no automatic search) */
typedef struct {
    char key[LOCAL_KEY_MAX];
    uint32_t appid;                     /* AppID the entry describes (FILE: the file's number the name belongs to), 0 none */
    uint8_t source,flags;               /* LOCAL_MATCH_* (0 when appid 0), LOCAL_META_NO_MATCH */
    uint64_t checked_utc;               /* last automatic lookup without a result, 0 never */
    uint64_t updated_utc;               /* last change (eviction order) */
    char name[LOCAL_NAME_MAX+1];        /* "Zmień nazwę", "" none */
    char steam_name[LOCAL_NAME_MAX+1];  /* store name of appid, "" unknown */
} LocalMetaEntry;
typedef struct {
    LocalMetaEntry *entries;uint32_t count;           /* memory_alloc'd array of LOCAL_META_MAX */
    uint8_t dirty,corrupt,ram_only;
    char directory[STORAGE_PATH_MAX];
} LocalMeta;
/* dir NULL: RAM only. 0 (also absent file; a corrupt file is renamed to local-meta.bin.bad, corrupt=1), -1 errno ENOMEM/EINVAL. */
int local_meta_load(LocalMeta *m,const char *dir);
int local_meta_save(LocalMeta *m);                    /* when dirty: 0 or -1 errno */
void local_meta_free(LocalMeta *m);
/* Entry of key (folded comparison), NULL none. */
LocalMetaEntry *local_meta_find(LocalMeta *m,const char *key);
/* Entry of key, created empty when missing (evicting the oldest entry without a name/manual choice when full).
 * NULL errno ENOSPC (full of the player's choices) / EINVAL. The caller sets dirty after changing it. */
LocalMetaEntry *local_meta_get(LocalMeta *m,const char *key,uint64_t now);
/* Moves the entry of old_key to new_key (a game moved between drives); an entry already at new_key is replaced. 0 (also
 * when old_key has none), -1 EINVAL. */
int local_meta_rekey(LocalMeta *m,const char *old_key,const char *new_key);
/* Copies the player's choices (name, manual match, "no match") of from_key to to_key (a copied game). 0 or -1. */
int local_meta_copy(LocalMeta *m,const char *from_key,const char *to_key,uint64_t now);
/* Pure (tests): file bytes -> entries (validated); 0 or -1. */
int local_meta_decode(LocalMeta *m,const unsigned char *bytes,size_t size);
#endif
