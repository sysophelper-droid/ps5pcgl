/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Legacy CPU renderer and UTF-8 text helpers (fallback UI) | Dawny renderer CPU i pomocnicze funkcje tekstu UTF-8 (UI zapasowe) */
#include "renderer.h"
#include "../assets/font_data.h"
#include "i18n.h"
#include <stdio.h>

static const UiFace *faces[] = {&ui_face_heading, &ui_face_body, &ui_face_small, &ui_face_polish};

/* Texts: built-in Polish or English only (docs/research/I18N_DESIGN.md 2.6: the fallback has the base font, an external
 * language shows English here). Safe from any thread: constant tables. */
static const char *T(unsigned key){return i18n_builtin_text(i18n_builtin_language(),key);}
#define TF(out,key,...) i18n_builtin_format(i18n_builtin_language(),(out),sizeof(out),(key),(const I18nArg[]){__VA_ARGS__},\
    (unsigned)(sizeof((const I18nArg[]){__VA_ARGS__})/sizeof(I18nArg)))
static const unsigned TILES[]={I18N_FALLBACK_TILE_LIBRARY,I18N_FALLBACK_TILE_HELP,I18N_FALLBACK_TILE_STEAM,I18N_FALLBACK_TILE_CONNECTION,
    I18N_FALLBACK_TILE_SETTINGS,I18N_FALLBACK_TILE_EXIT};
static const unsigned TYPES[]={I18N_FALLBACK_LIBRARY_TYPE_GAME,I18N_FALLBACK_LIBRARY_TYPE_DLC,I18N_FALLBACK_LIBRARY_TYPE_TOOL,
    I18N_FALLBACK_LIBRARY_TYPE_DEMO,I18N_FALLBACK_LIBRARY_TYPE_OTHER,I18N_FALLBACK_LIBRARY_TYPE_UNKNOWN};

/* ABGR8888 on little endian: byte order RGBA, matching SDL's PS5 backend. */
static uint32_t rgba(unsigned rgb)
{
    return 0xff000000u | ((rgb & 255u) << 16) | (rgb & 0xff00u) | ((rgb >> 16) & 255u);
}

uint32_t ui_next_utf8(const char **text)
{
    const unsigned char *p = (const unsigned char *)*text;
    if (!*p)
        return 0;
    if (*p < 128) {
        *text += 1;
        return *p;
    }
    unsigned length = *p >= 0xc2 && *p <= 0xdf ? 2 : *p >= 0xe0 && *p <= 0xef ? 3 :
                      *p >= 0xf0 && *p <= 0xf4 ? 4 : 0;
    uint32_t code = length ? *p & ((1u << (7 - length)) - 1u) : 0;
    for (unsigned i = 1; i < length; ++i) {
        if (!p[i] || (p[i] & 0xc0) != 0x80) {
            length = 0;
            break;
        }
        code = (code << 6) | (p[i] & 0x3f);
    }
    if (!length || (length == 3 && code < 0x800) || (length == 4 && code < 0x10000) ||
        (code >= 0xd800 && code <= 0xdfff) || code > 0x10ffff) {
        *text += 1;
        return '?';
    }
    *text += length;
    return code;
}

static const UiGlyph *glyph(const UiFace *font, uint32_t code)
{
    for (unsigned i = 0; i < font->count; ++i)
        if (font->glyphs[i].code == code)
            return &font->glyphs[i];
    return NULL;
}

int ui_has_glyph(uint32_t code)
{
    for (unsigned i = 0; i < sizeof(faces) / sizeof(faces[0]); ++i)
        if (!glyph(faces[i], code))
            return 0;
    return 1;
}

int ui_text_width(const char *text, int role)
{
    if (role < 0 || role > 3)
        return -1;
    int width = 0;
    while (*text) {
        const UiGlyph *g = glyph(faces[role], ui_next_utf8(&text));
        width += g ? g->advance : glyph(faces[role], '?')->advance;
    }
    return width;
}

static void rect(uint32_t *pixels, int x, int y, int width, int height, unsigned color)
{
    for (int row = y < 0 ? 0 : y; row < y + height && row < UI_HEIGHT; ++row)
        for (int col = x < 0 ? 0 : x; col < x + width && col < UI_WIDTH; ++col)
            pixels[row * UI_WIDTH + col] = rgba(color);
}

static int text(uint32_t *pixels, int x, int y, const char *value, int role, unsigned color)
{
    const UiFace *font = faces[role];
    uint32_t foreground = rgba(color);
    int missing = 0;
    while (*value) {
        const UiGlyph *g = glyph(font, ui_next_utf8(&value));
        if (!g) {
            g = glyph(font, '?');
            ++missing;
        }
        for (int row = 0; row < g->height; ++row) {
            int yy = y + font->ascent + g->top + row;
            if (yy < 0 || yy >= UI_HEIGHT)
                continue;
            for (int col = 0; col < g->width; ++col) {
                int xx = x + g->left + col;
                if (xx < 0 || xx >= UI_WIDTH)
                    continue;
                unsigned a = font->alpha[g->offset + row * g->width + col];
                if (!a)
                    continue;
                uint32_t back = pixels[yy * UI_WIDTH + xx], result = 0xff000000u;
                for (unsigned shift = 0; shift < 24; shift += 8)
                    result |= (((((foreground >> shift) & 255) * a +
                                 ((back >> shift) & 255) * (255 - a)) + 127) / 255) << shift;
                pixels[yy * UI_WIDTH + xx] = result;
            }
        }
        x += g->advance;
    }
    return missing;
}

int ui_draw_screen(uint32_t *pixels, unsigned elapsed_ms, unsigned duration_ms, const char *build)
{
    if (!pixels || !duration_ms)
        return -1;
    const unsigned bg = 0x172638, white = 0xedf4f8, accent = 0x7eccef, muted = 0x9cb1c4;
    rect(pixels, 0, 0, UI_WIDTH, UI_HEIGHT, bg);
    rect(pixels, 120, 95, 5, 38, accent);
    int missing = text(pixels, 145, 96, "PS5 PC GAME LAUNCHER", 2, white);
    missing += text(pixels, 1553, 96, T(I18N_FALLBACK_FIRST_TAG), 2, muted);
    missing += text(pixels, 120, 240, T(I18N_FALLBACK_FIRST_WELCOME), 0, white);
    missing += text(pixels, 124, 378, T(I18N_FALLBACK_FIRST_TAGLINE), 1, accent);
    missing += text(pixels, 124, 450, T(I18N_FALLBACK_FIRST_NEXT), 2, muted);
    rect(pixels, 120, 565, 1680, 2, 0x34485d);
    missing += text(pixels, 124, 612, T(I18N_FALLBACK_FIRST_FONT_LABEL), 2, muted);
    missing += text(pixels, 120, 660, "Zażółć gęślą jaźń.", 3, white);
    missing += text(pixels, 122, 756, "Ą Ć Ę Ł Ń Ó Ś Ź Ż    ą ć ę ł ń ó ś ź ż", 1, accent);
    missing += text(pixels, 124, 897, T(I18N_FALLBACK_FIRST_REFRESH), 2, muted);
    unsigned remaining = elapsed_ms < duration_ms ? duration_ms - elapsed_ms : 0;
    char footer[160];
    TF(footer, I18N_FALLBACK_FIRST_BACK_IN, I18N_ARG_UINT("seconds", (remaining + 999) / 1000));
    missing += text(pixels, 124, 968, footer, 2, white);
    snprintf(footer, sizeof(footer), "Build %s", build);
    missing += text(pixels, 1460, 968, footer, 2, muted);
    rect(pixels, 120, 1030, 1680, 4, 0x34485d);
    rect(pixels, 120, 1030, (int)((uint64_t)remaining * 1680 / duration_ms), 4, accent);
    return missing;
}

