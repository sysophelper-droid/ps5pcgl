/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_PAIRING_STORE_H
#define PS5PCGL_PAIRING_STORE_H
/* Token and binding are exactly 64 lower-case hex characters plus NUL.
 * 1 from load means absent; -1 means unsafe/corrupt and must never regenerate. */
int pairing_load(const char *directory,const char *binding,char token[65]);
int pairing_save(const char *directory,const char *binding,const char token[65]);
int pairing_clear(const char *directory);
/* Durable logout intent: 0 absent, 1 pending, -1 unsafe/corrupt. */
int pairing_logout_pending(const char *directory);
int pairing_logout_begin(const char *directory);
int pairing_logout_finish(const char *directory);
#endif
