#include "app_shell.h"
#include "game_profile.h"
#include "i18n.h"
#include "library_sort.h"
#include "storage_targets.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static Navigation n;
static AppShell shell;
static NetworkStatus net;
static unsigned clock_ms;
static AppActions tick(unsigned buttons,int connected)
{
    nav_library_rows(&n,net.catalog&&net.licenses_state==2?net.licenses_count:0);
    Navigation before=n;InputSample in={buttons,128,128,connected};nav_update(&n,&in,clock_ms+=10);
    return app_shell_update(&shell,&n,&before,&net);
}
static AppActions press(unsigned b){(void)tick(0,1);return tick(b,1);}
static void init(int ready)
{
    nav_init(&n);app_shell_init(&shell);memset(&net,0,sizeof(net));shell.startup_checked=1;clock_ms=0;
    if(ready){net.auth_present=1;net.auth_state=3;net.catalog=1;net.licenses_state=2;net.steam_catalog=1;net.library_providers=1u<<PROVIDER_STEAM;net.licenses_count=8;net.licenses_total=70;net.licenses_page=2;net.licenses_pages=9;net.catalog_filter=0;net.catalog_matches=70;net.catalog_counts[0]=70;
        for(unsigned i=0;i<8;++i){net.catalog_apps[i].appid=100+i;net.catalog_apps[i].app_type=0;strcpy(net.catalog_apps[i].name,"Gra testowa");}}
    (void)tick(0,1);
}
static void begin_qr(void)
{
    init(1);strcpy(net.auth_attempt,"11111111111111111111111111111111");
    n.selected=2;press(NAV_ACCEPT);n.exit_choice=0;
    assert(press(NAV_ACCEPT).network_mode==8&&shell.qr_pending);
    net.auth_state=1;strcpy(net.auth_attempt,"22222222222222222222222222222222");
    net.catalog=0;net.licenses_state=0;net.licenses_count=0;tick(0,1);
}