int ui_draw_navigation(uint32_t *pixels, const Navigation *s, const char *build)
{
    if (!pixels || !s || s->selected > 5 || s->view > NAV_EXIT) return -1;
    const unsigned bg=0x172638, white=0xedf4f8, accent=0x7eccef, muted=0x9cb1c4;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);
    rect(pixels,120,95,5,38,accent);
    int missing = text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    
    missing += text(pixels,120,175,T(s->view == NAV_MENU ? I18N_FALLBACK_NAV_MENU_TITLE : s->view == NAV_EXIT ? I18N_FALLBACK_NAV_EXIT_TITLE : I18N_FALLBACK_NAV_HELP_TITLE),0,white);
    missing += text(pixels,124,303,T(I18N_FALLBACK_NAV_CONTROLS),2,muted);
    if (s->view == NAV_MENU) {
        for (unsigned i=0;i<6;++i) {
            int x=120+(int)(i%2)*856, y=370+(int)(i/2)*158;
            int selected = i == s->selected;
            rect(pixels,x,y,824,132,selected ? accent : 0x23374c);
            rect(pixels,x+3,y+3,818,126,selected ? 0x304c65 : 0x23374c);
            missing += text(pixels,x+30,y+36,T(TILES[i]),1,white);
        }
    } else if (s->view == NAV_DETAIL) {
        rect(pixels,120,370,1680,425,0x23374c);
        missing += text(pixels,154,411,T(I18N_FALLBACK_NAV_HELP_OPEN),1,white);
        missing += text(pixels,154,493,T(I18N_FALLBACK_NAV_HELP_BACK),1,accent);
        missing += text(pixels,154,581,T(I18N_FALLBACK_NAV_HELP_ROWS),2,muted);
        missing += text(pixels,154,638,T(I18N_FALLBACK_NAV_HELP_LIBRARY),2,muted);
        missing += text(pixels,154,698,"Zażółć gęślą jaźń. Ą Ć Ę Ł Ń Ó Ś Ź Ż",2,white);
    } else {
        missing += text(pixels,124,420,T(I18N_FALLBACK_NAV_EXIT_BODY),1,white);
        for (unsigned i=0;i<2;++i) {
            int x=120+(int)i*856;
            rect(pixels,x,575,824,135,s->exit_choice == i ? accent : 0x23374c);
            missing += text(pixels,x+35,620,T(i ? I18N_FALLBACK_TILE_EXIT : I18N_FALLBACK_NAV_STAY),1,s->exit_choice == i ? bg : white);
        }
    }
    char status[160];
    missing += text(pixels,124,862,T(s->view==NAV_DETAIL?I18N_FALLBACK_NAV_DETAIL_FOOTER:I18N_FALLBACK_NAV_MENU_FOOTER),2,muted);
    missing += text(pixels,124,978,T(s->armed ? s->view==NAV_MENU?I18N_FALLBACK_NAV_HINT_MENU:I18N_FALLBACK_COMMON_SELECT_BACK : I18N_FALLBACK_NAV_RELEASE),2,accent);
    snprintf(status,sizeof(status),"Build %s",build);
    missing += text(pixels,1460,978,status,2,muted);
    if (!s->connected) {
        rect(pixels,315,360,1290,370,0x0f1b29);
        rect(pixels,315,360,7,370,accent);
        missing += text(pixels,360,399,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);
        missing += text(pixels,360,503,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,accent);
        missing += text(pixels,360,601,T(I18N_FALLBACK_COMMON_STATE_KEPT),2,muted);
    }
    return missing;
}

int ui_draw_network(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const char *build)
{
    if(!pixels || !s || !n || s->exit_choice>7 || n->phase<NET_IDLE || n->phase>NET_CANCELLED) return -1;
    if(n->native_backend){
        rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,0x172638);int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,0xedf4f8);
        missing+=text(pixels,120,175,T(I18N_FALLBACK_DIAG_STEAM_TITLE),0,0xedf4f8);
        missing+=text(pixels,124,303,T(I18N_FALLBACK_DIAG_STEAM_SUBTITLE),2,0x9cb1c4);
        const char *state=T(n->busy?I18N_FALLBACK_DIAG_BUSY:n->phase==NET_CERT_REJECTED?I18N_FALLBACK_LOGIN_STEAM_CERT:n->phase==NET_TIMEOUT?I18N_FALLBACK_DIAG_TIMEOUT:n->phase==NET_ERROR||n->phase==NET_BAD_RESPONSE?I18N_FALLBACK_DIAG_STEAM_FAILED:n->phase==NET_CANCELLED?I18N_FALLBACK_DIAG_CANCELLED:n->mode==0&&n->phase==NET_READY?I18N_FALLBACK_DIAG_HTTPS_OK:n->auth_state==3?I18N_FALLBACK_LOGIN_STATE_ACTIVE:I18N_FALLBACK_DIAG_GUARD);
        missing+=text(pixels,124,425,state,2,0x7eccef);
        const unsigned labels[]={I18N_FALLBACK_DIAG_CHECK_STEAM,I18N_FALLBACK_DIAG_CHECK_HTTPS,I18N_FALLBACK_DIAG_RETRY,I18N_FALLBACK_DIAG_CANCEL};
        for(unsigned i=0;i<4;++i){int x=120+(int)(i%2)*856,y=590+(int)(i/2)*125;rect(pixels,x,y,824,88,s->exit_choice==i?0x7eccef:0x23374c);rect(pixels,x+3,y+3,818,82,0x23374c);missing+=text(pixels,x+26,y+28,T(labels[i]),2,0xedf4f8);}
        missing+=text(pixels,124,940,T(I18N_FALLBACK_COMMON_SELECT_BACK),2,0x9cb1c4);return missing;
    }
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    static const unsigned phases[]={I18N_FALLBACK_DIAG_PHASE_IDLE,I18N_FALLBACK_DIAG_PHASE_DNS,I18N_FALLBACK_DIAG_PHASE_CONNECT,
        I18N_FALLBACK_DIAG_PHASE_TLS,I18N_FALLBACK_DIAG_PHASE_WAIT,I18N_FALLBACK_DIAG_PHASE_READY,
        I18N_FALLBACK_DIAG_PHASE_CERT,I18N_FALLBACK_DIAG_PHASE_TIMEOUT,I18N_FALLBACK_DIAG_PHASE_BAD,
        I18N_FALLBACK_DIAG_PHASE_ERROR,I18N_FALLBACK_DIAG_PHASE_CANCELLED};
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_DIAG_MAC_TITLE),0,white);
    missing+=text(pixels,124,303,T(I18N_FALLBACK_DIAG_MAC_SUBTITLE),2,muted);
    rect(pixels,120,365,1680,210,0x23374c);
    missing+=text(pixels,152,398,T(phases[n->phase]),1,n->phase==NET_READY ? accent : white);
    char line[180];
    if(n->pairing) {
        static const unsigned states[]={0,I18N_FALLBACK_DIAG_PAIR_PENDING,I18N_FALLBACK_DIAG_PAIR_GRANTED,
            I18N_FALLBACK_DIAG_PAIR_DENIED,I18N_FALLBACK_DIAG_PAIR_REVOKED,I18N_FALLBACK_DIAG_PAIR_STORAGE};
        if(n->pairing>=PAIR_PENDING && n->pairing<=PAIR_STORAGE_ERROR) {
            TF(line,states[n->pairing],I18N_ARG_STR("code",n->pairing_code));
            missing+=text(pixels,154,450,line,2,accent);
        }
    } else if(n->contract_ok) {
        TF(line,I18N_FALLBACK_DIAG_CONTRACT,I18N_ARG_UINT("items",n->contract_items),I18N_ARG_UINT("zero",n->contract_zero_minutes),
           I18N_ARG_UINT("unknown",n->contract_unknown_minutes));
        missing+=text(pixels,154,450,line,2,accent);
    }
    TF(line,I18N_FALLBACK_DIAG_DNS_LINE,I18N_ARG_STR("state",T(n->dns_ok ? I18N_FALLBACK_DIAG_DNS_OK : n->phase==NET_IDLE || n->phase==NET_DNS ? I18N_FALLBACK_DIAG_DNS_WAIT : I18N_FALLBACK_DIAG_DNS_ERROR)),
       I18N_ARG_INT("dns",n->dns_code),I18N_ARG_UINT("ms",n->elapsed_ms),I18N_ARG_INT("code",n->result),I18N_ARG_UINT("tls",n->verify_flags));
    missing+=text(pixels,154,498,line,2,muted);
    static const unsigned labels[]={I18N_FALLBACK_DIAG_CHECK_CONTRACT, I18N_FALLBACK_DIAG_TEST_CERT, I18N_FALLBACK_DIAG_TEST_TIMEOUT, I18N_FALLBACK_DIAG_CANCEL,
        I18N_FALLBACK_DIAG_PAIR_MAC, I18N_FALLBACK_DIAG_CHECK_ACCESS, I18N_FALLBACK_DIAG_UNPAIR, I18N_FALLBACK_DIAG_TEST_DENIED};
    for(unsigned i=0;i<8;++i) {
        int x=120+(int)(i%2)*856,y=590+(int)(i/2)*88;
        rect(pixels,x,y,824,76,s->exit_choice==i ? accent : 0x23374c);
        rect(pixels,x+3,y+3,818,70,s->exit_choice==i ? 0x304c65 : 0x23374c);
        missing+=text(pixels,x+26,y+22,T(labels[i]),2,white);
    }
    missing+=text(pixels,124,940,T(n->busy ? I18N_FALLBACK_DIAG_BUSY_BACKGROUND : I18N_FALLBACK_DIAG_HINT),2,muted);
    TF(line,I18N_FALLBACK_DIAG_COUNTERS,I18N_ARG_UINT("moves",s->moves),I18N_ARG_UINT("accepts",s->accepts),I18N_ARG_UINT("backs",s->backs));
    missing+=text(pixels,124,978,line,2,accent);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected) {
        rect(pixels,315,360,1290,370,0x0f1b29);
        missing+=text(pixels,360,399,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);
        missing+=text(pixels,360,503,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,accent);
    }
    return missing;
}

