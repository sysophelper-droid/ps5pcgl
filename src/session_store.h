/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SESSION_STORE_H
#define PS5PCGL_SESSION_STORE_H
/* Per-provider encrypted session store (DESIGN_H 1.3): one AES-256-GCM envelope with an installation-local
 * random key per provider, in private 0600 files "<key>-session.bin", "<key>-session.key" (lock
 * "<key>-session.lock", logout fence "<key>-logout.pending"); key = game_id_provider_key (steam, epic, gog).
 * Steam keeps its file names and record format byte for byte (magic PS5SESS1), Epic its own (PS5EPIC1).
 * The plaintext is opaque to the store (a token string for Steam, a fixed record for Epic) and never logged.
 * This does not isolate secrets from a privileged payload on the same PS5. */
#include <stddef.h>
#define SESSION_STORE_MAX 8192   /* plaintext bytes per provider */
/* 0 decrypted (*size bytes in plain, the rest of capacity wiped), 1 absent, 2 durable logout pending,
 * -1 unsafe/invalid/IO/unknown provider. plain is wiped on every failure. */
int session_store_load(const char *directory,unsigned provider,void *plain,size_t capacity,size_t *size);
/* 1..SESSION_STORE_MAX bytes; refused (-1) while a logout is pending. */
int session_store_save(const char *directory,unsigned provider,const void *plain,size_t size);
int session_store_begin_logout(const char *directory,unsigned provider);
int session_store_clear_credentials(const char *directory,unsigned provider);
/* Call only after metadata/artwork cleanup also succeeded: -1 while credentials are still present. */
int session_store_finish_logout(const char *directory,unsigned provider);
#endif
