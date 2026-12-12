/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_STEAM_STORE_H
#define PS5PCGL_STEAM_STORE_H
/* Public Steam store data without a Steam account (docs/LOCAL_GAMES.md section 11, docs/GAME_DESCRIPTIONS.md): the store
 * search (name -> AppID, for local games) and the short description of an AppID. One pinned host, store.steampowered.com
 * (TLS with hostname verification, steam_transport.c); bounded bodies, budget-backed cJSON (gog_json.c). Nothing here is
 * logged: search terms and names are game names. */
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#define STEAM_STORE_HOST "store.steampowered.com"
#define STEAM_STORE_RESULTS_MAX 10u                 /* results kept from one search */
#define STEAM_STORE_TERM_MAX 128u                   /* bytes of a search term (UTF-8, before URL encoding) */
#define STEAM_STORE_NAME_MAX 257u                   /* result name incl. NUL (CONTRACT_MAX_NAME_UTF8_BYTES + 1) */
#define STEAM_STORE_SEARCH_LIMIT (256u*1024u)       /* storesearch body */
#define STEAM_STORE_DETAILS_LIMIT (2u*1024u*1024u)  /* appdetails body (filters=basic carries the long description too) */
#define STEAM_STORE_DESCRIPTION_MAX 1024u           /* cleaned description incl. NUL */
typedef struct {uint32_t appid;char name[STEAM_STORE_NAME_MAX];} SteamStoreResult;
/* Pure: storesearch JSON {"total":n,"items":[{"type":"app","name":..,"id":..}]} -> apps in server order (other types,
 * ids outside 1..2^28-1, empty names and duplicate ids dropped; names cleaned: control bytes -> space, invalid UTF-8 -> '?',
 * cut on a character boundary), at most min(capacity, STEAM_STORE_RESULTS_MAX). 0 (count may be 0), STEAM_IO_PROTOCOL on
 * malformed JSON / missing items array / size 0 or over the limit, STEAM_IO_LIMIT when the budget refused the parse. */
int steam_store_parse_search(const char *json,size_t size,SteamStoreResult *out,unsigned capacity,unsigned *count);
/* Blocking (worker threads): GET /api/storesearch/?term=<urlencoded>&l=english&cc=US. term: 1..STEAM_STORE_TERM_MAX bytes
 * of UTF-8 after trimming (else STEAM_IO_PROTOCOL, no IO). 0, STEAM_IO_* (STEAM_IO_ERROR on 429/5xx, STEAM_IO_PROTOCOL on
 * another status). cancel may be NULL; 15 s deadline of the transport. */
int steam_store_search(const char *term,SteamStoreResult *out,unsigned capacity,unsigned *count,atomic_int *cancel);
/* Pure: appdetails JSON {"<appid>":{"success":true,"data":{"short_description":..}}} -> cleaned short description
 * (steam_store_text_clean). 0 found, STEAM_IO_NOT_FOUND (success false, no/empty description), STEAM_IO_PROTOCOL
 * (malformed), STEAM_IO_LIMIT (budget). */
int steam_store_parse_details(const char *json,size_t size,uint32_t appid,char *out,size_t capacity);
/* Blocking: GET /api/appdetails?appids=<id>&filters=basic&l=polish, then l=english when the Polish answer has no
 * description. Same codes as above; out "" unless 0. */
int steam_store_description(uint32_t appid,char *out,size_t capacity,atomic_int *cancel);
/* The same with the full text (2026-10-30, the details tab "Opis"): full gets about_the_game, else detailed_description, as
 * multi-line plain text (html_text_convert, HTML_TEXT_MULTILINE: paragraphs, lines, bullets; images and scripts removed),
 * <= full_capacity-1 bytes (HTML_TEXT_FULL_MAX in game_meta.c) cut with "…". full may be NULL. 0 when the short or the full
 * text is non-empty (the other may be ""); the Polish answer without either asks l=english. */
int steam_store_parse_descriptions(const char *json,size_t size,uint32_t appid,char *out,size_t capacity,char *full,size_t full_capacity);
/* lang (I18N_LANG_*, 2026-11-02): the app language asked first — Polish: l=polish then l=english; any other: l=english only. */
int steam_store_descriptions(uint32_t appid,int lang,char *out,size_t capacity,char *full,size_t full_capacity,atomic_int *cancel);
/* Pure / blocking: the store name of an AppID (appdetails data.name, l=english), cleaned like a search result name. Same
 * codes as the description calls. */
int steam_store_parse_name(const char *json,size_t size,uint32_t appid,char *out,size_t capacity);
int steam_store_app_name(uint32_t appid,char *out,size_t capacity,atomic_int *cancel);
/* HTML -> plain text: tags removed (<br>, </p> and block tags become a space), entities decoded (&amp; &lt; &gt; &quot;
 * &apos; &#39; &nbsp; &#N; &#xH;, others kept as text), control bytes and invalid UTF-8 dropped/replaced, whitespace
 * collapsed and trimmed, cut on a character boundary with "…" when longer than capacity-1. */
void steam_store_text_clean(const char *html,char *out,size_t capacity);
/* Comparison key of a name: ASCII letters lower-cased, digits kept, ASCII punctuation/spaces and the Unicode symbol/
 * punctuation blocks (™ ® © ’ – “ ” …, U+00A0-U+00BF, U+2000-U+206F, U+2100-U+214F) dropped, other UTF-8 kept. */
void steam_store_normalize(const char *name,char *out,size_t capacity);
/* Index of the only result whose normalized name equals the normalized query, -1 when none or more than one. */
int steam_store_match(const char *query,const SteamStoreResult *results,unsigned count);
/* Search term from a folder name: '_' and '.' become spaces, bracketed parts ([..] (..) {..}) are removed, spaces
 * collapsed, cut to STEAM_STORE_TERM_MAX on a character boundary. */
void steam_store_term_from_folder(const char *folder,char *out,size_t capacity);
/* Percent-encoding of a query value (unreserved ASCII kept, space -> %20). 0, -1 when out is too small. */
int steam_store_urlencode(const char *in,char *out,size_t capacity);
#endif