int ui_draw_storage(uint32_t *pixels,const Navigation *s,const SettingsStatus *n,unsigned draft,const char *build)
{
    if(!pixels || !s || !n || draft>4 || s->exit_choice>3 || n->state<SETTINGS_DEFAULT || n->state>SETTINGS_LOADING) return -1;
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    static const unsigned states[]={I18N_FALLBACK_STORAGE_STATE_DEFAULT,I18N_FALLBACK_STORAGE_STATE_LOADED,
        I18N_FALLBACK_STORAGE_STATE_RECOVERED,I18N_FALLBACK_STORAGE_STATE_SAVED,
        I18N_FALLBACK_STORAGE_STATE_INTERRUPTED,I18N_FALLBACK_STORAGE_STATE_ERROR,I18N_FALLBACK_STORAGE_STATE_LOADING};
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_STORAGE_TITLE),0,white);
    char folder[64],where[96];snprintf(folder,sizeof(folder),"%s",n->directory[0]?n->directory:SETTINGS_DIRECTORY);
    TF(where,I18N_FALLBACK_STORAGE_DIRECTORY,I18N_ARG_STR("path",folder));
    missing+=text(pixels,124,303,where,2,muted);
    rect(pixels,120,365,1680,210,0x23374c);
    missing+=text(pixels,152,394,T(n->busy ? I18N_FALLBACK_STORAGE_BUSY : states[n->state]),2,accent);
    char line[180];
    char dir_mode[16],file_mode[16];snprintf(dir_mode,sizeof(dir_mode),"%04o",n->directory_mode);snprintf(file_mode,sizeof(file_mode),"%04o",n->file_mode);
    TF(line,I18N_FALLBACK_STORAGE_STATS,I18N_ARG_UINT("free",n->free_mib),I18N_ARG_STR("dir_mode",dir_mode),I18N_ARG_STR("file_mode",file_mode),
       I18N_ARG_UINT("version",n->generation),I18N_ARG_INT("code",n->error),I18N_ARG_UINT("stage",n->stage));
    missing+=text(pixels,154,455,line,2,muted);
    TF(line,I18N_FALLBACK_STORAGE_SAVED_START,I18N_ARG_STR("tile",n->startup_tile<=4 ? T(TILES[n->startup_tile]) : "?"));
    missing+=text(pixels,154,515,line,2,white);
    const char *labels[]={line,T(I18N_FALLBACK_STORAGE_SAVE),T(I18N_FALLBACK_STORAGE_INTERRUPT),T(I18N_FALLBACK_STORAGE_LOAD)};
    snprintf(line,sizeof(line),"Start: %s",T(TILES[draft]));
    for(unsigned i=0;i<4;++i) {
        int x=120+(int)(i%2)*856,y=620+(int)(i/2)*135;
        rect(pixels,x,y,824,108,s->exit_choice==i ? accent : 0x23374c);
        rect(pixels,x+3,y+3,818,102,s->exit_choice==i ? 0x304c65 : 0x23374c);
        missing+=text(pixels,x+26,y+34,labels[i],2,white);
    }
    missing+=text(pixels,124,912,T(I18N_FALLBACK_STORAGE_HINT),2,muted);
    missing+=text(pixels,124,978,T(I18N_FALLBACK_COMMON_BACK_PREVIOUS),2,accent);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected) {
        rect(pixels,315,360,1290,370,0x0f1b29);
        missing+=text(pixels,360,399,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);
        missing+=text(pixels,360,503,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,accent);
    }
    return missing;
}

int ui_draw_login(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,uint64_t now,const char *build)
{
    if(!pixels || !s || !n || s->exit_choice>3) return -1;
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_TILE_STEAM),0,white);
    missing+=text(pixels,124,303,T(n->auth_state==3?I18N_FALLBACK_LOGIN_SUBTITLE_SIGNED_IN:I18N_FALLBACK_LOGIN_SUBTITLE),2,muted);
    unsigned state=I18N_FALLBACK_LOGIN_CHOOSE;
    static const unsigned states[]={I18N_FALLBACK_LOGIN_STATE_NONE,I18N_FALLBACK_LOGIN_STATE_SCAN,I18N_FALLBACK_LOGIN_STATE_CONNECTING,
        I18N_FALLBACK_LOGIN_STATE_ACTIVE,I18N_FALLBACK_LOGIN_STATE_DENIED,I18N_FALLBACK_LOGIN_STATE_CANCELLED,
        I18N_FALLBACK_LOGIN_STATE_EXPIRED,I18N_FALLBACK_LOGIN_STATE_RECONNECTING,I18N_FALLBACK_LOGIN_STATE_SESSION_EXPIRED,I18N_FALLBACK_LOGIN_STATE_UNFINISHED};
    if(n->auth_present && n->auth_state>=0 && n->auth_state<10) state=states[n->auth_state];
    if(n->pairing==PAIR_DENIED) state=I18N_FALLBACK_LOGIN_PAIR_FIRST;
    else if(n->phase==NET_ERROR)state=n->native_backend?I18N_FALLBACK_LOGIN_STEAM_UNREACHABLE:I18N_FALLBACK_LOGIN_MAC_UNREACHABLE;
    else if(n->phase==NET_TIMEOUT)state=I18N_FALLBACK_LOGIN_TIMEOUT;
    else if(n->phase==NET_BAD_RESPONSE)state=I18N_FALLBACK_LOGIN_BAD_RESPONSE;
    else if(n->phase==NET_CERT_REJECTED)state=n->native_backend?I18N_FALLBACK_LOGIN_STEAM_CERT:I18N_FALLBACK_LOGIN_MAC_CERT;
    else if(n->busy && !n->auth_present) state=I18N_FALLBACK_LOGIN_VIA_MAC;
    if(n->auth_cancel_pending) state=I18N_FALLBACK_LOGIN_CANCELLING;
    else if(n->auth_retries) state=I18N_FALLBACK_LOGIN_RETRYING;
    else if(n->auth_error==1) state=I18N_FALLBACK_LOGIN_STALE;
    else if(n->auth_error==2) state=I18N_FALLBACK_LOGIN_RATE;
    if(n->metadata_error&&n->phase==NET_ERROR&&n->mode==8)state=I18N_FALLBACK_LOGIN_LIBRARY_SAVE;
    if(n->logout_state==LOGOUT_COMPLETE)state=n->native_backend?I18N_FALLBACK_LOGIN_SIGNED_OUT:I18N_FALLBACK_LOGIN_SIGNED_OUT_MAC;
    else if(n->logout_state==LOGOUT_PENDING||n->logout_state==LOGOUT_ERROR)
        state=n->busy?I18N_FALLBACK_LOGIN_FINISHING:n->metadata_error?I18N_FALLBACK_LOGIN_CACHE_ERROR:I18N_FALLBACK_LOGIN_LOGOUT_UNFINISHED;
    int expired=n->auth_present && n->auth_state==1 && n->auth_expires_at<=now;
    if(expired) state=I18N_FALLBACK_LOGIN_STATE_EXPIRED;
    rect(pixels,120,350,600,600,0x23374c);
    if(!expired && n->auth_present && n->auth_state==1 && n->qr.size>=21 && n->qr.size<=STEAM_QR_MAX_SIDE) {
        unsigned scale=600/(n->qr.size+8),side=(n->qr.size+8)*scale;
        int left=120+(600-(int)side)/2,top=350+(600-(int)side)/2;
        rect(pixels,left,top,(int)side,(int)side,0xffffff);
        for(unsigned y=0;y<n->qr.size;++y) for(unsigned x=0;x<n->qr.size;++x)
            if(n->qr.modules[y*n->qr.size+x]) rect(pixels,left+(int)(x+4)*(int)scale,top+(int)(y+4)*(int)scale,(int)scale,(int)scale,0);
    } else {
        if(n->auth_state==3){missing+=text(pixels,192,470,"Steam",0,white);missing+=text(pixels,192,602,T(I18N_FALLBACK_LOGIN_CONNECTED),2,accent);}
        else missing+=text(pixels,192,602,T(I18N_FALLBACK_LOGIN_CODE_HERE),2,muted);
    }
    missing+=text(pixels,790,370,T(state),2,accent);
    missing+=text(pixels,790,438,T(n->auth_state==3?I18N_FALLBACK_LOGIN_OWN_APPS:I18N_FALLBACK_LOGIN_STEP1),2,white);
    missing+=text(pixels,790,485,T(n->auth_state==3?(n->session_store_error?I18N_FALLBACK_LOGIN_SESSION_NOT_SAVED:n->session_memory_only?I18N_FALLBACK_LOGIN_SESSION_MEMORY:I18N_FALLBACK_LOGIN_SESSION_SAVED):I18N_FALLBACK_LOGIN_STEP2),2,white);
    missing+=text(pixels,790,532,T(n->auth_state==3?I18N_FALLBACK_LOGIN_LOGOUT_NOTE:I18N_FALLBACK_LOGIN_STEP3),2,white);
    char line[180];
    if(n->auth_present && n->auth_state==1 && !expired) {
        uint64_t remaining=n->auth_expires_at-now;if(remaining>120) remaining=120;
        TF(line,I18N_FALLBACK_LOGIN_VALIDITY,I18N_ARG_UINT("seconds",remaining));
        missing+=text(pixels,790,597,line,2,muted);
        missing+=text(pixels,790,640,T(I18N_FALLBACK_LOGIN_AFTER_APPROVAL),2,muted);
    } else if(n->auth_present && n->auth_state==3) {
        snprintf(line,sizeof(line),"SteamID: %s",n->auth_steam_id);
        missing+=text(pixels,790,597,line,2,muted);
        missing+=text(pixels,790,640,T(I18N_FALLBACK_LOGIN_NETWORK),2,muted);
    }
    const unsigned labels[]={n->pairing==PAIR_DENIED||(!n->native_backend&&n->logout_state==LOGOUT_COMPLETE)?I18N_FALLBACK_LOGIN_CONNECT_CONSOLE:n->auth_state==3?I18N_FALLBACK_LOGIN_SIGN_IN_AGAIN:I18N_FALLBACK_LOGIN_START,(n->auth_state==9 || n->auth_state==5)?I18N_FALLBACK_DIAG_RETRY:I18N_FALLBACK_LOGIN_CHECK,n->auth_state==3?I18N_FALLBACK_TILE_LIBRARY:n->auth_state==7?I18N_FALLBACK_LOGIN_PAUSE:I18N_FALLBACK_LOGIN_CANCEL,(n->logout_state==LOGOUT_PENDING||n->logout_state==LOGOUT_ERROR)?I18N_FALLBACK_LOGIN_FINISH_LOGOUT:n->native_backend?I18N_FALLBACK_LOGIN_SIGN_OUT:I18N_FALLBACK_LOGIN_SIGN_OUT_UNLINK};
    for(unsigned i=0;i<4;++i) {
        int x=790+(int)(i%2)*515,y=685+(int)(i/2)*112;
        rect(pixels,x,y,485,88,s->exit_choice==i ? accent : 0x23374c);
        rect(pixels,x+3,y+3,479,82,s->exit_choice==i ? 0x304c65 : 0x23374c);
        missing+=text(pixels,x+20,y+28,T(labels[i]),2,white);
    }
    missing+=text(pixels,790,914,T(I18N_FALLBACK_LOGIN_BACK),2,muted);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected) {
        // A disconnected controller hides the sensitive challenge, preserving the normal reconnect overlay.
        rect(pixels,120,350,1680,600,bg);
        missing+=text(pixels,360,430,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);
        missing+=text(pixels,360,534,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,accent);
    }
    return missing;
}

