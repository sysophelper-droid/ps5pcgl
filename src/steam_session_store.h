/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_SESSION_STORE_H
#define PS5PCGL_STEAM_SESSION_STORE_H
#include <stddef.h>
#define STEAM_STORED_TOKEN_MAX 8192
/* AES-256-GCM with an installation-local random key, both private 0600 files.
 * This does not isolate secrets from a privileged payload on the same PS5.
 * Load: 0 decrypted, 1 absent, 2 durable logout pending, -1 unsafe/invalid/IO.
 * An authenticated CM must verify the token before the app grants access. */
int steam_session_store_load(const char *directory,char token[STEAM_STORED_TOKEN_MAX+1]);
int steam_session_store_save(const char *directory,const char *token);
int steam_session_store_begin_logout(const char *directory);
int steam_session_store_clear_credentials(const char *directory);
/* Call only after metadata/artwork cleanup also succeeded. */
int steam_session_store_finish_logout(const char *directory);
#endif
