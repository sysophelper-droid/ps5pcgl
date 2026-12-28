/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_CONTRACT_H
#define PS5PCGL_CONTRACT_H
#include <stddef.h>
#include <stdint.h>
#include "contract_limits.h"
enum { CONTRACT_LIBRARY_PAGE, CONTRACT_AUTH, CONTRACT_ERROR, CONTRACT_LICENSES_PAGE, CONTRACT_CATALOG_PAGE, CONTRACT_PLAYTIME_PAGE };
enum { CONTRACT_OK, CONTRACT_INVALID, CONTRACT_VERSION, CONTRACT_REQUEST_ID };
typedef struct {
    uint32_t appid,playtime_minutes;
    int app_type,entitlement,has_playtime,has_last_played;
    uint64_t last_played_at;
    char name[CONTRACT_MAX_NAME_UTF8_BYTES+1],cover_key[129];
} ContractGame;
typedef struct {
    uint32_t appid;
    int app_type,has_playtime;
    uint32_t playtime_minutes;
    char name[CONTRACT_MAX_NAME_UTF8_BYTES+1],source_type[49];
    uint8_t entitlement; /* CONTRACT_ENTITLEMENTS index, zero for existing providers */
} ContractApp;
enum {CONTRACT_OWNED=0,CONTRACT_FAMILY=3};
typedef struct {
    int kind,is_fixture;
    char request_id[33],steam_id[21],snapshot_id[33],next_cursor[33];
    uint64_t synchronized_at;
    uint32_t total_count,game_count;
    ContractGame games[CONTRACT_MAX_PAGE_GAMES];
    uint32_t license_count,package_count,offset,appids[CONTRACT_MAX_PAGE_GAMES];
    ContractApp apps[CONTRACT_MAX_PAGE_GAMES];
    uint32_t counts[6],missing_names;
    int playtime_ready;
    uint32_t playtime_counts[3];
    uint64_t playtime_sync;
    int auth_state;
    char attempt_id[33],challenge_uri[CONTRACT_MAX_CHALLENGE_UTF8_BYTES+1];
    uint64_t expires_at;
    uint32_t poll_after_ms,retry_after_ms;
    char error_code[40];
} ContractMessage;
/* On any failure the destination is unchanged. No JSON values are logged. */
int contract_decode(const char *json,size_t length,const char *request_id,ContractMessage *out);
#endif