/* ---------------- UI 2.0 controller (Navigation.ui2) ---------------- */
static UiModel model;
static void model_game(UiGame *g,uint32_t appid,int install,int type)
{
    memset(g,0,sizeof(*g));g->appid=appid;g->install=(uint8_t)install;g->app_type=(uint8_t)type;g->progress=UI_PROGRESS_UNKNOWN;
    snprintf(g->name,sizeof(g->name),"Gra %u",appid);
}
static void model_window(void)
{
    /* the bridge stand-in: 40 entries, the whole list is the window */
    model.total=40;model.window_first=0;model.window_count=40;
    for(uint32_t i=0;i<40;++i)model_game(&model.window[i],500+i,i==1?UI_INSTALL_INSTALLED:i==2?UI_INSTALL_DOWNLOADING:i==3?UI_INSTALL_PAUSED:i==4?UI_INSTALL_BROKEN:UI_INSTALL_NONE,i==5?1:0);
}
static void detail_follow(void)
{
    uint32_t appid=app_shell_game(&shell,&n);
    if(!appid){memset(&model.detail,0,sizeof(model.detail));return;}
    for(uint32_t i=0;i<model.window_count;++i)if(model.window[i].appid==appid)model.detail.game=model.window[i];
    for(uint32_t i=0;i<model.carousel_count;++i)if(model.carousel[i].appid==appid)model.detail.game=model.carousel[i];
}
static AppActions tick2(unsigned buttons,int connected)
{
    detail_follow();
    nav_grid(&n,model.total,6);nav_carousel(&n,model.carousel_count);nav_list(&n,app_shell_list_count(&shell,&n,&model));
    Navigation before=n;InputSample in={buttons,128,128,connected};nav_update(&n,&in,clock_ms+=10);
    AppActions a=app_shell_update_ui(&shell,&n,&before,&net,&model);
    detail_follow();
    return a;
}
static AppActions press2(unsigned b){(void)tick2(0,1);return tick2(b,1);}
static void init2(void)
{
    init(1);nav_set_ui2(&n,1);
    memset(&model,0,sizeof(model));model.account=UI_ACCOUNT_READY;model.library=UI_LIBRARY_READY;model.sort=SORT_NAME_ASC;
    model.install_feature=model.manage_feature=model.downloads_feature=UI_FEATURE_READY;model.favorites_loaded=1;
    model.carousel_count=3;model.carousel_kind=UI_CAROUSEL_INSTALLED;
    for(uint32_t i=0;i<3;++i)model_game(&model.carousel[i],900+i,UI_INSTALL_INSTALLED,0);
    model.target_count=2;model.storage_ready=1;
    model.targets[0].id=STORAGE_ID_INTERNAL;model.targets[1].id=STORAGE_ID_USB(0);
    model_window();
    (void)tick2(0,1);
}
static int has_item(int item){for(unsigned i=0;i<shell.item_count;++i)if(shell.items[i].item==item)return (int)i;return -1;}
static void focus_item(int item){int at=has_item(item);assert(at>=0);nav_focus(&n,(unsigned)at);}
/* 1.4.3 UX round: from Ustawienia (or Start) into one of its groups. */
static void open_group(unsigned group)
{
    if(n.view==NAV_MENU){n.selected=NAV_TILE_SETTINGS;press2(NAV_ACCEPT);}
    tick2(0,1);tick2(0,1);assert(n.view==NAV_SETTINGS);   /* the row count reaches navigation one frame later */
    int at=-1;for(unsigned i=0;i<shell.item_count;++i)if(shell.items[i].item==APP_ITEM_SET_GROUP&&shell.items[i].index==group)at=(int)i;
    assert(at>=0);nav_focus(&n,(unsigned)at);press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&shell.settings_group==group);tick2(0,1);
}
int main(int argc,char **argv)
{
    assert(argc==2);int scenario=atoi(argv[1]);AppActions a;
    if(scenario==0){
        init(0);shell.startup_checked=0;a=tick(0,1);assert(a.network_mode==11);
        for(unsigned i=0;i<100;++i)assert(tick(0,1).network_mode==-1);
        assert(n.view==NAV_MENU);
    }else if(scenario==1){
        init(1);a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&n.exit_choice==4&&a.network_mode==-1);
        press(NAV_DOWN);press(NAV_DOWN);assert(n.exit_choice==6);a=press(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&shell.detail_valid&&shell.detail.app.appid==102&&a.network_mode==-1);
        press(NAV_BACK);assert(n.view==NAV_LICENSES&&n.exit_choice==6&&!shell.detail_valid);
        press(NAV_BACK);assert(n.view==NAV_MENU&&n.selected==0);
        a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&n.exit_choice==6&&a.network_mode==-1&&net.licenses_page==2&&net.catalog_filter==0);
    }else if(scenario==2){
        init(0);net.pairing=PAIR_DENIED;press(NAV_ACCEPT);assert(n.view==NAV_CONNECTION&&n.depth==1);
        net.pairing=PAIR_GRANTED;n.exit_choice=2;a=press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&a.network_mode==11);
        net.auth_present=1;net.auth_state=3;net.catalog=1;net.licenses_state=2;net.licenses_count=1;
        n.exit_choice=2;press(NAV_ACCEPT);assert(n.view==NAV_LICENSES);
        press(NAV_BACK);assert(n.view==NAV_LOGIN&&n.exit_choice==2);
        press(NAV_BACK);assert(n.view==NAV_CONNECTION&&n.exit_choice==2);
        press(NAV_BACK);assert(n.view==NAV_MENU&&n.selected==0);
    }else if(scenario==3){
        init(1);press(NAV_ACCEPT);n.exit_choice=11;net.licenses_count=1;
        a=press(NAV_ACCEPT);assert(!shell.detail_valid&&n.view==NAV_LICENSES&&a.network_mode==14);
        net.licenses_state=1;net.licenses_count=0;press(NAV_DOWN);press(NAV_ACCEPT);assert(!shell.detail_valid);
    }else if(scenario==4||scenario==5){
        init(1);net.catalog=0;net.licenses_state=0;net.licenses_count=0;
        a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.network_mode==14);net.busy=1;net.licenses_state=1;
        assert(tick(0,1).network_mode==-1);if(scenario==5)press(NAV_RIGHT);
        net.busy=0;net.catalog=1;net.licenses_state=2;net.licenses_count=8;tick(0,1);
        assert(n.exit_choice==(scenario==4?4:1));
    }else if(scenario==6){
        init(1);press(NAV_ACCEPT);press(NAV_ACCEPT);assert(shell.detail_valid&&n.view==NAV_GAME);
        net.auth_state=8;tick(0,1);assert(!shell.detail_valid&&shell.detail.app.appid==0&&n.view==NAV_LOGIN);
    }else if(scenario==7){
        init(1);n.selected=2;press(NAV_ACCEPT);n.exit_choice=3;net.auth_state=1;
        a=press(NAV_ACCEPT);assert(n.view==NAV_LOGOUT&&n.exit_choice==0&&!a.hide_login&&!a.logout);
        a=press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&n.exit_choice==3&&!a.logout&&a.network_mode==-1);
        press(NAV_ACCEPT);press(NAV_RIGHT);a=press(NAV_ACCEPT);assert(a.logout&&n.view==NAV_LOGIN&&a.network_mode==-1);
    }else if(scenario==8){
        init(1);press(NAV_ACCEPT);press(NAV_ACCEPT);unsigned depth=n.depth;
        tick(0,0);tick(NAV_BACK,1);assert(n.view==NAV_GAME&&n.depth==depth&&shell.detail_valid);
        tick(0,1);press(NAV_BACK);assert(n.view==NAV_LICENSES&&n.exit_choice==4);
    }else if(scenario==9){
        init(1);press(NAV_ACCEPT);press(NAV_ACCEPT);net.licenses_state=1;tick(0,1);
        assert(n.view==NAV_LICENSES&&!shell.detail_valid);
        net.licenses_state=3;for(unsigned i=0;i<100;++i)assert(tick(0,1).network_mode==-1);
    }else if(scenario==10){
        init(0);net.logout_state=LOGOUT_PENDING;press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&n.exit_choice==3);
        n.exit_choice=0;a=press(NAV_ACCEPT);assert(a.network_mode==-1&&!a.logout);
        n.exit_choice=1;a=press(NAV_ACCEPT);assert(a.network_mode==-1);
    }else if(scenario==11||scenario==12){
        init(1);net.catalog=0;net.licenses_state=0;net.busy=1;
        a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.network_mode==-1&&shell.fetch_pending);
        if(scenario==11){press(NAV_BACK);assert(n.view==NAV_MENU&&!shell.fetch_pending);}
        net.busy=0;a=tick(0,1);assert(a.network_mode==(scenario==12?14:-1));
        assert(tick(0,1).network_mode==-1);
    }else if(scenario==13||scenario==14){
        init(0);n.selected=2;press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&shell.focus_account_after_check);
        net.busy=1;if(scenario==14)press(NAV_RIGHT);
        net.busy=0;net.auth_state=3;tick(0,1);assert(n.exit_choice==(scenario==13?2:1));
    }else if(scenario==15){
        begin_qr();net.auth_state=3;a=tick(0,1);
        assert(n.view==NAV_LICENSES&&!shell.qr_pending&&a.network_mode==14);
        net.catalog=1;net.licenses_state=2;net.licenses_count=8;tick(0,1);assert(n.exit_choice==4);
        press(NAV_BACK);assert(n.view==NAV_LOGIN);
        for(unsigned i=0;i<20;++i){a=tick(0,1);assert(n.view==NAV_LOGIN&&a.network_mode==-1);}
    }else if(scenario==16){
        begin_qr();n.exit_choice=2;net.auth_state=3;a=tick(NAV_ACCEPT,1);
        assert(a.hide_login&&!shell.qr_pending&&n.view==NAV_LOGIN);
        tick(0,1);assert(n.view==NAV_LOGIN);
    }else if(scenario==17){
        begin_qr();net.auth_state=3;a=tick(NAV_BACK,1);
        assert(n.view==NAV_MENU&&!shell.qr_pending&&a.hide_login);
        n.selected=2;press(NAV_ACCEPT);assert(n.view==NAV_LOGIN);
    }else if(scenario==18){
        const int terminal[]={4,5,6,8,9};
        for(unsigned i=0;i<sizeof(terminal)/sizeof(terminal[0]);++i){
            begin_qr();net.auth_state=terminal[i];tick(0,1);assert(!shell.qr_pending&&n.view==NAV_LOGIN);
            net.auth_state=3;tick(0,1);assert(n.view==NAV_LOGIN);
        }
    }else if(scenario==19){
        begin_qr();n.exit_choice=2;a=press(NAV_ACCEPT);assert(a.hide_login&&!shell.qr_pending);
        net.auth_state=3;tick(0,1);assert(n.view==NAV_LOGIN);
        n.exit_choice=0;assert(press(NAV_ACCEPT).network_mode==8);
        net.auth_state=1;strcpy(net.auth_attempt,"33333333333333333333333333333333");tick(0,1);
        net.auth_state=3;a=tick(0,1);assert(n.view==NAV_LICENSES&&a.network_mode==14);
    }else if(scenario==20||scenario==21){
        begin_qr();n.exit_choice=3;press(NAV_ACCEPT);assert(n.view==NAV_LOGOUT&&shell.qr_pending);
        net.auth_state=3;tick(0,1);assert(n.view==NAV_LOGOUT);
        if(scenario==20){press(NAV_RIGHT);a=press(NAV_ACCEPT);assert(a.logout&&!shell.qr_pending&&n.view==NAV_LOGIN);}
        else{a=press(NAV_ACCEPT);assert(!a.logout&&n.view==NAV_LICENSES&&a.network_mode==14);}
    }else if(scenario==22){
        begin_qr();net.auth_state=3;net.busy=1;a=tick(0,1);assert(n.view==NAV_LICENSES&&a.network_mode==-1&&shell.fetch_pending);
        net.busy=0;a=tick(0,1);assert(a.network_mode==14&&!shell.fetch_pending);
        assert(tick(0,1).network_mode==-1);
    }else if(scenario==23){
        init(1);n.selected=2;press(NAV_ACCEPT);n.exit_choice=0;
        strcpy(net.auth_attempt,"11111111111111111111111111111111");assert(press(NAV_ACCEPT).network_mode==8);
        tick(0,1);assert(n.view==NAV_LOGIN&&!shell.qr_pending);
    }else if(scenario==24){
        begin_qr();net.auth_state=7;n.exit_choice=2;a=press(NAV_ACCEPT);
        assert(a.network_mode==17&&!a.hide_login&&!shell.qr_pending&&n.view==NAV_LOGIN);
        net.auth_state=3;tick(0,1);assert(n.view==NAV_LOGIN);
    }else if(scenario==25){
        init(1);net.licenses_state=1;net.busy=0;net.licenses_count=0;
        a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.network_mode==-1&&!shell.fetch_pending);
        for(unsigned i=0;i<20;++i)assert(tick(0,1).network_mode==-1);
        net.licenses_state=2;net.licenses_count=8;tick(0,1);assert(n.exit_choice==4);
    }else if(scenario==26){
        init(1);net.catalog=0;a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.network_mode==14&&!shell.detail_valid);
    }else if(scenario==27){
        init(1);press(NAV_ACCEPT);net.licenses_state=3;net.licenses_count=0;tick(0,1);
        for(unsigned i=0;i<20;++i)assert(tick(0,1).network_mode==-1);
        for(unsigned i=1;i<4;++i){n.exit_choice=i;a=press(NAV_ACCEPT);assert(!a.page_delta&&!a.filter&&!shell.detail_valid);}
        n.exit_choice=0;a=press(NAV_ACCEPT);assert(a.network_mode==14&&shell.focus_after_load);
    }else if(scenario==28){
        init(1);press(NAV_ACCEPT);net.licenses_page=0;n.exit_choice=2;assert(!press(NAV_ACCEPT).page_delta);
        net.licenses_page=8;n.exit_choice=1;assert(!press(NAV_ACCEPT).page_delta);
        net.licenses_page=2;assert(press(NAV_ACCEPT).page_delta==1);
        n.exit_choice=2;assert(press(NAV_ACCEPT).page_delta==-1);
        n.exit_choice=3;assert(press(NAV_ACCEPT).filter);
    }else if(scenario==29){
        init(1);press(NAV_ACCEPT);net.busy=1;net.licenses_state=1;net.licenses_count=0;
        for(unsigned i=0;i<4;++i){n.exit_choice=i;a=press(NAV_ACCEPT);assert(a.network_mode==-1&&!a.page_delta&&!a.filter);}
    }else if(scenario==30||scenario==31){
        init(1);press(NAV_ACCEPT);n.exit_choice=0;assert(press(NAV_ACCEPT).network_mode==14);
        net.busy=1;net.licenses_state=1;net.licenses_count=0;tick(0,1);
        if(scenario==31)press(NAV_RIGHT);
        net.busy=0;net.licenses_state=2;net.licenses_count=8;tick(0,1);assert(n.exit_choice==(scenario==30?4:1));
    }else if(scenario==32){
        init(1);net.licenses_total=net.licenses_count=net.catalog_matches=net.catalog_counts[0]=0;net.licenses_page=0;net.licenses_pages=1;
        press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&n.exit_choice==0&&!shell.detail_valid);
        n.exit_choice=1;assert(!press(NAV_ACCEPT).page_delta);n.exit_choice=2;assert(!press(NAV_ACCEPT).page_delta);
        n.exit_choice=3;assert(press(NAV_ACCEPT).filter);assert(!shell.detail_valid);
    }else if(scenario>=33&&scenario<=37){
        init(1);strcpy(net.catalog_query,"gra");press(NAV_ACCEPT);n.exit_choice=12;
        a=press(NAV_ACCEPT);assert(n.view==NAV_SEARCH&&shell.search_active&&!strcmp(shell.search.draft,"gra")&&!a.hide_library);
        n.exit_choice=SEARCH_CLEAR;press(NAV_ACCEPT);n.exit_choice=19;press(NAV_ACCEPT);assert(!strcmp(shell.search.draft,"ł"));
        if(scenario==33){n.exit_choice=SEARCH_APPLY;a=press(NAV_ACCEPT);assert(a.query_set&&!strcmp(a.query,"ł")&&n.view==NAV_LICENSES&&!shell.search_active&&!shell.search.draft[0]);}
        if(scenario==34||scenario==35){
            if(scenario==34){n.exit_choice=SEARCH_CANCEL;a=press(NAV_ACCEPT);}else a=press(NAV_BACK);
            assert(!a.query_set&&n.view==NAV_LICENSES&&!strcmp(net.catalog_query,"gra")&&net.licenses_page==2&&n.exit_choice==12&&!shell.search.draft[0]);
        }
        if(scenario==36){net.auth_state=0;a=tick(0,1);assert(n.view==NAV_LOGIN&&!shell.search_active&&!shell.search.draft[0]&&!a.query_set);}
        if(scenario==37){tick(0,0);assert(n.view==NAV_SEARCH&&!strcmp(shell.search.draft,"ł"));tick(NAV_ACCEPT,1);assert(n.view==NAV_SEARCH&&!strcmp(shell.search.draft,"ł"));}
    }else if(scenario==38){init(1);press(NAV_ACCEPT);n.exit_choice=13;strcpy(net.catalog_query,"none");a=press(NAV_ACCEPT);assert(a.query_set&&!a.query[0]);
    }else if(scenario==39){init(1);press(NAV_ACCEPT);net.licenses_state=1;net.licenses_count=0;n.exit_choice=12;a=press(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&!shell.search_active&&!a.query_set);
    }else if(scenario==40){
        init(1);press(NAV_ACCEPT);press(NAV_DOWN);assert(shell.library_selected==101);
        n.exit_choice=12;tick(0,1);n.exit_choice=14;net.catalog_sort=SORT_NAME_ASC;
        a=press(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_DESC&&a.sort_appid==101);
        net.catalog_sort=SORT_TIME_DESC;a=press(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_ASC&&a.sort_appid==101);
        tick(0,0);assert(shell.library_selected==101);tick(NAV_ACCEPT,1);assert(shell.library_selected==101);
        tick(0,1);n.exit_choice=14;net.licenses_page=3;
        for(unsigned i=0;i<8;++i)net.catalog_apps[i].appid=200+i;
        a=press(NAV_ACCEPT);assert(a.sort_appid==200);
    }else if(scenario==41){
        init(1);press(NAV_ACCEPT);n.exit_choice=14;net.licenses_state=1;
        a=press(NAV_ACCEPT);assert(!a.sort_mode&&!shell.library_selected);
        net.licenses_state=3;a=press(NAV_ACCEPT);assert(!a.sort_mode);
        net.licenses_state=2;net.auth_state=8;a=press(NAV_ACCEPT);assert(!a.sort_mode&&!shell.library_selected);
    }else if(scenario==42){
        init(1);strcpy(net.auth_steam_id,"76561198000000001");net.licenses_sync=1792699608;
        press(NAV_ACCEPT);n.exit_choice=6;press(NAV_ACCEPT);
        assert(shell.detail_valid&&shell.detail.app.appid==102&&shell.detail.source==DETAIL_SOURCE_OWN_PACKAGES&&shell.detail.has_sync&&shell.detail.synchronized_at==net.licenses_sync);
        assert(!strcmp(shell.detail.owner,net.auth_steam_id));strcpy(net.catalog_apps[2].name,"Zmieniony cache");
        tick(0,1);assert(!strcmp(shell.detail.app.name,"Gra testowa"));
        strcpy(net.auth_steam_id,"76561198000000002");tick(0,1);
        assert(!shell.detail_valid&&!shell.detail.app.appid&&!shell.detail.owner[0]&&n.view==NAV_LICENSES);
    }else if(scenario==43){
        init(1);press(NAV_ACCEPT);press(NAV_DOWN);assert(app_shell_cover_appid(&shell,&n,&net)==101);
        press(NAV_RIGHT);assert(n.exit_choice==14&&app_shell_cover_appid(&shell,&n,&net)==101);
        n.exit_choice=5;press(NAV_ACCEPT);assert(n.view==NAV_GAME&&app_shell_cover_appid(&shell,&n,&net)==101);
        tick(0,0);assert(app_shell_cover_appid(&shell,&n,&net)==101);tick(0,1);
        net.auth_state=8;assert(!app_shell_cover_appid(&shell,&n,&net));tick(0,1);assert(!shell.detail_valid);
    }else if(scenario==44){
        init(1);net.catalog_apps[0].has_playtime=1;net.catalog_apps[0].playtime_minutes=0;press(NAV_ACCEPT);press(NAV_ACCEPT);
        assert(shell.detail_valid&&shell.detail.app.has_playtime&&!shell.detail.app.playtime_minutes);
        press(NAV_BACK);n.exit_choice=5;press(NAV_ACCEPT);assert(shell.detail_valid&&!shell.detail.app.has_playtime);
        press(NAV_BACK);assert(!shell.detail_valid&&!shell.detail.app.appid&&!shell.detail.source);
        assert(!app_shell_cover_appid(NULL,&n,&net));
    }else if(scenario==45){
        init(0);net.native_backend=net.session_memory_only=1;net.pairing=PAIR_GRANTED;net.logout_state=LOGOUT_COMPLETE;
        n.selected=2;press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&n.network_native);
        n.exit_choice=0;a=press(NAV_ACCEPT);assert(n.view==NAV_LOGIN&&a.network_mode==8&&shell.qr_pending);
    }else if(scenario==46){
        init(0);net.native_backend=net.session_memory_only=1;net.pairing=PAIR_GRANTED;
        n.selected=3;press(NAV_ACCEPT);assert(n.view==NAV_CONNECTION&&n.network_native);
        n.exit_choice=0;a=press(NAV_ACCEPT);assert(a.network_mode==11&&n.view==NAV_CONNECTION);
        n.exit_choice=1;press(NAV_ACCEPT);assert(n.view==NAV_LOGIN);press(NAV_BACK);assert(n.view==NAV_CONNECTION&&n.exit_choice==1);
        n.exit_choice=3;press(NAV_ACCEPT);assert(n.view==NAV_NETWORK);
        const int modes[]={11,0,16,-1};for(unsigned i=0;i<4;++i){n.exit_choice=i;a=press(NAV_ACCEPT);assert(a.network_mode==modes[i]);assert(a.cancel_network==(i==3));}
    }else if(scenario==47){
        /* Start: carousel cross opens the game, R3 favourite, square menu, tiles open their views. */
        init2();assert(n.view==NAV_MENU&&n.selected==0);
        press2(NAV_UP);assert(n.selected==NAV_CAROUSEL_FOCUS);press2(NAV_RIGHT);assert(n.selected==NAV_CAROUSEL_FOCUS+1);
        a=press2(NAV_R3);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_FAVORITE&&a.intents[0].appid==901);
        a=press2(NAV_SQUARE);assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_LIBRARY&&shell.game_appid==901);
        /* wave 4: only what Start shows (no sort/tab/search of the hidden library grid) */
        tick2(0,1);assert(has_item(APP_ITEM_DETAILS)==0&&has_item(APP_ITEM_PLAY)>0&&has_item(APP_ITEM_SORT)<0&&has_item(APP_ITEM_TAB)<0&&
                          has_item(APP_ITEM_SEARCH)<0&&has_item(APP_ITEM_REFRESH)>0);
        press2(NAV_BACK);assert(n.view==NAV_MENU&&n.selected==NAV_CAROUSEL_FOCUS+1);
        press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==901);
        press2(NAV_BACK);press2(NAV_DOWN);assert(n.selected==0);
        press2(NAV_RIGHT);press2(NAV_ACCEPT);assert(n.view==NAV_DOWNLOADS);press2(NAV_BACK);
        press2(NAV_RIGHT);press2(NAV_ACCEPT);assert(n.view==NAV_ACCOUNTS);   /* "Konta": Steam or Epic Games (item 15) */
    }else if(scenario==48){
        /* Grid cross -> details; rows follow the install state. */
        init2();press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&n.exit_choice==0);
        press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==500);tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_INSTALL&&shell.items[0].enabled&&has_item(APP_ITEM_FAVORITE)>0&&has_item(APP_ITEM_PROFILE)>0);
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);
        assert(shell.game_appid==501&&shell.items[0].item==APP_ITEM_PLAY&&!shell.items[0].enabled&&has_item(APP_ITEM_MANAGE)>0);
        a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_UNAVAILABLE&&n.view==NAV_GAME); /* launch not integrated */
        a=press2(NAV_SQUARE);assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_MANAGE);tick2(0,1);
        assert(has_item(APP_ITEM_VERIFY)==0&&has_item(APP_ITEM_UNINSTALL)==3&&shell.items[2].item==APP_ITEM_MOVE&&shell.items[2].enabled);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_VERIFY&&a.intents[0].appid==501&&n.view==NAV_GAME);
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_PAUSE&&shell.items[1].item==APP_ITEM_CANCEL);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PAUSE&&a.intents[0].appid==502);
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(shell.items[0].item==APP_ITEM_RESUME);
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(shell.items[0].item==APP_ITEM_VERIFY&&shell.items[1].item==APP_ITEM_UNINSTALL);
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(shell.game_appid==505&&shell.items[0].item==APP_ITEM_INSTALL&&!shell.items[0].enabled);
        a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_DLC&&n.view==NAV_GAME);
        a=press2(NAV_R3);assert(a.intents[0].kind==UI_INTENT_FAVORITE&&a.intents[0].appid==505);
    }else if(scenario==49){
        /* Install dialog and move. */
        init2();press2(NAV_ACCEPT);press2(NAV_ACCEPT);tick2(0,1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&!shell.install_move&&n.exit_choice==0);
        a=press2(NAV_TRIANGLE);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_REFRESH_TARGETS);
        press2(NAV_DOWN);assert(n.exit_choice==1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_INSTALL&&a.intents[0].appid==500&&a.intents[0].value==STORAGE_ID_USB(0));
        a=press2(NAV_ACCEPT);press2(NAV_BACK);assert(n.view==NAV_GAME);  /* circle cancels the dialog */
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);a=press2(NAV_SQUARE);tick2(0,1);
        focus_item(APP_ITEM_MOVE);a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&shell.install_move&&n.depth>=2);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_MOVE&&a.intents[0].appid==501&&a.intents[0].value==STORAGE_ID_INTERNAL&&n.view==NAV_GAME);
        model.target_count=0;press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);
        assert(n.view==NAV_CONTEXT&&!shell.items[2].enabled);/* move needs a second drive */
    }else if(scenario==50){
        /* Uninstall confirmation: No closes, Yes queues and closes. */
        init2();press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);
        focus_item(APP_ITEM_UNINSTALL);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UNINSTALL&&shell.confirm_appid==501&&n.exit_choice==0);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&!a.intent_count&&shell.confirm_kind==APP_CONFIRM_NONE);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_UNINSTALL);press2(NAV_ACCEPT);press2(NAV_RIGHT);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_UNINSTALL&&a.intents[0].appid==501);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_UNINSTALL);press2(NAV_ACCEPT);press2(NAV_RIGHT);
        a=press2(NAV_BACK);assert(n.view==NAV_CONTEXT||n.view==NAV_GAME);assert(!a.intent_count);
    }else if(scenario==51){
        /* Downloads queue: square pause/resume, triangle cancel with confirmation, cross details. */
        init2();model.download_count=2;
        model.downloads[0].appid=502;model.downloads[0].state=UI_INSTALL_DOWNLOADING;
        model.downloads[1].appid=503;model.downloads[1].state=UI_INSTALL_PAUSED;
        n.selected=NAV_TILE_DOWNLOADS;press2(NAV_ACCEPT);assert(n.view==NAV_DOWNLOADS);
        a=press2(NAV_SQUARE);assert(a.intents[0].kind==UI_INTENT_PAUSE&&a.intents[0].appid==502);
        press2(NAV_DOWN);a=press2(NAV_SQUARE);assert(a.intents[0].kind==UI_INTENT_RESUME&&a.intents[0].appid==503);
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_CANCEL&&shell.confirm_appid==503);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_CANCEL&&a.intents[0].appid==503&&n.view==NAV_DOWNLOADS);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==503);
        press2(NAV_BACK);model.download_count=0;tick2(0,1);assert(n.exit_choice==0);
    }else if(scenario==52){
        /* Session loss closes per-game screens and dialogs and asks to sign in. */
        init2();press2(NAV_ACCEPT);press2(NAV_ACCEPT);press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL);
        net.auth_state=6;memset(net.auth_steam_id,0,sizeof(net.auth_steam_id));tick2(0,1);
        assert(n.view==NAV_ACCOUNTS&&shell.confirm_kind==APP_CONFIRM_NONE);   /* the sign-in choice, not Steam's QR (item 15) */
        assert(app_shell_game(&shell,&n)==0);
    }else if(scenario==53){
        /* Library buttons: tabs wrap, letter jump, triangle search, square menu, Options. */
        init2();press2(NAV_ACCEPT);press2(NAV_DOWN);a=press2(NAV_RIGHT);assert(n.exit_choice==7&&shell.grid_appid==507);
        assert(a.sound==APP_SOUND_MOVE);   /* interface sound (docs/UI_SOUNDS.md): the grid focus moved */
        /* "DLC i inne" hidden by default (2026-10-30): L1 from the first tab wraps to "Ulubione" */
        a=press2(NAV_L1);assert(a.intents[0].kind==UI_INTENT_TAB&&a.intents[0].value==UI_TAB_FAVORITES&&shell.restore_appid==507&&shell.restore_frames);
        assert(a.sound==APP_SOUND_TAB);
        a=press2(NAV_R3);assert(a.sound==APP_SOUND_NONE);a=press2(NAV_R3);   /* favourite twice: no sound, state back */
        model.tab_counts[UI_TAB_ATTENTION]=1;a=press2(NAV_L1);assert(a.intents[0].value==UI_TAB_ATTENTION);
        model.tab=UI_TAB_ATTENTION;a=press2(NAV_R1);assert(a.intents[0].value==UI_TAB_ALL);
        model.tab_counts[UI_TAB_ATTENTION]=0;model.tab=UI_TAB_ALL;
        model.prefs.show_dlc_tab=1;a=press2(NAV_L1);assert(a.intents[0].kind==UI_INTENT_TAB&&a.intents[0].value==UI_TAB_OTHER);
        model.tab=UI_TAB_OTHER;a=press2(NAV_R1);assert(a.intents[0].value==UI_TAB_ALL);model.tab=UI_TAB_ALL;
        model.prefs.show_dlc_tab=0;model.tab=UI_TAB_FAVORITES;a=press2(NAV_R1);assert(a.intents[0].value==UI_TAB_ALL);model.tab=UI_TAB_ALL;
        a=press2(NAV_R2);assert(a.jump==1);a=press2(NAV_L2);assert(a.jump==-1);
        a=press2(NAV_R3);assert(a.intents[0].kind==UI_INTENT_FAVORITE&&a.intents[0].appid==507);
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_SEARCH&&shell.search_active);
        n.exit_choice=SEARCH_APPLY;a=press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.query_set&&a.focus_first);
        /* USB keyboard: a letter in the library opens a new search with it; Enter searches, Esc cancels. */
        {KbdEvent k[3]={{KBD_CHAR,"g"},{KBD_CHAR,"R"},{KBD_LEFT,""}};app_shell_keys(&shell,k,3);a=tick2(0,1);
         assert(n.view==NAV_SEARCH&&shell.search_active&&!strcmp(shell.search.draft,"gR")&&shell.search.cursor==1);
         k[0]=(KbdEvent){KBD_CHAR,"ł"};k[1]=(KbdEvent){KBD_ENTER,""};app_shell_keys(&shell,k,2);a=tick2(0,1);
         assert(n.view==NAV_LICENSES&&a.query_set&&!strcmp(a.query,"głR")&&a.focus_first&&!shell.search_active&&!shell.search.draft[0]);
         k[0]=(KbdEvent){KBD_CHAR," "};app_shell_keys(&shell,k,1);tick2(0,1);assert(n.view==NAV_LICENSES);   /* space: no search */
         k[0]=(KbdEvent){KBD_CHAR,"x"};k[1]=(KbdEvent){KBD_ESCAPE,""};app_shell_keys(&shell,k,2);a=tick2(0,1);assert(n.view==NAV_LICENSES&&!a.query_set);}
        /* Pad shortcuts of the search keyboard: R1 space, L2 caret, L1 erase, R3 Shift, triangle clear, Options = Szukaj. */
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_SEARCH);press2(NAV_TRIANGLE);assert(!shell.search.draft[0]);
        n.exit_choice=0;press2(NAV_ACCEPT);press2(NAV_R1);press2(NAV_R3);n.exit_choice=19;press2(NAV_ACCEPT);assert(!strcmp(shell.search.draft,"q Ł")&&!shell.search.shift);
        press2(NAV_L2);press2(NAV_L1);assert(!strcmp(shell.search.draft,"qŁ")&&shell.search.cursor==1);
        a=press2(NAV_OPTIONS);assert(n.view==NAV_LICENSES&&a.query_set&&!strcmp(a.query,"qŁ"));
        press2(NAV_SQUARE);tick2(0,1);assert(n.view==NAV_CONTEXT&&shell.game_appid==507);
        focus_item(APP_ITEM_SORT);a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_DESC&&a.sort_appid==507&&n.view==NAV_CONTEXT);
        model.sort=SORT_NAME_DESC;a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_TIME_DESC);
        model.sort=SORT_TIME_DESC;a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_TIME_ASC);
        model.sort=SORT_TIME_ASC;a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_ASC);
        focus_item(APP_ITEM_TAB);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_TAB&&a.intents[0].value==UI_TAB_INSTALLED);
        /* "Synchronizuj biblioteki…" starts the syncs and shows "Konta" (each account's status, docs/STEAM_LIBRARY_SYNC.md). */
        focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);assert(a.network_mode==14&&n.view==NAV_ACCOUNTS);press2(NAV_BACK);assert(n.view==NAV_LICENSES);
        net.busy=1;press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);assert(a.network_mode==-1&&a.notice==UI_NOTICE_BUSY&&n.view==NAV_ACCOUNTS);net.busy=0;
        press2(NAV_BACK);assert(n.view==NAV_LICENSES);
        strcpy(net.catalog_query,"gra");strcpy(model.query,"gra");press2(NAV_SQUARE);tick2(0,1);
        focus_item(APP_ITEM_CLEAR_SEARCH);a=press2(NAV_ACCEPT);assert(a.query_set&&!a.query[0]&&a.focus_first&&n.view==NAV_LICENSES);
        a=press2(NAV_OPTIONS);assert(n.view==NAV_MAIN_MENU);press2(NAV_OPTIONS);assert(n.view==NAV_LICENSES&&n.exit_choice==7);
        press2(NAV_BACK);assert(n.view==NAV_MENU);
    }else if(scenario==54){
        /* Start loads the library once per sign-in (UI 2.0 only), never while busy or logging out. */
        init2();net.catalog=0;net.licenses_state=0;model.library=UI_LIBRARY_LOADING;net.busy=1;
        shell.catalog_requested=0;a=tick2(0,1);assert(a.network_mode==-1);
        net.busy=0;a=tick2(0,1);assert(a.network_mode==14);app_shell_network_result(&shell,&a,0);
        a=tick2(0,1);assert(a.network_mode==-1);
        net.auth_state=0;tick2(0,1);net.auth_state=3;a=tick2(0,1);assert(a.network_mode==14);
        net.logout_state=LOGOUT_PENDING;shell.catalog_requested=0;a=tick2(0,1);assert(a.network_mode!=14);
        net.logout_state=LOGOUT_NONE;
        init(1);net.catalog=0;net.licenses_state=0;for(unsigned i=0;i<10;++i)assert(tick(0,1).network_mode==-1); /* legacy: on demand only */
    }else if(scenario==55){
        /* The legacy controller ignores the UI 2.0 buttons and never reads a model. */
        init(1);a=press(NAV_TRIANGLE);assert(n.view==NAV_MENU&&!a.intent_count);a=press(NAV_OPTIONS);assert(n.view==NAV_MENU);
        a=app_shell_update_ui(&shell,&n,&n,&net,NULL);assert(!a.intent_count&&app_shell_list_count(&shell,&n,&model)==0);
        assert(app_shell_game(&shell,&n)==0&&!app_shell_item_label(&shell,&model,0,NULL,0)[0]);
    }else if(scenario==56){
        /* 1.4.3 UX round: Ustawienia = five groups (Runtime only with the system service), each its own list; accounts only on
         * Konta (with "Serwery pobierania" under each); "Diagnostyka zapisu" left Ustawienia. Values and steps of every row. */
        init2();n.selected=NAV_TILE_SETTINGS;press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS);tick2(0,1);
        char value[64];
        assert(shell.item_count==4&&shell.items[0].item==APP_ITEM_SET_GROUP&&shell.items[0].index==APP_GROUP_GENERAL&&
               shell.items[1].index==APP_GROUP_LIBRARY&&shell.items[2].index==APP_GROUP_GAMES&&shell.items[3].index==APP_GROUP_APP&&
               has_item(APP_ITEM_ACCOUNT_STEAM)<0&&has_item(APP_ITEM_SET_STORAGE)<0);
        assert(!strcmp(app_shell_item_label(&shell,&model,2,value,sizeof(value)),"Domyślne ustawienia gier")&&!value[0]);
        model.system.feature=UI_FEATURE_READY;tick2(0,1);assert(shell.item_count==APP_GROUP_COUNT&&shell.items[3].index==APP_GROUP_RUNTIME);
        a=press2(NAV_RIGHT);assert(!a.intent_count&&n.view==NAV_SETTINGS);                 /* a group: no value to step */
        /* Ogólne: language (own file: enabled while ui-prefs loads), sounds, start screen, renderer, DLC tab */
        open_group(APP_GROUP_GENERAL);assert(n.view==NAV_SETTINGS_GROUP&&n.exit_choice==0&&shell.settings_group==APP_GROUP_GENERAL);
        assert(shell.item_count==7&&shell.items[0].item==APP_ITEM_SET_APP_LANGUAGE&&shell.items[0].enabled&&shell.items[1].item==APP_ITEM_SET_SOUNDS&&
               !shell.items[1].enabled&&shell.items[2].item==APP_ITEM_SET_START&&shell.items[3].item==APP_ITEM_SET_RENDERER&&!shell.items[3].enabled&&
               shell.items[4].item==APP_ITEM_SET_DLC_TAB&&shell.items[5].item==APP_ITEM_SET_LIGHTBAR&&!shell.items[5].enabled&&
               shell.items[6].item==APP_ITEM_SET_THEME&&!shell.items[6].enabled);
        focus_item(APP_ITEM_SET_START);a=press2(NAV_ACCEPT);assert(a.settings_tile==1&&n.view==NAV_SETTINGS_GROUP);
        a=press2(NAV_LEFT);assert(a.settings_tile==-1);
        focus_item(APP_ITEM_SET_RENDERER);a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_UNAVAILABLE&&!a.intent_count);   /* prefs still loading */
        model.prefs.state=UI_PREFS_LOADED;tick2(0,1);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PREF_RENDERER&&a.intents[0].value==UI_RENDERER_CPU);
        model.prefs.renderer=UI_RENDERER_CPU;a=press2(NAV_RIGHT);assert(a.intents[0].value==UI_RENDERER_AUTO);
        app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_SET_RENDERER),value,sizeof(value));assert(!strcmp(value,"Procesor (CPU)"));
        focus_item(APP_ITEM_SET_DLC_TAB);
        assert(!strcmp(app_shell_item_label(&shell,&model,4,value,sizeof(value)),"Pokaż zakładkę DLC i inne")&&!strcmp(value,"Nie"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_DLC_TAB&&a.intents[0].value==1);
        focus_item(APP_ITEM_SET_SOUNDS);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PREF_SOUNDS&&a.intents[0].value==0&&a.sound==APP_SOUND_NONE);
        assert(!strcmp(app_shell_item_label(&shell,&model,1,value,sizeof(value)),"Dźwięki interfejsu")&&!strcmp(value,"Włączone"));
        /* 1.4.5 "Podświetlenie pada" (docs/LIGHT_BAR.md): Włączone by default (ui-ext.bin flag off), value 1 = on, every direction toggles */
        focus_item(APP_ITEM_SET_LIGHTBAR);
        assert(!strcmp(app_shell_item_label(&shell,&model,5,value,sizeof(value)),"Podświetlenie pada")&&!strcmp(value,"Włączone"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_LIGHTBAR&&a.intents[0].value==0);
        model.prefs.ext_flags=UI_EXT_LIGHTBAR_OFF|0x80u;tick2(0,1);app_shell_item_label(&shell,&model,5,value,sizeof(value));assert(!strcmp(value,"Wyłączone"));
        a=press2(NAV_LEFT);assert(a.intents[0].kind==UI_INTENT_PREF_LIGHTBAR&&a.intents[0].value==1);
        a=press2(NAV_RIGHT);assert(a.intents[0].kind==UI_INTENT_PREF_LIGHTBAR&&a.intents[0].value==1);model.prefs.ext_flags=0;focus_item(APP_ITEM_SET_SOUNDS);
        focus_item(APP_ITEM_SET_THEME);
        const char *themes[]={"Steam-like","Epic-like","GOG-like","Christmas"};
        for(unsigned i=0;i<UI_THEME_COUNT;++i){
            model.prefs.ext_flags=UI_EXT_HUD_XL|UI_EXT_LIGHTBAR_OFF|(i<<UI_EXT_THEME_SHIFT);
            tick2(0,1);
            assert(!strcmp(app_shell_item_label(&shell,&model,6,value,sizeof(value)),"Motyw")&&!strcmp(value,themes[i]));
            a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_THEME&&a.intents[0].value==(i+1)%UI_THEME_COUNT);
            a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].value==(i+1)%UI_THEME_COUNT);
            a=press2(NAV_LEFT);assert(a.intent_count==1&&a.intents[0].value==(i+UI_THEME_COUNT-1)%UI_THEME_COUNT);
        }
        model.prefs.ext_flags=0;focus_item(APP_ITEM_SET_SOUNDS);
        /* Język aplikacji: Systemowy / Polski / English; texts from the catalogue follow at once (no restart, docs/I18N.md) */
        i18n_reset_for_test();i18n_set_system(1 /* English console */);(void)i18n_set_preference("pl");
        a=press2(NAV_DOWN);assert(n.exit_choice==2&&a.sound==APP_SOUND_MOVE);nav_focus(&n,0);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"Język aplikacji / App language")&&!strcmp(value,"Polski"));
        a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_APP_LANGUAGE&&a.intents[0].value==2);
        a=press2(NAV_LEFT);assert(a.intent_count==1&&a.intents[0].value==0);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==2);
        (void)i18n_set_preference(i18n_choice(a.intents[0].value));   /* what ui_bridge does */
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"App language / Język aplikacji")&&!strcmp(value,"English"));
        assert(!strcmp(app_shell_item_label(&shell,&model,4,value,sizeof(value)),"Show “DLC & more” tab")&&!strcmp(value,"No"));
        assert(!strcmp(app_shell_settings_group_label(APP_GROUP_GAMES),"Game defaults")&&!strcmp(app_shell_help_title(APP_HELP_CLOUD),"Cloud saves"));
        assert(!strcmp(app_shell_tab_label(UI_TAB_INSTALLED),"Installed")&&!strcmp(app_shell_tile_text(UI_TILE_REMOVED),"removed by you"));
        {char size[32];app_shell_size_text(2621440u,size);assert(!strcmp(size,"2.5 MB"));char key[48];app_shell_binding_label(GAME_BIND_MOUSE_X1,key,sizeof(key));assert(!strcmp(key,"Mouse: X1 (back)"));
         assert(!strcmp(app_shell_key_label((unsigned)app_shell_key_index(0x20)),"Space")&&!strcmp(app_shell_cover_kind_label(0),"Cover 2x"));
         assert(!strcmp(app_shell_runtime_row(&model,APP_RT_ENV+1,key,sizeof(key)),"Environment variable 2"));}
        (void)i18n_set_preference("en");a=press2(NAV_RIGHT);assert(a.intents[0].value==0);(void)i18n_set_preference(i18n_choice(0));
        app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"System (English)"));   /* English console */
        i18n_set_system(16);(void)i18n_set_preference("auto");
        app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Systemowy (Polski)"));
        (void)i18n_set_preference("pl");
        a=press2(NAV_BACK);assert(n.view==NAV_SETTINGS&&n.exit_choice==0);
        /* Biblioteka i pobieranie: drive, (offline, updates with their features), tile, sync, SteamGridDB key + covers, covers, cache */
        open_group(APP_GROUP_LIBRARY);
        assert(shell.item_count==7&&shell.items[0].item==APP_ITEM_SET_TARGET&&shell.items[1].item==APP_ITEM_SET_TILES&&shell.items[2].item==APP_ITEM_SET_SYNC&&
               shell.items[3].item==APP_ITEM_SET_SGDB&&shell.items[4].item==APP_ITEM_SET_SGDB_AUTO&&shell.items[5].item==APP_ITEM_SET_COVERS&&
               !shell.items[5].enabled&&shell.items[6].item==APP_ITEM_SET_CACHE&&!shell.items[6].enabled&&has_item(APP_ITEM_SET_DATA)<0);
        {UiModel keep=model;model.offline.feature=model.updates_feature=model.data_feature=UI_FEATURE_READY;tick2(0,1);
         assert(shell.item_count==10&&shell.items[1].item==APP_ITEM_OFFLINE&&shell.items[2].item==APP_ITEM_SET_GAME_UPDATES&&shell.items[9].item==APP_ITEM_SET_DATA);
         assert(!strcmp(app_shell_item_label(&shell,&model,2,value,sizeof(value)),"Aktualizacje gier"));
         nav_focus(&n,2);a=press2(NAV_RIGHT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);
         a=press2(NAV_ACCEPT);assert(n.view==NAV_UPDATES);press2(NAV_BACK);assert(n.view==NAV_SETTINGS_GROUP&&n.exit_choice==2);
         model=keep;tick2(0,1);}
        focus_item(APP_ITEM_SET_TARGET);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"Domyślny nośnik")&&!strcmp(value,"Automatycznie"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_DEFAULT_TARGET&&a.intents[0].value==STORAGE_ID_INTERNAL);
        model.prefs.default_target=STORAGE_ID_INTERNAL;
        a=press2(NAV_RIGHT);assert(a.intents[0].value==STORAGE_ID_USB(0));
        a=press2(NAV_LEFT);assert(a.intents[0].value==0);
        model.prefs.default_target=0;a=press2(NAV_LEFT);assert(a.intents[0].value==STORAGE_ID_USB(0)); /* wraps to the last drive */
        model.targets[1].status=3;a=press2(NAV_LEFT);assert(a.intents[0].value==STORAGE_ID_INTERNAL);  /* read-only drive skipped */
        model.targets[1].status=0;
        focus_item(APP_ITEM_SET_TILES);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PREF_TILES&&a.intents[0].value==UI_TILES_AFTER_INSTALL);
        focus_item(APP_ITEM_SET_SYNC);
        assert(!strcmp(app_shell_item_label(&shell,&model,2,value,sizeof(value)),"Synchronizuj biblioteki przy starcie")&&!strcmp(value,"Nie"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_SYNC&&a.intents[0].value==1);
        /* SteamGridDB key: typed on the keyboard (never shown back), checked before it leaves the shell, square removes it. */
        focus_item(APP_ITEM_SET_SGDB);a=press2(NAV_SQUARE);assert(!a.intent_count&&a.notice==UI_NOTICE_UNAVAILABLE);   /* nothing saved yet */
        a=press2(NAV_RIGHT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);
        assert(!strcmp(app_shell_item_label(&shell,&model,3,value,sizeof(value)),"Klucz SteamGridDB")&&!strcmp(value,"Nieznany"));
        a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_SGDB_KEY&&!shell.text.draft[0]&&shell.text.limit==64);
        text_editor_set(&shell.text,"abc-def");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==APP_TEXT_KEY_ERROR&&*app_shell_text_error(&shell));
        text_editor_set(&shell.text,"0123456789abcdef0123456789ABCDEF");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_SETTINGS_GROUP&&a.text_field==UI_PTEXT_SGDB_KEY&&!a.text_appid&&!strcmp(a.text,"0123456789abcdef0123456789ABCDEF"));
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);           /* not a profile edit */
        model.sgdb_key=UI_SGDB_KEY_SAVED;tick2(0,1);app_shell_item_label(&shell,&model,3,value,sizeof(value));assert(!strcmp(value,"Zapisany"));
        a=press2(NAV_SQUARE);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_SGDB_REMOVE);
        model.sgdb_key=UI_SGDB_KEY_BUSY;tick2(0,1);assert(!shell.items[3].enabled);model.sgdb_key=UI_SGDB_KEY_NONE;tick2(0,1);
        focus_item(APP_ITEM_SET_SGDB_AUTO);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_SGDB_COVERS&&a.intents[0].value==1);
        model.prefs.sgdb_covers=1;app_shell_item_label(&shell,&model,4,value,sizeof(value));assert(!strcmp(value,"Tak — brak klucza"));model.prefs.sgdb_covers=0;
        press2(NAV_BACK);assert(n.view==NAV_SETTINGS&&n.exit_choice==1);
        /* 1.4.5 "Dostęp przez sieć" (docs/LAN_ACCESS.md): a row only with the feature, Wyłączone / Włączone, every direction toggles
         * (value 1 = start, also after a failed start) */
        open_group(APP_GROUP_LIBRARY);for(unsigned i=0;i<shell.item_count;++i)assert(shell.items[i].item!=APP_ITEM_SET_LAN_WEB);press2(NAV_BACK);
        model.lan_web.feature=UI_FEATURE_READY;open_group(APP_GROUP_LIBRARY);
        { unsigned at=shell.item_count;for(unsigned i=0;i<shell.item_count;++i)if(shell.items[i].item==APP_ITEM_SET_LAN_WEB)at=i;
          assert(at<shell.item_count&&shell.items[at].enabled);focus_item(APP_ITEM_SET_LAN_WEB);
          assert(!strcmp(app_shell_item_label(&shell,&model,at,value,sizeof(value)),"Dostęp przez sieć")&&!strcmp(value,"Wyłączone"));
          a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAN_WEB&&a.intents[0].value==1);
          model.lan_web.state=UI_LAN_WEB_FAILED;a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].value==1);
          model.lan_web.state=UI_LAN_WEB_ON;tick2(0,1);app_shell_item_label(&shell,&model,at,value,sizeof(value));assert(!strcmp(value,"Włączone"));
          a=press2(NAV_LEFT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAN_WEB&&a.intents[0].value==0);
          model.lan_web.state=UI_LAN_WEB_STOPPING;tick2(0,1);app_shell_item_label(&shell,&model,at,value,sizeof(value));
          assert(!shell.items[at].enabled&&!strcmp(value,"Zatrzymywanie…"));a=press2(NAV_ACCEPT);assert(!a.intent_count);
          a=press2(NAV_ACCEPT);assert(a.intents[0].value==0); }
        model.lan_web.feature=0;model.lan_web.state=UI_LAN_WEB_OFF;press2(NAV_BACK);
        /* Domyślne ustawienia gier: language, 120 Hz output (1.4.4), frame limit, overlay corner/size, keys after Create + Triangle,
         * cloud saves */
        open_group(APP_GROUP_GAMES);
        assert(shell.item_count==7&&shell.items[0].item==APP_ITEM_SET_LANGUAGE&&shell.items[1].item==APP_ITEM_SET_HZ&&shell.items[2].item==APP_ITEM_SET_FPS_LIMIT&&
               shell.items[3].item==APP_ITEM_SET_HUD_CORNER&&shell.items[4].item==APP_ITEM_SET_HUD_SIZE&&shell.items[5].item==APP_ITEM_SET_SWITCH_KEYS&&
               shell.items[6].item==APP_ITEM_SET_CLOUD&&shell.items[6].enabled&&shell.items[1].enabled);
        a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_LANGUAGE&&a.intents[0].value==1);
        /* 1.4.4: "Wyjście 120 Hz" Wyłączone (default) / Włączone, value 1 = on, every direction toggles */
        focus_item(APP_ITEM_SET_HZ);
        assert(!strcmp(app_shell_item_label(&shell,&model,1,value,sizeof(value)),"Wyjście 120 Hz")&&!strcmp(value,"Wyłączone"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_HZ&&a.intents[0].value==1);
        model.prefs.refresh_120=1;tick2(0,1);app_shell_item_label(&shell,&model,1,value,sizeof(value));assert(!strcmp(value,"Włączone"));
        a=press2(NAV_LEFT);assert(a.intents[0].kind==UI_INTENT_PREF_HZ&&a.intents[0].value==0);
        a=press2(NAV_RIGHT);assert(a.intents[0].kind==UI_INTENT_PREF_HZ&&a.intents[0].value==0);model.prefs.refresh_120=0;
        focus_item(APP_ITEM_SET_FPS_LIMIT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_FPS_LIMIT&&a.intents[0].value==UI_FPS_LIMIT_30);
        a=press2(NAV_LEFT);assert(a.intents[0].kind==UI_INTENT_PREF_FPS_LIMIT&&a.intents[0].value==UI_FPS_LIMIT_60);
        app_shell_item_label(&shell,&model,2,value,sizeof(value));assert(!strcmp(value,"Bez limitu"));
        model.prefs.fps_limit=UI_FPS_LIMIT_40;
        assert(!strcmp(app_shell_item_label(&shell,&model,2,value,sizeof(value)),"Limit klatek (domyślny)")&&!strcmp(value,"40 kl./s"));
        focus_item(APP_ITEM_SET_HUD_CORNER);a=press2(NAV_LEFT);assert(a.intents[0].kind==UI_INTENT_PREF_HUD_CORNER&&a.intents[0].value==UI_HUD_BOTTOM_RIGHT);
        model.prefs.hud_corner=UI_HUD_BOTTOM_RIGHT;a=press2(NAV_ACCEPT);assert(a.intents[0].value==UI_HUD_TOP_LEFT);
        app_shell_item_label(&shell,&model,3,value,sizeof(value));assert(!strcmp(value,"Prawy dolny"));
        focus_item(APP_ITEM_SET_HUD_SIZE);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PREF_HUD_SIZE&&a.intents[0].value==2);
        app_shell_item_label(&shell,&model,4,value,sizeof(value));assert(!strcmp(value,"Duży (128 px)"));
        model.prefs.ext_flags|=UI_EXT_HUD_XL;
        app_shell_item_label(&shell,&model,4,value,sizeof(value));assert(!strcmp(value,"Bardzo duży"));
        a=press2(NAV_LEFT);assert(a.intents[0].value==0);
        a=press2(NAV_ACCEPT);assert(a.intents[0].value==1);
        model.prefs.ext_flags&=~UI_EXT_HUD_XL;
        focus_item(APP_ITEM_SET_SWITCH_KEYS);
        assert(!strcmp(app_shell_item_label(&shell,&model,5,value,sizeof(value)),"Klawisze po Create + trójkąt")&&!strcmp(value,"Z profilu"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_SWITCH_KEYS&&a.intents[0].value==GAME_SWITCH_PRESET_ARROWS);
        a=press2(NAV_LEFT);assert(a.intents[0].value==GAME_SWITCH_PRESET_WASD);
        model.prefs.switch_keys=GAME_SWITCH_PRESET_WASD;app_shell_item_label(&shell,&model,5,value,sizeof(value));assert(!strcmp(value,"WASD + mysz"));
        a=press2(NAV_RIGHT);assert(a.intents[0].value==GAME_SWITCH_PRESET_PROFILE);
        /* the controls row of a game on "Z profilu" names Ustawienia's keys */
        model.profile.state=UI_PROFILE_READY;model.profile.switch_preset=0;
        app_shell_profile_row(&model,APP_PROFILE_SWITCH_PRESET,value,sizeof(value));assert(!strcmp(value,"Domyślne (WASD + mysz)"));
        model.profile.switch_preset=GAME_SWITCH_PRESET_ARROWS;app_shell_profile_row(&model,APP_PROFILE_SWITCH_PRESET,value,sizeof(value));assert(!strcmp(value,"Strzałki"));
        model.prefs.switch_keys=0;model.profile.switch_preset=0;app_shell_profile_row(&model,APP_PROFILE_SWITCH_PRESET,value,sizeof(value));assert(!strcmp(value,"Z profilu"));
        memset(&model.profile,0,sizeof(model.profile));
        focus_item(APP_ITEM_SET_CLOUD);
        assert(!strcmp(app_shell_item_label(&shell,&model,6,value,sizeof(value)),"Zapisy w chmurze")&&!strcmp(value,"Włączone"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_CLOUD&&a.intents[0].value==0);
        model.prefs.cloud_off=1;tick2(0,1);app_shell_item_label(&shell,&model,6,value,sizeof(value));assert(!strcmp(value,"Wyłączone"));
        a=press2(NAV_LEFT);assert(a.intents[0].kind==UI_INTENT_PREF_CLOUD&&a.intents[0].value==1);model.prefs.cloud_off=0;
        press2(NAV_BACK);
        /* Runtime: state row (information), then the former menu's actions in place (asked first, the group stays open) */
        open_group(APP_GROUP_RUNTIME);model.system.rt_state=UI_RTF_MISSING;tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_SET_RUNTIME&&shell.items[1].item==APP_ITEM_RT_DOWNLOAD&&shell.items[2].item==APP_ITEM_RT_REPAIR&&shell.item_count==3);
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);a=press2(NAV_RIGHT);assert(!a.intent_count);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME&&!shell.confirm_repair);
        press2(NAV_BACK);assert(n.view==NAV_SETTINGS_GROUP&&n.exit_choice==1);
        press2(NAV_BACK);
        /* Aplikacja: version, update state, then check */
        open_group(APP_GROUP_APP);
        assert(shell.items[0].item==APP_ITEM_SET_VERSION&&shell.items[1].item==APP_ITEM_SET_UPDATE&&has_item(APP_ITEM_UPD_CHECK)==2);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"Wersja aplikacji")&&!strcmp(value,"0.0.0-dev (build host)"));
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);
        focus_item(APP_ITEM_UPD_CHECK);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_SYSTEM&&n.view==NAV_SETTINGS_GROUP);
        press2(NAV_BACK);press2(NAV_BACK);assert(n.view==NAV_MENU);
        /* Konta: each account with its download servers under it (with the update service); the servers open NAV_CDN of that provider */
        model.updates_feature=UI_FEATURE_READY;model.epic.feature=model.gog.feature=UI_FEATURE_READY;
        n.selected=NAV_TILE_ACCOUNT;press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_ACCOUNTS);
        assert(shell.item_count==6&&shell.items[0].item==APP_ITEM_ACCOUNT_STEAM&&shell.items[1].item==APP_ITEM_ACCOUNT_CDN&&shell.items[1].index==PROVIDER_STEAM&&
               shell.items[2].item==APP_ITEM_SET_EPIC&&shell.items[3].item==APP_ITEM_ACCOUNT_CDN&&shell.items[3].index==PROVIDER_EPIC&&
               shell.items[4].item==APP_ITEM_SET_GOG&&shell.items[5].item==APP_ITEM_ACCOUNT_CDN&&shell.items[5].index==PROVIDER_GOG);
        assert(!strcmp(app_shell_item_label(&shell,&model,3,value,sizeof(value)),"Serwery pobierania"));
        nav_focus(&n,5);a=press2(NAV_ACCEPT);assert(n.view==NAV_CDN&&shell.cdn_provider==PROVIDER_GOG&&n.exit_choice==0);press2(NAV_BACK);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(n.view==NAV_CDN&&shell.cdn_provider==PROVIDER_STEAM);press2(NAV_BACK);
        assert(n.view==NAV_ACCOUNTS&&n.exit_choice==1);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(n.view==NAV_LOGIN);press2(NAV_BACK);   /* row 0 is still Konto Steam */
        model.updates_feature=UI_FEATURE_MISSING;tick2(0,1);assert(shell.item_count==3&&has_item(APP_ITEM_ACCOUNT_CDN)<0);
        press2(NAV_BACK);
        /* Pomoc: the Help tile (fifth) and Options -> Pomoc open the topics; a topic's page, left/right another topic */
        n.selected=NAV_TILE_HELP;press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_DETAIL&&app_shell_list_count(&shell,&n,&model)==APP_HELP_ROWS);
        for(unsigned t=0;t<APP_HELP_COUNT;++t){const char *p[APP_HELP_PARAGRAPHS];unsigned c=app_shell_help_paragraphs(t,p);
            assert(app_shell_help_title(t)[0]&&(t==APP_HELP_CONTROLS?c==0:c>=2));for(unsigned i=0;i<c;++i)assert(p[i][0]);}
        nav_focus(&n,APP_HELP_CLOUD);a=press2(NAV_ACCEPT);tick2(0,1);
        assert(n.view==NAV_HELP_PAGE&&shell.help_topic==APP_HELP_CLOUD&&n.exit_choice==0&&app_shell_list_count(&shell,&n,&model)>=2);
        press2(NAV_DOWN);assert(n.exit_choice==1);
        a=press2(NAV_RIGHT);assert(shell.help_topic==APP_HELP_RESET&&n.exit_choice==0&&a.sound==APP_SOUND_TAB);
        a=press2(NAV_L1);assert(shell.help_topic==APP_HELP_CLOUD);
        nav_focus(&n,0);for(int k=0;k<APP_HELP_COUNT;++k)press2(NAV_R1);assert(shell.help_topic==APP_HELP_TROUBLE);   /* no wrap */
        press2(NAV_BACK);assert(n.view==NAV_DETAIL&&n.exit_choice==APP_HELP_TROUBLE);
        nav_focus(&n,APP_HELP_CONTROLS);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_HELP_PAGE&&app_shell_list_count(&shell,&n,&model)==1);
        a=press2(NAV_LEFT);assert(shell.help_topic==APP_HELP_CONTROLS&&a.sound!=APP_SOUND_TAB);   /* first topic: stays */
        press2(NAV_BACK);press2(NAV_BACK);assert(n.view==NAV_MENU);
        press2(NAV_OPTIONS);nav_focus(&n,NAV_MAIN_HELP);press2(NAV_ACCEPT);assert(n.view==NAV_DETAIL);
        i18n_reset_for_test();
    }else if(scenario==57){
        /* WP-J2 control profile editor and key picker. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(shell.game_appid==501);
        focus_item(APP_ITEM_PROFILE);assert(shell.items[has_item(APP_ITEM_PROFILE)].enabled);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE&&a.intents[0].appid==501);
        assert(app_shell_list_count(&shell,&n,&model)==0&&app_shell_game(&shell,&n)==501);
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_GAME_PROFILE);      /* nothing to edit while loading */
        model.profile.appid=501;model.profile.state=UI_PROFILE_READY;model.profile.preset=1;model.profile.mouse_speed=1200;
        model.profile.deadzone=20;model.profile.bindings[0]=0x20;
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==app_shell_game_profile_rows(&model)&&n.exit_choice==0);
        /* "Profil gry" -> Sterowanie */
        nav_focus(&n,APP_GP_CONTROLS);a=press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE&&!a.intent_count&&app_shell_game(&shell,&n)==501);
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS&&n.exit_choice==0);
        #define PSET(f,v) (a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_SET&&a.intents[0].appid==501&&a.intents[0].value==UI_PROFILE_VALUE(f,v))
        /* Mode: Automatycznie, Pad Xbox, DualSense, Klawiatura i mysz, Mieszany (the player's Xbox pad now). */
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_MODE,1));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_MODE,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_INPUT_AUTO,0));
        model.profile.input_auto=1;model.profile.auto_mode=GAME_INPUT_DUALSENSE;
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_MODE,0));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_MODE,3));
        {char v[64];app_shell_profile_row(&model,APP_PROFILE_MODE,v,sizeof(v));assert(!strcmp(v,"Automatycznie: DualSense"));
         model.profile.auto_mode=GAME_INPUT_XINPUT;app_shell_profile_row(&model,APP_PROFILE_MODE,v,sizeof(v));assert(!strcmp(v,"Automatycznie: pad Xbox"));
         model.profile.input_auto=0;app_shell_profile_row(&model,APP_PROFILE_MODE,v,sizeof(v));assert(!strcmp(v,"Pad Xbox"));}
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_PRESET,2));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_PRESET,3));
        model.profile.preset=0;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_PRESET,1));
        press2(NAV_DOWN);a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_MOUSE,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_MOUSE,2));
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(!a.intent_count);
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_SPEED,1300));
        model.profile.mouse_speed=2000;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_SPEED,2500));
        model.profile.mouse_speed=2500;a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_SPEED,2000));
        model.profile.mouse_speed=2000;a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_SPEED,1900));
        model.profile.mouse_speed=100;a=press2(NAV_LEFT);assert(!a.intent_count);
        model.profile.mouse_speed=20000;a=press2(NAV_RIGHT);assert(!a.intent_count);
        press2(NAV_DOWN);a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_DEADZONE,15));
        model.profile.deadzone=50;a=press2(NAV_RIGHT);assert(!a.intent_count);
        char value[64];assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_DEADZONE,value,sizeof(value)),"Martwa strefa gałek")&&!strcmp(value,"50%"));
        model.profile.deadzone=0;app_shell_profile_row(&model,APP_PROFILE_DEADZONE,value,sizeof(value));assert(!strcmp(value,"Jak w grze"));
        /* L2/R2 dead zone 0..50 by 5, rumble 0..100 by 10 (runtime 0.2.0-ps5steam.4) */
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(!a.intent_count);a=press2(NAV_LEFT);assert(!a.intent_count);
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_TRIGGER_DEADZONE,5));
        model.profile.trigger_deadzone=50;a=press2(NAV_RIGHT);assert(!a.intent_count);a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_TRIGGER_DEADZONE,45));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_TRIGGER,value,sizeof(value)),"Martwa strefa L2/R2")&&!strcmp(value,"50%"));
        press2(NAV_DOWN);model.profile.rumble=100;a=press2(NAV_RIGHT);assert(!a.intent_count);a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_RUMBLE,90));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_RUMBLE,value,sizeof(value)),"Siła wibracji")&&!strcmp(value,"Jak w grze"));
        model.profile.rumble=0;app_shell_profile_row(&model,APP_PROFILE_RUMBLE,value,sizeof(value));assert(!strcmp(value,"Wyłączone"));
        a=press2(NAV_LEFT);assert(!a.intent_count);a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_RUMBLE,10));
        model.profile.rumble=30;app_shell_profile_row(&model,APP_PROFILE_RUMBLE,value,sizeof(value));assert(!strcmp(value,"30%"));
        press2(NAV_DOWN);assert(n.exit_choice==APP_PROFILE_FIXED);
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_FIXED,value,sizeof(value)),"Krzyżyk")&&!strcmp(value,"Spacja"));
        a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&shell.bind_slot==0&&n.exit_choice==(unsigned)app_shell_key_index(0x20)&&!a.intent_count);
        a=press2(NAV_OPTIONS);assert(n.view==NAV_KEYS);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_PROFILE&&PSET(UI_PFIELD_BIND,app_shell_key_binding(app_shell_key_index(0x20)+1))&&app_shell_key_binding(app_shell_key_index(0x20)+1)==0x0d);
        assert(n.exit_choice==APP_PROFILE_FIXED);
        press2(NAV_ACCEPT);a=press2(NAV_BACK);assert(n.view==NAV_PROFILE&&!a.intent_count);       /* picker cancelled */
        a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_BIND,0));
        n.exit_choice=APP_PROFILE_ROWS-1;a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&shell.bind_slot==UI_BIND_COUNT-1&&
                                                                       n.exit_choice==(unsigned)app_shell_key_index(0));
        a=press2(NAV_BACK);a=press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE&&!a.intent_count);   /* still inside "Profil gry" */
        a=press2(NAV_BACK);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_CLOSE&&a.intents[0].appid==501);
        /* key table: every binding has a label, lookups are bounded */
        for(unsigned i=0;i<NAV_KEY_MAX;++i){assert(app_shell_key_label(i)[0]&&app_shell_key_index(app_shell_key_binding(i))==(int)i);}
        assert(!app_shell_key_label(NAV_KEY_MAX)[0]&&app_shell_key_index(0x5b)==-1&&app_shell_key_binding(NAV_KEY_MAX)==GAME_BIND_NONE);
        app_shell_binding_label(0x5b,value,sizeof(value));assert(!strcmp(value,"VK 0x5B"));
        app_shell_binding_label(0x100,value,sizeof(value));assert(!strcmp(value,"Mysz: lewy"));
        app_shell_binding_label(0,value,sizeof(value));assert(!strcmp(value,"—"));
        /* DLC has no control profile; without the service the row is "niedostępne" */
        model.profile_feature=UI_FEATURE_MISSING;tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(a.notice==UI_NOTICE_UNAVAILABLE&&n.view==NAV_GAME);
    }else if(scenario==58){
        /* WP-J2 Steam Cloud decision dialog: opens once per decision, choices, dismiss, never over an editor. */
        init2();model.cloud_feature=UI_FEATURE_READY;
        model.cloud.state=UI_CLOUD_DECISION;model.cloud.choice=UI_CLOUD_CHOICE_CONFLICT;model.cloud.appid=501;model.cloud.revision=7;
        tick2(0,1);assert(n.view==NAV_CLOUD&&n.depth==1);tick2(0,1);
        assert(shell.item_count==3&&shell.items[0].item==APP_ITEM_CLOUD_LOCAL&&shell.items[1].item==APP_ITEM_CLOUD_REMOTE&&shell.items[2].item==APP_ITEM_CLOUD_SKIP);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_MENU&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_CLOUD_RESOLVE&&a.intents[0].value==UI_CLOUD_KEEP_CLOUD);
        a=tick2(0,1);assert(n.view==NAV_MENU&&!a.intent_count);         /* same decision: not shown again */
        model.cloud.revision=8;tick2(0,1);assert(n.view==NAV_CLOUD);
        a=press2(NAV_BACK);assert(n.view==NAV_MENU&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_CLOUD_DISMISS);
        model.cloud.revision=9;model.cloud.choice=UI_CLOUD_CHOICE_ACCOUNT;model.cloud.needs_account=1;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_CLOUD&&shell.item_count==2&&shell.items[0].item==APP_ITEM_CLOUD_ACCOUNT);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_CLOUD_RESOLVE&&a.intents[0].value==(UI_CLOUD_AUTOMATIC|1u<<8));
        /* a conflict with a missing account baseline: the choice confirms the account too */
        model.cloud.revision=10;model.cloud.choice=UI_CLOUD_CHOICE_CONFLICT;tick2(0,1);tick2(0,1);
        a=press2(NAV_ACCEPT);assert(a.intents[0].value==(UI_CLOUD_KEEP_LOCAL|1u<<8));
        /* not over the keyboard: shown after it closes */
        press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES);press2(NAV_TRIANGLE);assert(n.view==NAV_SEARCH);
        model.cloud.revision=11;tick2(0,1);assert(n.view==NAV_SEARCH);
        press2(NAV_BACK);tick2(0,1);assert(n.view==NAV_CLOUD);
        press2(NAV_DOWN);press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_CLOUD_DISMISS&&a.intent_count==1&&n.view==NAV_LICENSES);
        /* signed out: no dialog */
        model.cloud.revision=12;net.auth_state=0;tick2(0,1);assert(n.view!=NAV_CLOUD);
    }else if(scenario==59){
        /* WP-J2 launch screen: opens once per flow, items follow the state, leaving cancels or closes. */
        init2();model.launch_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(shell.items[0].item==APP_ITEM_PLAY&&shell.items[0].enabled);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PLAY&&a.intents[0].appid==501&&n.view==NAV_GAME);
        model.launch.state=UI_LAUNCH_PREFLIGHT;model.launch.appid=501;model.launch.session=1;
        tick2(0,1);assert(n.view==NAV_LAUNCH);tick2(0,1);assert(shell.item_count==1&&shell.items[0].item==APP_ITEM_LAUNCH_CANCEL);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CANCEL);
        a=tick2(0,1);assert(n.view==NAV_GAME&&!a.intent_count);         /* the same flow is not reopened */
        model.launch.session=2;model.launch.state=UI_LAUNCH_CLOUD;tick2(0,1);assert(n.view==NAV_LAUNCH);
        /* a Cloud decision during the flow opens above the launch screen; leaving it does not cancel */
        model.cloud.state=UI_CLOUD_DECISION;model.cloud.choice=UI_CLOUD_CHOICE_CONFLICT;model.cloud.revision=3;model.cloud.appid=501;
        a=tick2(0,1);assert(n.view==NAV_CLOUD&&!a.intent_count);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_LAUNCH&&a.intents[0].kind==UI_INTENT_CLOUD_RESOLVE&&a.intent_count==1);
        model.cloud.state=UI_CLOUD_RUNNING;
        model.launch.state=UI_LAUNCH_FAILED;model.launch.cloud_failed=1;tick2(0,1);
        assert(shell.item_count==3&&shell.items[0].item==APP_ITEM_LAUNCH_SKIP_CLOUD&&shell.items[1].item==APP_ITEM_LAUNCH_RETRY&&shell.items[1].enabled);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_LAUNCH&&a.intents[0].kind==UI_INTENT_LAUNCH_SKIP_CLOUD);
        model.launch_feature=UI_FEATURE_MISSING;tick2(0,1);assert(!shell.items[1].enabled);
        press2(NAV_DOWN);press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        /* waiting to be closed: back leaves the screen without an intent */
        model.launch.session=3;model.launch.state=UI_LAUNCH_WAITING;tick2(0,1);assert(n.view==NAV_LAUNCH);tick2(0,1);
        assert(shell.item_count==0);a=press2(NAV_BACK);assert(n.view==NAV_GAME&&!a.intent_count);
        /* result after the return: shown at start-up even before the session is restored */
        net.auth_state=0;model.launch.session=4;model.launch.state=UI_LAUNCH_RESULT;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.item_count==1&&shell.items[0].item==APP_ITEM_LAUNCH_CLOSE);
        a=press2(NAV_BACK);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        /* back from a game into a fresh app (library on screen): the result opens over the game's details and closing it
         * returns to that game, not to the library */
        init2();model.cloud_feature=model.launch_feature=UI_FEATURE_READY;tick2(0,1);assert(n.view!=NAV_GAME);
        model.launch.appid=500;model.launch.session=9;model.launch.state=UI_LAUNCH_RESULT;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.game_appid==500);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&shell.game_appid==500&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        /* 1.4.5: the memory fix question - Yes / No above Close; an answer stays on the screen (its line follows the state),
         * Close without an answer sends no memory fix intent */
        model.launch.session=10;model.launch.state=UI_LAUNCH_RESULT;model.launch.memory_fix=UI_MEMFIX_ASK;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.item_count==3&&shell.items[0].item==APP_ITEM_MEMFIX_YES&&shell.items[1].item==APP_ITEM_MEMFIX_NO&&
               shell.items[2].item==APP_ITEM_LAUNCH_CLOSE);
        a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LAUNCH&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_MEMORY_FIX&&a.intents[0].appid==500&&a.intents[0].value==1);
        model.launch.memory_fix=UI_MEMFIX_SAVING;tick2(0,1);assert(shell.item_count==1&&shell.items[0].item==APP_ITEM_LAUNCH_CLOSE);
        model.launch.session=11;model.launch.memory_fix=UI_MEMFIX_ASK;tick2(0,1);tick2(0,1);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LAUNCH&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_MEMORY_FIX&&a.intents[0].value==0);
        model.launch.memory_fix=UI_MEMFIX_DECLINED;tick2(0,1);assert(shell.item_count==1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        model.launch.session=12;model.launch.state=UI_LAUNCH_RESULT;model.launch.memory_fix=UI_MEMFIX_ASK;tick2(0,1);tick2(0,1);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        /* A saved handoff adds relaunch to this game's result. Both memory choices and Close stay reachable. */
        model.launch.session=13;model.launch.relaunch_changes=1;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.item_count==4&&shell.items[0].item==APP_ITEM_MEMFIX_YES&&shell.items[1].item==APP_ITEM_MEMFIX_NO&&
               shell.items[2].item==APP_ITEM_LAUNCH_RETRY&&shell.items[3].item==APP_ITEM_LAUNCH_CLOSE);
        model.launch.after_cloud=UI_STEP_PENDING;tick2(0,1);assert(!shell.items[2].enabled);
        model.launch.after_cloud=UI_STEP_ACTIVE;tick2(0,1);assert(!shell.items[2].enabled);
        model.launch.after_cloud=UI_STEP_DONE;tick2(0,1);assert(shell.items[2].enabled);
        press2(NAV_DOWN);press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LAUNCH&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_RETRY&&a.intents[0].appid==500);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&shell.game_appid==500&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        model.launch.session=14;model.launch.memory_fix=UI_MEMFIX_NONE;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.item_count==2&&shell.items[0].item==APP_ITEM_LAUNCH_RETRY&&shell.items[1].item==APP_ITEM_LAUNCH_CLOSE);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
    }else if(scenario==60){
        /* WP-J2: session loss closes the editor (pending edits saved) and the key picker. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);press2(NAV_ACCEPT);
        model.profile.appid=501;model.profile.state=UI_PROFILE_READY;tick2(0,1);
        nav_focus(&n,APP_GP_CONTROLS);press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE);tick2(0,1);
        n.exit_choice=APP_PROFILE_FIXED;press2(NAV_ACCEPT);assert(n.view==NAV_KEYS);
        net.auth_state=6;memset(net.auth_steam_id,0,sizeof(net.auth_steam_id));a=tick2(0,1);
        assert(n.view==NAV_ACCOUNTS&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_CLOSE&&a.intents[0].appid==501);
    }else if(scenario==61){
        /* Verifier (wave 2): with a full 8-frame history (a long walk through Options) the
         * launch screen and the Cloud decision still open, once each, and back returns. */
        init2();model.cloud_feature=model.launch_feature=UI_FEATURE_READY;
        static const unsigned walk[]={NAV_LICENSES,NAV_GAME,NAV_CONNECTION,NAV_NETWORK,NAV_SETTINGS,NAV_STORAGE,NAV_LOGIN,NAV_DETAIL};
        shell.game_appid=501;
        for(unsigned i=0;i<sizeof(walk)/sizeof(walk[0]);++i){nav_open(&n,walk[i]);tick2(0,1);}
        assert(n.view==NAV_DETAIL&&n.depth==NAV_HISTORY_LIMIT);
        model.launch.state=UI_LAUNCH_PREFLIGHT;model.launch.appid=501;model.launch.session=5;tick2(0,1);
        assert(n.view==NAV_LAUNCH&&shell.launch_seen==5&&n.depth==NAV_HISTORY_LIMIT);
        model.cloud.state=UI_CLOUD_DECISION;model.cloud.choice=UI_CLOUD_CHOICE_CONFLICT;model.cloud.appid=501;model.cloud.revision=3;
        tick2(0,1);assert(n.view==NAV_CLOUD&&shell.cloud_seen==3);
        a=press2(NAV_BACK);assert(n.view==NAV_LAUNCH&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_CLOUD_DISMISS);
        model.cloud.state=UI_CLOUD_IDLE;a=press2(NAV_BACK);
        assert(n.view==NAV_DETAIL&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_CANCEL);
        model.launch.state=UI_LAUNCH_IDLE;a=tick2(0,1);assert(n.view==NAV_DETAIL);   /* not reopened */
        /* the Options menu still opens at the limit */
        press2(NAV_OPTIONS);assert(n.view==NAV_MAIN_MENU);
    }else if(scenario==62){
        /* Review: a failed update of an installed game keeps Graj and Zarządzaj. */
        init2();model.launch_feature=UI_FEATURE_READY;model.download_count=1;
        model.downloads[0].appid=501;model.downloads[0].state=UI_INSTALL_UNKNOWN;model.downloads[0].error=3;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);
        assert(shell.game_appid==501&&shell.items[0].item==APP_ITEM_PLAY&&has_item(APP_ITEM_MANAGE)>0&&has_item(APP_ITEM_INSTALL)<0);
        a=press2(NAV_SQUARE);assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_MANAGE&&!a.notice);
    }else if(scenario==63){
        /* Review: square on a failed queue row retries it ("Ponów"), triangle cancels it. */
        init2();model.download_count=1;
        model.downloads[0].appid=502;model.downloads[0].state=UI_INSTALL_UNKNOWN;model.downloads[0].error=4;
        n.selected=NAV_TILE_DOWNLOADS;press2(NAV_ACCEPT);assert(n.view==NAV_DOWNLOADS);
        a=press2(NAV_SQUARE);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_RESUME&&a.intents[0].appid==502);
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_CANCEL&&shell.confirm_appid==502);
    }else if(scenario==64){
        /* Review: a failure after the player left the starting game's screen still shows its reason. */
        init2();model.launch_feature=UI_FEATURE_READY;shell.game_appid=501;nav_open(&n,NAV_GAME);
        model.launch.state=UI_LAUNCH_STARTING;model.launch.appid=501;model.launch.session=7;
        tick2(0,1);assert(n.view==NAV_LAUNCH);tick2(0,1);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&!a.intent_count);
        a=tick2(0,1);assert(n.view==NAV_GAME);                                     /* still starting: not reopened */
        model.launch.state=UI_LAUNCH_FAILED;model.launch.error=UI_LAUNCH_E_NO_CLOSE;
        tick2(0,1);assert(n.view==NAV_LAUNCH);tick2(0,1);assert(has_item(APP_ITEM_LAUNCH_RETRY)>=0);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intents[0].kind==UI_INTENT_LAUNCH_CLOSE);
        model.launch.state=UI_LAUNCH_FAILED;a=tick2(0,1);assert(n.view==NAV_GAME);  /* the failure is shown once */
    }else if(scenario==65){
        /* Review: a damaged profile is reset from the editor (cross). */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        model.profile.appid=501;model.profile.state=UI_PROFILE_FAILED;tick2(0,1);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_RESET&&a.intents[0].appid==501&&n.view==NAV_GAME_PROFILE);
    }else if(scenario==66){
        /* Review: the game language row exists and cycles through Steam languages. */
        init2();model.prefs.state=UI_PREFS_LOADED;open_group(APP_GROUP_GAMES);   /* 1.4.3: Domyślne ustawienia gier */
        int row=has_item(APP_ITEM_SET_LANGUAGE);assert(row>=0&&shell.items[row].enabled);
        snprintf(model.language_label,sizeof(model.language_label),"Automatycznie (polski)");
        char value[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,value,sizeof(value)),"Język gier")&&!strcmp(value,"Automatycznie (polski)"));
        nav_focus(&n,(unsigned)row);
        a=press2(NAV_LEFT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_LANGUAGE&&a.intents[0].value==UI_LANGUAGE_CHOICES-1);
        model.prefs.language=UI_LANGUAGE_CHOICES-1;a=press2(NAV_ACCEPT);assert(a.intents[0].value==0);
    }else if(scenario==67){
        /* Review: the install/move dialog keeps unusable drives from closing it. */
        init2();press2(NAV_ACCEPT);press2(NAV_ACCEPT);tick2(0,1);
        model.targets[1].status=STORAGE_STATUS_UNSUPPORTED;
        a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL);press2(NAV_DOWN);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&!a.intent_count&&a.notice==UI_NOTICE_NO_TARGET);
        model.targets[1].status=0;model.detail.required_bytes=10ull<<30;model.targets[1].free_bytes=1ull<<30;
        a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&!a.intent_count&&a.notice==UI_NOTICE_NO_SPACE);
        model.targets[1].free_bytes=100ull<<30;a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intents[0].kind==UI_INTENT_INSTALL);
        model.detail.required_bytes=0;
        press2(NAV_BACK);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);model.detail.target_id=STORAGE_ID_INTERNAL;
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_MOVE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_INSTALL&&shell.install_move&&n.exit_choice==1);              /* starts on the other drive */
        press2(NAV_UP);a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&!a.intent_count&&a.notice==UI_NOTICE_SAME_TARGET);
    }else if(scenario==68){
        /* Review: the library grid menu keeps sort/tab/search (the carousel menu does not: scenario 47). */
        init2();press2(NAV_ACCEPT);a=press2(NAV_SQUARE);assert(n.view==NAV_CONTEXT&&!shell.menu_start);tick2(0,1);
        assert(has_item(APP_ITEM_SORT)>0&&has_item(APP_ITEM_TAB)>0&&has_item(APP_ITEM_SEARCH)>0);
    }else if(scenario==69){
        /* A library restored from disk stays until the player syncs it (2026-10-26: no automatic sync at start). */
        init2();net.metadata_from_disk=1;a=tick2(0,1);assert(a.network_mode==-1);
        a=tick2(0,1);assert(a.network_mode==-1);
        net.auth_state=6;tick2(0,1);net.auth_state=3;net.metadata_from_disk=1;a=tick2(0,1);assert(a.network_mode==-1);   /* next sign-in: still the cache */
        /* Start without network (2026-10-27): the saved session reconnects (7) with its owner known - the library
         * opens from the cache instead of the sign-in screen, and nothing asks for a sync. */
        init2();strcpy(net.auth_steam_id,"76561198000000001");net.auth_state=7;net.metadata_from_disk=1;tick2(0,1);
        press2(NAV_ACCEPT);a=tick2(0,1);assert(n.view!=NAV_LOGIN&&a.network_mode==-1);
        assert(app_shell_cover_appid(&shell,&n,&net)||n.view!=NAV_LICENSES);
    }else if(scenario==70||scenario==71||scenario==72||scenario==73){
        /* "Profil gry": hub rows (graphics and DirectDraw moved here), pickers, text editor, runtime options. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);
        {char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_PROFILE),v,sizeof(v)),"Profil gry"));}
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;p->exe_auto=p->args_auto=p->dir_auto=1;p->arch=64;
        strcpy(p->executable,"bin/Game.exe");strcpy(p->detected_executable,"bin/Game.exe");strcpy(p->working_dir,"bin");strcpy(p->detected_dir,"bin");
        strcpy(p->arguments,"-windowed");strcpy(p->detected_arguments,"-windowed");
        UiProfileFiles *f=&model.profile_files;f->appid=501;f->state=UI_FILES_READY;f->file_count=2;f->dir_count=3;
        strcpy(f->files[0].path,"bin/Game.exe");f->files[0].arch=64;strcpy(f->files[1].path,"tools/Alt.exe");f->files[1].arch=32;
        strcpy(f->dirs[0],"");strcpy(f->dirs[1],"bin");strcpy(f->dirs[2],"tools");
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==app_shell_game_profile_rows(&model));
        char v[600];
        if(scenario==70){
            assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_EXECUTABLE,v,sizeof(v)),"Plik uruchomieniowy")&&!strcmp(v,"Automatycznie (wykryto: Game.exe)"));
            app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v));assert(!strcmp(v,"Ze Steam: -windowed"));
            app_shell_game_profile_row(&model,APP_GP_WORKDIR,v,sizeof(v));assert(!strcmp(v,"Automatycznie (bin)"));
            p->exe_auto=0;strcpy(p->executable,"tools/Alt.exe");app_shell_game_profile_row(&model,APP_GP_EXECUTABLE,v,sizeof(v));assert(!strcmp(v,"tools/Alt.exe"));
            p->args_auto=0;p->arguments[0]=0;app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v));assert(!strcmp(v,"Brak"));
            p->dir_auto=0;p->working_dir[0]=0;app_shell_game_profile_row(&model,APP_GP_WORKDIR,v,sizeof(v));assert(!strcmp(v,"Folder gry"));
            app_shell_game_profile_row(&model,APP_GP_RUNTIME,v,sizeof(v));assert(!strcmp(v,"1920×1080, dopasuj"));
            /* square: automatic executable / folder, "Przywróć ze Steam" */
            a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_EXECUTABLE,0));
            press2(NAV_DOWN);a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_ARGS_RESET,0));
            press2(NAV_DOWN);a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_WORKDIR,0));
            /* Grafika (0 automatic, then DXVK, OpenGL, GDI, Direct3D 12, WineD3D on Vulkan, 2D only) and DirectDraw: accept and right
             * forward, left back. */
            press2(NAV_DOWN);assert(n.exit_choice==APP_GP_GRAPHICS);
            assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_GRAPHICS,v,sizeof(v)),"Grafika")&&!strcmp(v,"Automatycznie"));
            p->detected=1;p->detected_graphics=GAME_GRAPHICS_OPENGL;
            app_shell_game_profile_row(&model,APP_GP_GRAPHICS,v,sizeof(v));assert(!strcmp(v,"Automatycznie (wykryto: OpenGL)"));
            a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_DXVK));
            a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_DXVK));
            a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_2D));
            p->graphics=GAME_GRAPHICS_D3D12;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_WINED3D));
            p->graphics=GAME_GRAPHICS_WINED3D;app_shell_game_profile_row(&model,APP_GP_GRAPHICS,v,sizeof(v));assert(!strcmp(v,"WineD3D na Vulkanie"));
            a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_2D));
            p->graphics=GAME_GRAPHICS_2D;app_shell_game_profile_row(&model,APP_GP_GRAPHICS,v,sizeof(v));assert(!strcmp(v,"Tylko 2D (DirectDraw)"));
            a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_GRAPHICS,0));
            a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_GRAPHICS,GAME_GRAPHICS_WINED3D));
            p->graphics=GAME_GRAPHICS_DXVK;a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_GRAPHICS,0));
            app_shell_game_profile_row(&model,APP_GP_GRAPHICS,v,sizeof(v));assert(!strcmp(v,"DXVK (Direct3D 8–11)"));
            press2(NAV_DOWN);assert(n.exit_choice==APP_GP_DDRAW);
            assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_DDRAW,v,sizeof(v)),"DirectDraw")&&!strcmp(v,"Z gry"));
            a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_DDRAW,GAME_DDRAW_WINE));
            p->ddraw=GAME_DDRAW_WINE;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_DDRAW,GAME_DDRAW_GAME));
            a=press2(NAV_SQUARE);assert(!a.intent_count);
            press2(NAV_DOWN);press2(NAV_DOWN);assert(n.exit_choice==APP_GP_RUNTIME);a=press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME);
            a=press2(NAV_OPTIONS);assert(n.view==NAV_RUNTIME);                      /* no menu over an editor */
            a=press2(NAV_BACK);a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_CLOSE);
        }else if(scenario==71){
            /* Pickers: row 0 Automatycznie, then the listed files/folders; the current choice gets the focus. */
            a=press2(NAV_ACCEPT);assert(n.view==NAV_PICK&&shell.pick_kind==APP_PICK_EXECUTABLE&&n.exit_choice==0);
            tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==3);
            press2(NAV_DOWN);press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE&&PSET(UI_PFIELD_EXECUTABLE,2));
            p->exe_auto=0;strcpy(p->executable,"tools/Alt.exe");
            a=press2(NAV_ACCEPT);assert(n.view==NAV_PICK&&n.exit_choice==2);a=press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE&&!a.intent_count);
            nav_focus(&n,APP_GP_WORKDIR);a=press2(NAV_ACCEPT);assert(n.view==NAV_PICK&&shell.pick_kind==APP_PICK_WORKDIR);
            tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==4);
            press2(NAV_UP);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_WORKDIR,3));
            /* Files still loading: only "Automatycznie"; not installed: refused with a notice. */
            f->state=UI_FILES_LOADING;a=press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_PICK&&app_shell_list_count(&shell,&n,&model)==1);
            press2(NAV_BACK);f->state=UI_FILES_MISSING;a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE&&a.notice==UI_NOTICE_FILES_MISSING);
        }else if(scenario==72){
            /* Text editor: launch arguments (quoting rules), environment variables (runtime rules), pages, Steam restore. */
            nav_focus(&n,APP_GP_ARGUMENTS);a=press2(NAV_ACCEPT);
            assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_ARGUMENTS&&!strcmp(shell.text.draft,"-windowed")&&shell.text.limit==511);
            /* Pad shortcuts (docs/TEXT_INPUT.md): L2/R2 caret, L1 erase before it, R1 space, R3 one-shot Shift, triangle clear. */
            press2(NAV_L2);assert(shell.text.cursor==8);press2(NAV_L1);assert(!strcmp(shell.text.draft,"-windowd")&&shell.text.cursor==7);
            press2(NAV_R1);assert(!strcmp(shell.text.draft,"-window d"));press2(NAV_R2);press2(NAV_R2);press2(NAV_R2);assert(shell.text.cursor==9);
            press2(NAV_R3);assert(shell.text.shift);nav_focus(&n,10);press2(NAV_ACCEPT);assert(!strcmp(shell.text.draft,"-window dQ")&&!shell.text.shift);
            nav_focus(&n,11);press2(NAV_ACCEPT);assert(!strcmp(shell.text.draft,"-window dQw"));                 /* Shift was one-shot */
            press2(NAV_TRIANGLE);assert(!shell.text.draft[0]&&!shell.text.cursor&&n.view==NAV_TEXT);
            /* USB keyboard: characters at the caret, Home/End, Delete, Backspace */
            {KbdEvent k[4]={{KBD_CHAR,"a"},{KBD_CHAR,"ż"},{KBD_HOME,""},{KBD_CHAR,"-"}};app_shell_keys(&shell,k,4);tick2(0,1);
             assert(!strcmp(shell.text.draft,"-aż")&&shell.text.cursor==1&&!shell.key_count);
             k[0]=(KbdEvent){KBD_DELETE,""};k[1]=(KbdEvent){KBD_END,""};k[2]=(KbdEvent){KBD_BACKSPACE,""};app_shell_keys(&shell,k,3);tick2(0,1);
             assert(!strcmp(shell.text.draft,"-")&&shell.text.cursor==1);}
            nav_focus(&n,SEARCH_CLEAR);press2(NAV_ACCEPT);assert(!shell.text.draft[0]);
            nav_focus(&n,44);press2(NAV_ACCEPT);assert(!strcmp(shell.text.draft,"\""));             /* page abc key 44 = '"' */
            nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==APP_TEXT_ARGS_ERROR+3);
            assert(strstr(app_shell_text_error(&shell),"cudzysłów"));
            nav_focus(&n,10);press2(NAV_ACCEPT);assert(!shell.text.error);                          /* typing clears the error */
            nav_focus(&n,44);press2(NAV_ACCEPT);assert(!strcmp(shell.text.draft,"\"q\""));
            press2(NAV_L3);assert(shell.text.page==1);nav_focus(&n,10);press2(NAV_ACCEPT);assert(!strcmp(shell.text.draft,"\"q\"Q"));
            press2(NAV_L3);press2(NAV_L3);assert(shell.text.page==0);
            press2(NAV_SQUARE);assert(!strcmp(shell.text.draft,"-windowed")&&shell.text.cursor==9);  /* Przywróć ze Steam */
            a=press2(NAV_OPTIONS);                                                                   /* Options = Zapisz */
            assert(n.view==NAV_GAME_PROFILE&&a.text_field==UI_PTEXT_ARGUMENTS&&a.text_appid==501&&!strcmp(a.text,"-windowed"));
            /* environment variable 2 (slot 1) through Opcje runtime */
            nav_focus(&n,APP_GP_RUNTIME);press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME);tick2(0,1);
            p->env_count=1;strcpy(p->env[0],"DXVK_HUD=fps");
            nav_focus(&n,APP_RT_ENV+1);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_ENV+1&&shell.text.limit==143);
            text_editor_set(&shell.text,"WINEDEBUG=+all");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
            assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==PROSPERO_ENV_FAMILY&&strstr(app_shell_text_error(&shell),"PW_"));
            text_editor_set(&shell.text,"DXVK_HUD=full");a=press2(NAV_ACCEPT);assert(shell.text.error==PROSPERO_ENV_DUPLICATE);
            p->show_fps=1;text_editor_set(&shell.text,"GALLIUM_HUD=fps");a=press2(NAV_ACCEPT);assert(shell.text.error==PROSPERO_ENV_HUD);
            p->show_fps=0;text_editor_set(&shell.text,"PW_X=1");a=press2(NAV_ACCEPT);
            assert(n.view==NAV_RUNTIME&&a.text_field==UI_PTEXT_ENV+1&&!strcmp(a.text,"PW_X=1"));
            a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT);text_editor_set(&shell.text,"");       /* empty: removes the variable */
            nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME&&a.text_field==UI_PTEXT_ENV+1&&!a.text[0]);
            a=press2(NAV_ACCEPT);a=press2(NAV_BACK);assert(n.view==NAV_RUNTIME&&!a.text_field);   /* circle: cancelled */
            nav_focus(&n,APP_RT_ENV);a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_ENV_CLEAR,0));
            nav_focus(&n,APP_RT_ENV+3);a=press2(NAV_SQUARE);assert(!a.intent_count);               /* nothing to remove */
        }else{
            /* Opcje runtime rows */
            nav_focus(&n,APP_GP_RUNTIME);press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME);tick2(0,1);
            assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+3&&n.exit_choice==0);   /* + "Natywny D3DX", 1.4.5's two, last */
            assert(!strcmp(app_shell_runtime_row(&model,APP_RT_DESKTOP,v,sizeof(v)),"Rozdzielczość pulpitu")&&!strcmp(v,"Automatycznie (1920×1080)"));
            a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_DESKTOP,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_DESKTOP,UI_DESKTOP_CHOICES-1));
            p->desktop_width=2560;p->desktop_height=1440;app_shell_runtime_row(&model,APP_RT_DESKTOP,v,sizeof(v));assert(!strcmp(v,"2560×1440"));
            a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_DESKTOP,5));
            press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_SCALING,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_SCALING,2));
            press2(NAV_DOWN);a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_VIEW,1));
            press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS,1));
            press2(NAV_DOWN);app_shell_runtime_row(&model,APP_RT_CPU,v,sizeof(v));assert(!strcmp(v,"Nie dotyczy (gra 64-bitowa)"));
            a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_UNAVAILABLE);         /* 64-bit: disabled */
            p->arch=32;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CPU,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_CPU,2));
            press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_THREADS,1));
            press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_SHARED_INPUT,1));
            press2(NAV_DOWN);p->fast_clock=1;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FAST_CLOCK,0));
            /* "Log diagnostyczny Wine": Wyłączony -> Podstawowy -> Szczegółowy, square does nothing */
            press2(NAV_DOWN);assert(n.exit_choice==APP_RT_WINE_DEBUG);
            assert(!strcmp(app_shell_runtime_row(&model,APP_RT_WINE_DEBUG,v,sizeof(v)),"Log diagnostyczny Wine")&&!strcmp(v,"Wyłączony"));
            a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_WINE_DEBUG,GAME_WINE_DEBUG_BASIC));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_WINE_DEBUG,GAME_WINE_DEBUG_VERBOSE));
            p->wine_debug=GAME_WINE_DEBUG_VERBOSE;app_shell_runtime_row(&model,APP_RT_WINE_DEBUG,v,sizeof(v));assert(!strcmp(v,"Szczegółowy"));
            a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_WINE_DEBUG,GAME_WINE_DEBUG_OFF));a=press2(NAV_SQUARE);assert(!a.intent_count);
            p->wine_debug=GAME_WINE_DEBUG_BASIC;app_shell_runtime_row(&model,APP_RT_WINE_DEBUG,v,sizeof(v));assert(!strcmp(v,"Podstawowy"));
            app_shell_game_profile_row(&model,APP_GP_RUNTIME,v,sizeof(v));assert(strstr(v,", log Wine"));p->wine_debug=0;
            /* "Własne kanały Wine" (2026-10-30): a text row - cross opens the keyboard, square removes, left/right nothing */
            press2(NAV_DOWN);assert(n.exit_choice==APP_RT_WINE_CHANNELS);
            assert(!strcmp(app_shell_runtime_row(&model,APP_RT_WINE_CHANNELS,v,sizeof(v)),"Własne kanały Wine")&&!strcmp(v,"— (dodaj)"));
            a=press2(NAV_RIGHT);assert(!a.intent_count&&!a.text_field);a=press2(NAV_SQUARE);assert(!a.intent_count&&!a.text_field);
            a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_WINE_CHANNELS&&shell.text.limit==95&&!shell.text.draft[0]);
            text_editor_set(&shell.text,"+Reg");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
            assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==APP_TEXT_WINE_ERROR&&strstr(app_shell_text_error(&shell),"+reg,+seh"));
            text_editor_set(&shell.text,"+reg,+seh");a=press2(NAV_ACCEPT);
            assert(n.view==NAV_RUNTIME&&a.text_field==UI_PTEXT_WINE_CHANNELS&&a.text_appid==501&&!strcmp(a.text,"+reg,+seh"));
            strcpy(p->wine_channels,"+reg,+seh");app_shell_runtime_row(&model,APP_RT_WINE_CHANNELS,v,sizeof(v));assert(!strcmp(v,"+reg,+seh"));
            app_shell_runtime_row(&model,APP_RT_WINE_DEBUG,v,sizeof(v));assert(!strcmp(v,"Własne kanały"));
            app_shell_game_profile_row(&model,APP_GP_RUNTIME,v,sizeof(v));assert(strstr(v,", log Wine"));
            a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&!strcmp(shell.text.draft,"+reg,+seh"));press2(NAV_BACK);assert(n.view==NAV_RUNTIME);
            a=press2(NAV_SQUARE);assert(!a.intent_count&&a.text_field==UI_PTEXT_WINE_CHANNELS&&a.text_appid==501&&!a.text[0]);
            p->wine_channels[0]=0;
            press2(NAV_DOWN);assert(n.exit_choice==APP_RT_ENV);app_shell_runtime_row(&model,APP_RT_ENV,v,sizeof(v));assert(!strcmp(v,"— (dodaj)"));
            app_shell_runtime_row(&model,APP_RT_ENV+1,v,sizeof(v));assert(!strcmp(v,"—"));
            a=press2(NAV_RIGHT);assert(!a.intent_count);
            /* session loss closes the whole profile (edits saved) */
            net.auth_state=6;memset(net.auth_steam_id,0,sizeof(net.auth_steam_id));a=tick2(0,1);
            assert(n.view==NAV_ACCOUNTS&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_CLOSE);
        }
    }else if(scenario==75){
        /* Konto Epic Games (Epic A): Ustawienia row -> NAV_EPIC; QR login and cancel, the authorization-code fallback (keyboard,
         * checked before it leaves the shell, never a profile edit, open without a Steam session), busy rows, sync,
         * confirmed logout; an Epic game of a publisher's launcher is never installable. */
        init2();model.prefs.state=UI_PREFS_LOADED;n.selected=NAV_TILE_ACCOUNT;press2(NAV_ACCEPT);tick2(0,1);   /* 1.4.3: Konta only */
        int row=has_item(APP_ITEM_SET_EPIC);assert(row==1&&!shell.items[row].enabled);   /* no Epic account in this build */
        char value[64];app_shell_item_label(&shell,&model,(unsigned)row,value,sizeof(value));assert(!strcmp(value,"niedostępne"));
        nav_focus(&n,(unsigned)row);a=press2(NAV_ACCEPT);assert(n.view==NAV_ACCOUNTS&&a.notice==UI_NOTICE_UNAVAILABLE&&!a.intent_count);
        model.epic.feature=UI_FEATURE_READY;tick2(0,1);assert(shell.items[row].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,value,sizeof(value)),"Konto Epic Games")&&!strcmp(value,"Nie połączono"));
        a=press2(NAV_ACCEPT);assert(n.view==NAV_EPIC&&!a.intent_count&&!strcmp(nav_title(NAV_EPIC),"Konto Epic Games"));tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==2&&shell.items[0].item==APP_ITEM_EPIC_QR&&shell.items[1].item==APP_ITEM_EPIC_CODE);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_LOGIN&&n.view==NAV_EPIC);
        model.epic.state=UI_EPIC_WAITING;tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_EPIC_CANCEL&&shell.items[1].item==APP_ITEM_EPIC_CODE);
        app_shell_item_label(&shell,&model,0,value,sizeof(value));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_CANCEL);
        /* the fallback from a running QR attempt cancels it and shows the code page */
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_EPIC_CMD_CANCEL&&shell.epic_code_view&&n.exit_choice==0&&n.view==NAV_EPIC);
        model.epic.state=UI_EPIC_CANCELLED;tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_EPIC_CODE_ENTER&&shell.items[1].item==APP_ITEM_EPIC_QR);
        net.auth_state=0;tick2(0,1);   /* no Steam session: Ustawienia and the Epic keyboard stay usable */
        a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_EPIC_CODE&&!shell.text.draft[0]);
        tick2(0,1);assert(n.view==NAV_TEXT);
        text_editor_set(&shell.text,"not a code");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==APP_TEXT_CODE_ERROR&&strstr(app_shell_text_error(&shell),"32"));
        text_editor_set(&shell.text,"0123456789abcdef0123456789abcdeg");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&!a.text_field&&shell.text.error==APP_TEXT_CODE_ERROR);
        text_editor_set(&shell.text," 0123456789ABCDEF0123456789abcdef ");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_EPIC&&a.text_field==UI_PTEXT_EPIC_CODE&&!a.text_appid&&!strcmp(a.text," 0123456789ABCDEF0123456789abcdef "));
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);   /* not a profile edit */
        assert(!shell.text.draft[0]&&!shell.text_field);
        assert(app_shell_epic_code_valid("\"0123456789abcdef0123456789abcdef\"")&&!app_shell_epic_code_valid("0123")&&!app_shell_epic_code_valid(NULL));
        net.auth_state=3;tick2(0,1);
        /* a job of the account worker in progress disables the rows */
        model.epic.phase=UI_EPIC_PHASE_CODE;tick2(0,1);assert(!shell.items[0].enabled&&!shell.items[1].enabled);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_BUSY&&!a.intent_count);
        /* signed in: sync, logout only after the confirmation */
        model.epic.phase=UI_EPIC_PHASE_IDLE;model.epic.state=UI_EPIC_SIGNED_IN;model.epic.sync=UI_EPIC_SYNC_READY;
        snprintf(model.epic.display_name,sizeof(model.epic.display_name),"Gracz Epic");tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_EPIC_SYNC&&shell.items[0].enabled&&shell.items[1].item==APP_ITEM_EPIC_LOGOUT&&shell.items[1].enabled);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_SYNC);
        model.epic.sync=UI_EPIC_SYNC_LOADING;tick2(0,1);assert(!shell.items[0].enabled);model.epic.sync=UI_EPIC_SYNC_READY;tick2(0,1);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&!a.intent_count&&shell.confirm_kind==APP_CONFIRM_EPIC_LOGOUT&&n.exit_choice==0);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_EPIC&&!a.intent_count&&shell.confirm_kind==APP_CONFIRM_NONE);   /* "Nie" */
        a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_EPIC&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_LOGOUT);
        press2(NAV_BACK);assert(n.view==NAV_ACCOUNTS);tick2(0,1);
        assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,value,sizeof(value)),"Konto Epic Games")&&!strcmp(value,"Gracz Epic"));
        model.epic.phase=UI_EPIC_PHASE_LOGOUT;tick2(0,1);app_shell_item_label(&shell,&model,(unsigned)row,value,sizeof(value));
        assert(!strcmp(value,"Wylogowywanie…"));
        /* "Nieobsługiwane: wymaga launchera wydawcy": the install row stays, disabled, with the reason */
        init2();press2(NAV_ACCEPT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==500);
        int at=has_item(APP_ITEM_INSTALL);assert(at>=0&&shell.items[at].enabled);
        model.detail.unsupported=1;tick2(0,1);at=has_item(APP_ITEM_INSTALL);assert(at>=0&&!shell.items[at].enabled);
        app_shell_item_label(&shell,&model,(unsigned)at,value,sizeof(value));assert(!strcmp(value,"nieobsługiwane"));
        nav_focus(&n,(unsigned)at);a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.notice==UI_NOTICE_UNAVAILABLE&&!a.intent_count);
    }else if(scenario==74){
        /* Custom covers: Szczegóły gry -> Okładka… (picker strip), choice, restore, close; "Synchronizacja Steam Cloud" row. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==501);
        assert(has_item(APP_ITEM_COVER)>=0&&!shell.items[has_item(APP_ITEM_COVER)].enabled);      /* no picker service: "niedostępne" */
        model.cover_feature=UI_FEATURE_READY;tick2(0,1);focus_item(APP_ITEM_COVER);
        {char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_COVER),v,sizeof(v)),"Okładka…"));}
        a=press2(NAV_ACCEPT);assert(n.view==NAV_COVER&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_COVER_OPEN&&a.intents[0].appid==501);
        assert(app_shell_game(&shell,&n)==501&&app_shell_list_count(&shell,&n,&model)==0);  /* listing: nothing to pick yet */
        UiCoverPick *k=&model.cover_pick;k->appid=501;k->state=UI_PICK_READY;k->count=3;
        for(unsigned i=0;i<3;++i){k->items[i].kind=(uint8_t)(i==2?UI_PICK_KIND_SGDB:i);k->items[i].state=COVER_READY;}
        k->items[1].state=COVER_UNAVAILABLE;
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==4&&app_shell_cover_rows(&model)==4);   /* + "Przywróć okładkę Steam" */
        assert(!strcmp(app_shell_cover_kind_label(UI_PICK_KIND_STEAM_HEADER),"Nagłówek")&&!strcmp(app_shell_cover_kind_label(UI_PICK_KIND_SGDB),"SteamGridDB"));
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_COVER_SET&&a.intents[0].appid==501&&a.intents[0].value==0);
        a=press2(NAV_RIGHT);assert(n.exit_choice==1&&!a.intent_count);                         /* the strip: right steps too */
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_UNAVAILABLE);         /* no such asset */
        a=press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_COVER_SET&&a.intents[0].value==2);
        k->items[2].chosen=1;k->custom=1;a=press2(NAV_ACCEPT);assert(!a.intent_count);         /* already chosen */
        k->apply=UI_APPLY_RUNNING;a=press2(NAV_LEFT);a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_BUSY);
        k->apply=UI_APPLY_DONE;press2(NAV_RIGHT);press2(NAV_RIGHT);assert(n.exit_choice==3);
        a=press2(NAV_RIGHT);assert(n.exit_choice==3);                                          /* the last card */
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_COVER_SET&&a.intents[0].value==UI_COVER_RESTORE);
        k->custom=0;k->items[2].chosen=0;a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_UNAVAILABLE);   /* Steam's already */
        a=press2(NAV_BACK);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_COVER_CLOSE);
        /* the picker closes with the session too */
        focus_item(APP_ITEM_COVER);press2(NAV_ACCEPT);assert(n.view==NAV_COVER);
        net.auth_state=6;memset(net.auth_steam_id,0,sizeof(net.auth_steam_id));a=tick2(0,1);
        int closed=0;for(unsigned i=0;i<a.intent_count;++i)closed|=a.intents[i].kind==UI_INTENT_COVER_CLOSE;
        assert(n.view!=NAV_COVER&&closed);
        /* 2026-10-29: a game outside Steam with a SteamGridDB key - "Szukaj inną nazwą…" after "Przywróć okładkę" opens the
         * keyboard (the picker stays open behind it), the typed name goes to the bridge; no key or a Steam game: no such card. */
        init2();press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);model.cover_feature=UI_FEATURE_READY;tick2(0,1);
        focus_item(APP_ITEM_COVER);press2(NAV_ACCEPT);assert(n.view==NAV_COVER);
        {uint32_t epic=GAME_ID(PROVIDER_EPIC,7);shell.game_appid=epic;model.detail.game.appid=epic;snprintf(model.detail.game.name,sizeof(model.detail.game.name),"Gra Epic");
         memset(k,0,sizeof(*k));k->appid=epic;k->state=UI_PICK_READY;k->count=1;k->items[0].kind=UI_PICK_KIND_SGDB;k->items[0].state=COVER_READY;
         model.sgdb_key=UI_SGDB_KEY_NONE;tick2(0,1);assert(app_shell_cover_rows(&model)==2&&app_shell_cover_search_row(&model)<0);
         model.sgdb_key=UI_SGDB_KEY_SAVED;tick2(0,1);assert(app_shell_cover_rows(&model)==3&&app_shell_cover_search_row(&model)==2&&app_shell_list_count(&shell,&n,&model)==3);
         press2(NAV_RIGHT);press2(NAV_RIGHT);assert(n.exit_choice==2);
         a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_SGDB_QUERY&&!strcmp(shell.text.draft,"Gra Epic"));
         for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_COVER_CLOSE);
         text_editor_set(&shell.text,"   ");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text.error==APP_TEXT_EMPTY_ERROR&&!a.text_field);
         text_editor_set(&shell.text,"Gra Inna");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
         assert(n.view==NAV_COVER&&a.text_field==UI_PTEXT_SGDB_QUERY&&a.text_appid==epic&&!strcmp(a.text,"Gra Inna"));
         for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_COVER_CLOSE&&a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
         /* The last typed name comes back; circle on the keyboard returns to the open picker. */
         snprintf(k->query,sizeof(k->query),"Gra Inna");nav_focus(&n,2);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&!strcmp(shell.text.draft,"Gra Inna"));
         a=press2(NAV_BACK);assert(n.view==NAV_COVER);for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_COVER_CLOSE);
         k->appid=501;shell.game_appid=501;tick2(0,1);assert(app_shell_cover_search_row(&model)<0&&app_shell_cover_rows(&model)==2);}
        /* "Profil gry" -> Synchronizacja z chmurą (1.4.3): Domyślnie (Ustawienia's "Zapisy w chmurze") -> Włączona -> Wyłączona,
         * left back, square Domyślnie */
        init2();model.profile_feature=UI_FEATURE_READY;press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);
        focus_item(APP_ITEM_PROFILE);press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;tick2(0,1);
        char v[64];assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_CLOUD,v,sizeof(v)),"Synchronizacja z chmurą")&&!strcmp(v,"Domyślnie (Włączona)"));
        model.prefs.cloud_off=1;app_shell_game_profile_row(&model,APP_GP_CLOUD,v,sizeof(v));assert(!strcmp(v,"Domyślnie (Wyłączona)"));
        nav_focus(&n,APP_GP_CLOUD);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_ON));
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_OFF));
        p->cloud_on=1;app_shell_game_profile_row(&model,APP_GP_CLOUD,v,sizeof(v));assert(!strcmp(v,"Włączona"));   /* over the global off */
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_OFF));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_DEFAULT));
        p->cloud_on=0;p->cloud_off=1;app_shell_game_profile_row(&model,APP_GP_CLOUD,v,sizeof(v));assert(!strcmp(v,"Wyłączona"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_DEFAULT));a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_CLOUD,GAME_CLOUD_DEFAULT));
        p->cloud_off=0;model.prefs.cloud_off=0;
        /* "Emulacja Steam": Automatycznie -> Biblioteka steam_api -> Klient Steam, left back, square automatic */
        assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_STEAM,v,sizeof(v)),"Emulacja Steam")&&!strcmp(v,"Automatycznie (biblioteka steam_api)"));
        p->steam_detected=1;app_shell_game_profile_row(&model,APP_GP_STEAM,v,sizeof(v));assert(!strcmp(v,"Automatycznie (klient Steam)"));
        nav_focus(&n,APP_GP_STEAM);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_STEAM,GAME_STEAM_API));
        p->steam_mode=GAME_STEAM_API;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_STEAM,GAME_STEAM_CLIENT));
        p->steam_mode=GAME_STEAM_CLIENT;app_shell_game_profile_row(&model,APP_GP_STEAM,v,sizeof(v));assert(!strcmp(v,"Klient Steam (steamclient)"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_STEAM,GAME_STEAM_AUTO));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_STEAM,GAME_STEAM_API));
        a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_STEAM,GAME_STEAM_AUTO));
        /* 1.4.3: the profile is provider-neutral. Steam: every row, the Steam texts. Epic / GOG: no "Emulacja Steam", their own
         * source of the automatic arguments. Local: no cloud row (no cloud), "Emulacja Steam" only for a Steam copy (steam_api found
         * or a choice made). The focus (visible) always maps to the logical row it draws; no label of another provider. */
        {const uint32_t ids[4]={501,GAME_ID(PROVIDER_EPIC,7),GAME_ID(PROVIDER_GOG,8),GAME_ID(PROVIDER_LOCAL,9)};
         const char *none[4]={"Ze Steam (brak)","Tylko z Epic Games","Tylko z GOG","Brak"},*from[4]={"Ze Steam: -x","Z Epic Games: -x","Z GOG: -x","Wykryte: -x"};
         p->steam_mode=GAME_STEAM_AUTO;p->steam_detected=0;p->cloud_off=0;
         for(unsigned g=0;g<4;++g){
          p->appid=ids[g];p->steam_api=0;p->args_auto=1;p->arguments[0]=0;tick2(0,1);
          assert(app_shell_profile_provider(p)==g);
          unsigned rows=app_shell_game_profile_rows(&model),expect=g==PROVIDER_STEAM?10u:g==PROVIDER_LOCAL?8u:9u;
          assert(rows==expect&&app_shell_list_count(&shell,&n,&model)==rows);
          assert(app_shell_game_profile_shown(&model,APP_GP_STEAM)==(g==PROVIDER_STEAM)&&app_shell_game_profile_shown(&model,APP_GP_CLOUD)==(g!=PROVIDER_LOCAL));
          assert(app_shell_game_profile_logical(&model,rows)==APP_GP_ROWS);
          for(unsigned vis=0;vis<rows;++vis){unsigned r=app_shell_game_profile_logical(&model,vis);char val[160];
           assert(r<APP_GP_ROWS&&app_shell_game_profile_visible(&model,r)==vis);
           const char *label=app_shell_game_profile_row(&model,r,val,sizeof(val));assert(label[0]);   /* every label drawn */
           if(g!=PROVIDER_STEAM)assert(!strstr(label,"Steam")&&!strstr(val,"Steam"));}
          app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v));assert(!strcmp(v,none[g]));
          assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v)),"Parametry uruchomienia"));
          strcpy(p->arguments,"-x");app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v));assert(!strcmp(v,from[g]));
          p->args_auto=0;app_shell_game_profile_row(&model,APP_GP_ARGUMENTS,v,sizeof(v));assert(!strcmp(v,"-x"));   /* the player's own: as typed */
          /* The visible row after "Opcje runtime" is cloud (Steam / Epic / GOG) or "Język gry" (local): the action follows it. */
          nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_RUNTIME)+1u);a=press2(NAV_ACCEPT);
          #define GSET(f,v) (a.intent_count==1&&a.intents[0].kind==UI_INTENT_PROFILE_SET&&a.intents[0].appid==ids[g]&&a.intents[0].value==UI_PROFILE_VALUE(f,v))
          /* int143: the cloud row is ux143's Domyślnie -> Włączona -> Wyłączona cycle on the provider-neutral mapping */
          {static const unsigned char next_mode[3]={GAME_CLOUD_ON,GAME_CLOUD_DEFAULT,GAME_CLOUD_OFF};
           unsigned mode=p->cloud_off?GAME_CLOUD_OFF:p->cloud_on?GAME_CLOUD_ON:GAME_CLOUD_DEFAULT;
           if(g==PROVIDER_LOCAL)assert(n.view==NAV_PICK&&shell.pick_kind==APP_PICK_LANGUAGE);else assert(GSET(UI_PFIELD_CLOUD,next_mode[mode]));}
          if(n.view==NAV_PICK){press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE);}
          if(g!=PROVIDER_STEAM){nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_LANGUAGE));a=press2(NAV_SQUARE);assert(GSET(UI_PFIELD_LANGUAGE,0));}
          #undef GSET
         }
         p->steam_api=1;tick2(0,1);assert(app_shell_game_profile_rows(&model)==9u&&app_shell_game_profile_shown(&model,APP_GP_STEAM));   /* a local Steam copy */
         p->steam_api=0;p->steam_mode=GAME_STEAM_CLIENT;assert(app_shell_game_profile_shown(&model,APP_GP_STEAM));   /* a choice stays reachable */
         p->steam_mode=GAME_STEAM_AUTO;p->appid=GAME_ID(PROVIDER_EPIC,7);p->steam_api=1;assert(!app_shell_game_profile_shown(&model,APP_GP_STEAM));
         /* Review fix: holding right through "Emulacja Steam" -> Automatycznie on a local game without steam_api hides the row and
          * moves "Język gry" under the focus; the held repeats must not change the language (only a new press does). */
         {p->appid=GAME_ID(PROVIDER_LOCAL,9);p->steam_api=0;p->steam_mode=GAME_STEAM_CLIENT;tick2(0,1);
          unsigned vis=app_shell_game_profile_visible(&model,APP_GP_STEAM);assert(vis<APP_GP_ROWS);nav_focus(&n,vis);
          a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].value==UI_PROFILE_VALUE(UI_PFIELD_STEAM,GAME_STEAM_AUTO));
          p->steam_mode=GAME_STEAM_AUTO;   /* the bridge applied it: the row is gone, "Język gry" takes its place */
          assert(!app_shell_game_profile_shown(&model,APP_GP_STEAM)&&app_shell_game_profile_logical(&model,vis)==APP_GP_LANGUAGE);
          unsigned held=0;for(unsigned i=0;i<150;++i){a=tick2(NAV_RIGHT,1);held+=a.intent_count;assert(n.view==NAV_GAME_PROFILE&&n.exit_choice==vis);}
          assert(!held&&n.repeats>0);   /* repeats came, none acted */
          a=press2(NAV_RIGHT);assert(a.intent_count==1&&a.intents[0].value==UI_PROFILE_VALUE(UI_PFIELD_LANGUAGE,0));   /* a new press does */
          /* A held right on a row that stays keeps repeating (graphics). */
          nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_GRAPHICS));tick2(0,1);held=0;
          for(unsigned i=0;i<150;++i){a=tick2(NAV_RIGHT,1);held+=a.intent_count;}
          assert(held>1);tick2(0,1);}
         /* Review fix: square in the launch-arguments keyboard restores only where its hint shows (Steam, or arguments a check
          * stored); for Epic/GOG with nothing stored it leaves the draft alone. */
         for(unsigned g=PROVIDER_EPIC;g<=PROVIDER_GOG;++g){
          p->appid=ids[g];strcpy(p->arguments,"-mine");p->args_auto=0;p->detected_arguments[0]=0;tick2(0,1);
          assert(!app_shell_args_restorable(p));
          nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_ARGUMENTS));press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&!strcmp(shell.text.draft,"-mine"));
          press2(NAV_SQUARE);assert(n.view==NAV_TEXT&&!strcmp(shell.text.draft,"-mine"));
          strcpy(p->detected_arguments,"-d");assert(app_shell_args_restorable(p));press2(NAV_SQUARE);assert(!strcmp(shell.text.draft,"-d"));
          p->detected_arguments[0]=0;press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE);}
         p->arguments[0]=0;
         p->appid=501;p->arguments[0]=0;p->args_auto=1;tick2(0,1);}
    }else if(scenario==76){
        /* Item 15: only an Epic account - no Steam account at all. Start checks the saved Steam session (no screen), the library,
         * details, install, launch, search and settings work, nothing asks for Steam; "Odśwież bibliotekę" syncs Epic. */
        init2();memset(&net,0,sizeof(net));net.catalog=1;net.licenses_state=2;net.library_providers=1u<<PROVIDER_EPIC;net.licenses_count=8;
        model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;model.account=UI_ACCOUNT_SIGNED_OUT;
        model.launch_feature=model.profile_feature=UI_FEATURE_READY;
        /* Epic's games (a Steam game would ask to sign in to Steam first: scenario 81) */
        for(uint32_t i=0;i<40;++i)model.window[i].appid=GAME_ID(PROVIDER_EPIC,500+i);
        const uint32_t e501=GAME_ID(PROVIDER_EPIC,501);
        shell.startup_checked=0;a=tick2(0,1);assert(a.network_mode==11&&n.view==NAV_MENU);   /* Steam's saved session, if any */
        for(unsigned i=0;i<20;++i){a=tick2(0,1);assert(a.network_mode==-1&&n.view==NAV_MENU);}
        a=press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES&&a.network_mode==-1);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==e501&&has_item(APP_ITEM_PLAY)==0);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PLAY&&a.intents[0].appid==e501);
        press2(NAV_BACK);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&has_item(APP_ITEM_PAUSE)==0);
        press2(NAV_BACK);a=press2(NAV_TRIANGLE);assert(n.view==NAV_SEARCH);press2(NAV_BACK);assert(n.view==NAV_LICENSES);
        a=press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_SORT);a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_DESC);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);
        assert(a.network_mode==-1&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_SYNC&&!a.notice);
        assert(n.view==NAV_ACCOUNTS);press2(NAV_BACK);
        model.epic.sync=UI_EPIC_SYNC_LOADING;press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);
        assert(!a.intent_count&&a.notice==UI_NOTICE_BUSY&&n.view==NAV_ACCOUNTS);press2(NAV_BACK);model.epic.sync=UI_EPIC_SYNC_READY;
        for(unsigned i=0;i<20;++i){a=tick2(0,1);assert(a.network_mode==-1);}                  /* never a Steam library request */
        /* Steam states around it never close the Epic library (its QR expired, an error). */
        press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME);
        net.auth_state=6;tick2(0,1);assert(n.view==NAV_GAME);net.auth_state=9;tick2(0,1);assert(n.view==NAV_GAME);
        /* Epic signs out (its games leave): the game screens close, the library asks to choose an account. */
        model.epic.state=UI_EPIC_SIGNED_OUT;net.catalog=0;net.licenses_state=0;net.library_providers=0;tick2(0,1);
        assert(n.view==NAV_ACCOUNTS&&app_shell_game(&shell,&n)==0);
        /* Signed in again, first sync still running: the library opens (loading), not the account choice. */
        model.epic.state=UI_EPIC_SIGNED_IN;press2(NAV_BACK);n.selected=NAV_TILE_LIBRARY;a=press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES);
    }else if(scenario==77){
        /* Item 15: nobody signed in - the library and the Start tile open "Konta" (Steam or Epic Games), never Steam's QR. */
        init2();memset(&net,0,sizeof(net));model.library=UI_LIBRARY_SIGNED_OUT;model.account=UI_ACCOUNT_SIGNED_OUT;model.total=0;model.window_count=0;
        a=press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_ACCOUNTS&&a.network_mode==-1&&!strcmp(nav_title(NAV_ACCOUNTS),"Konta"));
        assert(app_shell_list_count(&shell,&n,&model)==2&&shell.items[0].item==APP_ITEM_ACCOUNT_STEAM&&shell.items[1].item==APP_ITEM_SET_EPIC);
        char value[64];
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"Konto Steam")&&!strcmp(value,"Nie połączono"));
        assert(!strcmp(app_shell_item_label(&shell,&model,1,value,sizeof(value)),"Konto Epic Games")&&!strcmp(value,"niedostępne"));
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(n.view==NAV_ACCOUNTS&&a.notice==UI_NOTICE_UNAVAILABLE);   /* no Epic in this build */
        model.epic.feature=UI_FEATURE_READY;tick2(0,1);assert(shell.items[1].enabled);
        app_shell_item_label(&shell,&model,1,value,sizeof(value));assert(!strcmp(value,"Nie połączono"));
        a=press2(NAV_ACCEPT);assert(n.view==NAV_EPIC&&!shell.epic_code_view);tick2(0,1);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_LOGIN);
        press2(NAV_BACK);assert(n.view==NAV_ACCOUNTS);press2(NAV_UP);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LOGIN&&a.network_mode==11);                                       /* Konto Steam: QR on request */
        press2(NAV_BACK);assert(n.view==NAV_ACCOUNTS);press2(NAV_BACK);assert(n.view==NAV_MENU);
        n.selected=NAV_TILE_ACCOUNT;a=press2(NAV_ACCEPT);assert(n.view==NAV_ACCOUNTS);press2(NAV_BACK);
        press2(NAV_OPTIONS);nav_focus(&n,NAV_MAIN_ACCOUNT);a=press2(NAV_ACCEPT);assert(n.view==NAV_ACCOUNTS);
        model.account=UI_ACCOUNT_READY;tick2(0,1);app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Połączono"));
        model.account=UI_ACCOUNT_RECONNECTING;app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Ponowne łączenie…"));
        /* B1: the Steam persona name (shown, never logged) replaces "Połączono" while signed in, like Epic's account name. */
        snprintf(model.steam_name,sizeof(model.steam_name),"Gracz Łódź");model.account=UI_ACCOUNT_READY;
        app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Gracz Łódź"));
        model.account=UI_ACCOUNT_RECONNECTING;app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Ponowne łączenie…"));
        model.account=UI_ACCOUNT_LOGOUT_PENDING;app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Wylogowywanie…"));
        model.steam_name[0]=0;model.account=UI_ACCOUNT_READY;app_shell_item_label(&shell,&model,0,value,sizeof(value));assert(!strcmp(value,"Połączono"));
    }else if(scenario==78){
        /* Item 15: both accounts. Refresh syncs both; Steam's sign-out keeps the Epic library open; a Steam sign-in next to
         * an Epic-only library loads Steam's part once. Items 6/1: offline Steam (7 with the saved owner) browses, searches,
         * sorts and launches; "Odśwież" then syncs Epic only (Steam's sync needs the network). */
        init2();net.library_providers|=1u<<PROVIDER_EPIC;model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;
        model.launch_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);
        assert(a.network_mode==14&&a.intent_count==1&&a.intents[0].value==UI_EPIC_CMD_SYNC&&n.view==NAV_ACCOUNTS);press2(NAV_BACK);
        press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME);
        net.auth_state=0;memset(net.auth_steam_id,0,sizeof(net.auth_steam_id));net.logout_state=LOGOUT_COMPLETE;net.steam_catalog=0;
        net.library_providers=1u<<PROVIDER_EPIC;tick2(0,1);assert(n.view==NAV_GAME);
        press2(NAV_BACK);assert(n.view==NAV_LICENSES);
        /* Steam signs in again next to the Epic library: its part is asked for once. */
        net.auth_state=3;net.logout_state=LOGOUT_NONE;strcpy(net.auth_steam_id,"76561198000000001");
        a=tick2(0,1);assert(a.network_mode==14&&a.initial_catalog);app_shell_network_result(&shell,&a,0);
        for(unsigned i=0;i<5;++i)assert(tick2(0,1).network_mode==-1);
        net.steam_catalog=1;net.library_providers|=1u<<PROVIDER_STEAM;tick2(0,1);
        /* Offline start: 7 with the owner (and 7 without it is not an account). */
        net.auth_state=7;model.epic.state=UI_EPIC_RECONNECTING;tick2(0,1);assert(n.view==NAV_LICENSES);
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_SEARCH);press2(NAV_BACK);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_SORT);a=press2(NAV_ACCEPT);assert(a.sort_mode==SORT_NAME_DESC);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_REFRESH);a=press2(NAV_ACCEPT);assert(a.network_mode==-1&&!a.intent_count&&a.notice==UI_NOTICE_OFFLINE);
        assert(n.view==NAV_ACCOUNTS);press2(NAV_BACK);
        press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&has_item(APP_ITEM_PLAY)==0);
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_PLAY);
        net.auth_steam_id[0]=0;model.epic.state=UI_EPIC_SIGNED_OUT;net.library_providers=1u<<PROVIDER_STEAM;tick2(0,1);
        assert(n.view==NAV_ACCOUNTS);
    }else if(scenario==79){
        /* Item 7: "Synchronizuj biblioteki przy starcie". On: once per start, Steam (signed in, its part from the disk) and Epic
         * (signed in, not synced yet); never repeated, never offline. Off (the default) or turned on later: nothing. */
        init2();model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;
        for(unsigned i=0;i<3;++i)assert(tick2(0,1).network_mode==-1);   /* preferences still loading: no decision yet */
        model.prefs.state=UI_PREFS_LOADED;model.prefs.sync_start=1;
        a=tick2(0,1);assert(a.network_mode==14&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_EPIC&&a.intents[0].value==UI_EPIC_CMD_SYNC);
        for(unsigned i=0;i<5;++i){a=tick2(0,1);assert(a.network_mode==-1&&!a.intent_count);}
        /* off: nothing, also after turning it on in this run (applies at the next start) */
        init2();model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;model.prefs.state=UI_PREFS_LOADED;
        for(unsigned i=0;i<3;++i){a=tick2(0,1);assert(a.network_mode==-1&&!a.intent_count);}
        model.prefs.sync_start=1;for(unsigned i=0;i<3;++i){a=tick2(0,1);assert(a.network_mode==-1&&!a.intent_count);}
        /* offline at start (Steam 7 with the saved owner, Epic reconnecting): each provider syncs once it is back online; an Epic
         * that synced at its sign-in is not synced again; a busy worker waits */
        init2();model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_RECONNECTING;model.prefs.state=UI_PREFS_LOADED;model.prefs.sync_start=1;
        net.auth_state=7;strcpy(net.auth_steam_id,"76561198000000001");
        for(unsigned i=0;i<3;++i){a=tick2(0,1);assert(a.network_mode==-1&&!a.intent_count);}
        net.auth_state=3;net.busy=1;a=tick2(0,1);assert(a.network_mode==-1);
        net.busy=0;a=tick2(0,1);assert(a.network_mode==14&&!a.intent_count);
        model.epic.state=UI_EPIC_SIGNED_IN;model.epic.phase=UI_EPIC_PHASE_RESTORE;a=tick2(0,1);assert(!a.intent_count);
        model.epic.phase=UI_EPIC_PHASE_IDLE;model.epic.sync=UI_EPIC_SYNC_READY;a=tick2(0,1);assert(!a.intent_count&&a.network_mode==-1);
        model.epic.sync=UI_EPIC_SYNC_NONE;for(unsigned i=0;i<3;++i){a=tick2(0,1);assert(!a.intent_count&&a.network_mode==-1);}
        /* no Steam library on the disk: the start-up load is the sync (not asked twice) */
        init2();net.steam_catalog=0;net.catalog=0;net.licenses_state=0;shell.catalog_requested=0;model.prefs.state=UI_PREFS_LOADED;model.prefs.sync_start=1;
        a=tick2(0,1);assert(a.network_mode==14&&a.initial_catalog);
        app_shell_network_result(&shell,&a,1);assert(!shell.catalog_requested&&!shell.start_sync_steam);
        net.licenses_retry_seconds=2;a=tick2(0,1);assert(a.network_mode==-1&&!shell.catalog_requested);
        net.licenses_retry_seconds=0;a=tick2(0,1);assert(a.network_mode==14&&a.initial_catalog);
        app_shell_network_result(&shell,&a,0);assert(shell.catalog_requested&&shell.start_sync_steam);
        net.catalog=1;net.licenses_state=2;net.steam_catalog=1;for(unsigned i=0;i<5;++i)assert(tick2(0,1).network_mode==-1);
    }else if(scenario==80){
        /* 2026-10-28, Ustawienia: "Pobierz wszystkie okładki" (cross again interrupts, progress value) and "Wyczyść cache…" (its
         * question; it stays open when the accounts go). */
        init2();model.covers_feature=model.cache_feature=UI_FEATURE_READY;model.prefs.state=UI_PREFS_LOADED;
        open_group(APP_GROUP_LIBRARY);   /* 1.4.3: Biblioteka i pobieranie */
        assert(has_item(APP_ITEM_SET_COVERS)==5&&has_item(APP_ITEM_SET_CACHE)==6&&shell.items[5].enabled&&shell.items[6].enabled);
        focus_item(APP_ITEM_SET_COVERS);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_COVERS_ALL&&a.intents[0].value==1);
        a=press2(NAV_RIGHT);assert(!a.intent_count);   /* an action: left/right change nothing */
        model.cover_bulk.state=UI_BULK_RUNNING;model.cover_bulk.total=10;model.cover_bulk.done=3;model.cover_bulk.failed=1;tick2(0,1);
        {char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,5,v,sizeof(v)),"Przerwij pobieranie okładek")&&!strcmp(v,"40% (4/10)"));}
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_COVERS_ALL&&a.intents[0].value==0);
        model.cover_bulk.state=UI_BULK_DONE;model.cover_bulk.done=9;tick2(0,1);
        {char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,5,v,sizeof(v)),"Pobierz wszystkie okładki")&&!strcmp(v,"Gotowe · nieudane: 1"));}
        focus_item(APP_ITEM_SET_CACHE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_CLEAR_CACHE&&!a.intent_count&&n.exit_choice==0);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);   /* "Nie" */
        press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM);
        net.auth_state=0;net.catalog=0;net.licenses_state=0;tick2(0,1);assert(n.view==NAV_CONFIRM);   /* not a game view */
        net.auth_state=3;net.catalog=1;net.licenses_state=2;
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_SETTINGS_GROUP&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_CACHE_CLEAR&&shell.confirm_kind==APP_CONFIRM_NONE);
        model.cache_clear=UI_CLEAR_RUNNING;tick2(0,1);
        {char v[64];(void)app_shell_item_label(&shell,&model,6,v,sizeof(v));assert(!shell.items[6].enabled&&!strcmp(v,"Czyszczenie…"));}
        a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_UNAVAILABLE&&n.view==NAV_SETTINGS_GROUP);
        /* Szczegóły gry: one tile row - "Usuń kafelek…" (with its question) while the game has a tile, else "Utwórz kafelek". */
        init2();model.tile_feature=model.launch_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==501);
        model.detail.tile=UI_TILE_CHECKING;tick2(0,1);
        assert(has_item(APP_ITEM_TILE)>=0&&has_item(APP_ITEM_TILE_REMOVE)<0);
        {char v[64];(void)app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_TILE),v,sizeof(v));assert(!strcmp(v,"sprawdzanie…"));}
        model.detail.tile=UI_TILE_READY;tick2(0,1);
        assert(has_item(APP_ITEM_TILE)<0&&has_item(APP_ITEM_TILE_REMOVE)>=0);
        {char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_TILE_REMOVE),v,sizeof(v)),"Usuń kafelek…")&&!strcmp(v,"zainstalowany"));}
        focus_item(APP_ITEM_TILE_REMOVE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_TILE_REMOVE&&app_shell_game(&shell,&n)==501&&!a.intent_count);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_TILE_REMOVE&&a.intents[0].appid==501);
        model.detail.tile=UI_TILE_REMOVED;tick2(0,1);
        focus_item(APP_ITEM_TILE);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_TILE);
        model.detail.tile=UI_TILE_LEFTOVER;tick2(0,1);assert(has_item(APP_ITEM_TILE_REMOVE)>=0);
        model.detail.tile_busy=1;tick2(0,1);assert(!shell.items[has_item(APP_ITEM_TILE_REMOVE)].enabled);
        assert(app_shell_tile_line(UI_TILE_REMOVED)[0]&&!app_shell_tile_text(UI_TILE_UNKNOWN)[0]&&!app_shell_tile_text(-1)[0]);
    }else if(scenario==81){
        /* 2026-10-28: an installed game of a signed-out platform: Play asks to sign in to it (its account screen), nothing starts;
         * the question stays when nobody is signed in (from the Start carousel). Its platform known again: Play starts it. */
        init2();model.launch_feature=UI_FEATURE_READY;model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;
        net.library_providers|=1u<<PROVIDER_EPIC;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==501);
        net.auth_state=0;net.logout_state=LOGOUT_COMPLETE;net.steam_catalog=0;net.library_providers=1u<<PROVIDER_EPIC;tick2(0,1);
        assert(n.view==NAV_GAME&&app_shell_sign_in_needed(&net,&model,501)==PROVIDER_STEAM);
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_SIGN_IN&&shell.confirm_appid==501&&!a.intent_count);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&!a.intent_count);   /* "Nie" */
        focus_item(APP_ITEM_PLAY);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LOGIN&&!a.intent_count);   /* "Zaloguj się": Konto Steam */
        /* an Epic game while Epic is signed out (Steam signed in): Konto Epic Games */
        init2();model.launch_feature=UI_FEATURE_READY;model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_OUT;
        uint32_t epic_game=GAME_ID(PROVIDER_EPIC,5);model_game(&model.carousel[0],epic_game,UI_INSTALL_INSTALLED,0);
        n.selected=NAV_CAROUSEL_FOCUS;n.carousel_focus=0;a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==epic_game);
        focus_item(APP_ITEM_PLAY);press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_SIGN_IN);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(n.view==NAV_EPIC&&!shell.epic_code_view&&!a.intent_count);
        press2(NAV_BACK);model.epic.phase=UI_EPIC_PHASE_RESTORE;tick2(0,1);   /* its saved session is being restored: it starts */
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PLAY&&a.intents[0].appid==epic_game);
        /* nobody signed in: the Start carousel's installed game asks to sign in */
        init2();model.epic.feature=UI_FEATURE_READY;net.auth_state=0;net.catalog=0;net.licenses_state=0;model.library=UI_LIBRARY_SIGNED_OUT;
        tick2(0,1);n.selected=NAV_CAROUSEL_FOCUS+1;n.carousel_focus=1;a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_SIGN_IN&&shell.confirm_appid==901&&app_shell_game(&shell,&n)==901);
        for(unsigned i=0;i<3;++i)tick2(0,1);assert(n.view==NAV_CONFIRM);   /* not closed as a game view */
        press2(NAV_RIGHT);press2(NAV_ACCEPT);assert(n.view==NAV_LOGIN);
    }else if(scenario==82){
        /* 2026-10-28: "Język gry" in "Profil gry" - the value (Automatycznie: what a launch uses; a choice the game lacks: what is used),
         * its picker (Automatycznie + the game's languages), left/right step, square back to automatic. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;
        strcpy(model.language_names[1],"polski");strcpy(model.language_names[2],"angielski");strcpy(model.language_names[4],"francuski");
        p->language_state=UI_GAME_LANG_READY;p->language_count=2;p->language_choices[0]=2;p->language_choices[1]=4;
        p->language_wanted=1;p->language_effective=2;p->language_reason=2;
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==app_shell_game_profile_rows(&model)&&APP_GP_PRESETS==11&&app_shell_game_profile_rows(&model)==10);
        char v[128];
        assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_LANGUAGE,v,sizeof(v)),"Język gry")&&!strcmp(v,"Automatycznie (angielski)"));
        nav_focus(&n,APP_GP_LANGUAGE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_PICK&&shell.pick_kind==APP_PICK_LANGUAGE&&app_shell_list_count(&shell,&n,&model)==3&&n.exit_choice==0);
        press2(NAV_DOWN);press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE&&PSET(UI_PFIELD_LANGUAGE,4));
        p->language=4;p->language_effective=4;p->language_wanted=4;tick2(0,1);
        app_shell_game_profile_row(&model,APP_GP_LANGUAGE,v,sizeof(v));assert(!strcmp(v,"francuski"));
        assert(app_shell_pick_current(&model,APP_PICK_LANGUAGE)==2);
        nav_focus(&n,APP_GP_LANGUAGE);a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_LANGUAGE,0));   /* past the last: Automatycznie */
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_LANGUAGE,2));
        a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_LANGUAGE,0));
        p->language=1;p->language_effective=2;p->language_wanted=1;   /* a choice the game lacks (kept on the list by the bridge) */
        app_shell_game_profile_row(&model,APP_GP_LANGUAGE,v,sizeof(v));assert(!strcmp(v,"angielski (wybrano: polski)"));
        p->language=0;p->language_effective=0;p->language_state=UI_GAME_LANG_LOADING;
        app_shell_game_profile_row(&model,APP_GP_LANGUAGE,v,sizeof(v));assert(!strcmp(v,"Automatycznie (sprawdzanie…)"));
        assert(!app_shell_game_profile_shown(&model,APP_GP_WINDOWS_LANGUAGE));
        model.runtime_caps_known=1;model.runtime_caps=UI_RUNTIME_CAP_GAME_LOCALE;tick2(0,1);
        strcpy(model.language_names[23],"japoński");
        nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_WINDOWS_LANGUAGE));
        assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_WINDOWS_LANGUAGE,v,sizeof(v)),"Język systemu Windows")&&!strcmp(v,"Jak język gry"));
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_WINDOWS_LANGUAGE,GAME_WINDOWS_LANGUAGES-1));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_WINDOWS_LANGUAGE,1));
        p->windows_language=8;tick2(0,1);app_shell_game_profile_row(&model,APP_GP_WINDOWS_LANGUAGE,v,sizeof(v));assert(!strcmp(v,"japoński"));
        press2(NAV_ACCEPT);assert(n.view==NAV_PICK&&shell.pick_kind==APP_PICK_WINDOWS_LANGUAGE&&n.exit_choice==8);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE&&PSET(UI_PFIELD_WINDOWS_LANGUAGE,9));
        a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_WINDOWS_LANGUAGE,0));
    }else if(scenario==83){
        /* Runtime .5 (docs/GAME_PAD.md section 8): "Sterowanie" rows after "Siła wibracji" only with ds_extras / input_switch
         * (the in-game switch is always on since 2026-10-30: only its keys row); bindings follow them; "Nakładka wydajności" cycles three values. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;p->preset=1;p->mouse_speed=1200;p->bindings[0]=0x20;p->rumble=100;
        tick2(0,1);nav_focus(&n,APP_GP_CONTROLS);press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE);tick2(0,1);
        char v[64];
        /* no capability known, or a .4 runtime: the old rows exactly */
        assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS&&app_shell_profile_rows(&model)==APP_PROFILE_ROWS);
        for(unsigned i=0;i<APP_PROFILE_ROWS;++i)assert(app_shell_profile_logical(&model,i)==i);
        assert(app_shell_profile_logical(&model,APP_PROFILE_ROWS)==APP_PROFILE_ALL_ROWS);
        model.runtime_caps_known=1;model.runtime_caps=UI_RUNTIME_CAP_DEADZONE|UI_RUNTIME_CAP_DUALSENSE;assert(app_shell_profile_rows(&model)==APP_PROFILE_ROWS);
        /* ds_extras: three rows after rumble */
        model.runtime_caps|=UI_RUNTIME_CAP_DS_EXTRAS;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS+3);
        assert(app_shell_profile_logical(&model,APP_PROFILE_RUMBLE)==APP_PROFILE_RUMBLE&&app_shell_profile_logical(&model,7)==APP_PROFILE_TRIGGER_RUMBLE&&
               app_shell_profile_logical(&model,9)==APP_PROFILE_LIGHT_BAR&&app_shell_profile_logical(&model,10)==APP_PROFILE_FIXED&&
               app_shell_profile_logical(&model,APP_PROFILE_ROWS+2)==APP_PROFILE_ROWS-1&&app_shell_profile_logical(&model,APP_PROFILE_ROWS+3)==APP_PROFILE_ALL_ROWS);
        nav_focus(&n,7);a=press2(NAV_ACCEPT);assert(!a.intent_count);a=press2(NAV_LEFT);assert(!a.intent_count);
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_TRIGGER_RUMBLE,10));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_TRIGGER_RUMBLE,v,sizeof(v)),"Triggery: wibracja")&&!strcmp(v,"Wyłączone"));
        p->trigger_rumble=100;a=press2(NAV_RIGHT);assert(!a.intent_count);a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_TRIGGER_RUMBLE,90));
        app_shell_profile_row(&model,APP_PROFILE_TRIGGER_RUMBLE,v,sizeof(v));assert(!strcmp(v,"100%"));
        press2(NAV_DOWN);p->trigger_resistance=5;a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_TRIGGER_RESISTANCE,0));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_TRIGGER_RESISTANCE,v,sizeof(v)),"Triggery: opór")&&!strcmp(v,"5%"));
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_LIGHT_BAR,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_LIGHT_BAR,GAME_LIGHT_COUNT-1));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_LIGHT_BAR,v,sizeof(v)),"Light bar")&&!strcmp(v,"Jak konsola"));
        p->light_bar=GAME_LIGHT_ORANGE;app_shell_profile_row(&model,APP_PROFILE_LIGHT_BAR,v,sizeof(v));assert(!strcmp(v,"Pomarańczowy"));
        press2(NAV_DOWN);assert(n.exit_choice==10);a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&shell.bind_slot==0);press2(NAV_BACK);
        a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_BIND,0));
        nav_focus(&n,9);a=press2(NAV_SQUARE);assert(!a.intent_count);   /* square clears bindings only */
        /* input_switch: no "Przełączanie w grze" row (always on), its keys row whatever the profile's former byte */
        model.runtime_caps|=UI_RUNTIME_CAP_INPUT_SWITCH;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS+4&&app_shell_profile_logical(&model,10)==APP_PROFILE_SWITCH_PRESET);
        p->input_switch=1;tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS+4);p->input_switch=0;tick2(0,1);
        nav_focus(&n,10);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_SWITCH_PRESET,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_SWITCH_PRESET,2));
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_SWITCH_PRESET,v,sizeof(v)),"Klawisze przełączania")&&!strcmp(v,"Z profilu"));
        p->switch_preset=2;app_shell_profile_row(&model,APP_PROFILE_SWITCH_PRESET,v,sizeof(v));assert(!strcmp(v,"WASD + mysz"));
        press2(NAV_DOWN);assert(app_shell_profile_logical(&model,n.exit_choice)==APP_PROFILE_FIXED);
        /* all four runtime .5 rows (36 visible): the last binding stays reachable, editable and clearable (NAV_LIST_LIMIT) */
        {const unsigned all5=APP_PROFILE_ROWS+4;   /* the runtime .5 rows (APP_PROFILE_ALL_ROWS adds the runtime .19 "Gracze") */
        assert(app_shell_list_count(&shell,&n,&model)==all5&&n.list_count==all5);
        nav_focus(&n,0);press2(NAV_UP);assert(n.exit_choice==all5-1&&app_shell_profile_logical(&model,n.exit_choice)==APP_PROFILE_ROWS-1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&shell.bind_slot==UI_BIND_COUNT-1);press2(NAV_BACK);assert(n.exit_choice==all5-1);}
        p->bindings[UI_BIND_COUNT-1]=0x26;a=press2(NAV_SQUARE);assert(PSET(UI_PFIELD_BIND+UI_BIND_COUNT-1,GAME_BIND_NONE));
        press2(NAV_DOWN);assert(n.exit_choice==0);
        /* input_switch alone */
        model.runtime_caps&=~UI_RUNTIME_CAP_DS_EXTRAS;assert(app_shell_profile_rows(&model)==APP_PROFILE_ROWS+1&&app_shell_profile_logical(&model,7)==APP_PROFILE_SWITCH_PRESET);
        assert(app_shell_profile_row(NULL,APP_PROFILE_ALL_ROWS,NULL,0)[0]==0&&!strcmp(app_shell_profile_row(NULL,APP_PROFILE_SWITCH_PRESET,NULL,0),"Klawisze przełączania"));
        /* "Nakładka wydajności": Wyłączona -> FPS -> Rozszerzona -> Wyłączona, left backwards */
        press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE);nav_focus(&n,APP_GP_RUNTIME);press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME);tick2(0,1);
        nav_focus(&n,APP_RT_FPS);
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_FPS,v,sizeof(v)),"Nakładka wydajności")&&!strcmp(v,"Wyłączona"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_FPS,2));
        p->show_fps=2;app_shell_runtime_row(&model,APP_RT_FPS,v,sizeof(v));assert(!strcmp(v,"Rozszerzona"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_FPS,0));
        p->show_fps=1;app_shell_runtime_row(&model,APP_RT_FPS,v,sizeof(v));assert(!strcmp(v,"FPS"));
    }else if(scenario==84){
        /* 2026-10-29, local games stage 2 (docs/LOCAL_GAMES.md section 11): "Zarządzaj…" of a local game (data, then its files on
         * the player's action only), the drive chooser of a move, the delete question, the search keyboard and its results,
         * "Zmień nazwę…", and triangle for the whole description (docs/GAME_DESCRIPTIONS.md). */
        init2();model.launch_feature=UI_FEATURE_READY;model.meta_feature=UI_FEATURE_READY;model.local.feature=UI_FEATURE_READY;
        uint32_t local=GAME_ID(PROVIDER_LOCAL,7);model_game(&model.carousel[0],local,UI_INSTALL_INSTALLED,0);
        n.selected=NAV_CAROUSEL_FOCUS;n.carousel_focus=0;press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==local);
        model.detail.local_root=1;model.detail.target_id=STORAGE_ID_USB(0);model.detail.size_on_disk=1000;model.targets[0].free_bytes=1ull<<40;tick2(0,1);
        assert(has_item(APP_ITEM_PLAY)>=0&&has_item(APP_ITEM_MANAGE)>=0&&has_item(APP_ITEM_CLOUD)<0);
        /* Tabs (2026-10-30): R1/L1 "Informacje" | "Opis" (also while the text loads); in "Opis" up/down scroll (the menu row is
         * kept for the return), L2/R2 a page, cross asks again after a failure only; leaving the details closes the tab. */
        press2(NAV_DOWN);press2(NAV_DOWN);unsigned row=n.exit_choice;assert(row==2);
        a=press2(NAV_R1);assert(shell.desc_open&&n.exit_choice==1&&!a.intent_count&&!a.notice&&a.sound==APP_SOUND_TAB);
        assert(app_shell_list_count(&shell,&n,&model)==APP_DESC_ROWS);
        int moves=shell.desc_moves;press2(NAV_DOWN);press2(NAV_DOWN);assert(shell.desc_moves==moves+2*APP_DESC_STEP&&n.exit_choice==1);
        press2(NAV_UP);assert(shell.desc_moves==moves+APP_DESC_STEP&&n.exit_choice==1);
        press2(NAV_R2);assert(shell.desc_moves==moves+APP_DESC_STEP+APP_DESC_PAGE);press2(NAV_L2);press2(NAV_L2);
        assert(shell.desc_moves==moves+APP_DESC_STEP-APP_DESC_PAGE);   /* the screen clamps at the top */
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&!a.intent_count&&shell.desc_open);   /* no menu item behind the tab */
        model.detail.game.appid=local;model.detail.full_state=UI_DESC_ERROR;a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_DESC_RETRY&&a.intents[0].appid==local);model.detail.full_state=UI_DESC_NONE;
        uint32_t epoch=shell.desc_epoch;a=press2(NAV_L1);assert(!shell.desc_open&&n.exit_choice==row&&a.sound==APP_SOUND_TAB);
        press2(NAV_R1);assert(shell.desc_open&&shell.desc_epoch==epoch+1&&!shell.desc_moves);   /* opened again: from its top */
        a=press2(NAV_SQUARE);assert(n.view==NAV_CONTEXT&&!shell.desc_open&&a.sound==APP_SOUND_NONE);   /* leaving closes it: no tab sound */
        a=press2(NAV_TRIANGLE);assert(!a.intent_count);   /* triangle no longer opens a description panel */
        assert(shell.menu_kind==APP_MENU_MANAGE&&shell.item_count==6&&has_item(APP_ITEM_META_SEARCH)==0&&has_item(APP_ITEM_META_RENAME)==1&&
               has_item(APP_ITEM_META_UNMATCH)==2&&has_item(APP_ITEM_LOCAL_COPY)==3&&has_item(APP_ITEM_LOCAL_MOVE)==4&&has_item(APP_ITEM_LOCAL_DELETE)==5);
        assert(!shell.items[2].enabled&&shell.items[3].enabled&&shell.items[4].enabled&&shell.items[5].enabled);   /* nothing matched yet */
        char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Wyszukaj dane gry…")&&!strcmp(app_shell_item_label(&shell,&model,5,v,sizeof(v)),"Usuń grę…"));
        model.detail.local_steam_appid=70;tick2(0,1);assert(shell.items[2].enabled);
        /* "Kopiuj na konsolę": queued to the console at once */
        focus_item(APP_ITEM_LOCAL_COPY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LOCAL_COPY&&a.intents[0].appid==local&&a.intents[0].value==STORAGE_ID_INTERNAL);
        /* "Przenieś…": the drive chooser (starts on a drive the game is not on) */
        press2(NAV_SQUARE);focus_item(APP_ITEM_LOCAL_MOVE);press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&shell.install_local&&n.exit_choice==0);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LOCAL_MOVE&&a.intents[0].value==STORAGE_ID_INTERNAL);
        /* "Usuń grę…": the question first; "Nie" keeps the game */
        press2(NAV_SQUARE);focus_item(APP_ITEM_LOCAL_DELETE);press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_LOCAL_DELETE);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&!a.intent_count);
        press2(NAV_SQUARE);focus_item(APP_ITEM_LOCAL_DELETE);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LOCAL_DELETE&&a.intents[0].appid==local);
        /* "Wyszukaj dane gry…": the keyboard with the game's name; an empty query stays with the reason; then the results */
        press2(NAV_SQUARE);focus_item(APP_ITEM_META_SEARCH);press2(NAV_ACCEPT);
        char want[64];snprintf(want,sizeof(want),"Gra %u",local);
        assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_LOCAL_QUERY&&!strcmp(shell.text.draft,want));
        char saved[sizeof(shell.text.draft)];memcpy(saved,shell.text.draft,sizeof(saved));
        shell.text.draft[0]=0;nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&shell.text.error==APP_TEXT_EMPTY_ERROR&&!a.text_field&&*app_shell_text_error(&shell));
        memcpy(shell.text.draft,saved,sizeof(saved));shell.text.error=0;
        nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_META&&a.text_field==UI_PTEXT_LOCAL_QUERY&&a.text_appid==local&&!strcmp(a.text,want));
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);   /* not a profile field */
        assert(app_shell_list_count(&shell,&n,&model)==0);
        model.meta.appid=local;model.meta.state=UI_META_READY;model.meta.count=2;snprintf(model.meta.query,sizeof(model.meta.query),"%s",want);tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==2&&app_shell_game(&shell,&n)==local);
        a=press2(NAV_TRIANGLE);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_LOCAL_QUERY&&!a.intent_count);   /* search again */
        press2(NAV_BACK);assert(n.view==NAV_META);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==2&&a.intents[0].kind==UI_INTENT_META_PICK&&a.intents[0].value==1&&a.intents[1].kind==UI_INTENT_META_CLOSE);
        /* "Zmień nazwę…" */
        press2(NAV_SQUARE);focus_item(APP_ITEM_META_RENAME);press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_LOCAL_NAME);
        nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.text_field==UI_PTEXT_LOCAL_NAME&&a.text_appid==local);
        /* a job of the game running: "Anuluj operację" instead of Graj */
        model.download_count=1;model.downloads[0].appid=local;model.downloads[0].state=UI_INSTALL_DOWNLOADING;model.downloads[0].op=6;tick2(0,1);
        assert(has_item(APP_ITEM_PLAY)<0&&has_item(APP_ITEM_CANCEL)==0&&!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Anuluj operację"));
    }else if(scenario==85){
        /* GOG (docs/GOG.md): the only account of the console - Konta lists Konto GOG, NAV_GOG drives the LAN page login, the
         * typed-code fallback (validated before it leaves the keyboard), sync and the confirmed logout; GOG games show
         * "Zainstaluj…" without the "wkrótce" of the switch since part B (UI_GOG_INSTALL_READY 1). */
        const char *code="Kq3_x9Z-x9Z-x9Z-x9Z-";
        assert(app_shell_gog_code_valid(code)&&app_shell_gog_code_valid(" \"https://embed.gog.com/on_login_success?origin=client&code=Kq3_x9Z-x9Z-x9Z-x9Z-&x=1\" "));
        assert(app_shell_gog_code_valid("https://www.gog.com/on_login_success?code=Kq3%5Fx9Z-x9Z-x9Z-x9Z-#top"));
        assert(!app_shell_gog_code_valid("short")&&!app_shell_gog_code_valid("https://evil.example/on_login_success?code=Kq3_x9Z-x9Z-x9Z-x9Z-"));
        assert(!app_shell_gog_code_valid("https://embed.gog.com/on_login_success?xcode=Kq3_x9Z-x9Z-x9Z-x9Z-")&&!app_shell_gog_code_valid("Kq3_x9Z-x9Z-x9Z-x9Z!"));
        assert(!app_shell_gog_code_valid("https://embed.gog.com/on_login_success?code=Kq3%ZZx9Z-x9Z-x9Z-x9Z-")&&!app_shell_gog_code_valid(NULL));
        init2();memset(&net,0,sizeof(net));model.library=UI_LIBRARY_SIGNED_OUT;model.account=UI_ACCOUNT_SIGNED_OUT;model.total=0;model.window_count=0;
        model.gog.feature=UI_FEATURE_READY;
        a=press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_ACCOUNTS);
        assert(app_shell_list_count(&shell,&n,&model)==3&&shell.items[2].item==APP_ITEM_SET_GOG&&shell.items[2].enabled);
        char value[64];
        assert(!strcmp(app_shell_item_label(&shell,&model,2,value,sizeof(value)),"Konto GOG")&&!strcmp(value,"Nie połączono"));
        nav_focus(&n,2);a=press2(NAV_ACCEPT);assert(n.view==NAV_GOG&&!strcmp(nav_title(NAV_GOG),"Konto GOG"));tick2(0,1);
        assert(shell.item_count==2&&shell.items[0].item==APP_ITEM_GOG_LAN&&shell.items[1].item==APP_ITEM_GOG_CODE);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,value,sizeof(value)),"Zaloguj przez telefon"));
        a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_GOG&&a.intents[0].value==UI_GOG_CMD_LOGIN);
        model.gog.state=UI_EPIC_WAITING;tick2(0,1);assert(shell.items[0].item==APP_ITEM_GOG_CANCEL&&shell.items[1].item==APP_ITEM_GOG_CODE);
        app_shell_item_label(&shell,&model,0,value,0);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_GOG&&a.intents[0].value==UI_GOG_CMD_CANCEL&&shell.gog_code_view);
        model.gog.state=UI_EPIC_CANCELLED;tick2(0,1);assert(shell.items[0].item==APP_ITEM_GOG_CODE_ENTER&&shell.items[1].item==APP_ITEM_GOG_LAN);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_GOG_CODE&&shell.text.limit==TEXT_EDITOR_BYTES);
        snprintf(shell.text.draft,sizeof(shell.text.draft),"%s","nie-kod");nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&shell.text.error==APP_TEXT_GOG_ERROR&&!strcmp(shell.text.draft,"nie-kod")&&a.text_field==0);   /* kept with the reason */
        assert(strstr(app_shell_text_error(&shell),"logowania GOG"));
        snprintf(shell.text.draft,sizeof(shell.text.draft),"%s",code);nav_focus(&n,SEARCH_APPLY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GOG&&a.text_field==UI_PTEXT_GOG_CODE&&!strcmp(a.text,code));
        /* signed in: sync and logout (confirmed) */
        model.gog.state=UI_EPIC_SIGNED_IN;snprintf(model.gog.display_name,sizeof(model.gog.display_name),"Gracz GOG");tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_GOG_SYNC&&shell.items[1].item==APP_ITEM_GOG_LOGOUT);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_GOG&&a.intents[0].value==UI_GOG_CMD_SYNC);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_GOG_LOGOUT);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(a.intents[0].kind==UI_INTENT_GOG&&a.intents[0].value==UI_GOG_CMD_LOGOUT&&n.view==NAV_GOG);
        press2(NAV_BACK);assert(n.view==NAV_ACCOUNTS);tick2(0,1);
        app_shell_item_label(&shell,&model,2,value,sizeof(value));assert(!strcmp(value,"Gracz GOG"));
        /* the GOG library alone: a GOG game opens with "Zainstaluj…" (part B installs it; no "wkrótce") */
        uint32_t gid=GAME_ID(PROVIDER_GOG,1);net.catalog=1;net.licenses_state=2;net.library_providers=1u<<PROVIDER_GOG;
        model.library=UI_LIBRARY_READY;model.total=1;model.window_count=1;model_game(&model.window[0],gid,UI_INSTALL_NONE,0);
        shell.game_appid=gid;nav_open(&n,NAV_GAME);tick2(0,1);
        int at=has_item(APP_ITEM_INSTALL);assert(at>=0&&UI_GOG_INSTALL_READY);
        value[0]=0;app_shell_item_label(&shell,&model,(unsigned)at,value,sizeof(value));assert(strcmp(value,"wkrótce"));
        assert(app_shell_sign_in_needed(&net,&model,gid)==-1);
        model.gog.state=UI_EPIC_SIGNED_OUT;assert(app_shell_sign_in_needed(&net,&model,gid)==-1);   /* DRM-free: Graj without the account (G9) */
        /* Options over the game's details (PS5 2026-10-29): the details stay loaded, not "Wczytywanie…" under the menu */
        nav_open(&n,NAV_MAIN_MENU);assert(app_shell_game(&shell,&n)==gid);nav_back(&n);assert(app_shell_game(&shell,&n)==gid);
    }else if(scenario==86){
        /* docs/GAME_DATA_CLEANUP.md: "Odinstaluj…" / "Usuń grę…" with three buttons ("Nie", "Usuń grę", "Usuń grę i dane": the last
         * carries UI_REMOVE_PURGE); Ustawienia "Wyczyść dane odinstalowanych gier…": the scan starts with its dialog, "Wyczyść"
         * acts only on a finished scan that found something, the row shows the progress and the freed size. */
        init2();press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);
        focus_item(APP_ITEM_UNINSTALL);press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UNINSTALL&&app_shell_list_count(&shell,&n,&model)==3&&n.exit_choice==0);
        press2(NAV_RIGHT);press2(NAV_RIGHT);assert(n.exit_choice==2);press2(NAV_RIGHT);assert(n.exit_choice==2);   /* no wrap */
        press2(NAV_LEFT);assert(n.exit_choice==1);press2(NAV_DOWN);assert(n.exit_choice==2);
        a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_UNINSTALL&&a.intents[0].appid==501&&a.intents[0].value==UI_REMOVE_PURGE);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_UNINSTALL);press2(NAV_ACCEPT);press2(NAV_RIGHT);
        a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UNINSTALL&&a.intents[0].value==0);   /* "Usuń grę": data kept */
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_UNINSTALL);press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_RIGHT);
        a=press2(NAV_BACK);assert(!a.intent_count&&n.view!=NAV_CONFIRM);
        /* the local game's "Usuń grę…" */
        init2();model.launch_feature=model.meta_feature=model.local.feature=UI_FEATURE_READY;
        uint32_t local=GAME_ID(PROVIDER_LOCAL,7);model_game(&model.carousel[0],local,UI_INSTALL_INSTALLED,0);
        n.selected=NAV_CAROUSEL_FOCUS;n.carousel_focus=0;press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==local);
        press2(NAV_SQUARE);focus_item(APP_ITEM_LOCAL_DELETE);press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_LOCAL_DELETE&&app_shell_list_count(&shell,&n,&model)==3);
        press2(NAV_RIGHT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_LOCAL_DELETE&&a.intents[0].appid==local&&a.intents[0].value==UI_REMOVE_PURGE);
        /* two-button questions stay two-button */
        assert(app_shell_confirm_choices(APP_CONFIRM_CLEAR_CACHE)==2&&app_shell_confirm_choices(APP_CONFIRM_DATA_CLEAN)==2&&app_shell_confirm_choices(APP_CONFIRM_CANCEL)==2);
        /* Ustawienia: no row without the glue's ops */
        init2();model.prefs.state=UI_PREFS_LOADED;open_group(APP_GROUP_LIBRARY);assert(has_item(APP_ITEM_SET_DATA)<0);
        model.data_feature=UI_FEATURE_READY;tick2(0,1);tick2(0,1);
        int row=has_item(APP_ITEM_SET_DATA);assert(row>=0&&shell.items[row].enabled&&(unsigned)row+1==shell.item_count);
        char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v)),"Wyczyść dane odinstalowanych gier…")&&!v[0]);
        focus_item(APP_ITEM_SET_DATA);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_DATA_CLEAN&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_DATA_SCAN&&n.exit_choice==0);
        model.data_clean.state=UI_DATA_SCANNING;tick2(0,1);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&!a.intent_count&&a.notice==UI_NOTICE_BUSY);   /* waits for the result */
        net.auth_state=0;net.catalog=0;net.licenses_state=0;tick2(0,1);assert(n.view==NAV_CONFIRM);   /* a settings dialog: stays signed out */
        net.auth_state=3;net.catalog=1;net.licenses_state=2;
        model.data_clean.state=UI_DATA_READY;model.data_clean.games=3;model.data_clean.bytes=5ull<<30;tick2(0,1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_DATA_CLEAN&&shell.confirm_kind==APP_CONFIRM_NONE);
        model.data_clean.state=UI_DATA_CLEANING;model.data_clean.done=1;model.data_clean.freed=1ull<<30;tick2(0,1);
        (void)app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v));assert(!shell.items[row].enabled&&!strcmp(v,"Usuwanie… 1/3"));
        model.data_clean.state=UI_DATA_DONE;model.data_clean.done=3;model.data_clean.freed=(5ull<<30)+(1ull<<29);tick2(0,1);
        (void)app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v));assert(shell.items[row].enabled&&!strcmp(v,"Zwolniono 5,5 GB"));
        model.data_clean.failed=1;(void)app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v));assert(!strcmp(v,"Zwolniono 5,5 GB · nie wszystko usunięto"));
        /* nothing found: "Wyczyść" closes the question without an intent; "Nie" too */
        focus_item(APP_ITEM_SET_DATA);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&a.intents[0].kind==UI_INTENT_DATA_SCAN);
        model.data_clean=(UiDataClean){0};model.data_clean.state=UI_DATA_READY;tick2(0,1);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);
        focus_item(APP_ITEM_SET_DATA);press2(NAV_ACCEPT);a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);
        {char t[32];app_shell_size_text(0,t);assert(!strcmp(t,"0 B"));app_shell_size_text(512ull<<20,t);assert(!strcmp(t,"512 MB"));
         app_shell_size_text((1ull<<40)*3,t);assert(!strcmp(t,"3,0 TB"));}
    }else if(scenario==87){
        /* Runtime .6 (docs/GAME_PAD.md section 8): the key picker's last row - mouse X1/X2 and the wheel - only with mouse_wheel;
         * a saved wheel binding keeps its label without it (the launch leaves it out), the picker then starts at the first key. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;p->preset=0;p->mode=2;p->mouse_speed=1200;p->rumble=100;
        p->bindings[0]=GAME_BIND_MOUSE_WHEEL_UP;
        tick2(0,1);nav_focus(&n,APP_GP_CONTROLS);press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE);tick2(0,1);
        char v[64];
        assert(app_shell_key_count(NULL)==NAV_KEY_COUNT&&app_shell_key_count(&model)==NAV_KEY_COUNT);   /* runtime not checked yet */
        model.runtime_caps_known=1;model.runtime_caps=UI_RUNTIME_CAP_DEADZONE|UI_RUNTIME_CAP_STICK_KEYS;tick2(0,1);
        assert(app_shell_key_count(&model)==NAV_KEY_COUNT);
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_FIXED,v,sizeof(v)),"Krzyżyk")&&!strcmp(v,"Kółko: w górę"));
        nav_focus(&n,APP_PROFILE_FIXED);a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&shell.bind_slot==0&&n.exit_choice==0&&n.key_count==NAV_KEY_COUNT);
        nav_focus(&n,NAV_KEY_MAX-1);assert(n.exit_choice==NAV_KEY_COUNT-1);   /* clamped: the mouse row is not there */
        press2(NAV_DOWN);press2(NAV_RIGHT);assert(n.exit_choice==NAV_KEY_COUNT-1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE&&PSET(UI_PFIELD_BIND,GAME_BIND_NONE));
        /* runtime .6: 72 keys, the saved binding focused, "Brak" -> down -> the last mouse key */
        model.runtime_caps|=UI_RUNTIME_CAP_MOUSE_WHEEL;tick2(0,1);assert(app_shell_key_count(&model)==NAV_KEY_MAX);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_KEYS&&n.key_count==NAV_KEY_MAX&&n.exit_choice==(unsigned)app_shell_key_index(GAME_BIND_MOUSE_WHEEL_UP));
        assert(n.exit_choice==NAV_KEY_COUNT+2&&!strcmp(app_shell_key_label(n.exit_choice),"Kółko G"));
        press2(NAV_UP);assert(n.exit_choice==NAV_KEY_COUNT+2-NAV_KEY_COLUMNS);press2(NAV_BACK);assert(n.view==NAV_PROFILE);
        press2(NAV_ACCEPT);nav_focus(&n,NAV_KEY_COUNT-1);press2(NAV_DOWN);assert(n.exit_choice==NAV_KEY_MAX-1);
        press2(NAV_RIGHT);assert(n.exit_choice==NAV_KEY_MAX-1);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE&&PSET(UI_PFIELD_BIND,GAME_BIND_MOUSE_WHEEL_RIGHT));
        static const char *const labels[6]={"Mysz: X1 (wstecz)","Mysz: X2 (dalej)","Kółko: w górę","Kółko: w dół","Kółko: w lewo","Kółko: w prawo"};
        for(unsigned i=0;i<6;++i){app_shell_binding_label((uint16_t)(GAME_BIND_MOUSE_X1+i),v,sizeof(v));assert(!strcmp(v,labels[i]));
            assert(app_shell_key_binding(NAV_KEY_COUNT+i)==GAME_BIND_MOUSE_X1+i);}
        app_shell_binding_label(0x109,v,sizeof(v));assert(!strcmp(v,"VK 0x109"));
        /* nav_keys clamps to the picker's range */
        nav_keys(&n,1);assert(n.key_count==NAV_KEY_COUNT);nav_keys(&n,500);assert(n.key_count==NAV_KEY_MAX);
    }else if(scenario==88){
        /* docs/STEAM_LIBRARY_SYNC.md: Konto Steam "Synchronizuj bibliotekę" (focus 4, under the 2x2 buttons) starts Steam's sync
         * and stays on the screen; its value and the "Konta" row follow the model; signed out / offline there is no row. */
        char v[64];init2();strcpy(net.auth_steam_id,"76561198000000001");
        nav_open(&n,NAV_ACCOUNTS);tick2(0,1);assert(shell.items[0].item==APP_ITEM_ACCOUNT_STEAM);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_LOGIN);net.busy=0;tick2(0,1);
        nav_list(&n,app_shell_list_count(&shell,&n,&model));assert(n.list_count==APP_LOGIN_BUTTONS&&app_shell_steam_sync_row(&model));
        nav_focus(&n,3);press2(NAV_DOWN);assert(n.exit_choice==APP_LOGIN_SYNC);
        press2(NAV_RIGHT);assert(n.exit_choice==APP_LOGIN_SYNC);press2(NAV_LEFT);assert(n.exit_choice==APP_LOGIN_SYNC);
        press2(NAV_DOWN);assert(n.exit_choice==0);press2(NAV_UP);assert(n.exit_choice==APP_LOGIN_SYNC);press2(NAV_UP);assert(n.exit_choice==2);
        press2(NAV_RIGHT);assert(n.exit_choice==3);press2(NAV_UP);assert(n.exit_choice==1);
        assert(!strcmp(app_shell_steam_sync_label(&model,v,sizeof(v)),"Synchronizuj bibliotekę")&&!v[0]);
        nav_focus(&n,APP_LOGIN_SYNC);a=press2(NAV_ACCEPT);assert(a.network_mode==14&&n.view==NAV_LOGIN&&!a.notice);
        /* running (also when it started by itself at the start): busy, the value and the Konta row show it */
        net.refresh_state=REFRESH_LOADING;a=press2(NAV_ACCEPT);assert(a.network_mode==-1&&a.notice==UI_NOTICE_BUSY&&n.view==NAV_LOGIN);
        model.steam_sync.state=UI_STEAM_SYNC_LOADING;model.steam_sync.step=UI_STEAM_STEP_APPS;model.steam_sync.done=128;model.steam_sync.total=560;
        app_shell_steam_sync_label(&model,v,sizeof(v));assert(!strcmp(v,"Trwa…"));
        model.steam_sync.retry_seconds=4;app_shell_steam_sync_label(&model,v,sizeof(v));assert(!strcmp(v,"Ponowienie za 4 s"));model.steam_sync.retry_seconds=0;
        net.refresh_state=REFRESH_IDLE;net.licenses_retry_seconds=4;a=press2(NAV_ACCEPT);assert(a.network_mode==-1&&a.notice==UI_NOTICE_BUSY);net.licenses_retry_seconds=0;
        press2(NAV_BACK);assert(n.view==NAV_ACCOUNTS);tick2(0,1);
        app_shell_item_label(&shell,&model,0,v,sizeof(v));assert(!strcmp(v,"Synchronizacja 3/6…"));
        model.steam_sync.state=UI_STEAM_SYNC_FAILED;app_shell_item_label(&shell,&model,0,v,sizeof(v));assert(!strcmp(v,"Błąd synchronizacji"));
        snprintf(model.steam_name,sizeof(model.steam_name),"Gracz");model.steam_sync.state=UI_STEAM_SYNC_READY;
        app_shell_item_label(&shell,&model,0,v,sizeof(v));assert(!strcmp(v,"Gracz"));
        /* failed: "Ponów" starts it again */
        model.steam_sync.state=UI_STEAM_SYNC_FAILED;app_shell_steam_sync_label(&model,v,sizeof(v));assert(!strcmp(v,"Ponów"));
        net.refresh_state=REFRESH_FAILED;a=press2(NAV_ACCEPT);assert(n.view==NAV_LOGIN);net.busy=0;tick2(0,1);
        nav_list(&n,app_shell_list_count(&shell,&n,&model));nav_focus(&n,APP_LOGIN_SYNC);a=press2(NAV_ACCEPT);assert(a.network_mode==14);
        /* offline (7, saved owner): no row, the focus leaves it; Options "Synchronizuj biblioteki…" then says offline */
        net.auth_state=7;model.account=UI_ACCOUNT_RECONNECTING;tick2(0,1);nav_list(&n,app_shell_list_count(&shell,&n,&model));
        assert(n.list_count==APP_LOGIN_SYNC&&n.exit_choice==2&&!app_shell_steam_sync_row(&model));
        nav_focus(&n,3);press2(NAV_DOWN);assert(n.exit_choice==1);   /* the 2x2 grid as before */
        assert(!app_shell_steam_sync_ready(&net));net.auth_state=3;assert(app_shell_steam_sync_ready(&net));
        net.logout_state=LOGOUT_PENDING;assert(!app_shell_steam_sync_ready(&net));net.logout_state=LOGOUT_NONE;
    }else if(scenario==89){
        /* Night 2026-11-15 P3 (docs/WINDOWS_RESET.md): "Zarządzaj…" -> "Resetuj Windows…" only with the glue's op (no row
         * otherwise); a two-button question first, "Nie" keeps the prefix, "Resetuj Windows" gives one intent for the game. */
        init2();press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_MANAGE&&has_item(APP_ITEM_UNINSTALL)>=0&&has_item(APP_ITEM_WINDOWS_RESET)<0);
        press2(NAV_BACK);assert(n.view==NAV_GAME);model.windows_reset_feature=UI_FEATURE_READY;press2(NAV_SQUARE);tick2(0,1);
        int row=has_item(APP_ITEM_WINDOWS_RESET);assert(row>=0&&shell.items[row].enabled&&row==(int)shell.item_count-1);
        char v[64];assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v)),"Resetuj Windows…")&&!v[0]);
        focus_item(APP_ITEM_WINDOWS_RESET);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_WINDOWS_RESET&&app_shell_list_count(&shell,&n,&model)==2&&n.exit_choice==0&&!a.intent_count);
        uint32_t game=shell.confirm_appid;assert(game&&app_shell_game(&shell,&n)==game);
        press2(NAV_RIGHT);press2(NAV_RIGHT);assert(n.exit_choice==1);   /* two buttons, no wrap */
        press2(NAV_LEFT);a=press2(NAV_ACCEPT);assert(n.view!=NAV_CONFIRM&&!a.intent_count);   /* "Nie" */
        if(n.view!=NAV_GAME)nav_back(&n);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_WINDOWS_RESET);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_WINDOWS_RESET&&a.intents[0].appid==game&&shell.confirm_kind==APP_CONFIRM_NONE);
        /* a local game's "Zarządzaj…" has the row too */
        init2();model.launch_feature=model.meta_feature=model.local.feature=UI_FEATURE_READY;model.windows_reset_feature=UI_FEATURE_READY;
        uint32_t local=GAME_ID(PROVIDER_LOCAL,7);model_game(&model.carousel[0],local,UI_INSTALL_INSTALLED,0);
        n.selected=NAV_CAROUSEL_FOCUS;n.carousel_focus=0;press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==local);
        press2(NAV_SQUARE);tick2(0,1);assert(has_item(APP_ITEM_WINDOWS_RESET)==(int)shell.item_count-1);
        focus_item(APP_ITEM_WINDOWS_RESET);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_WINDOWS_RESET&&a.intents[0].appid==local);
    }else if(scenario==109){
        init2();model.branch_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);
        uint32_t game=shell.game_appid;assert(has_item(APP_ITEM_BRANCH)>=0);
        press2(NAV_SQUARE);tick2(0,1);focus_item(APP_ITEM_BRANCH);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_BRANCH_LIST&&a.intents[0].appid==game);
        SteamBranchView *v=&model.branches;v->appid=game;v->state=BRANCH_LOADING;tick2(0,1);
        assert(shell.menu_kind==APP_MENU_BRANCH&&shell.item_count==1&&!shell.items[0].enabled);
        v->state=BRANCH_READY;v->list.count=2;strcpy(v->current,"public");strcpy(v->list.rows[0].name,"public");
        strcpy(v->list.rows[1].name,"legacy");v->list.rows[1].updated=1700000000;
        tick2(0,1);char date[64];assert(!strcmp(app_shell_item_label(&shell,&model,1,date,sizeof(date)),"legacy")&&!strcmp(date,"2023-11-14"));
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_BRANCH_PREVIEW&&a.intents[0].value==1);
        assert(n.view==NAV_CONFIRM&&app_shell_game(&shell,&n)==game&&shell.confirm_kind==APP_CONFIRM_BRANCH);
        v->state=BRANCH_ESTIMATING;press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM);
        v->state=BRANCH_CONFIRM;v->index=1;v->token=77;
        a=press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_BRANCH_SET&&a.intents[0].value==77);
        model.window[1].install=UI_INSTALL_NONE;tick2(0,1);assert(has_item(APP_ITEM_BRANCH)>=0);
        model.window[1].app_type=1;tick2(0,1);assert(has_item(APP_ITEM_BRANCH)<0);
    }else if(scenario==90){
        /* Night 2026-11-15 L2 (docs/STEAM_INSTALL_L2.md): "Zarządzaj…" of an installed Steam game -> "DLC…" (a state row while the
         * list loads / failed / is empty, then one row per DLC: cross gives one intent, the menu stays) and "Ścieżka Steam". */
        init2();press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);press2(NAV_SQUARE);tick2(0,1);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_MANAGE&&has_item(APP_ITEM_DLC)<0&&has_item(APP_ITEM_STEAM_PATH)<0);   /* no ops: no rows */
        press2(NAV_BACK);assert(n.view==NAV_GAME);model.dlc_feature=UI_FEATURE_READY;press2(NAV_SQUARE);tick2(0,1);
        uint32_t game=shell.game_appid;assert(GAME_ID_PROVIDER(game)==PROVIDER_STEAM&&model.detail.game.appid==game);
        int row=has_item(APP_ITEM_STEAM_PATH);assert(row>=0&&has_item(APP_ITEM_DLC)==row-1&&shell.items[row].enabled);
        char v[64];model.detail.steam_path=1;assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v)),"Ścieżka Steam (steamapps)")&&!strcmp(v,"Włączona"));
        model.detail.steam_path=0;app_shell_item_label(&shell,&model,(unsigned)row,v,sizeof(v));assert(!strcmp(v,"Wyłączona"));   /* an older install */
        focus_item(APP_ITEM_STEAM_PATH);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_STEAM_PATH&&a.intents[0].appid==game&&a.intents[0].value==1&&n.view==NAV_CONTEXT);
        model.detail.steam_path=1;a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==0);
        focus_item(APP_ITEM_DLC);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_DLC_LIST&&a.intents[0].appid==game&&n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_DLC);
        assert(app_shell_game(&shell,&n)==game);
        tick2(0,1);assert(shell.item_count==1&&shell.items[0].item==APP_ITEM_DLC_STATUS&&!shell.items[0].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Wczytywanie listy DLC…")&&!v[0]);
        model.dlc.appid=game;model.dlc.state=UI_DLC_FAILED;tick2(0,1);assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Nie udało się wczytać listy DLC"));
        model.dlc.state=UI_DLC_READY;tick2(0,1);assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Brak DLC do zarządzania"));
        model.dlc.count=2;memset(model.dlc.entries,0,sizeof(model.dlc.entries));
        model.dlc.entries[0].appid=401;model.dlc.entries[0].enabled=1;model.dlc.entries[0].installed=1;model.dlc.entries[0].size=1536ull*1024u*1024u;
        snprintf(model.dlc.entries[0].name,sizeof(model.dlc.entries[0].name),"Season Pass");
        model.dlc.entries[1].appid=402;
        tick2(0,1);assert(shell.item_count==2&&shell.items[0].item==APP_ITEM_DLC_ENTRY&&shell.items[1].index==1&&shell.items[1].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Season Pass")&&!strcmp(v,"Włączone · 1,5 GB"));
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"DLC 402")&&!strcmp(v,"Wyłączone"));
        model.dlc.pending=1;app_shell_item_label(&shell,&model,0,v,sizeof(v));assert(strstr(v," · w kolejce"));
        app_shell_item_label(&shell,&model,1,v,sizeof(v));assert(!strcmp(v,"Wyłączone · w kolejce"));
        tick2(0,1);nav_list(&n,app_shell_list_count(&shell,&n,&model));nav_focus(&n,1);a=tick2(NAV_ACCEPT,1);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_DLC_SET&&a.intents[0].appid==game&&a.intents[0].value==(402u|UI_DLC_ENABLE)&&n.view==NAV_CONTEXT);
        tick2(0,1);nav_focus(&n,0);a=tick2(NAV_ACCEPT,1);assert(a.intent_count==1&&a.intents[0].value==401u);
        /* the list of another game is never shown for this one */
        model.dlc.appid=game+1;tick2(0,1);assert(shell.item_count==1&&shell.items[0].item==APP_ITEM_DLC_STATUS);
        press2(NAV_BACK);assert(n.view==NAV_GAME);
        /* a local game's "Zarządzaj…" has neither row */
        init2();model.launch_feature=model.meta_feature=model.local.feature=UI_FEATURE_READY;model.dlc_feature=UI_FEATURE_READY;
        uint32_t local=GAME_ID(PROVIDER_LOCAL,7);model_game(&model.carousel[0],local,UI_INSTALL_INSTALLED,0);
        n.selected=NAV_CAROUSEL_FOCUS;n.carousel_focus=0;press2(NAV_ACCEPT);assert(n.view==NAV_GAME&&shell.game_appid==local);
        press2(NAV_SQUARE);tick2(0,1);assert(has_item(APP_ITEM_DLC)<0&&has_item(APP_ITEM_STEAM_PATH)<0);
    }else if(scenario==92){
        /* Runtime .19 (docs/RUNTIME_INTEGRATION_19.md): "Gracze" (players4) after the runtime .5 rows, "PlayStation (DualShock 4)"
         * in the controller modes (pad_playstation), and the "Opcje runtime" rows of audio_surround / refresh_120 / overlay /
         * memory_guard after "Szybki zegar (TSC)" - each only with its capability; text and environment rows keep working. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;p->preset=1;p->mouse_speed=1200;p->rumble=100;
        tick2(0,1);nav_focus(&n,APP_GP_CONTROLS);press2(NAV_ACCEPT);assert(n.view==NAV_PROFILE);tick2(0,1);
        char v[96];
        model.runtime_caps_known=1;model.runtime_caps=UI_RUNTIME_CAP_DUALSENSE;tick2(0,1);
        assert(app_shell_profile_rows(&model)==APP_PROFILE_ROWS);
        p->input_auto=0;p->mode=GAME_INPUT_MIXED;nav_focus(&n,APP_PROFILE_MODE);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_INPUT_AUTO,0));   /* 5 choices */
        model.runtime_caps|=UI_RUNTIME_CAP_PLAYERS4|UI_RUNTIME_CAP_PAD_PLAYSTATION;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_PROFILE_ROWS+1&&app_shell_profile_logical(&model,APP_PROFILE_FIXED)==APP_PROFILE_PLAYERS);
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_MODE,GAME_INPUT_PLAYSTATION));
        p->mode=GAME_INPUT_PLAYSTATION;app_shell_profile_row(&model,APP_PROFILE_MODE,v,sizeof(v));assert(!strcmp(v,"PlayStation (DualShock 4)"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_INPUT_AUTO,0));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_MODE,GAME_INPUT_MIXED));
        nav_focus(&n,APP_PROFILE_FIXED);
        assert(!strcmp(app_shell_profile_row(&model,APP_PROFILE_PLAYERS,v,sizeof(v)),"Gracze")&&!strcmp(v,"1"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_PLAYERS,2));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_PLAYERS,4));
        p->players=4;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_PLAYERS,1));app_shell_profile_row(&model,APP_PROFILE_PLAYERS,v,sizeof(v));assert(!strcmp(v,"4"));
        press2(NAV_DOWN);assert(app_shell_profile_logical(&model,n.exit_choice)==APP_PROFILE_FIXED);   /* then the bindings */
        model.runtime_pad_switch=1;model.runtime_caps|=UI_RUNTIME_CAP_OVERLAY;tick2(0,1);
        nav_focus(&n,APP_PROFILE_FIXED);assert(app_shell_profile_logical(&model,n.exit_choice)==APP_PROFILE_PAD_SWITCH);
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_PAD_SWITCH,1));
        p->pad_switch=1;a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_PAD_SWITCH,0));
        p->pad_switch=0;model.runtime_pad_switch=0;model.runtime_caps&=~UI_RUNTIME_CAP_OVERLAY;tick2(0,1);
        /* Opcje runtime */
        press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE);nav_focus(&n,APP_GP_RUNTIME);press2(NAV_ACCEPT);assert(n.view==NAV_RUNTIME);tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+3&&app_shell_runtime_rows(&model)==APP_RT_ROWS+3);
        for(unsigned i=0;i<APP_RT_ROWS;++i)assert(app_shell_runtime_logical(&model,i)==i);
        assert(app_shell_runtime_logical(&model,APP_RT_ROWS)==APP_RT_D3DX&&app_shell_runtime_logical(&model,APP_RT_ROWS+1)==APP_RT_SUD&&
               app_shell_runtime_logical(&model,APP_RT_ROWS+2)==APP_RT_CPU_CORES&&app_shell_runtime_logical(&model,APP_RT_ROWS+3)==APP_RT_ALL_ROWS&&
               !APP_RT_TEXT_ROW(APP_RT_AUDIO)&&!APP_RT_TEXT_ROW(APP_RT_D3DX)&&!APP_RT_TEXT_ROW(APP_RT_SUD)&&!APP_RT_TEXT_ROW(APP_RT_CPU_CORES));
        /* 1.4.5 (docs/DENUVO.md): "Denuvo: bezpośrednie wywołania" Wyłączone/Włączone and "Rdzenie CPU" Automatycznie/4/6/8 after it,
         * every runtime; square does nothing. */
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_SUD,v,sizeof(v)),"Denuvo: bezpośrednie wywołania")&&!strcmp(v,"Wyłączone"));
        nav_focus(&n,APP_RT_ROWS+1);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_SUD,GAME_SUD_ON));a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->sud=GAME_SUD_ON;app_shell_runtime_row(&model,APP_RT_SUD,v,sizeof(v));assert(!strcmp(v,"Włączone"));
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_SUD,GAME_SUD_OFF));p->sud=GAME_SUD_OFF;
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_CPU_CORES,v,sizeof(v)),"Rdzenie CPU")&&!strcmp(v,"Automatycznie"));
        nav_focus(&n,APP_RT_ROWS+2);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CPU_CORES,GAME_CPU_CORES_4));
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_CPU_CORES,GAME_CPU_CORES_8));a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->cpu_cores=GAME_CPU_CORES_6;app_shell_runtime_row(&model,APP_RT_CPU_CORES,v,sizeof(v));assert(!strcmp(v,"6"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CPU_CORES,GAME_CPU_CORES_8));
        p->cpu_cores=GAME_CPU_CORES_8;a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_CPU_CORES,GAME_CPU_CORES_AUTO));p->cpu_cores=GAME_CPU_CORES_AUTO;
        /* 1.2.8: "Natywny D3DX" last, every runtime; Automatycznie (lista gier) / Włączony / Wyłączony, square does nothing. */
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_D3DX,v,sizeof(v)),"Natywny D3DX")&&!strcmp(v,"Automatycznie (lista gier)"));
        nav_focus(&n,APP_RT_ROWS);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_D3DX,GAME_D3DX_ON));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_D3DX,GAME_D3DX_OFF));
        a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->d3dx=GAME_D3DX_OFF;app_shell_runtime_row(&model,APP_RT_D3DX,v,sizeof(v));assert(!strcmp(v,"Wyłączony"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_D3DX,GAME_D3DX_AUTO));p->d3dx=GAME_D3DX_AUTO;
        model.runtime_caps|=UI_RUNTIME_CAP_AUDIO_SURROUND|UI_RUNTIME_CAP_REFRESH_120|UI_RUNTIME_CAP_OVERLAY|UI_RUNTIME_CAP_MEMORY_GUARD;tick2(0,1);
        const unsigned at=APP_RT_FAST_CLOCK+1;
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+8&&app_shell_runtime_logical(&model,at)==APP_RT_AUDIO&&
               app_shell_runtime_logical(&model,at+4)==APP_RT_NO_FRAME&&app_shell_runtime_logical(&model,at+5)==APP_RT_WINE_DEBUG&&
               app_shell_runtime_logical(&model,APP_RT_ROWS+4)==APP_RT_ROWS-1&&app_shell_runtime_logical(&model,APP_RT_ROWS+5)==APP_RT_D3DX&&
               app_shell_runtime_logical(&model,APP_RT_ROWS+6)==APP_RT_SUD&&app_shell_runtime_logical(&model,APP_RT_ROWS+7)==APP_RT_CPU_CORES&&
               app_shell_runtime_logical(&model,APP_RT_ROWS+8)==APP_RT_ALL_ROWS);
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_AUDIO,v,sizeof(v)),"Wyjście dźwięku")&&!strcmp(v,"Stereo"));
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_NO_FRAME,v,sizeof(v)),"Zamknij po braku klatek")&&!strcmp(v,"Po 3 min (domyślnie)"));
        app_shell_runtime_row(&model,APP_RT_OVERLAY,v,sizeof(v));assert(!strcmp(v,"Automatycznie (gry DXVK)"));
        nav_focus(&n,at);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_AUDIO,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_AUDIO,2));
        a=press2(NAV_SQUARE);assert(!a.intent_count);
        nav_focus(&n,at+1);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_REFRESH,1));
        /* 1.4.4: Domyślne (Ustawienia's value shown) -> Włączone -> Wyłączone -> Domyślne; square does nothing */
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_REFRESH,v,sizeof(v)),"Wyjście 120 Hz")&&!strcmp(v,"Domyślne (Wyłączone)"));
        model.prefs.refresh_120=1;app_shell_runtime_row(&model,APP_RT_REFRESH,v,sizeof(v));assert(!strcmp(v,"Domyślne (Włączone)"));
        a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_REFRESH,GAME_REFRESH_OFF));a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->refresh=GAME_REFRESH_120;app_shell_runtime_row(&model,APP_RT_REFRESH,v,sizeof(v));assert(!strcmp(v,"Włączone"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_REFRESH,GAME_REFRESH_OFF));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_REFRESH,GAME_REFRESH_DEFAULT));
        p->refresh=GAME_REFRESH_OFF;app_shell_runtime_row(&model,APP_RT_REFRESH,v,sizeof(v));assert(!strcmp(v,"Wyłączone"));
        a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_REFRESH,GAME_REFRESH_DEFAULT));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_REFRESH,GAME_REFRESH_120));
        p->refresh=GAME_REFRESH_DEFAULT;model.prefs.refresh_120=0;
        nav_focus(&n,at+2);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_OVERLAY,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_OVERLAY,2));
        nav_focus(&n,at+3);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_GUARD,1));
        p->guard=1;app_shell_runtime_row(&model,APP_RT_GUARD,v,sizeof(v));assert(!strcmp(v,"Wyłączona"));
        nav_focus(&n,at+4);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_NO_FRAME,1));a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_NO_FRAME,3));
        nav_focus(&n,APP_RT_WINE_CHANNELS+5);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_WINE_CHANNELS);press2(NAV_BACK);
        assert(n.view==NAV_RUNTIME);
        nav_focus(&n,APP_RT_ENV+5);a=press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_ENV);press2(NAV_BACK);
        /* Runtime .23 (C39): "Procesy pomocnicze" after the .19 rows, only with child_processes; Nie/Tak, square does nothing. */
        model.runtime_caps|=UI_RUNTIME_CAP_CHILD_PROCESSES;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+9&&app_shell_runtime_logical(&model,at+5)==APP_RT_CHILDREN&&
               app_shell_runtime_logical(&model,at+6)==APP_RT_WINE_DEBUG&&app_shell_runtime_logical(&model,APP_RT_ROWS+6)==APP_RT_D3DX&&
               app_shell_runtime_logical(&model,APP_RT_ROWS+8)==APP_RT_CPU_CORES&&app_shell_runtime_logical(&model,APP_RT_ROWS+9)==APP_RT_ALL_ROWS);
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_CHILDREN,v,sizeof(v)),"Procesy pomocnicze")&&!strcmp(v,"Nie"));
        nav_focus(&n,at+5);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_CHILDREN,1));a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->children=1;app_shell_runtime_row(&model,APP_RT_CHILDREN,v,sizeof(v));assert(!strcmp(v,"Tak"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_CHILDREN,0));p->children=0;
        /* Runtime .23 (C37): "DXVK" right after it, only with dxvk3; Domyślny (2.6.2) / 3.1.1 (test), square does nothing. */
        model.runtime_caps|=UI_RUNTIME_CAP_DXVK3;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+10&&app_shell_runtime_logical(&model,at+6)==APP_RT_DXVK&&
               app_shell_runtime_logical(&model,at+7)==APP_RT_WINE_DEBUG);
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_DXVK,v,sizeof(v)),"DXVK")&&!strcmp(v,"Domyślny (2.6.2)"));
        nav_focus(&n,at+6);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_DXVK,GAME_DXVK_3));a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->dxvk=GAME_DXVK_3;app_shell_runtime_row(&model,APP_RT_DXVK,v,sizeof(v));assert(!strcmp(v,"3.1.1 (test)"));
        a=press2(NAV_RIGHT);assert(PSET(UI_PFIELD_DXVK,GAME_DXVK_DEFAULT));p->dxvk=GAME_DXVK_DEFAULT;
        model.runtime_caps&=~UI_RUNTIME_CAP_CHILD_PROCESSES;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+9&&app_shell_runtime_logical(&model,at+5)==APP_RT_DXVK);   /* alone */
        model.runtime_caps&=~UI_RUNTIME_CAP_DXVK3;tick2(0,1);
        /* Runtime .37 (hud): "Limit klatek" right after "Wyjście 120 Hz"; Domyślny (Ustawienia's value) / Bez limitu / 30 / 40 only
         * with 120 Hz output / 60; "Nakładka wydajności: Włączona" says it draws over every API. */
        model.runtime_caps|=UI_RUNTIME_CAP_HUD;tick2(0,1);
        assert(app_shell_list_count(&shell,&n,&model)==APP_RT_ROWS+9&&app_shell_runtime_logical(&model,at+1)==APP_RT_REFRESH&&
               app_shell_runtime_logical(&model,at+2)==APP_RT_FPS_LIMIT&&app_shell_runtime_logical(&model,at+3)==APP_RT_OVERLAY);
        model.prefs.fps_limit=UI_FPS_LIMIT_30;
        assert(!strcmp(app_shell_runtime_row(&model,APP_RT_FPS_LIMIT,v,sizeof(v)),"Limit klatek")&&!strcmp(v,"Domyślny (30 kl./s)"));
        p->refresh=0;nav_focus(&n,at+2);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_OFF));
        p->fps_limit=GAME_FPS_LIMIT_30;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_60));   /* 40 skipped at 60 Hz */
        a=press2(NAV_SQUARE);assert(!a.intent_count);
        p->refresh=GAME_REFRESH_120;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_40));
        /* 1.4.4: 40 follows the effective 120 Hz output - Domyślne with Ustawienia's on offers it, the game's Wyłączone does not */
        p->refresh=GAME_REFRESH_DEFAULT;model.prefs.refresh_120=1;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_40));
        p->refresh=GAME_REFRESH_OFF;a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_60));
        /* review N5: without refresh_120 declared by the runtime 40 is never offered, whatever the row says */
        model.runtime_caps&=~UI_RUNTIME_CAP_REFRESH_120;p->refresh=GAME_REFRESH_120;p->fps_limit=GAME_FPS_LIMIT_30;
        assert(!app_shell_profile_120(&model));model.prefs.refresh_120=1;p->refresh=GAME_REFRESH_DEFAULT;assert(!app_shell_profile_120(&model));
        model.runtime_caps|=UI_RUNTIME_CAP_REFRESH_120;assert(app_shell_profile_120(&model));
        model.runtime_caps&=~UI_RUNTIME_CAP_REFRESH_120;tick2(0,1);
        {unsigned row=0;while(row<APP_RT_ALL_ROWS&&app_shell_runtime_logical(&model,row)!=APP_RT_FPS_LIMIT)++row;   /* no 120 Hz row now */
         assert(app_shell_runtime_logical(&model,at+1)==APP_RT_FPS_LIMIT&&row==at+1);
         nav_focus(&n,row);a=press2(NAV_ACCEPT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_60));}
        model.runtime_caps|=UI_RUNTIME_CAP_REFRESH_120;tick2(0,1);nav_focus(&n,at+2);
        model.prefs.refresh_120=0;p->refresh=GAME_REFRESH_120;
        p->fps_limit=GAME_FPS_LIMIT_GLOBAL;a=press2(NAV_LEFT);assert(PSET(UI_PFIELD_FPS_LIMIT,GAME_FPS_LIMIT_60));
        p->fps_limit=GAME_FPS_LIMIT_40;app_shell_runtime_row(&model,APP_RT_FPS_LIMIT,v,sizeof(v));assert(!strcmp(v,"40 kl./s"));
        assert(app_shell_fps_limit_next(GAME_FPS_LIMIT_60,0,0)==GAME_FPS_LIMIT_GLOBAL&&app_shell_fps_limit_next(GAME_FPS_LIMIT_60,0,1)==GAME_FPS_LIMIT_30&&
               app_shell_fps_limit_next(GAME_FPS_LIMIT_60,1,1)==GAME_FPS_LIMIT_40&&app_shell_fps_limit_next(200,0,0)==GAME_FPS_LIMIT_OFF);
        p->show_fps=GAME_FPS_ON;app_shell_runtime_row(&model,APP_RT_FPS,v,sizeof(v));assert(!strcmp(v,"Włączona (każde API)"));
        model.runtime_caps&=~UI_RUNTIME_CAP_HUD;app_shell_runtime_row(&model,APP_RT_FPS,v,sizeof(v));assert(!strcmp(v,"FPS"));
        p->show_fps=0;p->fps_limit=GAME_FPS_LIMIT_GLOBAL;p->refresh=0;model.prefs.fps_limit=0;tick2(0,1);
        nav_focus(&n,APP_RT_CPU);p->arch=64;a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_UNAVAILABLE);   /* earlier rows unchanged */
    }else if(scenario==108){
        init2();model.profile_feature=model.config_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);press2(NAV_ACCEPT);
        model.profile.appid=501;model.profile.state=UI_PROFILE_READY;tick2(0,1);
        nav_focus(&n,app_shell_game_profile_visible(&model,APP_GP_CONFIG));a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIG_FILES&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_CONFIG&&a.intents[0].value==CONFIG_SCAN);
        static GameConfig g;
        model.config=&g;g.appid=501;g.count=model.config_files=2;tick2(0,1);
        press2(NAV_DOWN);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIG_LINES&&a.intent_count==1&&a.intents[0].value==UI_CONFIG_VALUE(CONFIG_OPEN,1));
        g.opened=g.original=g.previous=1;model.config_lines=g.doc.count=90;
        strcpy(g.doc.text,"FPS=60");g.doc.lines[55].display=7;strcpy(g.doc.text+7,"Width=800");tick2(0,1);
        press2(NAV_R2);assert(n.exit_choice==8);press2(NAV_L2);assert(!n.exit_choice);
        press2(NAV_OPTIONS);assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_CONFIG_FIND);
        text_editor_set(&shell.text,"absent");press2(NAV_OPTIONS);assert(n.view==NAV_TEXT&&shell.text.error==APP_TEXT_FIND_ERROR);
        text_editor_set(&shell.text,"width");a=press2(NAV_OPTIONS);assert(!a.text_field&&n.view==NAV_CONFIG_LINES&&n.exit_choice==55);
        press2(NAV_ACCEPT);assert(n.view==NAV_TEXT&&!strcmp(shell.text.draft,"Width=800"));
        text_editor_set(&shell.text,"Width=900");a=press2(NAV_OPTIONS);
        assert(a.text_field==UI_PTEXT_CONFIG_EDIT+55&&!strcmp(a.text,"Width=900")&&!a.intent_count);
        press2(NAV_TRIANGLE);assert(n.view==NAV_TEXT&&!shell.text.draft[0]);
        text_editor_set(&shell.text,"Height=600");a=press2(NAV_OPTIONS);assert(a.text_field==UI_PTEXT_CONFIG_ADD+55&&a.text_appid==501);
        unsigned buttons[]={NAV_SQUARE,NAV_L1,NAV_R1},cmds[]={CONFIG_DELETE,CONFIG_RESTORE,CONFIG_ORIGINAL};
        for(unsigned i=0;i<3;++i){
            a=press2(buttons[i]);assert(!a.intent_count&&n.view==NAV_CONFIRM&&!n.exit_choice);
            a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIG_LINES&&n.exit_choice==55);
            press2(buttons[i]);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
            assert(n.view==NAV_CONFIG_LINES&&a.intent_count==1&&a.intents[0].value==UI_CONFIG_VALUE(cmds[i],55));
        }
        g.readonly=1;press2(NAV_ACCEPT);press2(NAV_SQUARE);press2(NAV_TRIANGLE);assert(n.view==NAV_CONFIG_LINES);
        press2(NAV_BACK);assert(n.view==NAV_CONFIG_FILES&&n.exit_choice==1);
        a=press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE&&a.intent_count==1&&a.intents[0].value==CONFIG_CLOSE);
    }else if(scenario==91){
        /* Night 2026-11-15 L3 (docs/GAME_PRESETS.md): "Moje presety" row of "Profil gry" only with the op; its menus stay inside
         * the editor (no PROFILE_CLOSE), sub-menus come back to the list with circle, names through the keyboard, delete asks. */
        init2();model.profile_feature=UI_FEATURE_READY;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);focus_item(APP_ITEM_PROFILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME_PROFILE);
        UiProfileEdit *p=&model.profile;p->appid=501;p->state=UI_PROFILE_READY;
        tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==APP_GP_PRESETS-1);   /* no op: no row; no locale runtime: no Windows language */
        model.preset_feature=UI_FEATURE_READY;tick2(0,1);assert(app_shell_list_count(&shell,&n,&model)==APP_GP_PRESETS);
        char v[128];
        assert(!strcmp(app_shell_game_profile_row(&model,APP_GP_PRESETS,v,sizeof(v)),"Moje presety")&&!strcmp(v,"Własne ustawienia"));
        nav_focus(&n,APP_GP_PRESETS);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESETS&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_PRESET&&
               a.intents[0].appid==501&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_LIST,0,0)&&app_shell_game(&shell,&n)==501);
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        /* loading: a state row and disabled actions */
        model.presets.appid=501;model.presets.state=UI_PRESETS_LOADING;model.presets.busy=1;tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_PRESET_STATUS&&!shell.items[0].enabled&&has_item(APP_ITEM_PRESET_SAVE)>=0&&!shell.items[has_item(APP_ITEM_PRESET_SAVE)].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Wczytywanie presetów…")&&!v[0]);
        assert(has_item(APP_ITEM_PRESET_UNLINK)<0);
        /* two presets, the game uses the second */
        model.presets.state=UI_PRESETS_READY;model.presets.busy=0;model.presets.count=2;model.presets.linked=8;
        model.presets.entries[0].id=3;model.presets.entries[0].games=0;snprintf(model.presets.entries[0].name,UI_PRESET_NAME_BYTES,"Pad");
        model.presets.entries[1].id=8;model.presets.entries[1].games=2;snprintf(model.presets.entries[1].name,UI_PRESET_NAME_BYTES,"Klawiatura");
        tick2(0,1);
        assert(shell.items[0].item==APP_ITEM_PRESET_ENTRY&&shell.items[1].index==1&&shell.items[1].enabled&&has_item(APP_ITEM_PRESET_UNLINK)==3);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Pad")&&!strcmp(v,"0 gier"));
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"Klawiatura")&&!strcmp(v,"Używany"));
        app_shell_game_profile_row(&model,APP_GP_PRESETS,v,sizeof(v));assert(!strcmp(v,"Klawiatura"));
        focus_item(APP_ITEM_PRESET_UNLINK);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PRESET&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_UNLINK,0,0));
        /* "Zapisz jako mój preset…": the keyboard (empty name refused there), then the text action; the editor stays open */
        focus_item(APP_ITEM_PRESET_SAVE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_PRESET_NAME&&shell.text.limit==UI_PRESET_NAME_BYTES-1u);
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        a=press2(NAV_OPTIONS);assert(n.view==NAV_TEXT&&shell.text.error==APP_TEXT_EMPTY_ERROR&&!a.text_field);
        text_editor_set(&shell.text,"Mój pad");a=press2(NAV_OPTIONS);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESETS&&a.text_field==UI_PTEXT_PRESET_NAME&&a.text_appid==501&&!strcmp(a.text,"Mój pad"));
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        /* one preset's menu: apply / update go back to the list with one intent each */
        tick2(0,1);nav_focus(&n,1);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESET&&shell.preset_index==1&&shell.item_count==5&&!a.intent_count);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Użyj dla tej gry")&&!strcmp(v,"Używany"));
        focus_item(APP_ITEM_PRESET_UPDATE);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_UPDATE,1,0)&&shell.menu_kind==APP_MENU_PRESETS);
        /* circle in a sub-menu: back to the list, not to the hub */
        tick2(0,1);nav_focus(&n,0);press2(NAV_ACCEPT);assert(shell.menu_kind==APP_MENU_PRESET&&shell.preset_index==0);
        a=press2(NAV_BACK);assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESETS);
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        /* rename: the keyboard starts with the name; saving names the row */
        tick2(0,1);nav_focus(&n,0);press2(NAV_ACCEPT);focus_item(APP_ITEM_PRESET_RENAME);press2(NAV_ACCEPT);
        assert(n.view==NAV_TEXT&&shell.text_field==UI_PTEXT_PRESET_RENAME+0u&&!strcmp(shell.text.draft,"Pad"));
        text_editor_set(&shell.text,"Pad 2");a=press2(NAV_OPTIONS);
        assert(a.text_field==UI_PTEXT_PRESET_RENAME&&!strcmp(a.text,"Pad 2")&&n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESETS);
        /* delete: a question (inside the editor), "Usuń preset" gives the intent and the list comes back */
        tick2(0,1);nav_focus(&n,0);press2(NAV_ACCEPT);focus_item(APP_ITEM_PRESET_DELETE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_PRESET_DELETE&&app_shell_list_count(&shell,&n,&model)==2);
        for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PRESET&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_DELETE,0,0)&&
               n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_PRESETS);
        /* export of the game's settings: the drives (asked fresh), a ready one gives the intent with its id */
        tick2(0,1);focus_item(APP_ITEM_PRESET_EXPORT_GAME);a=press2(NAV_ACCEPT);
        assert(shell.menu_kind==APP_MENU_PRESET_EXPORT&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_REFRESH_TARGETS);
        snprintf(model.targets[0].label,sizeof(model.targets[0].label),"Pamięć wewnętrzna");snprintf(model.targets[1].label,sizeof(model.targets[1].label),"USB 1");
        model.targets[1].free_bytes=2ull<<30;model.targets[0].status=2;tick2(0,1);
        assert(shell.item_count==2&&!shell.items[0].enabled&&shell.items[1].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"USB 1")&&!strncmp(v,"wolne 2",7));
        nav_focus(&n,1);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_EXPORT_GAME,0,STORAGE_ID_USB(0))&&shell.menu_kind==APP_MENU_PRESETS);
        /* import: scan intent, files listed with their drive, a file gives the intent with its row */
        tick2(0,1);focus_item(APP_ITEM_PRESET_IMPORT);a=press2(NAV_ACCEPT);
        assert(shell.menu_kind==APP_MENU_PRESET_IMPORT&&a.intent_count>=1&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_SCAN,0,0));
        model.presets.files_state=UI_PRESETS_LOADING;tick2(0,1);assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Szukanie plików…"));
        model.presets.files_state=UI_PRESETS_READY;model.presets.file_count=2;
        snprintf(model.presets.files[0].path,UI_PRESET_PATH_BYTES,"ps5pcgamelauncher/presets/game-steam-501.ps5pcgl");model.presets.files[0].kind=UI_PRESET_FILE_GAME;
        model.presets.files[0].target=STORAGE_ID_USB(0);
        snprintf(model.presets.files[1].path,UI_PRESET_PATH_BYTES,"preset-pad.ps5pcgl");model.presets.files[1].kind=UI_PRESET_FILE_PRESET;
        snprintf(model.presets.files[1].name,UI_PRESET_NAME_BYTES,"Pad");model.presets.files[1].target=STORAGE_ID_INTERNAL;
        tick2(0,1);assert(shell.item_count==2);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Ustawienia gry")&&!strcmp(v,"game-steam-501.ps5pcgl · USB 1"));
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"Pad")&&!strcmp(v,"preset-pad.ps5pcgl · Pamięć wewnętrzna"));
        tick2(0,1);nav_list(&n,app_shell_list_count(&shell,&n,&model));nav_focus(&n,1);a=tick2(NAV_ACCEPT,1);
        assert(a.intent_count==1&&a.intents[0].value==UI_PRESET_VALUE(UI_PRESET_CMD_IMPORT,1,0));
        /* leaving the menus elsewhere (Options from the list) closes the editor once; back to the hub does not */
        tick2(0,1);a=press2(NAV_BACK);assert(n.view==NAV_GAME_PROFILE);for(unsigned i=0;i<a.intent_count;++i)assert(a.intents[i].kind!=UI_INTENT_PROFILE_CLOSE);
        nav_focus(&n,APP_GP_PRESETS);press2(NAV_ACCEPT);assert(n.view==NAV_CONTEXT);
        int closed=0;a=press2(NAV_BACK);for(unsigned i=0;i<a.intent_count;++i)closed+=a.intents[i].kind==UI_INTENT_PROFILE_CLOSE;
        assert(n.view==NAV_GAME_PROFILE&&!closed);
        a=press2(NAV_BACK);for(unsigned i=0;i<a.intent_count;++i)closed+=a.intents[i].kind==UI_INTENT_PROFILE_CLOSE;assert(n.view==NAV_GAME&&closed==1);
        /* signed out while a preset menu is open: the game views close and the editor saves once */
        /* the damaged presets file: a state row, every action off */
        model.presets.damaged=1;focus_item(APP_ITEM_PROFILE);press2(NAV_ACCEPT);assert(n.view==NAV_GAME_PROFILE);
        nav_focus(&n,APP_GP_PRESETS);press2(NAV_ACCEPT);tick2(0,1);
        assert(n.view==NAV_CONTEXT&&shell.items[0].item==APP_ITEM_PRESET_STATUS&&!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Plik presetów jest uszkodzony"));
        for(unsigned i=1;i<shell.item_count;++i)assert(!shell.items[i].enabled);
        net.auth_state=0;model.account=UI_ACCOUNT_SIGNED_OUT;a=tick2(0,1);closed=0;for(unsigned i=0;i<a.intent_count;++i)closed+=a.intents[i].kind==UI_INTENT_PROFILE_CLOSE;
        assert(n.view!=NAV_CONTEXT&&n.view!=NAV_GAME_PROFILE&&closed==1);
    }else if(scenario==93){
        /* 2026-12-13 (docs/NIGHT_PLAN_2026-12-13.md row 2): Ustawienia "Aktualizacja aplikacji" and "Runtime" after "Wersja aplikacji"
         * (only with the service), their action menus, the questions, the restart question once per install, a game start without
         * the runtime asks to download it, a failed launch for a missing runtime offers it too. */
        /* 1.4.3 UX round: "Runtime" and "Aplikacja" are groups of Ustawienia - a state row, then the former menus' actions */
        init2();n.selected=NAV_TILE_SETTINGS;press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS);tick2(0,1);
        assert(shell.item_count==APP_GROUP_COUNT-1);   /* no Runtime group without the service */
        open_group(APP_GROUP_APP);assert(shell.item_count==1&&has_item(APP_ITEM_SET_UPDATE)<0);press2(NAV_BACK);
        UiSysUpdate *y=&model.system;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;y->rt_zip=374019138ull;y->rt_unpacked=1098088376ull;
        snprintf(y->rt_version,sizeof(y->rt_version),"0.2.0-ps5steam.36");y->up_state=UI_UPD_CURRENT;snprintf(y->up_current,sizeof(y->up_current),"1.3.0");
        model.prefs.state=UI_PREFS_LOADED;tick2(0,1);tick2(0,1);   /* the list length reaches navigation one frame later */
        char v[96];
        open_group(APP_GROUP_RUNTIME);tick2(0,1);
        assert(shell.item_count==3&&shell.items[0].item==APP_ITEM_SET_RUNTIME&&shell.items[1].item==APP_ITEM_RT_DOWNLOAD&&shell.items[2].item==APP_ITEM_RT_REPAIR);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,v,sizeof(v)),"Runtime")&&!strcmp(v,"Brak — pobierz (357 MB)"));
        /* the state row: information only; download + repair each ask first (the Play question), then one intent and the group stays */
        a=press2(NAV_RIGHT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"Pobierz runtime")&&!strcmp(v,"357 MB"));
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME&&!shell.confirm_repair&&!shell.confirm_appid);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_SYSTEM&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RUNTIME,0)&&n.view==NAV_SETTINGS_GROUP);
        y->rt_state=UI_RTF_RUNNING;y->busy=1;y->job=UI_SYS_CMD_RUNTIME;y->can_cancel=1;y->rt_stage=3;y->rt_done=187009569ull;y->rt_total=374019138ull;tick2(0,1);
        assert(shell.item_count==2&&shell.items[1].item==APP_ITEM_RT_CANCEL&&shell.items[1].enabled);
        app_shell_runtime_text(&model,v,sizeof(v));assert(!strcmp(v,"Pobieranie 50%"));
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_CANCEL,0));
        y->can_cancel=0;y->rt_stage=6;tick2(0,1);assert(shell.items[1].item==APP_ITEM_RT_CANCEL&&!shell.items[1].enabled);   /* commit: too late */
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_UNAVAILABLE);
        y->rt_state=UI_RTF_FAILED;y->busy=0;y->rt_error_class=UI_SYSERR_SPACE;app_shell_runtime_text(&model,v,sizeof(v));assert(!strcmp(v,"Błąd: za mało miejsca"));
        y->rt_error_class=UI_SYSERR_OTHER;y->rt_error=-22;app_shell_runtime_text(&model,v,sizeof(v));assert(!strcmp(v,"Błąd: kod -22"));
        y->rt_state=UI_RTF_OK;y->job=0;tick2(0,1);assert(shell.item_count==2&&shell.items[1].item==APP_ITEM_RT_REPAIR);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME&&shell.confirm_repair);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_REPAIR,0));
        app_shell_runtime_text(&model,v,sizeof(v));assert(!strcmp(v,"0.2.0-ps5steam.36 · gotowy"));
        press2(NAV_BACK);assert(n.view==NAV_SETTINGS);
        /* Aplikacja: version, update state, check, install the version found (question with its notes), roll back, test channel */
        y->up_state=UI_UPD_AVAILABLE;snprintf(y->up_sha256,sizeof(y->up_sha256),"%064d",1);snprintf(y->up_version,sizeof(y->up_version),"1.3.1");snprintf(y->up_prev,sizeof(y->up_prev),"1.2.21");
        snprintf(y->notes,sizeof(y->notes),"Line one\nLine two");
        open_group(APP_GROUP_APP);tick2(0,1);
        assert(has_item(APP_ITEM_SET_VERSION)==0&&has_item(APP_ITEM_SET_UPDATE)==1&&has_item(APP_ITEM_UPD_CHECK)==2&&has_item(APP_ITEM_UPD_INSTALL)==3&&
               has_item(APP_ITEM_UPD_ROLLBACK)==4&&shell.item_count==5);
        assert(!strcmp(app_shell_item_label(&shell,&model,1,v,sizeof(v)),"Aktualizacja aplikacji")&&!strcmp(v,"Dostępna 1.3.1"));
        assert(!strcmp(app_shell_item_label(&shell,&model,3,v,sizeof(v)),"Zainstaluj 1.3.1")&&!strcmp(app_shell_item_label(&shell,&model,4,v,sizeof(v)),"Przywróć 1.2.21"));
        y->valve=(UiValveUpdate){.enabled=1,.installed="1792618285",.version="1797911173",.size=70000000};
        tick2(0,1);tick2(0,1);assert(has_item(APP_ITEM_VALVE_ROW)==5&&has_item(APP_ITEM_VALVE_AUTO)==6);
        app_shell_item_label(&shell,&model,5,v,sizeof(v));assert(!strcmp(v,"1792618285"));
        focus_item(APP_ITEM_VALVE_AUTO);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_VALVE_TOGGLE);
        focus_item(APP_ITEM_VALVE_CHECK);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_VALVE_CHECK);
        y->valve.seq=1;y->valve.available=1;tick2(0,1);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_VALVE&&app_shell_list_count(&shell,&n,&model)==3);
        a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_SETTINGS_GROUP);
        tick2(0,1);assert(n.view==NAV_SETTINGS_GROUP);
        y->valve.seq++;tick2(0,1);press2(NAV_RIGHT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_VALVE_DECISION(UI_SYS_CMD_VALVE_SKIP,2));
        y->valve.seq++;y->valve.fallback=1;tick2(0,1);
        assert(shell.confirm_kind==APP_CONFIRM_VALVE_FALLBACK&&app_shell_list_count(&shell,&n,&model)==2);
        a=press2(NAV_BACK);assert(!a.intent_count);
        y->valve.seq++;y->valve.fallback=0;y->valve.repair=1;tick2(0,1);
        assert(n.view==NAV_CONFIRM&&app_shell_list_count(&shell,&n,&model)==2);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_VALVE_DECISION(UI_SYS_CMD_VALVE_INSTALL,4));
        y->valve.available=0;y->job=UI_SYS_CMD_VALVE_INSTALL;y->busy=y->can_cancel=1;tick2(0,1);
        assert(shell.confirm_kind==APP_CONFIRM_VALVE_WORK&&ui_system_blocks_launch(y));
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_CANCEL);
        y->valve=(UiValveUpdate){0};y->job=y->busy=y->can_cancel=0;tick2(0,1);
        focus_item(APP_ITEM_UPD_CHECK);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_CHECK,0));
        focus_item(APP_ITEM_UPD_INSTALL);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_INSTALL&&!a.intent_count&&app_shell_list_count(&shell,&n,&model)==2);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);   /* "Nie" */
        focus_item(APP_ITEM_UPD_INSTALL);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        /* exactly the version and SHA-256 the question showed, as the install text (a change meanwhile does not leak in) */
        char want[96];snprintf(want,sizeof(want),"1.3.1 %064d",1);
        assert(!a.intent_count&&a.text_field==UI_PTEXT_UPDATE_INSTALL&&!strcmp(a.text,want)&&n.view==NAV_SETTINGS_GROUP);
        /* the bridge refused it (the update offered changed): the question opens again with the new one */
        snprintf(y->up_version,sizeof(y->up_version),"1.3.2");snprintf(y->up_sha256,sizeof(y->up_sha256),"%064d",2);model.system_stale=1;tick2(0,1);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_INSTALL&&!strcmp(shell.confirm_version,"1.3.2"));
        snprintf(y->up_version,sizeof(y->up_version),"1.3.3");   /* changed again while the question is open: still what it showed */
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);snprintf(want,sizeof(want),"1.3.2 %064d",2);assert(a.text_field==UI_PTEXT_UPDATE_INSTALL&&!strcmp(a.text,want));
        snprintf(y->up_version,sizeof(y->up_version),"1.3.1");
        y->up_state=UI_UPD_INSTALLING;y->busy=1;y->job=UI_SYS_CMD_INSTALL;y->can_cancel=1;y->up_stage=2;y->up_done=1;y->up_total=4;tick2(0,1);
        assert(has_item(APP_ITEM_UPD_CANCEL)==2&&has_item(APP_ITEM_UPD_CHECK)<0&&has_item(APP_ITEM_UPD_INSTALL)<0);
        app_shell_update_text(&model,v,sizeof(v));assert(!strcmp(v,"Instalowanie 25%"));
        /* installed: the restart question opens by itself once (over the group); "Później" keeps the app running */
        y->up_state=UI_UPD_INSTALLED;y->busy=0;y->job=0;y->restart_pending=UI_RESTART_APP;y->restart_seq=1;y->up_version[0]=0;
        snprintf(y->up_installed,sizeof(y->up_installed),"1.3.1");a=tick2(0,1);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART&&!a.intent_count);
        a=press2(NAV_ACCEPT);assert(n.view==NAV_SETTINGS_GROUP&&!a.intent_count);
        for(int i=0;i<5;++i)tick2(0,1);assert(n.view!=NAV_CONFIRM);
        tick2(0,1);assert(has_item(APP_ITEM_UPD_RESTART)==(int)shell.item_count-1);   /* last row, under the test channel */
        app_shell_update_text(&model,v,sizeof(v));assert(!strcmp(v,"1.3.1: uruchom ponownie"));
        /* a later check keeps the restart row (restart_pending is its own flag) and its place */
        y->up_state=UI_UPD_CURRENT;tick2(0,1);assert(has_item(APP_ITEM_UPD_RESTART)==(int)shell.item_count-1);
        tick2(0,1);focus_item(APP_ITEM_UPD_RESTART);a=press2(NAV_ACCEPT);
        assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART);   /* always asked */
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RESTART,0));
        /* a rollback: its question, then the restart question again (a new sequence) */
        y->up_state=UI_UPD_CURRENT;tick2(0,1);focus_item(APP_ITEM_UPD_ROLLBACK);press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_ROLLBACK);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_ROLLBACK,0));
        y->up_state=UI_UPD_ROLLED_BACK;y->restart_seq=2;tick2(0,1);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RESTART,0));
        /* error texts per class */
        app_shell_system_error(UI_SYSERR_NETWORK,-2,v,sizeof(v));assert(!strcmp(v,"brak połączenia"));
        app_shell_system_error(UI_SYSERR_LIMIT,-4,v,sizeof(v));assert(!strcmp(v,"limit GitHuba, spróbuj później"));
        app_shell_system_error(UI_SYSERR_CHECKSUM,-7,v,sizeof(v));assert(!strcmp(v,"zła suma kontrolna"));
        app_shell_system_error(UI_SYSERR_BUSY,-24,v,sizeof(v));assert(!strcmp(v,"już trwa"));
        /* a game without the runtime: Play asks to download it; "Pobierz" starts the job; while it runs Play waits */
        UiSysUpdate keep=*y;init2();model.launch_feature=UI_FEATURE_READY;model.system=keep;model.system.rt_state=UI_RTF_MISSING;model.runtime=UI_RUNTIME_MISSING;
        model.system.restart_pending=0;model.system.restart_seq=0;model.system.up_state=UI_UPD_CURRENT;
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==501);
        assert(app_shell_runtime_needed(&model));
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME&&shell.confirm_appid==501&&!a.intent_count&&app_shell_game(&shell,&n)==501);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_GAME&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_SYSTEM&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RUNTIME,0));
        model.system.rt_state=UI_RTF_RUNNING;model.system.busy=1;focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);assert(a.notice==UI_NOTICE_BUSY&&!a.intent_count&&n.view==NAV_GAME);
        /* installed: games wait for the restart - Play asks to restart instead (the runtime is no longer "needed") */
        model.system.busy=0;model.system.rt_state=UI_RTF_OK;model.system.restart_pending=UI_RESTART_RUNTIME;shell.update_seen=model.system.restart_seq=5;
        assert(!app_shell_runtime_needed(&model));app_shell_runtime_text(&model,v,sizeof(v));assert(!strcmp(v,"Zainstalowany — uruchom ponownie"));
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART);
        press2(NAV_BACK);assert(n.view==NAV_GAME);
        model.system.restart_pending=0;model.system.resume_error=-21;
        assert(!ui_system_blocks_launch(&model.system));   /* a repeated resume failure is shown, games may go on */
        app_shell_update_text(&model,v,sizeof(v));assert(!strcmp(v,"Przerwana aktualizacja — uruchom ponownie"));
        model.system.resume_error=0;model.system.up_state=UI_UPD_UNAVAILABLE;app_shell_update_text(&model,v,sizeof(v));assert(!strcmp(v,"Niedostępna bez /data"));
        /* another version on the disk without a swap of this start (a deploy): shown with an optional restart, games not blocked */
        model.system.up_state=UI_UPD_CURRENT;model.system.version_mismatch=1;snprintf(model.system.up_installed,sizeof(model.system.up_installed),"1.2.21");
        assert(!ui_system_blocks_launch(&model.system));app_shell_update_text(&model,v,sizeof(v));assert(!strcmp(v,"1.2.21: uruchom ponownie"));
        model.system.version_mismatch=0;model.system.up_installed[0]=0;
        model.system.up_state=UI_UPD_CURRENT;
        /* the pinned runtime is there (another build) or the selected one works: Play starts as before */
        model.system.rt_state=UI_RTF_OTHER;assert(!app_shell_runtime_needed(&model));
        model.system.rt_state=UI_RTF_MISSING;model.runtime=UI_RUNTIME_READY;assert(!app_shell_runtime_needed(&model));
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PLAY);
        model.system.feature=UI_FEATURE_MISSING;model.runtime=UI_RUNTIME_MISSING;assert(!app_shell_runtime_needed(&model));
        /* a failed launch for a missing runtime: "Pobierz runtime" on the launch screen opens the same question */
        model.system.feature=UI_FEATURE_READY;model.launch.state=UI_LAUNCH_FAILED;model.launch.session=7;model.launch.appid=501;
        model.launch.error=UI_LAUNCH_E_RUNTIME_MISSING;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&has_item(APP_ITEM_LAUNCH_RUNTIME)>=0);
        focus_item(APP_ITEM_LAUNCH_RUNTIME);a=press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME&&shell.confirm_appid==501);
        model.launch.error=UI_LAUNCH_E_LICENSE;press2(NAV_BACK);tick2(0,1);assert(n.view==NAV_LAUNCH&&has_item(APP_ITEM_LAUNCH_RUNTIME)<0);
        /* "Spróbuj ponownie" waits for a running job too */
        model.system.busy=1;tick2(0,1);focus_item(APP_ITEM_LAUNCH_RETRY);a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_BUSY);
        /* "Uruchom bez synchronizacji" too; with a restart pending both open the restart question */
        model.launch.cloud_failed=1;tick2(0,1);tick2(0,1);focus_item(APP_ITEM_LAUNCH_SKIP_CLOUD);a=press2(NAV_ACCEPT);assert(!a.intent_count&&a.notice==UI_NOTICE_BUSY);
        model.system.busy=0;model.system.restart_pending=UI_RESTART_APP;shell.update_seen=model.system.restart_seq;
        focus_item(APP_ITEM_LAUNCH_SKIP_CLOUD);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART);
    }else if(scenario==96){
        /* 1.4.3 (docs/RUNTIME_FETCH.md "Postęp na każdym ekranie"): the runtime job's line (top bar, Play row, launch screen) at each
         * stage and part, its end, the game whose Play started it, and the launch screen that follows the job. */
        init2();model.launch_feature=UI_FEATURE_READY;model.runtime=UI_RUNTIME_MISSING;
        UiSysUpdate *y=&model.system;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;y->rt_zip=511005984ull;
        snprintf(y->rt_version,sizeof(y->rt_version),"0.2.0-ps5pcgl.37");y->up_state=UI_UPD_CURRENT;
        char v[128],w[128];float f;
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),&f)==APP_RT_LINE_NONE&&!v[0]&&f<0);
        press2(NAV_ACCEPT);press2(NAV_RIGHT);press2(NAV_ACCEPT);tick2(0,1);assert(n.view==NAV_GAME&&shell.game_appid==501);
        focus_item(APP_ITEM_PLAY);press2(NAV_ACCEPT);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RUNTIME,0)&&shell.runtime_for==501);
        /* stages: check / space (no bytes), the runtime's and the template's download (one span of both), install, verify, finish */
        y->rt_state=UI_RTF_RUNNING;y->busy=1;y->job=UI_SYS_CMD_RUNTIME;y->can_cancel=1;y->rt_stage=2;
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),&f)==APP_RT_LINE_RUNNING&&!strcmp(v,"Runtime: przygotowanie…")&&f<0);
        app_shell_runtime_line(&model,1,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime…"));
        y->rt_stage=3;y->rt_part=1;y->rt_done=204472320ull;y->rt_total=511005984ull;
        app_shell_runtime_line(&model,0,v,sizeof(v),&f);assert(!strcmp(v,"Pobieranie runtime'u 40% · 195 MB / 487 MB")&&f>0.39f&&f<0.41f);
        app_shell_runtime_line(&model,1,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime 40% · 195 MB / 487 MB"));
        app_shell_runtime_line(&model,2,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime 40%"));
        tick2(0,1);assert(!strcmp(app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_PLAY),w,sizeof(w)),"Graj")&&!strcmp(w,"Runtime 40% · 195 MB / 487 MB"));
        y->rt_part=2;y->rt_done=430000000ull;app_shell_runtime_line(&model,0,v,sizeof(v),NULL);assert(!strcmp(v,"Pobieranie szablonu Windows 84% · 410 MB / 487 MB"));
        y->rt_done=600000000ull;app_shell_runtime_line(&model,0,v,sizeof(v),NULL);assert(!strcmp(v,"Pobieranie szablonu Windows 100% · 487 MB / 487 MB"));   /* never past the total */
        y->rt_stage=4;y->rt_part=1;y->rt_done=300000000ull;y->rt_total=1235024685ull;app_shell_runtime_line(&model,0,v,sizeof(v),NULL);assert(!strcmp(v,"Instalowanie runtime'u 24%"));
        y->rt_stage=5;y->rt_part=0;y->rt_done=600000000ull;app_shell_runtime_line(&model,0,v,sizeof(v),NULL);assert(!strcmp(v,"Sprawdzanie runtime'u 48%"));
        y->rt_stage=1;app_shell_runtime_line(&model,0,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime: sprawdzanie 48%"));   /* a repair's full check */
        y->rt_stage=6;y->rt_done=y->rt_total=0;y->can_cancel=0;assert(app_shell_runtime_line(&model,0,v,sizeof(v),&f)==APP_RT_LINE_RUNNING&&!strcmp(v,"Instalowanie runtime'u…")&&f<0);
        /* the end: ready for a while (the bridge clears system_rt_ended), only the game that asked says so on its Play row */
        y->rt_state=UI_RTF_OK;y->busy=0;y->job=0;y->rt_stage=8;model.system_rt_ended=UI_RT_ENDED_READY;model.runtime=UI_RUNTIME_READY;
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_READY&&!strcmp(v,"Runtime gotowy"));
        tick2(0,1);app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_PLAY),w,sizeof(w));assert(!strcmp(w,"Runtime gotowy"));
        shell.game_appid=502;app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_PLAY),w,sizeof(w));assert(!w[0]);shell.game_appid=501;
        /* 1.4.3 review: a failure says its reason (the job's own end, rt_end_*) */
        y->rt_end_state=UI_RTF_FAILED;y->rt_end_class=UI_SYSERR_NETWORK;++y->rt_end_seq;
        model.system_rt_ended=UI_RT_ENDED_FAILED;assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_FAILED&&!strcmp(v,"Pobieranie runtime'u nie powiodło się: brak połączenia"));
        app_shell_runtime_line(&model,1,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime: błąd"));
        model.system_rt_ended=0;assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_NONE);
        y->restart_pending=UI_RESTART_RUNTIME;y->restart_seq=1;shell.update_seen=1;
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_RESTART&&!strcmp(v,"Runtime: uruchom ponownie aplikację, by dokończyć"));
        app_shell_runtime_line(&model,1,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime: uruchom ponownie"));
        /* 1.4.3 review: an install that failed after its commit asks for the restart too - with the failure, never "to finish" */
        y->rt_end_state=UI_RTF_FAILED;y->rt_end_class=UI_SYSERR_SPACE;y->rt_end_recover=1;assert(app_shell_runtime_recover(&model));
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_RECOVER&&!strcmp(v,"Runtime: instalacja nieudana (za mało miejsca) — uruchom ponownie aplikację"));
        app_shell_runtime_line(&model,1,v,sizeof(v),NULL);assert(!strcmp(v,"Runtime: błąd — uruchom ponownie"));
        tick2(0,1);app_shell_item_label(&shell,&model,(unsigned)has_item(APP_ITEM_PLAY),w,sizeof(w));assert(!strcmp(w,"Runtime: błąd — uruchom ponownie"));
        y->rt_end_recover=0;y->rt_end_state=UI_RTF_OK;y->rt_end_class=0;
        y->restart_requested=1;assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_NONE);   /* restarting now */
        y->restart_requested=0;y->restart_pending=0;
        /* Play starts the game: the job no longer belongs to it */
        focus_item(APP_ITEM_PLAY);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PLAY&&!shell.runtime_for);
        /* the launch screen of a start that failed for the runtime: "Pobierz runtime", then the job's progress and "Przerwij" */
        model.runtime=UI_RUNTIME_MISSING;y->rt_state=UI_RTF_MISSING;
        model.launch.state=UI_LAUNCH_FAILED;model.launch.session=9;model.launch.appid=501;model.launch.error=UI_LAUNCH_E_RUNTIME_MISSING;tick2(0,1);tick2(0,1);
        assert(n.view==NAV_LAUNCH&&app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_NONE&&has_item(APP_ITEM_LAUNCH_RUNTIME)==0);
        focus_item(APP_ITEM_LAUNCH_RUNTIME);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_LAUNCH&&a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_RUNTIME,0)&&shell.runtime_for==501);
        /* 1.4.3 review: an older end (counted before this question) is not this job's */
        assert(shell.runtime_seq==y->rt_end_seq&&y->rt_end_state==UI_RTF_OK&&app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_NONE);
        y->rt_state=UI_RTF_RUNNING;y->busy=1;y->can_cancel=1;y->rt_stage=3;y->rt_part=1;y->rt_done=204472320ull;y->rt_total=511005984ull;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_RUNNING&&shell.item_count==2&&shell.items[0].item==APP_ITEM_RT_CANCEL&&shell.items[0].enabled&&
               shell.items[1].item==APP_ITEM_LAUNCH_CLOSE);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD(UI_SYS_CMD_CANCEL,0)&&n.view==NAV_LAUNCH);
        /* ready without a restart (the template alone): "Uruchom grę" in its place (focus stays on the first row), the retry intent */
        y->rt_state=UI_RTF_OK;y->busy=0;y->rt_stage=8;y->rt_end_state=UI_RTF_OK;++y->rt_end_seq;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_READY&&shell.items[0].item==APP_ITEM_LAUNCH_RETRY&&shell.items[0].enabled);
        assert(!strcmp(app_shell_item_label(&shell,&model,0,w,sizeof(w)),"Uruchom grę"));
        /* installed with a restart: "Uruchom ponownie teraz" asks the restart question */
        y->restart_pending=UI_RESTART_RUNTIME;y->restart_seq=2;shell.update_seen=2;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_RESTART&&shell.items[0].item==APP_ITEM_UPD_RESTART&&shell.items[0].enabled);
        nav_focus(&n,0);a=press2(NAV_ACCEPT);assert(!a.intent_count&&n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_UPDATE_RESTART);
        press2(NAV_BACK);assert(n.view==NAV_LAUNCH);y->restart_pending=0;
        /* failed: the reason, "Pobierz runtime" again - also after a state check rewrote rt_state (1.4.3 review: rt_end_*);
         * failed after its commit: the restart (the recovery); cancelled: the plain failure */
        y->rt_state=UI_RTF_FAILED;y->rt_end_state=UI_RTF_FAILED;y->rt_end_class=UI_SYSERR_NETWORK;++y->rt_end_seq;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_FAILED&&shell.items[0].item==APP_ITEM_LAUNCH_RUNTIME&&shell.items[0].enabled);
        y->rt_state=UI_RTF_MISSING;tick2(0,1);assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_FAILED);
        y->restart_pending=UI_RESTART_RUNTIME;y->restart_seq=3;shell.update_seen=3;y->rt_end_recover=1;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_RECOVER&&shell.items[0].item==APP_ITEM_UPD_RESTART&&shell.items[0].enabled&&
               shell.items[1].item==APP_ITEM_LAUNCH_CLOSE);
        y->restart_pending=0;y->rt_end_recover=0;
        y->rt_state=UI_RTF_CANCELLED;y->rt_end_state=UI_RTF_CANCELLED;++y->rt_end_seq;tick2(0,1);
        assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_NONE&&has_item(APP_ITEM_LAUNCH_RUNTIME)==0);
        /* ready, then "Uruchom grę": the retry, the job no longer this screen's */
        y->rt_state=UI_RTF_OK;y->rt_end_state=UI_RTF_OK;++y->rt_end_seq;tick2(0,1);nav_focus(&n,0);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_LAUNCH_RETRY&&a.intents[0].appid==501&&!shell.runtime_for);
        /* another game's failure while a job runs (started from Ustawienia): it waits for that job too; another error: nothing */
        y->rt_state=UI_RTF_RUNNING;y->busy=1;model.launch.appid=502;tick2(0,1);assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_RUNNING);
        model.launch.error=UI_LAUNCH_E_LICENSE;assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_NONE);
        y->feature=UI_FEATURE_MISSING;model.launch.error=UI_LAUNCH_E_RUNTIME_MISSING;assert(app_shell_launch_runtime(&shell,&model)==APP_RT_LINE_NONE);
        assert(app_shell_runtime_line(&model,0,v,sizeof(v),NULL)==APP_RT_LINE_NONE&&!v[0]);
    }else if(scenario==94){
        init2();model.updates_feature=UI_FEATURE_READY;model.updates.ready=1u<<PROVIDER_GOG;
        model.updates.count=1;model.updates.games[0].appid=GAME_ID(PROVIDER_GOG,5);
        nav_open(&n,NAV_DOWNLOADS);tick2(0,1);press2(NAV_ACCEPT);assert(n.view==NAV_UPDATES);
        AppActions a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UPDATES_CHECK);
        model.updates.checking=1;a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UPDATES_CANCEL);
        model.updates.checking=0;nav_focus(&n,UI_UPDATES_ACTIONS);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UPDATES_TOGGLE&&a.intents[0].appid==GAME_ID(PROVIDER_GOG,5));
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(!a.intent_count);
        model.updates.games[0].selected=1;a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UPDATES_ENQUEUE&&!a.intents[0].value);
        nav_focus(&n,2);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_UPDATES_ENQUEUE&&a.intents[0].value==1);
        press2(NAV_BACK);assert(n.view==NAV_DOWNLOADS);
        nav_open(&n,NAV_ACCOUNTS);tick2(0,1);tick2(0,1);focus_item(APP_ITEM_ACCOUNT_CDN);press2(NAV_ACCEPT);   /* 1.4.3: under Konto Steam */
        assert(n.view==NAV_CDN&&shell.cdn_provider==PROVIDER_STEAM);
        press2(NAV_LEFT);assert(shell.cdn_provider==PROVIDER_GOG);
        model.cdn_provider=PROVIDER_GOG+1;model.cdn.connected=1;model.cdn.count=1;tick2(0,1);
        nav_focus(&n,1);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_CDN_TEST&&a.intents[0].appid==PROVIDER_GOG);
        nav_focus(&n,3);a=press2(NAV_ACCEPT);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_CDN_SELECT&&a.intents[0].value==1);
    }else if(scenario==95){
        init2();net.auth_state=0;net.catalog=0;net.licenses_state=0;model.offline.feature=UI_FEATURE_READY;
        nav_open(&n,NAV_SETTINGS);open_group(APP_GROUP_LIBRARY);focus_item(APP_ITEM_OFFLINE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONTEXT&&shell.menu_kind==APP_MENU_OFFLINE&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_OFFLINE_SCAN);
        model.offline.count=1;OfflineRow *row=&model.offline.rows[0];row->id=OFFLINE_JOB_TAG|1u;row->status=INNO_OK;
        snprintf(row->name,sizeof(row->name),"Synthetic game");
        model.target_count=1;model.targets[0].id=16;model.targets[0].is_default=1;
        tick2(0,1);focus_item(APP_ITEM_OFFLINE_FILE);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_INSTALL&&shell.offline_pick.id==row->id&&!app_shell_game(&shell,&n));
        shell.offline_pick.sized=1;shell.offline_pick.packed=2ull<<30;shell.offline_pick.bytes=5ull<<30;
        model.targets[0].free_bytes=64ull<<30;model.targets[0].reserve_bytes=60ull<<30;
        a=press2(NAV_ACCEPT);assert(n.view==NAV_INSTALL&&!a.intent_count&&a.notice==UI_NOTICE_NO_SPACE);
        model.targets[0].free_bytes=66ull<<30;
        a=press2(NAV_ACCEPT);
        assert(n.view==NAV_CONTEXT&&a.intent_count==1&&a.intents[0].kind==UI_INTENT_OFFLINE_INSTALL&&
               a.intents[0].appid==row->id&&a.intents[0].value==16);
        nav_open(&n,NAV_DOWNLOADS);model.download_count=1;model.downloads[0].appid=row->id;tick2(0,1);
        press2(NAV_TRIANGLE);assert(n.view==NAV_CONFIRM);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_CANCEL&&a.intents[0].appid==row->id);
    }else if(scenario==97){
        init2();shell.game_appid=501;nav_open(&n,NAV_GAME);tick2(0,1);tick2(0,1);
        focus_item(APP_ITEM_REPORT_PROBLEM);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_REPORT&&shell.report_mode==ISSUE_REPORT_PROBLEM&&!shell.report_include_name&&app_shell_game(&shell,&n)==501);
        assert(!a.intent_count&&a.network_mode<0);
        press2(NAV_ACCEPT);assert(!shell.report_include_name);   /* no public name */
        shell.report_name_available=1;a=press2(NAV_ACCEPT);assert(shell.report_include_name&&!a.intent_count&&a.network_mode<0);
        press2(NAV_ACCEPT);assert(!shell.report_include_name);
        press2(NAV_ACCEPT);press2(NAV_BACK);
        assert(n.view==NAV_GAME&&!shell.report_include_name&&n.exit_choice==(unsigned)has_item(APP_ITEM_REPORT_PROBLEM));
        focus_item(APP_ITEM_REPORT_WORKS);press2(NAV_ACCEPT);
        assert(n.view==NAV_REPORT&&shell.report_mode==ISSUE_REPORT_WORKS&&!shell.report_include_name);
        press2(NAV_BACK);
        net.auth_state=0;net.catalog=0;net.licenses_state=0;nav_open(&n,NAV_DETAIL);tick2(0,1);
        nav_focus(&n,APP_HELP_REPORT);a=press2(NAV_ACCEPT);
        assert(n.view==NAV_REPORT&&shell.report_mode==ISSUE_REPORT_BUG&&!app_shell_game(&shell,&n)&&!a.intent_count&&a.network_mode<0);
        press2(NAV_ACCEPT);assert(!shell.report_include_name);
        press2(NAV_BACK);assert(n.view==NAV_DETAIL&&n.exit_choice==APP_HELP_REPORT);
    }else if(scenario==98){
        init2();shell.game_appid=500;nav_open(&n,NAV_GAME);detail_follow();
        app_shell_refresh_ui(&shell,&n,&model);focus_item(APP_ITEM_FAVORITE);
        unsigned old=n.exit_choice;
        InputSample accept={NAV_ACCEPT,128,128,1};
        assert(nav_sample_active(&n,&accept)&&n.exit_choice==old);
        /* Installation finished in a skipped poll. Keep the same action focused when Play/Manage change the row count. */
        model.launch_feature=UI_FEATURE_READY;model.window[0].install=UI_INSTALL_INSTALLED;detail_follow();
        app_shell_refresh_ui(&shell,&n,&model);
        assert(n.exit_choice!=old&&shell.items[n.exit_choice].item==APP_ITEM_FAVORITE);
        Navigation before=n;nav_update(&n,&accept,clock_ms+=4);
        a=app_shell_update_ui(&shell,&n,&before,&net,&model);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_FAVORITE&&a.intents[0].appid==500);
        (void)tick2(0,1);
        /* Rebuilding rows after the action makes the new enabled state available to the first draw. */
        model.launch_feature=UI_FEATURE_MISSING;
        app_shell_refresh_ui(&shell,&n,&model);
        assert(has_item(APP_ITEM_PLAY)>=0&&!shell.items[has_item(APP_ITEM_PLAY)].enabled&&n.list_count==shell.item_count);
        /* No d-pad bits: the stick both triggers the early sync and sends left/right, including a hysteresis repeat. */
        nav_open(&n,NAV_SETTINGS_GROUP);shell.settings_group=APP_GROUP_GAMES;model.prefs.state=UI_PREFS_LOADED;
        app_shell_refresh_ui(&shell,&n,&model);focus_item(APP_ITEM_SET_FPS_LIMIT);
        InputSample stick={0,220,128,1};
        assert(nav_sample_active(&n,&stick));
        before=n;nav_update(&n,&stick,clock_ms+=4);a=app_shell_update_ui(&shell,&n,&before,&net,&model);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_FPS_LIMIT);
        stick.x=175;assert(nav_sample_active(&n,&stick));
        before=n;nav_update(&n,&stick,clock_ms=n.repeat_at);a=app_shell_update_ui(&shell,&n,&before,&net,&model);
        assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_PREF_FPS_LIMIT);
        stick.x=128;assert(!nav_sample_active(&n,&stick));
    }else if(scenario==99){
        init2();UiSysUpdate *y=&model.system;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;
        model.runtime=UI_RUNTIME_MISSING;model.online=1;model.library=UI_LIBRARY_LOADING;
        assert(!tick2(0,1).intent_count);model.library=UI_LIBRARY_READY;model.online=0;
        assert(!tick2(0,1).intent_count);model.online=1;
        const int excluded[]={UI_RTF_OK,UI_RTF_OTHER,UI_RTF_UNAVAILABLE,UI_RTF_UNKNOWN,UI_RTF_CHECKING};
        for(unsigned i=0;i<sizeof(excluded)/sizeof(excluded[0]);++i){
            y->rt_state=excluded[i];assert(!tick2(0,1).intent_count);
        }
        y->rt_state=UI_RTF_MISSING;y->restart_pending=UI_RESTART_APP;assert(!tick2(0,1).intent_count);
        y->restart_pending=0;y->busy=1;assert(!tick2(0,1).intent_count);
        y->busy=0;model.runtime=UI_RUNTIME_READY;assert(!tick2(0,1).intent_count);
        model.runtime=UI_RUNTIME_OUTDATED;y->rt_state=UI_RTF_CORRUPT;
        a=tick2(0,1);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_SYSTEM&&a.intents[0].value==UI_SYS_CMD_RUNTIME_AUTO);
        y->busy=y->can_cancel=1;y->job=UI_SYS_CMD_RUNTIME_AUTO;y->rt_state=UI_RTF_RUNNING;y->rt_stage=2;
        tick2(0,1);assert(n.view==NAV_MENU);
        y->rt_stage=3;tick2(0,1);assert(n.view==NAV_CONFIRM&&shell.confirm_kind==APP_CONFIRM_RUNTIME_AUTO&&!n.exit_choice);
        press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_CANCEL&&n.view==NAV_MENU);
        y->busy=y->can_cancel=y->job=0;y->rt_state=y->rt_end_state=UI_RTF_CANCELLED;++y->rt_end_seq;
        for(int i=0;i<10;++i){y->rt_state=UI_RTF_MISSING;assert(!tick2(0,1).intent_count&&app_shell_runtime_reminder(&shell,&model));}
        n.selected=NAV_TILE_LIBRARY;press2(NAV_ACCEPT);assert(n.view==NAV_LICENSES);
        press2(NAV_L3);tick2(0,1);assert(n.view==NAV_SETTINGS_GROUP&&shell.settings_group==APP_GROUP_RUNTIME);
        focus_item(APP_ITEM_RT_DOWNLOAD);press2(NAV_ACCEPT);press2(NAV_RIGHT);a=press2(NAV_ACCEPT);
        assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_RUNTIME);
        y->rt_state=UI_RTF_OK;assert(!app_shell_runtime_reminder(&shell,&model));
    }else if(scenario==100){
        init2();UiSysUpdate *y=&model.system;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;
        model.runtime=UI_RUNTIME_MISSING;model.online=1;y->rt_auto_error=UI_SYSERR_SPACE;
        a=tick2(0,1);assert(!a.intent_count&&a.notice==UI_NOTICE_NO_SPACE&&n.view==NAV_MENU);
        for(int i=0;i<3;++i){a=tick2(0,1);assert(!a.notice&&!a.intent_count);}
        y->rt_auto_error=0;assert(!tick2(0,1).intent_count);
        init2();model.runtime=UI_RUNTIME_MISSING;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;
        model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_RECONNECTING;assert(!tick2(0,1).intent_count);
        model.epic.state=UI_EPIC_SIGNED_IN;assert(!tick2(0,1).intent_count);
        model.gog.feature=UI_FEATURE_READY;model.gog.state=UI_EPIC_SIGNED_IN;assert(!tick2(0,1).intent_count);
        model.epic.feature=UI_FEATURE_MISSING;assert(!tick2(0,1).intent_count);
        model.online=1;a=tick2(0,1);assert(a.intent_count==1&&a.intents[0].value==UI_SYS_CMD_RUNTIME_AUTO);
        y->rt_state=y->rt_end_state=UI_RTF_FAILED;++y->rt_end_seq;
        assert(!tick2(0,1).intent_count&&app_shell_runtime_reminder(&shell,&model));
        y->rt_state=UI_RTF_MISSING;assert(!tick2(0,1).intent_count);
        init2();model.runtime=UI_RUNTIME_MISSING;model.online=1;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;
        assert(tick2(0,1).intent_count==1);
        for(int i=0;i<10;++i)assert(!tick2(0,1).intent_count);   /* worker refused at start */
    }else if(scenario>=101&&scenario<=107){
        init2();UiSysUpdate *y=&model.system;y->feature=UI_FEATURE_READY;y->rt_state=UI_RTF_MISSING;
        model.runtime=UI_RUNTIME_MISSING;
        unsigned provider=scenario==101?PROVIDER_STEAM:scenario==102||scenario==104?PROVIDER_EPIC:
                          scenario==103||scenario==107?PROVIDER_GOG:PROVIDER_LOCAL;
        if(provider!=PROVIDER_STEAM){
            memset(&net,0,sizeof(net));net.catalog=1;net.licenses_state=2;model.account=UI_ACCOUNT_SIGNED_OUT;
        }
        net.library_providers=model.providers=1u<<provider;
        if(provider==PROVIDER_STEAM)model.online=1;
        else if(provider==PROVIDER_EPIC){
            model.epic.feature=UI_FEATURE_READY;model.epic.state=UI_EPIC_SIGNED_IN;
            if(scenario==102)model.epic.session_ready=1;   /* refresh with a cached library, no sync */
        }else if(provider==PROVIDER_GOG){
            model.gog.feature=UI_FEATURE_READY;model.gog.state=UI_EPIC_SIGNED_IN;
            if(scenario==103)model.gog.session_ready=1;
        }else{
            model.local.feature=UI_FEATURE_READY;model.local.ready=1;
            assert(!tick2(0,1).intent_count);y->up_state=UI_UPD_CHECKING;y->busy=1;assert(!tick2(0,1).intent_count);
            y->busy=0;y->up_state=scenario==105?UI_UPD_CURRENT:UI_UPD_FAILED;
        }
        if(scenario==104||scenario==107){
            y->up_state=UI_UPD_AVAILABLE;   /* GitHub is not a substitute for a cached account */
            assert(!tick2(0,1).intent_count);
            model.providers=net.library_providers=1u<<PROVIDER_LOCAL;   /* before its catalog attaches */
            assert(!tick2(0,1).intent_count);
            if(scenario==104){
                model.epic.synchronized_at=123;model.epic.sync=UI_EPIC_SYNC_FAILED;model.epic.error=UI_EPIC_ERR_NETWORK;
                assert(!tick2(0,1).intent_count);model.epic.error=0;model.epic.sync=UI_EPIC_SYNC_READY;
            }else{
                model.gog.synchronized_at=123;model.gog.sync=UI_GOG_SYNC_READY;model.gog.state=UI_EPIC_RECONNECTING;
                assert(!tick2(0,1).intent_count);model.gog.state=UI_EPIC_SIGNED_IN;
            }
        }
        if(scenario==106){
            for(int i=0;i<10;++i)assert(!tick2(0,1).intent_count);
            assert(!shell.runtime_attempted);y->up_state=UI_UPD_AVAILABLE;   /* a later successful check */
        }
        a=tick2(0,1);assert(a.intent_count==1&&a.intents[0].kind==UI_INTENT_SYSTEM&&a.intents[0].value==UI_SYS_CMD_RUNTIME_AUTO);
        y->rt_state=y->rt_end_state=UI_RTF_FAILED;++y->rt_end_seq;
        for(int i=0;i<10;++i)assert(!tick2(0,1).intent_count);
    }else abort();
    return 0;
}