/* External names may use glyphs outside the bundled font. Replace those visibly
 * and clip by measured advance; never terminate the application for metadata. */
static void external_text(uint32_t *pixels,int x,int y,const char *value,int width,unsigned color)
{
    char shown[1032];size_t size=0;int used=0,clipped=0;
    while(*value) {
        const char *start=value;uint32_t code=ui_next_utf8(&value);
        const UiGlyph *g=glyph(faces[2],code);int supported=g!=NULL;
        if(!g)g=glyph(faces[2],'?');
        if(used+g->advance+ui_text_width("...",2)>width){clipped=1;break;}
        size_t bytes=supported?(size_t)(value-start):1;
        if(size+bytes+4>=sizeof(shown)){clipped=1;break;}
        if(supported){for(size_t i=0;i<bytes;++i)shown[size++]=start[i];}else shown[size++]='?';
        used+=g->advance;
    }
    if(clipped){shown[size++]='.';shown[size++]='.';shown[size++]='.';}shown[size]=0;
    (void)text(pixels,x,y,shown,2,color);
}
int ui_library_state(const NetworkStatus *n)
{
    if(!n||n->licenses_state<0||n->licenses_state>3||n->licenses_state==3)return LIBRARY_FAILED;
    if(n->licenses_state==1)return LIBRARY_LOADING;
    if(n->licenses_state!=2||!n->catalog)return LIBRARY_WAITING;
    if(!n->licenses_total)return LIBRARY_EMPTY;
    if(n->catalog_query[0]&&!n->catalog_matches)return LIBRARY_SEARCH_EMPTY;
    if(n->catalog_filter==0&&!n->catalog_counts[0])return LIBRARY_NO_GAMES;
    if(!n->catalog_matches)return LIBRARY_FILTER_EMPTY;
    return LIBRARY_READY;
}
const char *ui_library_message(const NetworkStatus *n)
{
    static const unsigned messages[]={I18N_FALLBACK_LIBRARY_MSG_WAITING,I18N_FALLBACK_LIBRARY_MSG_LOADING,
        I18N_FALLBACK_LIBRARY_MSG_FAILED,I18N_FALLBACK_LIBRARY_MSG_EMPTY,
        I18N_FALLBACK_LIBRARY_MSG_NO_GAMES,I18N_FALLBACK_LIBRARY_MSG_FILTER_EMPTY,I18N_KEY_COUNT /* ready: "" */,I18N_FALLBACK_LIBRARY_MSG_SEARCH_EMPTY};
    return T(messages[ui_library_state(n)]);
}
const char *ui_library_error_hint(int failure)
{
    switch(failure){
    case LIBERR_TIMEOUT:return T(I18N_FALLBACK_LIBRARY_ERROR_TIMEOUT);
    case LIBERR_CERTIFICATE:return T(I18N_FALLBACK_LIBRARY_ERROR_CERTIFICATE);
    case LIBERR_RESPONSE:return T(I18N_FALLBACK_LIBRARY_ERROR_RESPONSE);
    case LIBERR_STEAM:return T(I18N_FALLBACK_LIBRARY_ERROR_STEAM);
    case LIBERR_RATE:return T(I18N_FALLBACK_LIBRARY_ERROR_RATE);
    case LIBERR_INCOMPLETE:return T(I18N_FALLBACK_LIBRARY_ERROR_INCOMPLETE);
    case LIBERR_STORAGE:return T(I18N_FALLBACK_LIBRARY_ERROR_STORAGE);
    case LIBERR_VERSION:return T(I18N_FALLBACK_LIBRARY_ERROR_VERSION);
    case LIBERR_MEMORY:return T(I18N_FALLBACK_LIBRARY_ERROR_MEMORY);
    case LIBERR_INTERNAL:return T(I18N_FALLBACK_LIBRARY_ERROR_INTERNAL);
    case LIBERR_SESSION:return T(I18N_FALLBACK_LIBRARY_ERROR_SESSION);
    case LIBERR_PAIRING:return T(I18N_FALLBACK_LIBRARY_ERROR_PAIRING);
    default:return T(I18N_FALLBACK_LIBRARY_ERROR_SERVICE);
    }
}
const char *ui_refresh_error_hint(int failure)
{
    switch(failure){
    case LIBERR_TIMEOUT:return T(I18N_FALLBACK_LIBRARY_REFRESH_TIMEOUT);
    case LIBERR_CERTIFICATE:return T(I18N_FALLBACK_LIBRARY_REFRESH_CERTIFICATE);
    case LIBERR_RESPONSE:return T(I18N_FALLBACK_LIBRARY_REFRESH_RESPONSE);
    case LIBERR_STEAM:return T(I18N_FALLBACK_LIBRARY_REFRESH_STEAM);
    case LIBERR_RATE:return T(I18N_FALLBACK_LIBRARY_REFRESH_RATE);
    case LIBERR_INCOMPLETE:return T(I18N_FALLBACK_LIBRARY_REFRESH_INCOMPLETE);
    case LIBERR_STORAGE:return T(I18N_FALLBACK_LIBRARY_REFRESH_STORAGE);
    case LIBERR_VERSION:return T(I18N_FALLBACK_LIBRARY_REFRESH_VERSION);
    case LIBERR_MEMORY:return T(I18N_FALLBACK_LIBRARY_REFRESH_MEMORY);
    case LIBERR_INTERNAL:return T(I18N_FALLBACK_LIBRARY_REFRESH_INTERNAL);
    default:return T(I18N_FALLBACK_LIBRARY_REFRESH_SERVICE);
    }
}
static void cover_draw_at(uint32_t *pixels,const CoverView *cover,uint32_t appid,int x,int y,int w,int h)
{
    rect(pixels,x-3,y-3,w+6,h+6,0x304c65);rect(pixels,x,y,w,h,0x172638);
    if(cover&&cover->appid==appid&&cover->state==COVER_READY){
        for(int j=0;j<h;++j)for(int i=0;i<w;++i)pixels[(y+j)*UI_WIDTH+x+i]=rgba(cover->pixels[(j*COVER_HEIGHT/h)*COVER_WIDTH+i*COVER_WIDTH/w]);
    }else{
        // Code-native library spine: distinguish absence from another game's art.
        rect(pixels,x+w/2-47,y+h/2-86,94,130,0x304c65);rect(pixels,x+w/2-40,y+h/2-86,5,130,0x7eccef);
        rect(pixels,x+w/2-24,y+h/2-63,54,4,0x9cb1c4);rect(pixels,x+w/2-24,y+h/2-51,35,4,0x9cb1c4);
        const char *label=T(cover&&cover->appid==appid&&cover->state==COVER_UNAVAILABLE?I18N_FALLBACK_LIBRARY_NO_COVER:I18N_FALLBACK_LIBRARY_COVER_LOADING);
        (void)text(pixels,x+12,y+h-72,label,2,0x9cb1c4);
    }
}
static int catalog_screen(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const CoverView *cover,const char *build)
{
    if(n->licenses_count>8||n->catalog_filter< -2||n->catalog_filter>5||n->catalog_sort<0||n->catalog_sort>=SORT_COUNT)return -1;
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    static const unsigned filter_keys[]={I18N_FALLBACK_LIBRARY_FILTER_DLC_OTHER,I18N_FALLBACK_LIBRARY_FILTER_ALL,I18N_FALLBACK_LIBRARY_FILTER_GAMES,
        I18N_FALLBACK_LIBRARY_FILTER_DLC,I18N_FALLBACK_LIBRARY_FILTER_TOOLS,I18N_FALLBACK_LIBRARY_FILTER_DEMOS,I18N_FALLBACK_LIBRARY_FILTER_OTHER,
        I18N_FALLBACK_LIBRARY_FILTER_UNKNOWN};
    const char *filter_name=T(filter_keys[n->catalog_filter+2]);
    int state=ui_library_state(n),ready=n->catalog&&n->licenses_state==2;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_TILE_LIBRARY),0,white);
    char line[256];
    char updated[32];snprintf(updated,sizeof(updated),"%s",T(I18N_FALLBACK_LIBRARY_NO_DATE));if(n->metadata_updated_at)game_details_date(n->metadata_updated_at,updated);
    if(ready)TF(line,n->metadata_from_disk?I18N_FALLBACK_LIBRARY_SUMMARY_SAVED:I18N_FALLBACK_LIBRARY_SUMMARY,I18N_ARG_UINT("games",n->catalog_counts[0]),
        I18N_ARG_UINT("apps",n->licenses_total),I18N_ARG_STR("date",updated));
    else snprintf(line,sizeof(line),"%s",T(I18N_FALLBACK_LIBRARY_SUBTITLE));
    missing+=text(pixels,124,280,line,2,muted);
    if(ready){
        if(n->catalog_matches)TF(line,I18N_FALLBACK_LIBRARY_FILTER_PAGE,
            I18N_ARG_STR("filter",filter_name),I18N_ARG_UINT("matches",n->catalog_matches),I18N_ARG_UINT("first",n->licenses_page*8+1),
            I18N_ARG_UINT("last",n->licenses_page*8+n->licenses_count),I18N_ARG_UINT("page",n->licenses_page+1),I18N_ARG_UINT("pages",n->licenses_pages));
        else TF(line,I18N_FALLBACK_LIBRARY_FILTER_NONE,I18N_ARG_STR("filter",filter_name));
    }else if(state==LIBRARY_LOADING&&n->licenses_total)TF(line,I18N_FALLBACK_LIBRARY_FETCHED,I18N_ARG_UINT("fetched",n->licenses_fetched),I18N_ARG_UINT("total",n->licenses_total));
    else snprintf(line,sizeof(line),"%s",T(state==LIBRARY_FAILED?I18N_FALLBACK_LIBRARY_SYNC_FAILED:state==LIBRARY_LOADING?I18N_FALLBACK_LIBRARY_SYNC_WAITING:I18N_FALLBACK_LIBRARY_SYNC_SOON));
    missing+=text(pixels,124,330,line,2,accent);
    int left=cover?464:154,offset=cover?310:0;
    int search_enabled=ready;
    for(unsigned i=0;i<3;++i){int x=i==0?750:i==1?1170:1370,w=i==0?400:i==1?180:430;unsigned selected=s->exit_choice==12+i;
        rect(pixels,x,185,w,68,selected?accent:0x23374c);rect(pixels,x+3,188,w-6,62,selected?0x304c65:0x23374c);
        if(!i){char query[180];if(n->catalog_query[0])TF(query,I18N_FALLBACK_LIBRARY_SEARCH_QUERY,I18N_ARG_STR("query",n->catalog_query));else snprintf(query,sizeof(query),"%s",T(I18N_FALLBACK_LIBRARY_SEARCH));external_text(pixels,x+20,205,query,w-40,search_enabled?white:muted);}
        else if(i==1)missing+=text(pixels,x+20,205,T(I18N_FALLBACK_LIBRARY_CLEAR),2,search_enabled&&n->catalog_query[0]?white:muted);
        else {char label[96];TF(label,I18N_FALLBACK_LIBRARY_SORT,I18N_ARG_STR("sort",library_sort_label(n->catalog_sort)));external_text(pixels,x+20,205,label,w-40,search_enabled?white:muted);}
    }
    if(state==LIBRARY_READY){
        missing+=text(pixels,left,370,T(I18N_FALLBACK_LIBRARY_COLUMN_NAME),2,muted);
        missing+=text(pixels,n->show_playtime?1135:1430,370,T(I18N_FALLBACK_LIBRARY_COLUMN_TYPE),2,muted);
        if(n->show_playtime)missing+=text(pixels,1470,370,T(I18N_FALLBACK_LIBRARY_COLUMN_TIME),2,muted);
    }
    rect(pixels,120,420,1680,370,0x23374c);
    if(state==LIBRARY_READY){
        if(cover&&n->licenses_count){
            uint32_t selected=n->catalog_apps[0].appid;
            if(s->exit_choice>=4&&s->exit_choice<n->licenses_count+4)selected=n->catalog_apps[s->exit_choice-4].appid;
            else for(uint32_t i=0;i<n->licenses_count;++i)if(n->catalog_apps[i].appid==cover->appid)selected=cover->appid;
            cover_draw_at(pixels,cover,selected,151,438,216,324);
        }
        for(uint32_t i=0;i<n->licenses_count;++i){
            const ContractApp *a=&n->catalog_apps[i];if(a->app_type<0||a->app_type>5)return -1;
            int y=432+(int)i*44;
            if(s->exit_choice==i+4){rect(pixels,120+offset,y-3,1680-offset,44,0x304c65);rect(pixels,120+offset,y-3,6,44,accent);}
            external_text(pixels,left,y,a->name[0]?a->name:T(I18N_FALLBACK_LIBRARY_NO_NAME),(n->show_playtime?950:1240)-offset,white);
            external_text(pixels,n->show_playtime?1135:1430,y,T(a->entitlement==CONTRACT_FAMILY?I18N_FAMILY_BADGE:TYPES[a->app_type]),n->show_playtime?300:345,accent);
            if(n->show_playtime){
                if(playtime_display_format(a->has_playtime,a->playtime_minutes,line))return -1;
                external_text(pixels,1470,y,line,305,white);
            }
        }
    }else{
        missing+=text(pixels,154,480,ui_library_message(n),1,white);
        const char *hint=T(state==LIBRARY_SEARCH_EMPTY?I18N_FALLBACK_LIBRARY_HINT_SEARCH_EMPTY:state==LIBRARY_FAILED?(n->native_backend?I18N_FALLBACK_LIBRARY_HINT_FAILED_STEAM:I18N_FALLBACK_LIBRARY_HINT_FAILED_MAC):
            state==LIBRARY_EMPTY?I18N_FALLBACK_LIBRARY_HINT_EMPTY:
            state==LIBRARY_NO_GAMES?I18N_FALLBACK_LIBRARY_HINT_NO_GAMES:
            state==LIBRARY_FILTER_EMPTY?I18N_FALLBACK_LIBRARY_HINT_FILTER_EMPTY:
            I18N_FALLBACK_LIBRARY_HINT_DEFAULT);
        if(state==LIBRARY_FAILED){hint=ui_library_error_hint(n->licenses_failure);if(n->native_backend){if(n->licenses_failure==LIBERR_CERTIFICATE)hint=T(I18N_FALLBACK_LOGIN_STEAM_CERT);else if(n->licenses_failure==LIBERR_SERVICE||n->licenses_failure==LIBERR_STEAM)hint=T(I18N_FALLBACK_LOGIN_STEAM_UNREACHABLE);}}
        else if(state==LIBRARY_LOADING&&n->licenses_retry_seconds)hint=T(n->licenses_failure==LIBERR_RATE?
            I18N_FALLBACK_LIBRARY_HINT_RATE_WAIT:I18N_FALLBACK_LIBRARY_HINT_STEAM_WAIT);
        missing+=text(pixels,154,565,hint,2,muted);
        if(n->licenses_retry_seconds){TF(line,state==LIBRARY_LOADING?I18N_FALLBACK_LIBRARY_RETRY_AUTO:I18N_FALLBACK_LIBRARY_RETRY_MANUAL,I18N_ARG_UINT("seconds",n->licenses_retry_seconds),I18N_ARG_UINT("tries",n->licenses_retries),I18N_ARG_UINT("max",LIBRARY_MAX_RETRIES));missing+=text(pixels,154,630,line,2,accent);}
    }
    char filter[96];TF(filter,I18N_FALLBACK_LIBRARY_FILTER,I18N_ARG_STR("filter",filter_name));
    const char *labels[]={T(n->licenses_retry_seconds?I18N_FALLBACK_LIBRARY_WAIT:n->refresh_state==REFRESH_LOADING?I18N_FALLBACK_LIBRARY_REFRESHING:n->refresh_state==REFRESH_FAILED?I18N_FALLBACK_LIBRARY_RETRY:state==LIBRARY_FAILED?I18N_FALLBACK_LIBRARY_RETRY:state==LIBRARY_LOADING?I18N_FALLBACK_LIBRARY_SYNCING:I18N_FALLBACK_LIBRARY_REFRESH),T(I18N_FALLBACK_COMMON_NEXT_PAGE),T(I18N_FALLBACK_COMMON_PREVIOUS_PAGE),filter};
    int enabled[]={!n->busy&&state!=LIBRARY_LOADING&&n->refresh_state!=REFRESH_LOADING&&!n->licenses_retry_seconds,ready&&n->licenses_page+1<n->licenses_pages,ready&&n->licenses_page>0,ready};
    for(unsigned i=0;i<4;++i){int x=120+(int)(i%2)*856,y=805+(int)(i/2)*80;
        rect(pixels,x,y,824,68,s->exit_choice==i?accent:0x23374c);rect(pixels,x+3,y+3,818,62,s->exit_choice==i?0x304c65:0x23374c);
        missing+=text(pixels,x+24,y+20,labels[i],2,enabled[i]?white:muted);
    }
    const char *footer=T(ready&&n->show_playtime&&!n->playtime_ready?I18N_FALLBACK_LIBRARY_FOOTER_NO_PLAYTIME:I18N_FALLBACK_LIBRARY_FOOTER_DEFAULT);
    if(ready){
        if((n->refresh_state==REFRESH_LOADING||n->refresh_state==REFRESH_FAILED)&&n->licenses_retry_seconds){
            TF(line,n->refresh_state==REFRESH_LOADING?I18N_FALLBACK_LIBRARY_FOOTER_RETRY_AUTO:I18N_FALLBACK_LIBRARY_FOOTER_RETRY_MANUAL,I18N_ARG_UINT("seconds",n->licenses_retry_seconds),I18N_ARG_UINT("tries",n->licenses_retries),I18N_ARG_UINT("max",LIBRARY_MAX_RETRIES));footer=line;
        }else if(n->refresh_state==REFRESH_LOADING){TF(line,I18N_FALLBACK_LIBRARY_FOOTER_REFRESHING,I18N_ARG_UINT("fetched",n->sync_fetched),I18N_ARG_UINT("total",n->sync_total));footer=line;}
        else if(n->refresh_state==REFRESH_FAILED)footer=n->native_backend&&n->licenses_failure==LIBERR_SERVICE?T(I18N_FALLBACK_LIBRARY_REFRESH_STEAM):ui_refresh_error_hint(n->licenses_failure);
        else if(n->refresh_state==REFRESH_CANCELLED)footer=T(I18N_FALLBACK_LIBRARY_FOOTER_CANCELLED);
        else if(n->metadata_error)footer=T(I18N_FALLBACK_LIBRARY_FOOTER_CACHE_ERROR);
        else if(n->metadata_from_disk)footer=T(I18N_FALLBACK_LIBRARY_FOOTER_FROM_DISK);
    }
    missing+=text(pixels,124,978,footer,2,muted);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected){rect(pixels,120,420,1680,370,bg);missing+=text(pixels,360,460,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);}
    return missing;
}

