/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef PS5PCGL_QR_CODE_H
#define PS5PCGL_QR_CODE_H
#include <stdint.h>
#define STEAM_QR_MAX_SIDE 57
#define STEAM_QR_MAX_MODULES (STEAM_QR_MAX_SIDE*STEAM_QR_MAX_SIDE)
typedef struct {uint32_t size;uint8_t modules[STEAM_QR_MAX_MODULES];} SteamQRCode;
int steam_qr_uri_valid(const char *uri);
/* Generate locally, error correction M, integral modules; no networking or IO. */
int steam_qr_generate(const char *uri,SteamQRCode *out);
/* Same for a sign-in page of another platform (Epic device activation, authorization-code login): "https://" + 1..
 * QR_HTTPS_MAX-8 printable ASCII characters (no space), version <= 10 (side <= STEAM_QR_MAX_SIDE). 0 or -1. */
#define QR_HTTPS_MAX 200
int qr_https_uri_valid(const char *uri);
int qr_generate_https(const char *uri,SteamQRCode *out);
/* The one-time LAN page of a sign-in (lan_paste.h): exactly "http://" + dotted IPv4 + ":" + port 1..65535 + "/g/" + 26
 * characters [A-Z2-7]. 0 or -1. */
int qr_lan_uri_valid(const char *uri);
int qr_generate_lan(const char *uri,SteamQRCode *out);
/* The "Dostęp przez sieć" page (lan_web.h): exactly "http://" + dotted IPv4 + ":" + port 1..65535 + "/". 0 or -1. */
int qr_lan_web_uri_valid(const char *uri);
int qr_generate_lan_web(const char *uri,SteamQRCode *out);
/* Issue reports use a separate byte-mode encoder (ECC L); the login caps and layouts stay fixed. */
#define QR_ISSUE_BASE "https://github.com/sysophelper-droid/ps5pcgl/issues/new?template="
#define QR_ISSUE_MAX 1200u
#define QR_ISSUE_MAX_VERSION 25
#define QR_ISSUE_MAX_SIDE (4u*QR_ISSUE_MAX_VERSION+17u)
typedef struct {uint32_t size;uint8_t modules[QR_ISSUE_MAX_SIDE*QR_ISSUE_MAX_SIDE];} IssueQRCode;
int qr_generate_issue(const char *uri,IssueQRCode *out);
#endif
