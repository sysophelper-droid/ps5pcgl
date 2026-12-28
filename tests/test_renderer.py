import ctypes
import json
import re
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parent.parent
WIDTH, HEIGHT = 1920, 1080


class RendererTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory(prefix="ps5steam-render-")
        directory = Path(cls.temp.name)
        helper = directory / "check_layout.c"
        helper.write_text('''
#include "video_layout.h"
#include "renderer.h"
#include "i18n.h"
#include <stdlib.h>
#include <string.h>
int set_language(const char *code) { return i18n_set_language(code); }
/* An external (community) catalogue with no texts at all: the fallback must show English, never its texts. */
int use_external(int on) {
    static uint32_t at[I18N_KEY_COUNT]; static uint8_t mask[I18N_KEY_COUNT]; static I18nCatalog c;
    if (!on) { i18n_use_catalog(NULL); i18n_frame_end(); return 0; }
    c.table = (I18nTable){"", 1, at, mask, I18N_KEY_COUNT, I18N_RULE_EN}; strcpy(c.code, "de"); i18n_use_catalog(&c); return 0;
}
int draw_navigation_variant(uint32_t *pixels,int variant) {
    Navigation state={0};state.connected=state.armed=1;
    state.selected=(unsigned)variant%6;
    if(variant>=6 && variant<11) {state.view=NAV_DETAIL;state.selected=(unsigned)variant-6;}
    if(variant>=11) {state.view=NAV_EXIT;state.exit_choice=(unsigned)variant%2;}
    if(variant==13) state.connected=0;
    return ui_draw_navigation(pixels,&state,"abcdef123456");
}
int draw_network_variant(uint32_t *pixels,int phase) {
    Navigation state={0};state.connected=state.armed=1;
    NetworkStatus network={0};network.phase=phase;network.dns_ok=phase!=NET_ERROR;
    return ui_draw_network(pixels,&state,&network,"abcdef123456");
}
int draw_native_variant(uint32_t *pixels,int variant) {
    Navigation state={.connected=1,.armed=1,.network_native=1,.view=NAV_LOGIN};
    NetworkStatus network={.native_backend=1,.session_memory_only=1,.pairing=PAIR_GRANTED,.phase=NET_READY,.auth_present=1,.auth_state=variant%10};
    if(variant>=27){network.auth_state=3;network.session_memory_only=variant%2;network.session_store_error=variant%2;strcpy(network.auth_steam_id,"76561198000000001");if(variant<29)return ui_draw_login(pixels,&state,&network,0,"abcdef123456");state.view=NAV_CONNECTION;return ui_draw_connection(pixels,&state,&network,"abcdef123456");}
    if(network.auth_state==3)strcpy(network.auth_steam_id,"76561198000000001");
    if(variant<10)return ui_draw_login(pixels,&state,&network,0,"abcdef123456");
    if(variant<21){state.view=NAV_NETWORK;state.exit_choice=(unsigned)variant%4;network.phase=variant-10;return ui_draw_network(pixels,&state,&network,"abcdef123456");}
    if(variant<25){state.view=NAV_CONNECTION;state.exit_choice=(unsigned)variant%4;return ui_draw_connection(pixels,&state,&network,"abcdef123456");}
    state.view=NAV_LOGOUT;state.exit_choice=(unsigned)variant%2;return ui_draw_logout(pixels,&state,"abcdef123456");
}
int draw_contract_variant(uint32_t *pixels) {
    Navigation state={0};state.connected=state.armed=1;
    NetworkStatus network={0};network.phase=NET_READY;network.dns_ok=1;
    network.contract_ok=1;network.contract_items=32;network.contract_zero_minutes=32;network.contract_unknown_minutes=32;
    return ui_draw_network(pixels,&state,&network,"abcdef123456");
}
int draw_pairing_variant(uint32_t *pixels,int variant) {
    Navigation state={0};state.connected=state.armed=1;state.exit_choice=(unsigned)variant%8;
    NetworkStatus network={0};network.phase=NET_READY;network.dns_ok=1;network.pairing=variant%5+1;
    strcpy(network.pairing_code,"123456");
    if(variant==7) state.connected=0;
    return ui_draw_network(pixels,&state,&network,"abcdef123456");
}
int draw_logout_variant(uint32_t *pixels,int variant) {
    Navigation s={0};s.view=NAV_LOGOUT;s.connected=variant!=2;s.exit_choice=(unsigned)variant%2;
    if(variant<3)return ui_draw_logout(pixels,&s,"abcdef123456");
    NetworkStatus n={0};n.logout_state=variant-2;n.busy=variant==3;n.auth_present=1;
    return ui_draw_login(pixels,&s,&n,0,"abcdef123456");
}
int draw_login_variant(uint32_t *pixels,int variant) {
    Navigation state={0};state.connected=state.armed=1;state.view=NAV_LOGIN;state.exit_choice=(unsigned)variant%4;
    NetworkStatus network={0};network.phase=NET_READY;network.auth_present=1;network.auth_state=variant%10;
    strcpy(network.auth_steam_id,"76561198000000001");network.auth_expires_at=1000;network.qr.size=57;memset(network.qr.modules,1,sizeof(network.qr.modules));
    if(variant==10) network.pairing=PAIR_DENIED;
    if(variant==13) network.auth_cancel_pending=1;
    if(variant==14) network.auth_retries=3;
    if(variant==15) network.auth_error=1;
    if(variant==16) network.auth_error=2;
    if(variant==11) state.connected=0;
    return ui_draw_login(pixels,&state,&network,variant==12 ? 1000 : 900,"abcdef123456");
}
int draw_licenses_variant(uint32_t *pixels,int variant) {
    Navigation state={.connected=1,.armed=1,.view=NAV_LICENSES,.exit_choice=(unsigned)variant%4};
    NetworkStatus n={.licenses_state=variant%4,.licenses_total=20000,.licenses_fetched=20000,.licenses_pages=625,.licenses_page=624,.licenses_count=32,.licenses_packages=20000};
    for(unsigned i=0;i<32;++i)n.licenses_ids[i]=4294967295u-i;
    if(variant==4)state.connected=0;
    return ui_draw_licenses(pixels,&state,&n,"abcdef123456");
}
int draw_catalog_variant(uint32_t *pixels,int variant) {
    Navigation state={.connected=variant!=11,.armed=1,.view=NAV_LICENSES,.exit_choice=(unsigned)variant%4};
    NetworkStatus n={.catalog=1,.show_playtime=variant>=7,.playtime_ready=variant!=8,.playtime_counts={100,3,19900},.catalog_filter=variant%7-1,.licenses_state=variant%4,.licenses_count=8,
        .licenses_total=20000,.licenses_fetched=20000,.licenses_packages=20000,.licenses_pages=2500,.licenses_page=2499,.catalog_missing_names=20000,.catalog_matches=20000};
    for(unsigned i=0;i<6;++i)n.catalog_counts[i]=20000;
    for(unsigned i=0;i<8;++i){n.catalog_apps[i].appid=4294967295u-i;n.catalog_apps[i].app_type=(int)i%6;
        memset(n.catalog_apps[i].name,'A',256);n.catalog_apps[i].name[256]=0;strcpy(n.catalog_apps[i].source_type,"dedicatedserver");}
    for(unsigned i=0;i<8;++i){n.catalog_apps[i].has_playtime=i%3!=2;n.catalog_apps[i].playtime_minutes=i==0?0:i==1?4294967295u:i*61;}
    strcpy(n.catalog_apps[0].name,"Zażółć gęślą jaźń ™ ® 😀 漢字");n.catalog_apps[1].name[0]=0;
    return ui_draw_licenses(pixels,&state,&n,"abcdef123456");
}
static NetworkStatus library_variant(int variant,int alternate)
{
    NetworkStatus n={.catalog=1,.catalog_filter=0,.auth_state=3,.licenses_state=2,.licenses_total=70,.licenses_fetched=70,
        .licenses_count=8,.licenses_pages=5,.catalog_matches=35,.catalog_counts={35,35},.show_playtime=1,.playtime_ready=1};
    for(unsigned i=0;i<8;++i){n.catalog_apps[i].appid=i*2+1;n.catalog_apps[i].app_type=0;strcpy(n.catalog_apps[i].name,alternate?"Inna ukryta nazwa":"Gra testowa");}
    if(variant==0)n.licenses_state=0;
    if(variant==1||variant==7){n.licenses_state=1;n.licenses_fetched=32;if(variant==7)n.licenses_total=n.licenses_fetched=0;}
    if(variant==2){n.licenses_state=3;n.licenses_error=NET_ERROR;}
    if(variant==3){n.licenses_total=n.licenses_fetched=n.licenses_count=n.catalog_matches=0;n.catalog_counts[0]=n.catalog_counts[1]=0;n.licenses_pages=1;}
    if(variant==4){n.catalog_counts[0]=0;n.catalog_counts[1]=70;n.catalog_matches=n.licenses_count=0;n.licenses_pages=1;}
    if(variant==5){n.catalog_filter=3;n.catalog_matches=n.licenses_count=0;n.licenses_pages=1;}
    if(variant==10)n.catalog_apps[0].entitlement=CONTRACT_FAMILY;
    if(variant==8)n.catalog=0;
    if(variant==9){strcpy(n.catalog_query,"missing");n.catalog_matches=n.licenses_count=0;n.licenses_pages=1;}
    return n;
}
int library_state_variant(int variant){NetworkStatus n=library_variant(variant,0);return ui_library_state(&n);}
const char *library_message_variant(int variant){NetworkStatus n=library_variant(variant,0);return ui_library_message(&n);}
int draw_library_variant(uint32_t *pixels,int variant,int alternate){
    Navigation s={.connected=1,.armed=1,.view=NAV_LICENSES,.exit_choice=0};NetworkStatus n=library_variant(variant,alternate);
    return ui_draw_library(pixels,&s,&n,"abcdef123456");
}
int draw_library_error_variant(uint32_t *pixels,int failure,int alternate) {
    Navigation nav={.connected=1,.armed=1,.view=NAV_LICENSES};NetworkStatus n=library_variant(6,alternate);
    n.licenses_state=3;n.licenses_failure=failure;
    if(failure==5||failure==6){n.licenses_retry_seconds=300;n.licenses_retries=3;}
    if(failure==13){n.licenses_state=1;n.licenses_retry_seconds=300;n.licenses_retries=3;n.licenses_failure=LIBERR_STEAM;}
    if(failure==14){n.licenses_state=2;n.playtime_ready=0;}
    if(failure==15)n.licenses_failure=LIBERR_MEMORY;
    return ui_draw_library(pixels,&nav,&n,"abcdef123456");
}
int draw_settings_variant(uint32_t *pixels,int variant) {
    Navigation state={0};state.connected=state.armed=1;state.exit_choice=(unsigned)variant%4;
    SettingsStatus settings={0};settings.state=variant%7;settings.directory_mode=0700;settings.file_mode=0600;
    settings.free_mib=123456;settings.generation=12;settings.startup_tile=(unsigned)variant%5;
    if(variant==34) state.connected=0;
    return ui_draw_settings(pixels,&state,&settings,(unsigned)variant%5,"abcdef123456");
}
int draw_app_variant(uint32_t *pixels,int variant) {
    Navigation n={.connected=variant!=17,.armed=1};NetworkStatus net={.auth_state=3,.phase=NET_READY};
    SettingsStatus st={.state=SETTINGS_SAVED,.startup_tile=0,.directory_mode=0700,.file_mode=0600};
    ContractApp app={.appid=4294967295u,.app_type=variant%6,.has_playtime=variant%3!=0,.playtime_minutes=variant%3==1?0:4294967295u};
    memset(app.name,'A',256);app.name[256]=0;
    if(variant==12)strcpy(app.name,"Zażółć gęślą jaźń ™ 😀 漢字");
    if(variant==13)app.name[0]=0;
    int rc;
    if(variant<11){n.view=NAV_CONNECTION;net.phase=variant;net.pairing=variant%6;strcpy(net.pairing_code,"123456");rc=ui_draw_connection(pixels,&n,&net,"abcdef123456");}
    else if(variant<18){n.view=NAV_GAME;n.depth=2;n.history[0]=(NavFrame){NAV_MENU,0};n.history[1]=(NavFrame){NAV_LICENSES,4};rc=ui_draw_game(pixels,&n,&(GameDetails){.app=app,.source=DETAIL_SOURCE_OWN_PACKAGES,.has_sync=1,.synchronized_at=1792699608},variant!=16,NULL,"abcdef123456");}
    else {n.view=NAV_STORAGE;n.exit_choice=(unsigned)variant%4;rc=ui_draw_storage(pixels,&n,&st,0,"abcdef123456");}
    return rc+ui_draw_location(pixels,&n,&net);
}
int draw_row_focus(uint32_t *pixels,int row) {
    Navigation n={.connected=1,.armed=1,.view=NAV_LICENSES,.exit_choice=(unsigned)row+4};
    NetworkStatus net={.catalog=1,.auth_state=3,.licenses_state=2,.licenses_count=8,.licenses_total=8,.licenses_fetched=8,.licenses_pages=1,.catalog_filter=0,.catalog_matches=8};
    net.catalog_counts[0]=8;
    for(unsigned i=0;i<8;++i){net.catalog_apps[i].appid=i+1;strcpy(net.catalog_apps[i].name,"Gra testowa");}
    return ui_draw_library(pixels,&n,&net,"abcdef123456");
}
int draw_cover_variant(uint32_t *pixels,int variant) {
    NetworkStatus n=library_variant(6,0);Navigation nav={.connected=variant!=4,.armed=1,.view=NAV_LICENSES,.exit_choice=5};
    CoverView *cover=calloc(1,sizeof(*cover));if(!cover)return -1;
    cover->appid=variant==3?9999:n.catalog_apps[1].appid;cover->state=variant==1?COVER_LOADING:variant==2?COVER_UNAVAILABLE:COVER_READY;
    for(unsigned i=0;i<COVER_PIXELS;++i)cover->pixels[i]=0xdc1e28;
    int rc=ui_draw_library_cover(pixels,&nav,&n,cover,"abcdef123456");free(cover);return rc;
}
int draw_sort_variant(uint32_t *pixels,int mode) {
    NetworkStatus n=library_variant(6,0);n.catalog_sort=mode;
    Navigation nav={.view=NAV_LICENSES,.connected=1,.armed=1,.exit_choice=14};
    return ui_draw_library(pixels,&nav,&n,"abcdef123456");
}
int draw_details_variant(uint32_t *pixels,int variant) {
    Navigation nav={.view=NAV_GAME,.connected=variant!=6,.armed=1};
    GameDetails d={.app={.appid=123,.app_type=variant%6,.has_playtime=variant!=3,.playtime_minutes=variant==2?0:149},.source=variant==7?DETAIL_SOURCE_UNKNOWN:DETAIL_SOURCE_OWN_PACKAGES,.has_sync=variant!=7,.synchronized_at=253402300799ULL};
    strcpy(d.app.name,"Zażółć gęślą jaźń");strcpy(d.app.source_type,"game");
    if(variant==1){memset(d.app.name,'W',256);d.app.name[256]=0;}
    if(variant==3)d.app.name[0]=d.app.source_type[0]=0;
    CoverView *c=calloc(1,sizeof(*c));if(!c)return -1;
    c->appid=variant==5?999:123;c->state=variant==3?COVER_UNAVAILABLE:variant==4?COVER_LOADING:COVER_READY;
    for(unsigned i=0;i<COVER_PIXELS;++i)c->pixels[i]=0xdc1e28;
    int rc=ui_draw_game(pixels,&nav,&d,variant!=8,c,"abcdef123456");free(c);return rc;
}
int draw_search_variant(uint32_t *pixels,int variant) {
    Navigation nav={.view=NAV_SEARCH,.connected=variant!=56,.armed=1,.exit_choice=(unsigned)variant%55};
    SearchEditor e={0};search_editor_begin(&e,"Zażółć gęślą jaźń");
    if(variant==55){memset(e.draft,'W',64);e.draft[64]=0;e.limited=1;}
    return ui_draw_search(pixels,&nav,&e,"abcdef123456");
}
int draw_metadata_variant(uint32_t *pixels,int variant,int alternate) {
    Navigation nav={.view=NAV_LICENSES,.connected=1,.armed=1};NetworkStatus n=library_variant(6,alternate);
    n.licenses_total=20000;n.catalog_counts[0]=20000;n.metadata_updated_at=253402300799ULL;
    if(variant==0)n.metadata_from_disk=1;
    if(variant==1){n.refresh_state=REFRESH_LOADING;n.sync_fetched=19968;n.sync_total=20000;}
    if(variant>=2&&variant<=13){n.refresh_state=REFRESH_FAILED;n.licenses_failure=variant-1;}
    if(variant==14)n.refresh_state=REFRESH_CANCELLED;
    if(variant==15)n.metadata_error=28;
    if(variant>=17){n.refresh_state=variant==19?REFRESH_FAILED:REFRESH_LOADING;n.licenses_retry_seconds=variant==18?299:300;n.licenses_retries=3;}
    if(variant==16){nav.view=NAV_GAME;GameDetails d={.app=n.catalog_apps[0],.source=DETAIL_SOURCE_CACHED_PACKAGES,.has_sync=1,.synchronized_at=n.metadata_updated_at};return ui_draw_game(pixels,&nav,&d,1,0,"abcdef123456");}
    return ui_draw_library(pixels,&nav,&n,"abcdef123456");
}
int check_layout(void) {
    const unsigned w=1920, h=1080;
    size_t n=video_buffer_size(w,h)/4;
    unsigned char *seen=calloc(n,1);
    uint32_t *source=malloc((size_t)w*h*4), *dest=calloc(n,4);
    if(!seen || !source || !dest) return 1;
    for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++) {
        size_t offset=video_pixel_offset(x,y,w);
        if(offset>=n || seen[offset]) return 2;
        seen[offset]=1;
        source[(size_t)y*w+x]=(uint32_t)((size_t)y*w+x);
    }
    video_swizzle(dest,source,w,h);
    for(unsigned y=0;y<h;y++) for(unsigned x=0;x<w;x++)
        if(dest[video_pixel_offset(x,y,w)]!=source[(size_t)y*w+x]) return 3;
    free(seen);free(source);free(dest);return 0;
}
''')
        library = directory / "renderer.dylib"
        subprocess.run(["/usr/bin/clang", "-std=c11", "-O2", "-Wall", "-Wextra", "-Werror",
                        "-dynamiclib", "-I", str(ROOT / "src"), str(ROOT / "src/renderer.c"), str(ROOT / "src/library_search.c"), str(ROOT / "src/library_sort.c"), str(ROOT / "src/game_details.c"), str(ROOT / "src/playtime_display.c"),
                        str(ROOT / "src/i18n.c"), str(ROOT / "src/i18n_plural.c"),
                        str(ROOT / "src/video_layout.c"), str(ROOT / "src/navigation.c"), str(helper), "-o", str(library)], check=True)
        cls.lib = ctypes.CDLL(str(library))
        cls.lib.ui_next_utf8.argtypes = [ctypes.POINTER(ctypes.c_char_p)]
        cls.lib.ui_next_utf8.restype = ctypes.c_uint32
        cls.lib.ui_has_glyph.argtypes = [ctypes.c_uint32]
        cls.lib.ui_text_width.argtypes = [ctypes.c_char_p, ctypes.c_int]
        cls.lib.ui_draw_screen.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint, ctypes.c_uint, ctypes.c_char_p]
        cls.lib.draw_navigation_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_network_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_logout_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_login_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_pairing_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_contract_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32)]
        cls.lib.draw_catalog_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_licenses_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_app_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_row_focus.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]
        cls.lib.draw_settings_variant.argtypes = [ctypes.POINTER(ctypes.c_uint32), ctypes.c_int]

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def decode(self, raw):
        pointer = ctypes.c_char_p(raw)
        result = []
        for _ in range(len(raw) + 1):
            cp = self.lib.ui_next_utf8(ctypes.byref(pointer))
            if not cp:
                return result
            result.append(cp)
        self.fail("UTF-8 decoder failed to advance")

    def test_connected_screens_details_and_diagnostics_stay_in_frame(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))()
        indices=list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array)))
        for i in indices:array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(22):
            self.assertEqual(self.lib.draw_app_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in indices))

    def test_native_session_policy_connection_diagnostics_and_logout_render_safely(self):
        frame=(ctypes.c_uint32*(WIDTH*HEIGHT+2))();frame[0]=0x12345678;frame[-1]=0x87654321
        pixels=ctypes.cast(ctypes.byref(frame,4),ctypes.POINTER(ctypes.c_uint32))
        self.lib.draw_native_variant.argtypes=[ctypes.POINTER(ctypes.c_uint32),ctypes.c_int]
        for variant in range(31):
            self.assertEqual(self.lib.draw_native_variant(pixels,variant),0,variant)
            self.assertEqual((frame[0],frame[-1]),(0x12345678,0x87654321))
        for text in ['Sesja działa do zamknięcia aplikacji.',
                     'PS5 łączy się bezpośrednio ze Steam. Komputer nie jest wymagany.',
                     'Sesja tylko w pamięci. Po zamknięciu aplikacji zeskanuj nowy QR.',
                     'Zaloguj konto w Steam Guard. Parowanie nie jest wymagane.',
                     'Zapisana sesja wróci po ponownym uruchomieniu.',
                     'Nie zapisano sesji. Po restarcie wymagany QR.',
                     'Zapis sesji niedostępny. Aktywne logowanie działa tylko w pamięci.',
                     'Sesja zapisana na PS5. Po restarcie wznowimy połączenie.']:
            self.assertLessEqual(self.lib.ui_text_width(text.encode(),2),1616)

    def test_selected_library_row_has_visible_focus_and_moves(self):
        array=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        self.assertEqual(self.lib.draw_row_focus(array,0),0)
        self.assertEqual(array[430*WIDTH+121],0xffefcc7e)
        self.assertEqual(self.lib.draw_row_focus(array,7),0)
        self.assertNotEqual(array[430*WIDTH+121],0xffefcc7e)
        self.assertEqual(array[(430+7*44)*WIDTH+121],0xffefcc7e)

    def test_shell_messages_fit_television_safe_area(self):
        for label,limit in [('Konsola połączona. Możesz przejść do konta Steam.',1610),
                            ('Mac jest niedostępny. Sprawdź serwis i ponów.',1610),
                            ('X lub kółko: powrót do tego samego wiersza',1300),
                            ('X: otwórz / akcja    Góra/dół: wybór    Kółko: powrót',1300)]:
            self.assertLessEqual(self.lib.ui_text_width(label.encode(),2),limit)

    def test_cover_states_and_controller_overlay_stay_inside_guarded_frame(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))();indices=list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array)))
        for i in indices:array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(5):
            self.assertEqual(self.lib.draw_cover_variant(pointer,variant),0)
            self.assertTrue(all(array[i]==0x12345678 for i in indices))

    def test_wrong_appid_artwork_never_renders_as_current_game(self):
        pixels=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        self.lib.draw_cover_variant(pixels,0);self.assertEqual(pixels[500*WIDTH+200],0xff281edc)
        for variant in [1,2,3,4]:
            self.lib.draw_cover_variant(pixels,variant);self.assertNotEqual(pixels[500*WIDTH+200],0xff281edc)

    def test_keyboard_all_keys_limit_and_reconnect_overlay_fit_guarded_frame(self):
        guard=32;array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))();indices=list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array)))
        for i in indices:array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(57):
            self.assertEqual(self.lib.draw_search_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in indices))

    def test_polish_utf8_decodes_to_expected_codepoints(self):
        value = "Zażółć gęślą jaźń. ĄĆĘŁŃÓŚŹŻ ąćęłńóśźż"
        self.assertEqual(self.decode(value.encode()), list(map(ord, value)))

    def test_all_sort_labels_fit_and_renderer_rejects_invalid_modes(self):
        self.lib.draw_sort_variant.argtypes=[ctypes.POINTER(ctypes.c_uint32),ctypes.c_int]
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for mode in range(1,5):self.assertEqual(self.lib.draw_sort_variant(pointer,mode),0)
        for label in ['Sortuj: Nazwa A–Z','Sortuj: Nazwa Z–A','Sortuj: Czas rosnąco','Sortuj: Czas malejąco']:
            self.assertLessEqual(self.lib.ui_text_width(label.encode(),2),390)
        self.assertEqual(self.lib.draw_sort_variant(pointer,5),-1)
        self.assertTrue(all(array[i]==0x12345678 for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array)))))

    def test_detail_full_names_wrap_without_ellipsis_or_lost_characters(self):
        self.lib.ui_game_name_rows.argtypes=[ctypes.c_char_p,ctypes.c_void_p]
        rows=((ctypes.c_char*257)*7)()
        for name in ['W'*256,' '.join(['Zażółć gęślą jaźń']*7),'Długa nazwa '*18]:
            count=self.lib.ui_game_name_rows(name.encode(),rows);self.assertIn(count,range(1,8))
            self.assertEqual(b''.join(rows[i].value for i in range(count)),name.encode())
            for i in range(count):self.assertLessEqual(self.lib.ui_text_width(rows[i].value,2),1240)
        self.assertEqual(self.lib.ui_game_name_rows(b'A'*257,rows),-1)
        for ch in range(32,127):self.assertIn(self.lib.ui_game_name_rows(bytes([ch])*256,rows),range(1,8))

    def test_details_poster_is_strictly_bound_to_AppID_with_loading_and_missing_fallbacks(self):
        self.lib.draw_details_variant.argtypes=[ctypes.POINTER(ctypes.c_uint32),ctypes.c_int]
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        p=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(9):
            self.assertEqual(self.lib.draw_details_variant(p,variant),0)
            if variant in [0,3,4,5]:self.assertEqual(p[450*WIDTH+200]==0xff281edc,variant==0)
        self.assertTrue(all(array[i]==0x12345678 for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array)))))

    def test_total_time_full_uint32_range_fits_without_list_ellipsis(self):
        self.lib.playtime_display_format.argtypes=[ctypes.c_int,ctypes.c_uint32,ctypes.c_void_p]
        for known,minutes in [(0,0),(1,0),(1,1),(1,59),(1,60),(1,61),(1,4294967295)]:
            out=ctypes.create_string_buffer(32)
            self.assertEqual(self.lib.playtime_display_format(known,minutes,out),0)
            self.assertLessEqual(self.lib.ui_text_width(out.value+b'...',2),305)
            self.assertLessEqual(self.lib.ui_text_width(b'Czas lacznie: '+out.value,2),1240)
        self.assertLess(self.lib.ui_text_width('Czas łącznie'.encode(),2),305)

    def test_malformed_utf8_and_unsupported_unicode_are_safe(self):
        for raw in [b"\xff", b"\xc0\xaf", b"\xe2\x82", b"\xed\xa0\x80", b"\xf4\x90\x80\x80"]:
            with self.subTest(raw=raw):
                self.assertEqual(self.decode(raw)[0], ord('?'))
        self.assertEqual(self.decode("🎮".encode()), [0x1f3ae])
        self.assertEqual(self.lib.ui_has_glyph(0x1f3ae), 0)

    def test_all_polish_glyphs_present_in_every_font(self):
        for ch in "ąćęłńóśźżĄĆĘŁŃÓŚŹŻ":
            self.assertEqual(self.lib.ui_has_glyph(ord(ch)), 1, ch)
        info = json.loads((ROOT / "assets/font_data.json").read_text())
        self.assertEqual(set(info), {"heading", "body", "small", "polish"})

    def test_text_fits_inside_safe_screen_area(self):
        for text, role in [("Witaj na PS5.", 0), ("Zażółć gęślą jaźń.", 3),
                           ("Ą Ć Ę Ł Ń Ó Ś Ź Ż    ą ć ę ł ń ó ś ź ż", 1)]:
            self.assertLess(self.lib.ui_text_width(text.encode(), role), 1680)

    def test_frame_bounds_and_refreshing_countdown(self):
        guard = 64
        array = (ctypes.c_uint32 * (WIDTH * HEIGHT + 2 * guard))()
        for i in list(range(guard)) + list(range(WIDTH * HEIGHT + guard, len(array))):
            array[i] = 0x12345678
        pointer = ctypes.cast(ctypes.byref(array, guard * 4), ctypes.POINTER(ctypes.c_uint32))
        self.assertEqual(self.lib.ui_draw_screen(pointer, 0, 20000, b"abcdef123456"), 0)
        first = pointer[1031 * WIDTH + 1700]
        self.assertEqual(pointer[0], 0xff382617)  # RGBA bytes for #172638.
        self.assertEqual(self.lib.ui_draw_screen(pointer, 15000, 20000, b"abcdef123456"), 0)
        self.assertNotEqual(first, pointer[1031 * WIDTH + 1700])
        self.assertTrue(all(array[i] == 0x12345678 for i in range(guard)))
        self.assertTrue(all(array[i] == 0x12345678 for i in range(WIDTH * HEIGHT + guard, len(array))))

    def test_video_layout_has_no_collisions_or_out_of_bounds_pixels(self):
        self.assertEqual(self.lib.check_layout(), 0)

    def test_navigation_views_have_all_glyphs_and_stay_in_frame(self):
        guard=64
        array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))): array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(14):
            self.assertEqual(self.lib.draw_navigation_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))

    def test_settings_statuses_fit_frame_and_have_all_glyphs(self):
        guard=64
        array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))): array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(35):
            self.assertEqual(self.lib.draw_settings_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        for value in ['Przerwano przed zatwierdzeniem. Poprzedni zapis zachowany.',
                      'X zmienia start lub wykonuje akcję. Zmiany wymagają zapisania.']:
            self.assertLessEqual(self.lib.ui_text_width(value.encode(),2),1648)

    def test_network_statuses_render_without_missing_glyphs(self):
        array=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        for phase in range(11):self.assertEqual(self.lib.draw_network_variant(array,phase),0,phase)

    def test_contract_summary_fits_and_has_all_glyphs(self):
        array=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        self.assertEqual(self.lib.draw_contract_variant(array),0)
        line='Dane testowe / API 1: 32 pozycji    0 min: 32    Brak czasu: 32    SteamID: tekst'
        self.assertLessEqual(self.lib.ui_text_width(line.encode(),2),1616)


    def test_pairing_states_and_new_buttons_render(self):
        array=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        for variant in range(8):self.assertEqual(self.lib.draw_pairing_variant(array,variant),0,variant)
        for label in ['Kod parowania: 123456   (ważny 2 minuty)','Dostęp odrzucony. Wymagane zatwierdzone parowanie.']:
            self.assertLess(self.lib.ui_text_width(label.encode(),2),1610)

    def test_licenses_states_and_maximum_ids_fit_frame(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(5):
            self.assertEqual(self.lib.draw_licenses_variant(pointer,variant),0)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        self.assertLess(self.lib.ui_text_width('AppID: 4294967295'.encode(),2),400)
        self.assertLess(self.lib.ui_text_width('Własne uprawnienia Steam'.encode(),0),1680)

    def test_family_list_changes_only_the_type_column(self):
        for lang in [b'pl',b'en']:
            self.lib.set_language(lang)
            images=[]
            for variant in [6,10]:
                pixels=(ctypes.c_uint32*(WIDTH*HEIGHT))()
                self.assertEqual(self.lib.draw_library_variant(pixels,variant,0),0)
                images.append(bytes(pixels))
            a,b=images
            self.assertNotEqual(a,b)
            for y in range(HEIGHT):
                start=y*WIDTH*4;end=start+WIDTH*4
                if a[start:end]!=b[start:end]:
                    self.assertTrue(430<=y<476,y)
                    self.assertEqual(a[start:start+1135*4],b[start:start+1135*4])
                    self.assertEqual(a[start+1435*4:end],b[start+1435*4:end])
        self.lib.set_language(b'pl')

    def test_catalog_external_names_missing_metadata_and_filters_render_safely(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(12):
            self.assertEqual(self.lib.draw_catalog_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        for label in ['Aplikacje własnego konta','Gry: 20000    DLC: 20000    Narzędzia: 20000    Dema: 20000    Inne: 20000    Nieznane: 20000',
                      'AppID: 20000 / 20000   Pakiety: 20000   Filtr: Narzędzia (20000)   Strona: 2500 / 2500']:
            self.assertLessEqual(self.lib.ui_text_width(label.encode(),0 if label.startswith('Aplikacje') else 2),1680)

    def test_logout_confirmation_and_pending_outcomes_render_within_bounds(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(6):
            self.assertEqual(self.lib.draw_logout_variant(pointer,variant),0)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        for value in ['Wylogowanie nieukończone. Połącz z Maciem i ponów.','Wylogowano. Powiązanie PS5 usunięte.']:
            self.assertLess(self.lib.ui_text_width(value.encode(),2),1010)

    def test_login_qr_states_fit_frame_and_have_glyphs(self):
        guard=64
        array=(ctypes.c_uint32*(WIDTH*HEIGHT+2*guard))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(17):
            self.assertEqual(self.lib.draw_login_variant(pointer,variant),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        for value in ['Steam nie zakończył próby. Spróbuj ponownie.','Stan odświeża się automatycznie. Kółko wraca.','Błąd sieci. Ponawiam sprawdzenie...',
                      'Próba nieaktualna. Rozpocznij nową.','Limit prób. Odczekaj minutę.','SteamID: 18446744073709551615',
                      'Połączono z siecią Steam.','Sesja Steam aktywna.','Po zatwierdzeniu otworzymy bibliotekę.']:
            self.assertLess(self.lib.ui_text_width(value.encode(),2),1010)

    def test_library_distinguishes_waiting_loading_error_empty_account_no_games_and_empty_filter(self):
        expected=[0,1,2,3,4,5,6,1,0,7]
        self.lib.library_message_variant.restype=ctypes.c_char_p
        for variant,state in enumerate(expected):self.assertEqual(self.lib.library_state_variant(variant),state,variant)
        self.assertEqual(self.lib.library_message_variant(3).decode(),'Biblioteka jest pusta.')
        self.assertEqual(self.lib.library_message_variant(4).decode(),'Brak gier w tej bibliotece.')
        self.assertEqual(self.lib.library_message_variant(5).decode(),'Brak aplikacji w tym filtrze.')
        self.assertEqual(len({self.lib.library_message_variant(i) for i in range(7)}),7)

    def test_library_states_render_inside_guarded_buffer_and_messages_fit(self):
        guard=64;array=(ctypes.c_uint32*(WIDTH*HEIGHT+guard*2))()
        for i in list(range(guard))+list(range(WIDTH*HEIGHT+guard,len(array))):array[i]=0x12345678
        pointer=ctypes.cast(ctypes.byref(array,guard*4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(10):
            self.assertEqual(self.lib.draw_library_variant(pointer,variant,0),0,variant)
            self.assertTrue(all(array[i]==0x12345678 for i in range(guard)))
            self.assertTrue(all(array[i]==0x12345678 for i in range(WIDTH*HEIGHT+guard,len(array))))
        for value in ['Gry: 20000    Aplikacje konta: 20000    Własne aktywne uprawnienia',
                      'Filtr: Narzędzia (20000)    Pozycje: 19993–20000    Strona: 2500 / 2500',
                      'Pobrano 20000 z 20000 aplikacji. Lista pojawi się po ukończeniu.',
                      'Sprawdź połączenie z Maciem i wybierz Ponów pobieranie.']:
            self.assertLess(self.lib.ui_text_width(value.encode(),2),1616)

    def test_library_failure_hints_cooldowns_and_optional_time_warning_fit_and_hide_staged_rows(self):
        self.lib.ui_library_error_hint.argtypes=[ctypes.c_int];self.lib.ui_library_error_hint.restype=ctypes.c_char_p
        self.lib.draw_library_error_variant.argtypes=[ctypes.POINTER(ctypes.c_uint32),ctypes.c_int,ctypes.c_int]
        size=WIDTH*HEIGHT
        for failure in range(1,16):
            with self.subTest(failure=failure):
                frame=(ctypes.c_uint32*(size+2))();frame[0]=0x12345678;frame[-1]=0x87654321
                pixels=ctypes.cast(ctypes.byref(frame,4),ctypes.POINTER(ctypes.c_uint32))
                self.assertEqual(self.lib.draw_library_error_variant(pixels,failure,0),0)
                self.assertEqual((frame[0],frame[-1]),(0x12345678,0x87654321))
                if failure!=14:
                    before=bytes(frame);self.assertEqual(self.lib.draw_library_error_variant(pixels,failure,1),0);self.assertEqual(bytes(frame),before)
                if failure<=13:self.assertLessEqual(self.lib.ui_text_width(self.lib.ui_library_error_hint(failure),2),1600)
        for text in ['Możesz ponowić za 300 s    Automatyczne próby: 3 / 3    Kółko: powrót','Mac odpowiada, ale Steam jest niedostępny. Czekam na ponowienie.']:
            self.assertLessEqual(self.lib.ui_text_width(text.encode(),2),1600)
        self.assertLessEqual(self.lib.ui_text_width('Czas Steam niedostępny. Odśwież bibliotekę, aby ponowić.'.encode(),2),1320)

    def test_metadata_refresh_keeps_committed_rows_visible_and_dates_fit(self):
        self.lib.draw_metadata_variant.argtypes=[ctypes.POINTER(ctypes.c_uint32),ctypes.c_int,ctypes.c_int]
        self.lib.ui_refresh_error_hint.argtypes=[ctypes.c_int];self.lib.ui_refresh_error_hint.restype=ctypes.c_char_p
        frame=(ctypes.c_uint32*(WIDTH*HEIGHT+2))();frame[0]=0x12345678;frame[-1]=0x87654321
        p=ctypes.cast(ctypes.byref(frame,4),ctypes.POINTER(ctypes.c_uint32))
        for variant in range(20):
            self.assertEqual(self.lib.draw_metadata_variant(p,variant,0),0,variant);before=bytes(frame)
            self.assertEqual(self.lib.draw_metadata_variant(p,variant,1),0,variant)
            self.assertNotEqual(before,bytes(frame),variant)
            self.assertEqual((frame[0],frame[-1]),(0x12345678,0x87654321))
        self.lib.draw_metadata_variant(p,17,0);before=bytes(frame);self.lib.draw_metadata_variant(p,18,0);self.assertNotEqual(bytes(frame),before)
        for failure in range(1,14):self.assertLessEqual(self.lib.ui_text_width(self.lib.ui_refresh_error_hint(failure),2),1320)
        for text in ['Gry: 20000    Aplikacje konta: 20000    Aktualizacja: 9999-12-31 23:59 UTC (zapis)',
                     'Odświeżanie: 19968 / 20000. Przeglądasz poprzednią listę.',
                     'Odświeżanie przerwane. Poprzednia lista zachowana.',
                     'Uprawnienie: własne pakiety Steam (zapis)',
                     'Możesz ponowić za 300 s. Próby: 3 / 3. Poprzednia lista dostępna.']:
            self.assertLessEqual(self.lib.ui_text_width(text.encode(),2),1616 if text.startswith('Gry:') else 1320)

    def test_library_never_renders_partial_or_failed_cached_rows(self):
        a=(ctypes.c_uint32*(WIDTH*HEIGHT))();b=(ctypes.c_uint32*(WIDTH*HEIGHT))()
        for variant in [0,1,2,7,8]:
            self.assertEqual(self.lib.draw_library_variant(a,variant,0),0)
            self.assertEqual(self.lib.draw_library_variant(b,variant,1),0)
            self.assertEqual(bytes(a),bytes(b),variant)
        self.lib.draw_library_variant(a,6,0);self.lib.draw_library_variant(b,6,1)
        self.assertNotEqual(bytes(a),bytes(b))

    # --- languages (docs/I18N.md, design 2.6: the fallback shows built-in Polish or English only) ---------------------
    @staticmethod
    def catalogue(name):
        values = {}
        for line in (ROOT / 'lang' / f'{name}.lang').read_text(encoding='utf-8').splitlines():
            m = re.match(r'^(fallback\.[a-z0-9_.]+)\s*=\s*(.*)$', line)
            if m: values[m.group(1)] = re.sub(r'\{[a-z_]+\}', '20000', m.group(2))
        return values

    def test_english_views_have_all_glyphs_stay_in_frame_and_fit(self):
        self.lib.set_language.argtypes = [ctypes.c_char_p]
        self.assertEqual(self.lib.set_language(b'en'), 0)
        try:
            self.lib.library_message_variant.restype = ctypes.c_char_p
            self.assertEqual(self.lib.library_message_variant(3).decode(), 'The library is empty.')
            for test in ['test_connected_screens_details_and_diagnostics_stay_in_frame', 'test_cover_states_and_controller_overlay_stay_inside_guarded_frame',
                         'test_keyboard_all_keys_limit_and_reconnect_overlay_fit_guarded_frame', 'test_navigation_views_have_all_glyphs_and_stay_in_frame',
                         'test_settings_statuses_fit_frame_and_have_all_glyphs', 'test_network_statuses_render_without_missing_glyphs',
                         'test_contract_summary_fits_and_has_all_glyphs', 'test_pairing_states_and_new_buttons_render',
                         'test_licenses_states_and_maximum_ids_fit_frame', 'test_catalog_external_names_missing_metadata_and_filters_render_safely',
                         'test_logout_confirmation_and_pending_outcomes_render_within_bounds', 'test_login_qr_states_fit_frame_and_have_glyphs',
                         'test_library_states_render_inside_guarded_buffer_and_messages_fit',
                         'test_library_failure_hints_cooldowns_and_optional_time_warning_fit_and_hide_staged_rows',
                         'test_metadata_refresh_keeps_committed_rows_visible_and_dates_fit', 'test_library_never_renders_partial_or_failed_cached_rows',
                         'test_frame_bounds_and_refreshing_countdown']:
                with self.subTest(test=test): getattr(self, test)()
            pl, en = self.catalogue('pl'), self.catalogue('en')
            self.assertEqual(set(pl), set(en))
            for key, text in en.items():
                self.assertFalse(re.search('[ąćęłńóśźżĄĆĘŁŃÓŚŹŻ]', text), key)
                # the login column starts at x=790 (1010 px to the safe edge); everything else fits the 1600 px text area
                self.assertLessEqual(self.lib.ui_text_width(text.encode(), 2), 1010 if key.startswith('fallback.login.') else 1600, key)
        finally:
            self.assertEqual(self.lib.set_language(b'pl'), 0)

    def test_external_language_falls_back_to_english_and_polish_stays_default(self):
        self.lib.library_message_variant.restype = ctypes.c_char_p
        self.assertEqual(self.lib.library_message_variant(3).decode(), 'Biblioteka jest pusta.')
        self.lib.set_language.argtypes = [ctypes.c_char_p]
        self.assertNotEqual(self.lib.set_language(b'de'), 0)   # unknown code: nothing changes
        self.assertEqual(self.lib.library_message_variant(3).decode(), 'Biblioteka jest pusta.')
        self.lib.use_external(1)
        try:
            self.assertEqual(self.lib.library_message_variant(3).decode(), 'The library is empty.')
            self.test_navigation_views_have_all_glyphs_and_stay_in_frame()
        finally:
            self.lib.use_external(0)
        self.assertEqual(self.lib.library_message_variant(3).decode(), 'Biblioteka jest pusta.')


if __name__ == "__main__":
    unittest.main()