int ui_draw_licenses(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const char *build)
{
    if(!pixels||!s||!n||s->exit_choice>14||n->licenses_count>32)return -1;
    if(n->catalog)return catalog_screen(pixels,s,n,NULL,build);
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_LICENSES_TITLE),0,white);
    missing+=text(pixels,124,290,T(I18N_FALLBACK_LICENSES_SUBTITLE),2,muted);
    char line[180];
    if(n->licenses_state==2)TF(line,I18N_FALLBACK_LICENSES_SUMMARY,I18N_ARG_UINT("fetched",n->licenses_fetched),I18N_ARG_UINT("total",n->licenses_total),
        I18N_ARG_UINT("packages",n->licenses_packages),I18N_ARG_UINT("page",n->licenses_page+1),I18N_ARG_UINT("pages",n->licenses_pages));
    else if(n->licenses_state==1)TF(line,I18N_FALLBACK_LICENSES_LOADING,I18N_ARG_UINT("fetched",n->licenses_fetched),I18N_ARG_UINT("total",n->licenses_total));
    else if(n->licenses_state==3)TF(line,I18N_FALLBACK_LICENSES_FAILED,I18N_ARG_INT("code",n->licenses_error));
    else snprintf(line,sizeof(line),"%s",T(I18N_FALLBACK_LICENSES_CHOOSE));
    missing+=text(pixels,124,340,line,2,accent);
    rect(pixels,120,390,1680,390,0x23374c);
    if(n->licenses_state==2) {
        for(unsigned i=0;i<n->licenses_count;++i){snprintf(line,sizeof(line),"AppID: %u",n->licenses_ids[i]);missing+=text(pixels,150+(int)(i%4)*420,410+(int)(i/4)*45,line,2,white);}
        if(!n->licenses_total)missing+=text(pixels,150,430,T(I18N_FALLBACK_LICENSES_NONE),2,white);
    }
    const char *labels[]={T(I18N_FALLBACK_LICENSES_RELOAD),T(I18N_FALLBACK_COMMON_NEXT_PAGE),T(I18N_FALLBACK_COMMON_PREVIOUS_PAGE),T(I18N_FALLBACK_LICENSES_MENU)};
    for(unsigned i=0;i<4;++i){int x=120+(int)(i%2)*856,y=805+(int)(i/2)*80;
        rect(pixels,x,y,824,68,s->exit_choice==i?accent:0x23374c);rect(pixels,x+3,y+3,818,62,s->exit_choice==i?0x304c65:0x23374c);
        missing+=text(pixels,x+24,y+20,labels[i],2,white);}
    missing+=text(pixels,124,978,T(I18N_FALLBACK_LICENSES_FOOTER),2,muted);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected){rect(pixels,120,390,1680,390,bg);missing+=text(pixels,360,460,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);}
    return missing;
}

