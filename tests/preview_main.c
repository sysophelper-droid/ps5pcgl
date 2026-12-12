#include "renderer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3)
        return 1;
    uint32_t *pixels = malloc((size_t)UI_WIDTH * UI_HEIGHT * sizeof(*pixels));
    if (!pixels)
        return 2;
    Navigation state;
    nav_init(&state);
    state.connected = state.armed = 1;
    state.selected = 1;
    if (argc == 3 && !strcmp(argv[2],"detail")) state.view = NAV_DETAIL;
    if (argc == 3 && !strcmp(argv[2],"disconnected")) state.connected = 0;
    if (argc == 3 && !strcmp(argv[2],"exit")) state.view = NAV_EXIT;
    int network=argc==3 && !strncmp(argv[2],"network",7);
    NetworkStatus status={.phase=NET_READY,.dns_ok=1,.elapsed_ms=72};
    if(network) {state.view=NAV_NETWORK;status.contract_ok=1;status.contract_items=6;status.contract_zero_minutes=2;status.contract_unknown_minutes=1;}
    if(network && !strcmp(argv[2],"network-error")) {status.phase=NET_CERT_REJECTED;status.verify_flags=8;status.contract_ok=0;}
    if(network && !strcmp(argv[2],"network-pairing")) {status.contract_ok=0;status.pairing=PAIR_PENDING;strcpy(status.pairing_code,"123456");state.exit_choice=4;}
    int library=argc==3&&!strncmp(argv[2],"library-",8);
    int licenses=argc==3 && (!strcmp(argv[2],"licenses")||!strcmp(argv[2],"catalog")||!strcmp(argv[2],"playtime")||library);
    if(licenses){state.view=NAV_LICENSES;status.licenses_state=2;status.licenses_total=status.licenses_fetched=70;status.licenses_packages=20;status.licenses_pages=3;status.licenses_count=32;for(unsigned i=0;i<32;++i)status.licenses_ids[i]=i+1;}
    if(argc==3&&(!strcmp(argv[2],"catalog")||!strcmp(argv[2],"playtime")||library)){
        status.catalog=1;status.catalog_filter=-1;status.licenses_count=8;status.licenses_total=status.licenses_fetched=status.catalog_matches=70;status.licenses_pages=9;
        status.catalog_counts[0]=35;status.catalog_counts[1]=30;status.catalog_counts[2]=2;status.catalog_counts[4]=2;status.catalog_counts[5]=1;status.catalog_missing_names=1;
        const char *names[]={"Zażółć gęślą jaźń — gra testowa","Gra z bardzo długą nazwą, która ma zostać przycięta do dostępnej szerokości i nie może nachodzić na kolumnę typu aplikacji","Dodatkowa zawartość","Narzędzie testowe","Ścieżka dźwiękowa","Gra ze znakami ™ ® 😀 漢字", "", "Druga gra testowa"};
        for(unsigned i=0;i<8;++i){status.catalog_apps[i].appid=i+1;snprintf(status.catalog_apps[i].name,sizeof(status.catalog_apps[i].name),"%s",names[i]);status.catalog_apps[i].app_type=i==2?1:i==3?2:i==4?4:i==6?5:0;}
        strcpy(status.catalog_apps[4].source_type,"music");
    }
    if(argc==3&&(!strcmp(argv[2],"playtime")||library)){
        status.show_playtime=status.playtime_ready=1;status.playtime_counts[0]=5;status.playtime_counts[1]=1;status.playtime_counts[2]=65;
        for(unsigned i=0;i<8;++i){status.catalog_apps[i].has_playtime=i<5;status.catalog_apps[i].playtime_minutes=i*125;}
    }
    if(argc==3&&!strcmp(argv[2],"library-time")){
        const uint32_t minutes[]={0,9,29,59,60,125,4294967295u,0};
        for(unsigned i=0;i<8;++i){status.catalog_apps[i].has_playtime=i!=7;status.catalog_apps[i].playtime_minutes=minutes[i];}
    }
    if(library)status.catalog_sort=SORT_NAME_ASC;
    if(argc==3&&!strcmp(argv[2],"library-sort-name")){status.catalog_sort=SORT_NAME_DESC;state.exit_choice=14;}
    if(argc==3&&!strcmp(argv[2],"library-sort-time")){status.catalog_sort=SORT_TIME_DESC;state.exit_choice=14;}
    if(library&&strcmp(argv[2],"library-focus")){
        status.catalog_filter=0;status.catalog_matches=35;status.licenses_pages=5;
        for(unsigned i=0;i<8;++i)status.catalog_apps[i].app_type=0;
        if(!strcmp(argv[2],"library-games"))state.exit_choice=6;
        if(!strcmp(argv[2],"library-loading")){status.licenses_state=1;status.licenses_fetched=32;}
        if(!strcmp(argv[2],"library-error")){status.licenses_state=3;status.licenses_error=NET_ERROR;}
        if(!strcmp(argv[2],"library-empty")){status.licenses_total=status.licenses_fetched=status.licenses_count=status.catalog_matches=0;status.licenses_pages=1;memset(status.catalog_counts,0,sizeof(status.catalog_counts));}
        if(!strcmp(argv[2],"library-no-games")){memset(status.catalog_counts,0,sizeof(status.catalog_counts));status.catalog_counts[1]=70;status.licenses_count=status.catalog_matches=0;status.licenses_pages=1;}
        if(!strcmp(argv[2],"library-empty-filter")){status.catalog_filter=3;status.licenses_count=status.catalog_matches=0;status.licenses_pages=1;}
    }
    if(library&&!strncmp(argv[2],"library-error-",14)){
        status.licenses_state=3;status.licenses_failure=atoi(argv[2]+14);status.licenses_count=0;
    }
    if(library&&!strcmp(argv[2],"library-retry")){status.licenses_state=1;status.licenses_failure=LIBERR_STEAM;status.licenses_retry_seconds=300;status.licenses_retries=3;status.licenses_count=0;}
    if(library&&!strcmp(argv[2],"library-time-unavailable"))status.playtime_ready=0;
    if(library&&!strncmp(argv[2],"library-cache",13)){
        status.metadata_updated_at=1792706400;status.metadata_from_disk=1;
        if(!strcmp(argv[2],"library-cache-refresh")){status.refresh_state=REFRESH_LOADING;status.sync_fetched=32;status.sync_total=70;}
        if(!strcmp(argv[2],"library-cache-retry")){status.refresh_state=REFRESH_LOADING;status.licenses_retry_seconds=300;status.licenses_retries=3;}
        if(!strcmp(argv[2],"library-cache-error")){status.refresh_state=REFRESH_FAILED;status.licenses_failure=LIBERR_INCOMPLETE;}
    }
    int settings=argc==3 && !strncmp(argv[2],"settings",8);
    SettingsStatus stored={.state=SETTINGS_SAVED,.startup_tile=3,.generation=2,.free_mib=123456,.directory_mode=0700,.file_mode=0600};
    if(settings)state.view=NAV_SETTINGS;
    if(settings && !strcmp(argv[2],"settings-interrupted")) stored.state=SETTINGS_INTERRUPTED;
    int login=argc==3 && !strncmp(argv[2],"login",5);
    if(login) {state.view=NAV_LOGIN;status.auth_present=1;status.auth_state=1;status.auth_expires_at=1792605000;
        if(steam_qr_generate("https://s.team/q/1/1234567890123456789",&status.qr)) return 5;}
    if(login && (!strcmp(argv[2],"login-authenticated")||!strcmp(argv[2],"login-native-active"))) {status.auth_state=3;status.qr.size=0;strcpy(status.auth_steam_id,"76561198000000001");}
    int logout=argc==3 && !strcmp(argv[2],"logout");
    if(logout){state.view=NAV_LOGOUT;state.exit_choice=0;}
    int connection=argc==3&&!strncmp(argv[2],"connection",10);
    if(connection){state.view=NAV_CONNECTION;status.pairing=PAIR_GRANTED;status.auth_state=3;
        if(!strcmp(argv[2],"connection-pairing")){status.pairing=PAIR_PENDING;strcpy(status.pairing_code,"123456");}
        if(!strcmp(argv[2],"connection-error")){status.pairing=PAIR_NONE;status.auth_state=0;status.phase=NET_ERROR;}}
    if(argc==3&&strstr(argv[2],"native")){status.native_backend=status.session_memory_only=1;state.network_native=1;}
    int game=argc==3&&(!strcmp(argv[2],"game")||!strncmp(argv[2],"game-",5));ContractApp app={.appid=42,.app_type=0,.has_playtime=1,.playtime_minutes=149};
    strcpy(app.name,"Zażółć gęślą jaźń — gra testowa");
    if(game){state.selected=0;nav_open(&state,NAV_LICENSES);nav_open(&state,NAV_GAME);}
    if(argc==3&&!strcmp(argv[2],"library-focus")){state.exit_choice=6;state.history[0]=(NavFrame){NAV_MENU,0};state.depth=1;}
    int storage=argc==3&&!strcmp(argv[2],"storage");if(storage)state.view=NAV_STORAGE;
    status.auth_present=1;if(!login)status.auth_state=3;
    CoverView *cover=calloc(1,sizeof(*cover));if(!cover)return 6;
    int sorting=argc==3&&!strncmp(argv[2],"library-sort-",13);
    if(sorting){uint32_t order[8],scratch[8];ContractApp sorted[8];
        library_sort_order(status.catalog_apps,8,status.catalog_sort,order,scratch);
        for(unsigned i=0;i<8;++i)sorted[i]=status.catalog_apps[order[i]];
        memcpy(status.catalog_apps,sorted,sizeof(sorted));}
    int covers=argc==3&&(!strncmp(argv[2],"library-cover",13)||sorting||!strcmp(argv[2],"library-time"));
    if(covers){if(!sorting)state.exit_choice=5;cover->appid=status.catalog_apps[1].appid;cover->state=COVER_READY;
        for(int y=0;y<COVER_HEIGHT;++y)for(int x=0;x<COVER_WIDTH;++x)cover->pixels[y*COVER_WIDTH+x]=y<80?0x7eccef:y<210?(x<30?0x304c65:0x425e7d):0x23374c;
        if(!strcmp(argv[2],"library-cover-missing"))cover->state=COVER_UNAVAILABLE;
        if(!strcmp(argv[2],"library-cover-loading"))cover->state=COVER_LOADING;
        if(!strcmp(argv[2],"library-cover-stale"))cover->appid=99999;
    }
    if(game){cover->appid=app.appid;cover->state=COVER_READY;
        for(int y=0;y<COVER_HEIGHT;++y)for(int x=0;x<COVER_WIDTH;++x)cover->pixels[y*COVER_WIDTH+x]=y<80?0x7eccef:y<210?(x<30?0x304c65:0x425e7d):0x23374c;
        strcpy(app.source_type,"game");
        if(!strcmp(argv[2],"game-time-zero"))app.playtime_minutes=0;
        if(!strcmp(argv[2],"game-time-short"))app.playtime_minutes=29;
        if(!strcmp(argv[2],"game-time-hour"))app.playtime_minutes=60;
        if(!strcmp(argv[2],"game-time-missing"))app.has_playtime=0;
        if(!strcmp(argv[2],"game-time-max"))app.playtime_minutes=4294967295u;
        if(!strcmp(argv[2],"game-long")){memset(app.name,'W',256);app.name[256]=0;}
        if(!strcmp(argv[2],"game-missing")){app.name[0]=app.source_type[0]=0;app.has_playtime=0;cover->state=COVER_UNAVAILABLE;}
        if(!strcmp(argv[2],"game-loading"))cover->state=COVER_LOADING;
        if(!strcmp(argv[2],"game-stale"))cover->appid=99999;
        if(!strcmp(argv[2],"game-disconnected"))state.connected=0;
    }
    SearchEditor editor={0};int search=argc==3&&!strncmp(argv[2],"search",6);
    if(search){state.view=NAV_SEARCH;state.exit_choice=53;search_editor_begin(&editor,"Zażółć gęślą jaźń");if(!strcmp(argv[2],"search-limit")){memset(editor.draft,'W',64);editor.draft[64]=0;editor.limited=1;}if(!strcmp(argv[2],"search-disconnected"))state.connected=0;}
    if(argc==3&&!strcmp(argv[2],"library-search-empty")){strcpy(status.catalog_query,"nieistniejaca gra");status.catalog_matches=status.licenses_count=0;status.licenses_pages=1;state.exit_choice=13;}
    if(argc==3&&!strcmp(argv[2],"library-search")){strcpy(status.catalog_query,"gra");state.exit_choice=12;}
    int missing = search?ui_draw_search(pixels,&state,&editor,"012345abcdef"):covers?ui_draw_library_cover(pixels,&state,&status,cover,"012345abcdef"):game?ui_draw_game(pixels,&state,&(GameDetails){.app=app,.source=argc==3&&!strcmp(argv[2],"game-cache")?DETAIL_SOURCE_CACHED_PACKAGES:DETAIL_SOURCE_OWN_PACKAGES,.has_sync=1,.synchronized_at=1792699608},1,cover,"012345abcdef"):connection?ui_draw_connection(pixels,&state,&status,"012345abcdef"):storage?ui_draw_storage(pixels,&state,&stored,3,"012345abcdef"):logout?ui_draw_logout(pixels,&state,"012345abcdef"):licenses ? ui_draw_licenses(pixels,&state,&status,"012345abcdef") : login ? ui_draw_login(pixels,&state,&status,1792604900,"012345abcdef") : settings ? ui_draw_settings(pixels,&state,&stored,3,"012345abcdef") :
                  network ? ui_draw_network(pixels,&state,&status,"012345abcdef") :
                            ui_draw_navigation(pixels,&state,"012345abcdef");
    missing+=ui_draw_location(pixels,&state,&status);
    FILE *out = fopen(argv[1], "wb");
    if (!out) {
        free(pixels);
        return 3;
    }
    fprintf(out, "P6\n%d %d\n255\n", UI_WIDTH, UI_HEIGHT);
    for (size_t i = 0; i < (size_t)UI_WIDTH * UI_HEIGHT; ++i) {
        unsigned char rgb[3] = {pixels[i] & 255, (pixels[i] >> 8) & 255, (pixels[i] >> 16) & 255};
        fwrite(rgb, 1, 3, out);
    }
    fclose(out);
    free(cover);free(pixels);
    return missing ? 4 : 0;
}
