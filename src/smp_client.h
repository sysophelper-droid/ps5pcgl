/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_SMP_CLIENT_H
#define PS5PCGL_SMP_CLIENT_H
#include <stddef.h>
#include <stdint.h>
#include "lapy_client.h"

/* ShadowMountPlus local API (http://127.0.0.1:10101): registers folders under
 * /data/homebrew as Home tiles. Semantics follow Playden title_registry.cpp
 * (GPL-3.0-or-later): query first, never submit twice, a lost answer after
 * /manual/add is "uncertain" (query only afterwards), scan is best effort
 * (SMP rescans every 15 s on 13.60). Worker thread only: blocks <= timeout. */
#define SMP_PORT 10101u
#define SMP_TIMEOUT_MS 5000u
#define SMP_RESPONSE_LIMIT (1024u*1024u)
typedef struct {const LocalNetOps *net;unsigned port,timeout_ms;} SmpClient;
void smp_client_init(SmpClient *client,const LocalNetOps *net);   /* port 10101, 5 s */

enum {SMP_UNAVAILABLE,SMP_ABSENT,SMP_PENDING,SMP_READY,SMP_COLLISION};
enum {SMP_STAGE_REGISTERED,SMP_STAGE_PENDING,SMP_STAGE_SCAN_DEFERRED,SMP_STAGE_UNCERTAIN,SMP_STAGE_COLLISION,
      SMP_STAGE_QUERY,SMP_STAGE_TITLE,SMP_STAGE_REFUSED,SMP_STAGE_DONE};
typedef struct {int ok,stage;uint32_t code;} SmpResult;

/* Titles we may register: the runtime PPSA99995 and our tile range PPSA99200-PPSA99899
 * (our own PPSA99587 excluded). */
int smp_title_allowed(const char *title_id);
/* POST route with a JSON body; response (budget memory, NUL-terminated) is
 * returned for any HTTP status. 0, or -1 errno (transport/HTTP framing). */
int smp_post(const SmpClient *client,const char *route,const char *body,int *http_status,char **response,size_t *size);
/* {"status":0,...}: 0 parsed (*code = status), -1 malformed. */
int smp_status(const char *json,size_t size,uint64_t *code);
/* Registration state of title_id in a /api/v1/games response for a source
 * folder <homebrew>/<title_id> (homebrew NULL = /data/homebrew). */
int smp_parse_games(const char *json,size_t size,const char *title_id,const char *homebrew,int *state);
int smp_query(const SmpClient *client,const char *title_id,int *state);
int smp_register(const SmpClient *client,const char *title_id,SmpResult *result);
/* Remove the manual source; delete the folder first or the scanner adds it back. */
int smp_remove_source(const SmpClient *client,const char *title_id,SmpResult *result);
int smp_uninstall(const SmpClient *client,const char *title_id,SmpResult *result);
#endif