int ui_draw_logout(uint32_t *pixels,const Navigation *s,const char *build)
{
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,220,T(I18N_FALLBACK_LOGOUT_TITLE),0,white);
    missing+=text(pixels,124,390,T(I18N_FALLBACK_LOGOUT_BODY),2,white);
    missing+=text(pixels,124,455,T(I18N_FALLBACK_LOGOUT_NEXT),2,muted);
    missing+=text(pixels,124,520,T(I18N_FALLBACK_LOGOUT_KEPT),2,muted);
    const char *labels[]={T(I18N_FALLBACK_NAV_STAY),T(I18N_FALLBACK_LOGOUT_CONFIRM)};
    for(unsigned i=0;i<2;++i){int x=120+(int)i*660,y=685;
        rect(pixels,x,y,620,110,s->exit_choice==i?accent:0x23374c);
        rect(pixels,x+3,y+3,614,104,0x23374c);missing+=text(pixels,x+32,y+38,labels[i],1,white);}
    missing+=text(pixels,124,914,T(I18N_FALLBACK_LOGOUT_HINT),2,muted);
    char line[80];snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected){rect(pixels,120,350,1680,500,bg);missing+=text(pixels,360,430,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);}
    return missing;
}

static int shell_button(uint32_t *pixels,int x,int y,const char *label,int active)
{
    rect(pixels,x,y,824,108,active?0x7eccef:0x23374c);
    rect(pixels,x+3,y+3,818,102,active?0x304c65:0x23374c);
    return text(pixels,x+26,y+34,label,2,0xedf4f8);
}
int ui_draw_settings(uint32_t *pixels,const Navigation *s,const SettingsStatus *n,unsigned draft,const char *build)
{
    if(!pixels||!s||!n||draft>4||s->exit_choice>3)return -1;
    static const unsigned states[]={I18N_FALLBACK_SETTINGS_STATE_DEFAULT,I18N_FALLBACK_SETTINGS_STATE_LOADED,I18N_FALLBACK_SETTINGS_STATE_RECOVERED,
        I18N_FALLBACK_SETTINGS_STATE_SAVED,I18N_FALLBACK_SETTINGS_STATE_KEPT,I18N_FALLBACK_SETTINGS_STATE_ERROR,I18N_FALLBACK_SETTINGS_STATE_LOADING};
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,0x172638);rect(pixels,120,95,5,38,0x7eccef);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,0xedf4f8);
    missing+=text(pixels,120,175,T(I18N_FALLBACK_TILE_SETTINGS),0,0xedf4f8);
    missing+=text(pixels,124,303,T(I18N_FALLBACK_SETTINGS_SUBTITLE),2,0x9cb1c4);
    rect(pixels,120,365,1680,210,0x23374c);
    missing+=text(pixels,154,404,T(n->busy?I18N_FALLBACK_COMMON_BUSY:n->state>=0&&n->state<7?states[n->state]:I18N_FALLBACK_SETTINGS_CHECK_DIAGNOSTICS),2,0x7eccef);
    char line[180];TF(line,I18N_FALLBACK_SETTINGS_SAVED_CHOICE,I18N_ARG_STR("tile",T(n->startup_tile<5?TILES[n->startup_tile]:I18N_FALLBACK_SETTINGS_NONE)));
    missing+=text(pixels,154,470,line,1,0xedf4f8);
    snprintf(line,sizeof(line),"Start: %s",T(TILES[draft]));
    const char *labels[]={line,T(I18N_FALLBACK_STORAGE_SAVE),T(I18N_FALLBACK_SETTINGS_LOAD),T(I18N_FALLBACK_STORAGE_TITLE)};
    for(unsigned i=0;i<4;++i)missing+=shell_button(pixels,120+(int)(i%2)*856,620+(int)(i/2)*135,labels[i],s->exit_choice==i);
    missing+=text(pixels,124,912,T(I18N_FALLBACK_SETTINGS_HINT),2,0x9cb1c4);
    missing+=text(pixels,124,978,T(I18N_FALLBACK_COMMON_BACK_PREVIOUS),2,0x7eccef);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,0x9cb1c4);
    return missing;
}
int ui_draw_connection(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const char *build)
{
    if(!pixels||!s||!n||s->exit_choice>3)return -1;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,0x172638);rect(pixels,120,95,5,38,0x7eccef);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,0xedf4f8);
    missing+=text(pixels,120,175,T(n->native_backend?I18N_FALLBACK_CONNECTION_TITLE_STEAM:I18N_FALLBACK_DIAG_MAC_TITLE),0,0xedf4f8);
    missing+=text(pixels,124,303,T(n->native_backend?I18N_FALLBACK_CONNECTION_SUBTITLE_STEAM:I18N_FALLBACK_CONNECTION_SUBTITLE_MAC),2,0x9cb1c4);
    rect(pixels,120,365,1680,210,0x23374c);
    unsigned status=n->busy?I18N_FALLBACK_CONNECTION_CHECKING:n->pairing==PAIR_PENDING?I18N_FALLBACK_CONNECTION_APPROVE:
        n->pairing==PAIR_DENIED?I18N_FALLBACK_CONNECTION_PAIR_NEEDED:n->pairing==PAIR_STORAGE_ERROR?I18N_FALLBACK_CONNECTION_PAIR_STORAGE:
        n->phase==NET_ERROR||n->phase==NET_TIMEOUT||n->phase==NET_BAD_RESPONSE||n->phase==NET_CERT_REJECTED?I18N_FALLBACK_CONNECTION_MAC_UNREACHABLE:
        n->pairing==PAIR_GRANTED||n->auth_state==3?I18N_FALLBACK_CONNECTION_CONNECTED:I18N_FALLBACK_CONNECTION_CHOOSE;
    if(n->native_backend)status=n->busy?I18N_FALLBACK_CONNECTION_CHECKING_STEAM:n->auth_state==3?I18N_FALLBACK_LOGIN_STATE_ACTIVE:I18N_FALLBACK_CONNECTION_SIGN_IN;
    missing+=text(pixels,154,404,T(status),2,0x7eccef);
    char line[160];
    if(n->pairing==PAIR_PENDING)TF(line,I18N_FALLBACK_CONNECTION_PAIRING_CODE,I18N_ARG_STR("code",n->pairing_code));
    else snprintf(line,sizeof(line),"%s",T(n->native_backend?(n->session_store_error?I18N_FALLBACK_CONNECTION_STORE_ERROR:n->auth_state==3&&n->session_memory_only?I18N_FALLBACK_CONNECTION_MEMORY_ONLY:n->auth_state==3?I18N_FALLBACK_CONNECTION_SAVED:I18N_FALLBACK_CONNECTION_WILL_SAVE):I18N_FALLBACK_CONNECTION_PAIRING_INFO));
    missing+=text(pixels,154,470,line,1,0xedf4f8);
    const char *labels[]={T(n->native_backend?I18N_FALLBACK_LOGIN_CHECK:I18N_FALLBACK_DIAG_CHECK_ACCESS),T(n->native_backend?I18N_FALLBACK_CONNECTION_STEAM_LOGIN:I18N_FALLBACK_CONNECTION_PAIR),T(I18N_FALLBACK_TILE_STEAM),T(I18N_FALLBACK_CONNECTION_NETWORK_DIAGNOSTICS)};
    for(unsigned i=0;i<4;++i)missing+=shell_button(pixels,120+(int)(i%2)*856,620+(int)(i/2)*135,labels[i],s->exit_choice==i);
    missing+=text(pixels,124,978,T(I18N_FALLBACK_COMMON_SELECT_PREVIOUS),2,0x7eccef);
    snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,0x9cb1c4);
    return missing;
}
int ui_draw_library(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const char *build)
{
    if(!n)return -1;
    NetworkStatus shown=*n;
    if(!shown.catalog){shown.catalog=1;shown.catalog_filter=0;shown.licenses_count=0;if(shown.licenses_state==2)shown.licenses_state=0;}
    return ui_draw_licenses(pixels,s,&shown,build);
}
int ui_draw_search(uint32_t *pixels,const Navigation *s,const SearchEditor *editor,const char *build)
{
    if(!pixels||!s||!editor||s->exit_choice>=SEARCH_KEY_COUNT||!search_query_valid(editor->draft))return -1;
    const unsigned bg=0x172638,white=0xedf4f8,muted=0x9cb1c4,accent=0x7eccef;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);missing+=text(pixels,120,175,T(I18N_FALLBACK_SEARCH_TITLE),0,white);
    missing+=text(pixels,124,280,T(I18N_FALLBACK_SEARCH_SUBTITLE),2,muted);
    char count[32];snprintf(count,sizeof(count),"%u / 64",search_characters(editor->draft));missing+=text(pixels,1640,280,count,2,editor->limited?accent:muted);
    rect(pixels,120,320,1680,65,0x23374c);
    if(editor->draft[0]){
        const char *shown=editor->draft;int clipped=0;
        while(*shown&&ui_text_width(shown,2)>1530){(void)ui_next_utf8(&shown);clipped=1;}
        char line[160];snprintf(line,sizeof(line),"%s%s |",clipped?"...":"",shown);external_text(pixels,154,338,line,1610,white);
    }else missing+=text(pixels,154,338,T(I18N_FALLBACK_SEARCH_PLACEHOLDER),2,muted);
    for(unsigned key=0;key<SEARCH_KEY_COUNT;++key){
        int action=key>=50;unsigned col=action?key-50:key%10,row=action?5:key/10;
        int w=action?320:150,x=120+(int)col*(action?340:170),y=action?828:410+(int)row*76,h=64;
        int selected=s->exit_choice==key;rect(pixels,x,y,w,h,selected?accent:0x23374c);rect(pixels,x+3,y+3,w-6,h-6,selected?0x304c65:0x23374c);
        const char *label=search_key_label(key);int role=action?2:1;
        missing+=text(pixels,x+(w-ui_text_width(label,role))/2,y+(action?19:11),label,role,white);
    }
    missing+=text(pixels,124,932,T(editor->limited?I18N_FALLBACK_SEARCH_LIMIT:I18N_FALLBACK_SEARCH_HINT),2,editor->limited?accent:muted);
    char line[80];snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    if(!s->connected){rect(pixels,120,320,1680,590,bg);missing+=text(pixels,360,460,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,white);missing+=text(pixels,360,560,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,accent);}
    return missing;
}
int ui_draw_library_cover(uint32_t *pixels,const Navigation *s,const NetworkStatus *n,const CoverView *cover,const char *build)
{
    if(!pixels||!s||!n||!cover||s->exit_choice>14)return -1;
    NetworkStatus shown=*n;
    if(!shown.catalog){shown.catalog=1;shown.catalog_filter=0;shown.licenses_count=0;if(shown.licenses_state==2)shown.licenses_state=0;}
    return catalog_screen(pixels,s,&shown,cover,build);
}
int ui_game_name_rows(const char *name,char rows[7][257])
{
    if(!name||!rows)return -1;
    size_t remaining=0;while(remaining<=256&&name[remaining])++remaining;
    if(remaining>256)return -1;
    unsigned row=0,size=0;int width=0;rows[0][0]=0;
    while(*name){const char *start=name;uint32_t code=ui_next_utf8(&name);
        const UiGlyph *g=glyph(faces[2],code);int supported=g!=NULL;
        if(!g)g=glyph(faces[2],'?');
        if(width+g->advance>1240){rows[row][size]=0;if(++row==7)return -1;size=0;width=0;}
        size_t bytes=supported?(size_t)(name-start):1;
        if(size+bytes>256)return -1;
        if(supported){for(size_t i=0;i<bytes;++i)rows[row][size++]=start[i];}else rows[row][size++]='?';
        width+=g->advance;
    }
    rows[row][size]=0;return (int)row+1;
}
int ui_draw_game(uint32_t *pixels,const Navigation *s,const GameDetails *detail,int valid,const CoverView *cover,const char *build)
{
    if(!pixels||!s||!detail)return -1;
    const ContractApp *a=&detail->app;
    if(a->app_type<0||a->app_type>5||detail->source<0||detail->source>DETAIL_SOURCE_CACHED_PACKAGES)return -1;
    const unsigned bg=0x172638,white=0xedf4f8,accent=0x7eccef,muted=0x9cb1c4;
    rect(pixels,0,0,UI_WIDTH,UI_HEIGHT,bg);rect(pixels,120,95,5,38,accent);
    int missing=text(pixels,145,96,"PS5 PC GAME LAUNCHER",2,white);
    missing+=text(pixels,120,175,T(a->app_type==0?I18N_FALLBACK_GAME_TITLE_GAME:I18N_FALLBACK_GAME_TITLE_APP),0,white);
    rect(pixels,120,285,1680,570,0x23374c);rect(pixels,120,285,6,570,accent);
    if(valid){
        cover_draw_at(pixels,cover,a->appid,151,310,300,450);
        char rows[7][257];int count=ui_game_name_rows(a->name[0]?a->name:T(I18N_FALLBACK_LIBRARY_NO_NAME),rows);if(count<0)return -1;
        for(int i=0;i<count;++i)missing+=text(pixels,520,310+i*42,rows[i],2,white);
        int y=310+count*42+24;char line[200];
        if(a->entitlement==CONTRACT_FAMILY)snprintf(line,sizeof(line),"%s",T(I18N_FAMILY_BADGE));
        else TF(line,I18N_FALLBACK_GAME_APPID,I18N_ARG_UINT("appid",a->appid),I18N_ARG_STR("type",T(TYPES[a->app_type])));
        missing+=text(pixels,520,y,line,2,accent);y+=44;
        TF(line,I18N_FALLBACK_GAME_STEAM_TYPE,I18N_ARG_STR("type",a->source_type[0]?a->source_type:T(I18N_FALLBACK_COMMON_NO_DATA)));external_text(pixels,520,y,line,1240,muted);y+=44;
        char duration[PLAYTIME_TEXT_BYTES];if(playtime_display_format(a->has_playtime,a->playtime_minutes,duration))return -1;
        TF(line,I18N_FALLBACK_GAME_PLAYTIME,I18N_ARG_STR("time",duration));
        missing+=text(pixels,520,y,line,2,white);y+=44;
        missing+=text(pixels,520,y,T(detail->app.entitlement==CONTRACT_FAMILY?I18N_FAMILY_DETAIL:detail->source==DETAIL_SOURCE_OWN_PACKAGES?I18N_FALLBACK_GAME_OWN_PACKAGES:detail->source==DETAIL_SOURCE_CACHED_PACKAGES?I18N_FALLBACK_GAME_CACHED_PACKAGES:I18N_FALLBACK_GAME_NO_LICENSE_DATA),2,accent);y+=44;
        char stamp[32];
        if(detail->has_sync&&game_details_date(detail->synchronized_at,stamp)==0)TF(line,I18N_FALLBACK_GAME_SYNCED,I18N_ARG_STR("date",stamp));
        else snprintf(line,sizeof(line),"%s",T(I18N_FALLBACK_GAME_SYNCED_NONE));
        missing+=text(pixels,520,y,line,2,muted);
    }else missing+=text(pixels,154,430,T(I18N_FALLBACK_GAME_GONE),2,accent);
    rect(pixels,120,880,824,68,accent);rect(pixels,123,883,818,62,0x304c65);
    missing+=text(pixels,146,900,T(I18N_FALLBACK_GAME_BACK),2,white);
    missing+=text(pixels,124,978,T(I18N_FALLBACK_GAME_HINT),2,accent);
    char line[80];snprintf(line,sizeof(line),"Build %s",build);missing+=text(pixels,1460,978,line,2,muted);
    return missing;
}

int ui_draw_location(uint32_t *pixels,const Navigation *s,const NetworkStatus *n)
{
    if(!pixels||!s||!n||s->view>=NAV_VIEW_COUNT||s->depth>NAV_HISTORY_LIMIT)return -1;
    char path[256]={0};size_t used=0;
    for(unsigned i=0;i<s->depth;++i){int add=snprintf(path+used,sizeof(path)-used,"%s / ",nav_title(s->history[i].view));if(add<0||(size_t)add>=sizeof(path)-used)break;used+=(size_t)add;}
    (void)snprintf(path+used,sizeof(path)-used,"%s",nav_title(s->view));
    rect(pixels,650,90,1150,48,0x172638);external_text(pixels,650,96,path,1150,0x9cb1c4);
    if(s->view==NAV_MENU){
        const char *state=T(n->busy?I18N_FALLBACK_LOCATION_CHECKING:n->logout_state==LOGOUT_ERROR||n->logout_state==LOGOUT_PENDING?I18N_FALLBACK_LOCATION_FINISH_LOGOUT:
            n->auth_state==3?I18N_FALLBACK_LOCATION_ACTIVE:n->pairing==PAIR_DENIED?I18N_FALLBACK_LOCATION_CONNECT_MAC:I18N_FALLBACK_LOCATION_MANAGE);
        rect(pixels,120,850,1680,64,0x172638);(void)text(pixels,124,862,state,2,0x9cb1c4);
    }
    if(!s->connected){
        rect(pixels,315,360,1290,370,0x0f1b29);rect(pixels,315,360,7,370,0x7eccef);
        int missing=text(pixels,360,399,T(I18N_FALLBACK_COMMON_CONTROLLER_OFF),3,0xedf4f8);
        missing+=text(pixels,360,503,T(I18N_FALLBACK_COMMON_CONTROLLER_HINT),1,0x7eccef);
        missing+=text(pixels,360,601,T(I18N_FALLBACK_COMMON_STATE_KEPT),2,0x9cb1c4);return missing;
    }
    return 0;
}
