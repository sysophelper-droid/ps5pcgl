/* SPDX-License-Identifier: GPL-3.0-or-later
 * Included by network_client.c: native implementation behind its existing UI
 * adapter. All CM operations and disk IO belong to that adapter's worker.
 * Item 65: the account runs through c->provider_ops (Steam: provider_steam.c); artwork is dispatched by the
 * provider bits of the game id (provider_for_game), so the images client needs no account instance. */
/* SHA-256 of the versioned native adapter identity; not a credential. */
static const char native_cache_binding[]="1cc008d7f2d5db0aa19b3f820101c722a97db503fd90f7defc1c58ed8c187238";
static int native_cover_authorized(const char *owner,uint32_t appid){const ProviderOps *o=provider_for_game(appid);return o&&o->artwork_known(owner,appid);}
/* Account state of the client's provider (zero, RAM storage, before the instance exists). */
static void native_state(const NetworkClient *c,ProviderStatus *out){if(c->provider)c->provider_ops->status(c->provider,out);else{memset(out,0,sizeof(*out));out->storage=PROVIDER_STORE_RAM;}}
static void native_wipe_state(ProviderStatus *s){volatile unsigned char *p=(volatile unsigned char *)s;for(size_t n=sizeof(*s);n--;)*p++=0;}
static int artwork_asset(uint32_t appid,const char *ref,size_t limit,atomic_int *cancel,unsigned char **body,size_t *size){
    const ProviderOps *o=provider_for_game(appid);return o?o->asset(appid,ref,limit,cancel,body,size):STEAM_IO_PROTOCOL;}
static int artwork_cover(const char *owner,uint32_t appid,atomic_int *cancel,unsigned char **body,size_t *size){
    const ProviderOps *o=provider_for_game(appid);return o?o->cover(owner,appid,cancel,body,size):STEAM_IO_PROTOCOL;}
/* Owner of the cover caches of appid (caller holds c->lock): Steam's known account (cover_owner, from the account
 * status: signed in or 7 offline); another provider's own account (ProviderOps.artwork_owner, Epic: account id) - with
 * or without a Steam account (item 15). "" = nothing may be fetched or cached. */
static void job_owner_locked(const NetworkClient *c,uint32_t appid,char owner[PROVIDER_OWNER_MAX]){
    memset(owner,0,PROVIDER_OWNER_MAX);
    if(GAME_ID_IS_STEAM(appid)){memcpy(owner,c->cover_owner,sizeof(c->cover_owner));return;}
    const ProviderOps *o=provider_for_game(appid);
    if(o&&o->artwork_owner){o->artwork_owner(owner,PROVIDER_OWNER_MAX);owner[PROVIDER_OWNER_MAX-1]=0;}
}
/* Steam's library assets have fixed shapes (capsule, hero); other providers' key images are fitted whole. */
static int decode_provider(uint32_t appid,const unsigned char *body,size_t size,int kind,uint32_t *pixels,CoverDecodeInfo *info){
    if(!GAME_ID_IS_STEAM(appid))return cover_image_decode_any(body,size,kind,pixels,info);
    return kind==COVER_KIND_THUMB?cover_image_decode_info(body,size,pixels,info):cover_image_decode_kind(body,size,kind,pixels,info);
}
_Static_assert(sizeof(native_cache_binding)==65,"Native cache binding must be a SHA-256 hex digest");
static int native_phase(int rc){return !rc?NET_READY:rc==STEAM_IO_CANCELLED?NET_CANCELLED:rc==STEAM_IO_TIMEOUT?NET_TIMEOUT:rc==STEAM_IO_CERTIFICATE?NET_CERT_REJECTED:rc==STEAM_IO_PROTOCOL?NET_BAD_RESPONSE:NET_ERROR;}
static void native_storage_locked(NetworkClient *c){ProviderStatus n;native_state(c,&n);int state=n.storage;native_wipe_state(&n);c->status.session_memory_only=state!=PROVIDER_STORE_SAVED;c->status.session_store_error=state==PROVIDER_STORE_ERROR;}
static void native_publish_locked(NetworkClient *c,const ProviderStatus *n,const char *attempt){
    NetworkStatus *s=&c->status;int previous=s->auth_present?s->auth_state:-1;s->native_backend=1;native_storage_locked(c);s->pairing=PAIR_GRANTED;s->auth_present=1;s->auth_state=n->state;s->auth_expires_at=n->expires_at;s->auth_poll_ms=n->poll_ms;s->auth_cancel_pending=0;
    memset(&s->qr,0,sizeof(s->qr));memset(s->auth_steam_id,0,sizeof(s->auth_steam_id));memset(s->auth_display_name,0,sizeof(s->auth_display_name));
    if(n->state==1){if(steam_qr_generate(n->qr,&s->qr)){s->auth_state=9;c->auto_poll=0;}else {c->auto_poll=1;c->next_poll=np_milliseconds()+n->poll_ms;if(attempt[0])memcpy(s->auth_attempt,attempt,33);}}
    else c->auto_poll=0;
    /* 7 = reconnecting with a saved session: the owner stays known (offline play from the cached library). */
    if(n->state==3||n->state==7){memcpy(s->auth_steam_id,n->owner,sizeof(s->auth_steam_id));s->auth_steam_id[sizeof(s->auth_steam_id)-1]=0;
        memcpy(s->auth_display_name,n->display_name,sizeof(s->auth_display_name));s->auth_display_name[sizeof(s->auth_display_name)-1]=0;}   /* B1: shown, never logged */
    c->session_watch=n->state==3||n->state==7;c->session_next=np_milliseconds()+1000;c->session_deadline=0;
    /* Item 15: Steam's games are shown only while its account is known; the other providers' games stay. */
    if(c->steam_committed&&!network_steam_known(s))steam_drop_locked(c);
    if(previous!=s->auth_state)diag_emit(DIAG_AUTH_STATE,s->auth_state,0);
}
/* Full-quality artwork: the provider's ordered candidates (Steam: 2x capsule, 1x capsule, PICS capsule and its _2x
 * sibling; heroes library_hero.jpg). 404/410 moves to the next candidate, any other failure stops. *found = index. */
static int native_large_fetch(NetworkClient *c,const char *owner,uint32_t appid,int master,uint32_t *pixels,int *stage,CoverDecodeInfo *decode,int *found){
    const ProviderOps *o=provider_for_game(appid);char paths[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];unsigned n=o?o->artwork_refs(owner,appid,master,paths,PROVIDER_ARTWORK_REFS):0;
    int rc=STEAM_IO_NOT_FOUND;*found=-1;
    for(unsigned i=0;i<n&&rc==STEAM_IO_NOT_FOUND;++i){
        unsigned char *body=NULL;size_t size=0;
        rc=o->asset(appid,paths[i],COVER_LARGE_MAX_BYTES,&c->cancelled,&body,&size);
        if(!rc){*found=(int)i;if(decode_provider(appid,body,size,master,pixels,decode)){rc=STEAM_IO_PROTOCOL;*stage=34;}}
        memory_free(body);
    }
    if(rc&&!*stage)*stage=33;
    return rc;
}
static void secure_wipe(void *data,size_t size){volatile unsigned char *p=data;while(size--)*p++=0;}
/* Custom covers (docs/GAME_COVERS.md "Własna okładka"): the image of a choice. Steam assets <= 2 MiB from the public
 * library CDN, SteamGridDB grids <= 4 MiB from cdn2.steamgriddb.com (pinned URL, no credentials). */
static int choice_fetch(uint32_t appid,int source,const char *ref,int thumb,atomic_int *cancel,unsigned char **body,size_t *size){
    if(source==COVER_SOURCE_STEAM)return artwork_asset(appid,ref,COVER_LARGE_MAX_BYTES,cancel,body,size);   /* the game's provider asset */
    if(source==COVER_SOURCE_SGDB)return sgdb_fetch(ref,thumb?SGDB_THUMB_MAX:SGDB_IMAGE_MAX,cancel,body,size);
    return STEAM_IO_PROTOCOL;
}
/* ---- SteamGridDB for games outside Steam (docs/GAME_COVERS.md "SteamGridDB dla gier spoza Steam") ----
 * Diagnostics (DIAG_STEAM_RESULT, fixed codes only - never a title, query, id or URL): 50 picker title search (0 ok, else
 * -rc: 20 key, 21 response, 22 rate limit, STEAM_IO_*), 51 its match (SGDB_FIND_*), 52 automatic decision of a new search
 * (SGDB_FIND_*, 5 = exact match without a usable grid), 53 automatic request failed (-rc, not cached: tried again), 54
 * automatic grid image (0 stored, else -rc; 8 = deleted, searched again in an hour), 55 the setting (0 off, 1 on). */
#define SGDB_PICK_WAIT_MS 15000u    /* the picker waits this long for its turn at the gate */
#define SGDB_AUTO_WAIT_MS 30000u    /* a cover fetcher waits this long (several fetchers queue up) */
static uint32_t unix_now(void){time_t t=time(NULL);return t>0?(uint32_t)t:0u;}
static int auto_provider(uint32_t appid){unsigned p=GAME_ID_PROVIDER(appid);return p==PROVIDER_EPIC||p==PROVIDER_GOG;}
/* Title of appid for a search (the glue's source, network_title_lookup): 1 found. */
static int title_of(NetworkClient *c,uint32_t appid,char *out,size_t capacity){
    pthread_mutex_lock(&c->lock);NetworkTitleFn fn=c->title_fn;void *context=c->title_context;pthread_mutex_unlock(&c->lock);
    memset(out,0,capacity);if(!fn||fn(context,appid,out,capacity))return 0;out[capacity-1]=0;return out[0]!=0;
}
/* The thumbnail of id is final for "Pobierz wszystkie okładki": not a GOG/Epic game, a chosen cover, or the automatic
 * decision is made (on: grid stored / fresh negative; off: no grid left in the thumbnail cache). */
static int auto_settled(NetworkClient *c,uint32_t id,uint32_t now){
    if(!auto_provider(id))return 1;SgdbMatch m;int have=!sgdb_match_get(c->credential_directory,id,&m);CoverChoice ch;
    if(cover_choice_get(c->credential_directory,id,&ch)!=1)return 1;
    if(!atomic_load(&c->sgdb_auto))return !(have&&(m.applied&SGDB_APPLIED_THUMB));
    return have&&((m.state==SGDB_MATCH_FOUND&&(m.applied&SGDB_APPLIED_THUMB))||(m.state==SGDB_MATCH_MISSING&&sgdb_match_fresh(&m,now)));
}
/* The disk caches of appid now hold applied (SGDB_APPLIED_*: a restore to the grid) or no grid (0: the player's choice). */
static void auto_mark(NetworkClient *c,uint32_t appid,uint8_t applied){
    SgdbMatch m;if(!auto_provider(appid)||sgdb_match_get(c->credential_directory,appid,&m)||m.state!=SGDB_MATCH_FOUND||m.applied==applied)return;
    m.applied=applied;(void)sgdb_match_put(c->credential_directory,&m);
}
/* The game's automatic grid while the setting is on and it was found: 1 and url. */
static int auto_grid(NetworkClient *c,uint32_t appid,char url[SGDB_URL_MAX]){
    SgdbMatch m;return auto_provider(appid)&&atomic_load(&c->sgdb_auto)&&!sgdb_match_get(c->credential_directory,appid,&m)&&!sgdb_match_url(&m,url);
}
/* Automatic SteamGridDB cover of a GOG/Epic game without a chosen cover, kind COVER_KIND_THUMB or COVER_KIND_DETAIL into
 * pixels: 0 = the grid (disk, else downloaded - both kinds decoded and stored, so one download serves both); 1 = not
 * this way (setting off, no/ambiguous match, no key or title, an error): the caller goes on with the provider's cover.
 * Turned off, a kind still holding the grid is dropped from the disk first so the provider's cover comes back. */
static int auto_cover(NetworkClient *c,const char *owner,uint32_t appid,int kind,atomic_int *cancel,uint32_t *pixels,CoverDecodeInfo *decode,int *disk_hit){
    const char *dir=c->credential_directory;uint8_t bit=kind==COVER_KIND_THUMB?SGDB_APPLIED_THUMB:SGDB_APPLIED_MASTER;SgdbMatch m;memset(&m,0,sizeof(m));
    int have=!sgdb_match_get(dir,appid,&m);
    if(!atomic_load(&c->sgdb_auto)){
        if(have&&(m.applied&bit)&&native_cover_authorized(owner,appid)&&!cover_cache_forget_kind(dir,owner,appid,kind)){m.applied&=(uint8_t)~bit;(void)sgdb_match_put(dir,&m);}
        return 1;
    }
    if(have&&m.state==SGDB_MATCH_FOUND&&(m.applied&bit)&&!cover_cache_load_kind(dir,owner,appid,kind,pixels)){*disk_hit=1;return 0;}
    uint32_t now=unix_now();
    if(!(have&&sgdb_match_fresh(&m,now))){
        /* Decided once per game (then cached): a search needs the game's library account, its title and the key. */
        char title[NETWORK_SGDB_QUERY],key[SGDB_KEY_MAX+1];int rc=0;
        if(!native_cover_authorized(owner,appid)||!title_of(c,appid,title,sizeof(title)))return 1;
        if(sgdb_key_load(dir,key)){secure_wipe(key,sizeof(key));secure_wipe(title,sizeof(title));return 1;}
        SgdbGame game;SgdbGrid *grids=memory_calloc(SGDB_GRIDS_MAX,sizeof(*grids));unsigned count=0;int outcome=SGDB_FIND_NONE;
        rc=grids?sgdb_find(key,title,1,SGDB_AUTO_WAIT_MS,&game,grids,SGDB_GRIDS_MAX,&count,&outcome,cancel):STEAM_IO_LIMIT;
        secure_wipe(key,sizeof(key));secure_wipe(title,sizeof(title));
        if(rc){if(rc!=STEAM_IO_CANCELLED)diag_emit(DIAG_STEAM_RESULT,53,-rc);memory_free(grids);return 1;}   /* undecided: tried again later */
        uint8_t old=have?m.applied:0;memset(&m,0,sizeof(m));m.id=appid;m.checked=now;m.state=SGDB_MATCH_MISSING;
        if(outcome==SGDB_FIND_EXACT&&count){unsigned top=sgdb_top_grid(grids,count);m.state=SGDB_MATCH_FOUND;m.game=game.id;
            if(sgdb_match_set_url(&m,grids[top].url)){memset(&m,0,sizeof(m));m.id=appid;m.checked=now;m.state=SGDB_MATCH_MISSING;}}
        diag_emit(DIAG_STEAM_RESULT,52,outcome==SGDB_FIND_EXACT&&m.state!=SGDB_MATCH_FOUND?5:outcome);
        secure_wipe(&game,sizeof(game));memory_free(grids);
        /* A grid stored earlier (an older decision) leaves the disk when the new decision has none. */
        if(m.state!=SGDB_MATCH_FOUND)for(unsigned k=0;k<2;++k)if(old&(1u<<k))(void)cover_cache_forget_kind(dir,owner,appid,k?COVER_KIND_DETAIL:COVER_KIND_THUMB);
        (void)sgdb_match_put(dir,&m);
        if(m.state!=SGDB_MATCH_FOUND)return 1;
    }else if(m.state!=SGDB_MATCH_FOUND)return 1;
    /* The grid itself: no credentials, both kinds decoded and stored on the disk. */
    char url[SGDB_URL_MAX];unsigned char *body=NULL;size_t size=0;unsigned mw=0,mh=0;(void)cover_kind_size(COVER_KIND_DETAIL,&mw,&mh);
    uint32_t *other=memory_alloc(kind==COVER_KIND_THUMB?(size_t)mw*mh*sizeof(uint32_t):COVER_PIXELS*sizeof(uint32_t));CoverDecodeInfo spare={0};
    int rc=!other?STEAM_IO_LIMIT:sgdb_match_url(&m,url)?STEAM_IO_PROTOCOL:sgdb_fetch(url,SGDB_IMAGE_MAX,cancel,&body,&size);
    int other_kind=kind==COVER_KIND_THUMB?COVER_KIND_DETAIL:COVER_KIND_THUMB;
    if(!rc&&(cover_image_decode_any(body,size,kind,pixels,decode)||cover_image_decode_any(body,size,other_kind,other,&spare)))rc=STEAM_IO_PROTOCOL;
    memory_free(body);secure_wipe(url,sizeof(url));
    if(rc==STEAM_IO_NOT_FOUND){   /* the grid was deleted from SteamGridDB: searched again in an hour */
        for(unsigned k=0;k<2;++k)if(m.applied&(1u<<k))(void)cover_cache_forget_kind(dir,owner,appid,k?COVER_KIND_DETAIL:COVER_KIND_THUMB);
        uint32_t id=m.id;memset(&m,0,sizeof(m));m.id=id;m.state=SGDB_MATCH_MISSING;m.checked=now>SGDB_MATCH_RETRY_S-3600u?now-(SGDB_MATCH_RETRY_S-3600u):0u;(void)sgdb_match_put(dir,&m);
    }
    if(rc!=STEAM_IO_CANCELLED)diag_emit(DIAG_STEAM_RESULT,54,rc<0?-rc:0);
    if(!rc){
        uint8_t applied=0;
        if(!cover_cache_save_kind_if(dir,owner,appid,kind,pixels,native_cover_authorized))applied|=bit;
        if(!cover_cache_save_kind_if(dir,owner,appid,other_kind,other,native_cover_authorized))applied|=(uint8_t)(bit==SGDB_APPLIED_THUMB?SGDB_APPLIED_MASTER:SGDB_APPLIED_THUMB);
        SgdbMatch now_m;if(!sgdb_match_get(dir,appid,&now_m)&&now_m.state==SGDB_MATCH_FOUND&&!memcmp(now_m.hash,m.hash,16)&&(now_m.applied|applied)!=now_m.applied){now_m.applied|=applied;(void)sgdb_match_put(dir,&now_m);}
    }
    memory_free(other);
    return rc?1:0;
}
/* Picker listing: Steam's library assets of the app, then SteamGridDB grids when a key is saved. */
static void native_pick_list(NetworkClient *c,unsigned generation){
    char owner[PROVIDER_OWNER_MAX];uint32_t appid;unsigned pick_generation;
    char query[NETWORK_SGDB_QUERY],found[NETWORK_SGDB_TITLE];int search=0;memset(query,0,sizeof(query));memset(found,0,sizeof(found));
    pthread_mutex_lock(&c->lock);appid=c->pick_appid;job_owner_locked(c,appid,owner);pick_generation=c->pick_generation;
    if(appid&&c->sgdb_query_appid==appid)memcpy(query,c->sgdb_query,sizeof(query));   /* "Szukaj inną nazwą…" */
    pthread_mutex_unlock(&c->lock);
    typedef struct {uint8_t kind,source;char ref[COVER_CHOICE_REF],thumb[COVER_CHOICE_REF];} Candidate;
    Candidate *list=memory_calloc(NETWORK_PICK_MAX,sizeof(*list));SgdbGrid *grids=memory_calloc(SGDB_GRIDS_MAX,sizeof(*grids));
    unsigned n=0,count=0;int sgdb=NET_SGDB_NO_KEY,ok=appid&&list&&grids&&native_cover_authorized(owner,appid),custom=0;CoverChoice chosen;memset(&chosen,0,sizeof(chosen));
    if(ok&&!GAME_ID_IS_STEAM(appid)){
        /* Other providers: their own key images (Epic: the portrait cover, the landscape hero), then SteamGridDB. */
        const ProviderOps *o=provider_for_game(appid);char refs[PROVIDER_ARTWORK_REFS][PROVIDER_REF_MAX];
        static const struct {int kind;uint8_t pick;} kinds[]={{COVER_KIND_DETAIL,NET_PICK_STEAM_1X},{COVER_KIND_HERO,NET_PICK_STEAM_HERO}};
        for(unsigned k=0;o&&k<2;++k){unsigned got=o->artwork_refs(owner,appid,kinds[k].kind,refs,PROVIDER_ARTWORK_REFS);
            for(unsigned i=0;i<got&&n<NETWORK_PICK_MAX;++i)if(strlen(refs[i])<COVER_CHOICE_REF){list[n].kind=kinds[k].pick;list[n].source=COVER_SOURCE_STEAM;memcpy(list[n].ref,refs[i],strlen(refs[i])+1);++n;}}
        sgdb=NET_SGDB_EMPTY;custom=!cover_choice_get(c->credential_directory,appid,&chosen);
        /* A game with a Steam AppID of its own (local games: steam_appid.txt or a match, docs/LOCAL_GAMES.md section 11):
         * SteamGridDB grids of that AppID; any other (Epic, GOG, a local game without one) or a typed "Szukaj inną nazwą…"
         * query: the grids of the SteamGridDB game its title matches (2026-10-29). */
        uint32_t steam=o&&o->steam_appid?o->steam_appid(appid):0;char key[SGDB_KEY_MAX+1],title[NETWORK_SGDB_QUERY];memset(title,0,sizeof(title));
        int keyed=n<NETWORK_PICK_MAX&&!sgdb_key_load(c->credential_directory,key);
        if(!keyed)sgdb=n<NETWORK_PICK_MAX?NET_SGDB_NO_KEY:NET_SGDB_EMPTY;
        else if(steam&&!query[0]){
            int rc=sgdb_grids(key,steam,grids,NETWORK_PICK_MAX-n,&count,&c->cancelled);
            sgdb=rc==SGDB_E_KEY?NET_SGDB_KEY_REFUSED:rc?NET_SGDB_ERROR:count?NET_SGDB_OK:NET_SGDB_EMPTY;
            for(unsigned i=0;!rc&&i<count&&n<NETWORK_PICK_MAX;++i){list[n].kind=NET_PICK_SGDB;list[n].source=COVER_SOURCE_SGDB;
                memcpy(list[n].ref,grids[i].url,sizeof(list[n].ref));memcpy(list[n].thumb,grids[i].thumb,sizeof(list[n].thumb));++n;}
            diag_emit(DIAG_STEAM_RESULT,38,rc<0?-rc:0);}
        else if(query[0]||title_of(c,appid,title,sizeof(title))){
            SgdbGame game;int outcome=SGDB_FIND_NONE;search=1;
            int rc=sgdb_find(key,query[0]?query:title,0,SGDB_PICK_WAIT_MS,&game,grids,NETWORK_PICK_MAX-n,&count,&outcome,&c->cancelled);
            sgdb=rc==SGDB_E_KEY?NET_SGDB_KEY_REFUSED:rc==SGDB_E_RATE?NET_SGDB_RATE:rc?NET_SGDB_ERROR:outcome==SGDB_FIND_NONE?NET_SGDB_NO_MATCH:count?NET_SGDB_OK:NET_SGDB_EMPTY;
            if(!rc&&outcome!=SGDB_FIND_NONE)memcpy(found,game.name,sizeof(found)<sizeof(game.name)?sizeof(found):sizeof(game.name));
            found[sizeof(found)-1]=0;
            for(unsigned i=0;!rc&&i<count&&n<NETWORK_PICK_MAX;++i){list[n].kind=NET_PICK_SGDB;list[n].source=COVER_SOURCE_SGDB;
                memcpy(list[n].ref,grids[i].url,sizeof(list[n].ref));memcpy(list[n].thumb,grids[i].thumb,sizeof(list[n].thumb));++n;}
            if(rc!=STEAM_IO_CANCELLED){diag_emit(DIAG_STEAM_RESULT,50,rc<0?-rc:0);if(!rc)diag_emit(DIAG_STEAM_RESULT,51,outcome);}
            secure_wipe(&game,sizeof(game));}
        else sgdb=NET_SGDB_NO_MATCH;   /* no title to search by */
        secure_wipe(key,sizeof(key));secure_wipe(title,sizeof(title));
    }else if(ok){
        static const struct {uint8_t kind;const char *path;} steam[]={{NET_PICK_STEAM_2X,"library_600x900_2x.jpg"},{NET_PICK_STEAM_1X,"library_600x900.jpg"},
            {NET_PICK_STEAM_PICS,NULL},{NET_PICK_STEAM_HEADER,"header.jpg"},{NET_PICK_STEAM_CAPSULE,"capsule_616x353.jpg"},{NET_PICK_STEAM_HERO,"library_hero.jpg"}};
        char pics[129];int has_pics=steam_artwork_lookup(owner,appid,pics)&&strcmp(pics,"library_600x900.jpg")&&strcmp(pics,"library_600x900_2x.jpg");
        for(unsigned i=0;i<sizeof(steam)/sizeof(steam[0]);++i){
            const char *path=steam[i].path?steam[i].path:has_pics?pics:NULL;if(!path||strlen(path)>=COVER_CHOICE_REF)continue;
            list[n].kind=steam[i].kind;list[n].source=COVER_SOURCE_STEAM;memcpy(list[n].ref,path,strlen(path)+1);++n;
        }
        char key[SGDB_KEY_MAX+1];int loaded=sgdb_key_load(c->credential_directory,key);
        if(!loaded){
            int rc=sgdb_grids(key,appid,grids,NETWORK_PICK_MAX-n,&count,&c->cancelled);
            sgdb=rc==SGDB_E_KEY?NET_SGDB_KEY_REFUSED:rc?NET_SGDB_ERROR:count?NET_SGDB_OK:NET_SGDB_EMPTY;
            for(unsigned i=0;!rc&&i<count&&n<NETWORK_PICK_MAX;++i){list[n].kind=NET_PICK_SGDB;list[n].source=COVER_SOURCE_SGDB;
                memcpy(list[n].ref,grids[i].url,sizeof(list[n].ref));memcpy(list[n].thumb,grids[i].thumb,sizeof(list[n].thumb));++n;}
            diag_emit(DIAG_STEAM_RESULT,38,rc<0?-rc:0);   /* SteamGridDB listing: 0 ok, else -STEAM_IO_* / 20 key / 21 response */
        }
        secure_wipe(key,sizeof(key));
        custom=!cover_choice_get(c->credential_directory,appid,&chosen);
    }
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==generation&&!cancelled(c)&&c->pick_appid==appid&&c->pick_generation==pick_generation&&c->pick_state==NET_PICK_LISTING){
        if(!ok)c->pick_state=NET_PICK_FAILED;
        else{
            c->pick_state=NET_PICK_READY;c->pick_sgdb=sgdb;c->pick_count=n;c->pick_custom=(uint8_t)custom;
            c->pick_search=(uint8_t)search;memcpy(c->pick_sgdb_title,found,sizeof(c->pick_sgdb_title));
            for(unsigned i=0;i<n;++i){c->pick[i].kind=list[i].kind;c->pick[i].source=list[i].source;c->pick[i].state=COVER_LOADING;
                memcpy(c->pick[i].ref,list[i].ref,sizeof(c->pick[i].ref));memcpy(c->pick[i].thumb,list[i].thumb,sizeof(c->pick[i].thumb));
                c->pick[i].chosen=(uint8_t)(custom&&chosen.source==list[i].source&&!strcmp(chosen.ref,list[i].ref));}
        }
        ++c->pick_revision;
    }else if(c->pick_appid==appid&&c->pick_generation==pick_generation&&c->pick_state==NET_PICK_LISTING&&cancelled(c))c->pick_state=NET_PICK_FAILED;
    c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);
    if(list)secure_wipe(list,NETWORK_PICK_MAX*sizeof(*list));memory_free(list);memory_free(grids);secure_wipe(query,sizeof(query));secure_wipe(found,sizeof(found));
}
/* One 180x270 preview of the picker (the SteamGridDB thumbnail, or the Steam asset itself). */
static void native_pick_preview(NetworkClient *c,unsigned generation){
    uint32_t appid;unsigned pick_generation;int index,source;char ref[COVER_CHOICE_REF];
    pthread_mutex_lock(&c->lock);appid=c->pick_appid;pick_generation=c->pick_generation;index=c->pick_index;
    source=index>=0&&(unsigned)index<c->pick_count?c->pick[index].source:0;
    memcpy(ref,index>=0&&(unsigned)index<c->pick_count?(source==COVER_SOURCE_SGDB?c->pick[index].thumb:c->pick[index].ref):"",sizeof(ref));
    pthread_mutex_unlock(&c->lock);
    unsigned char *body=NULL;size_t size=0;uint32_t *pixels=NULL;CoverDecodeInfo info={0};
    int rc=!source?STEAM_IO_PROTOCOL:choice_fetch(appid,source,ref,1,&c->cancelled,&body,&size);
    if(!rc&&!(pixels=memory_alloc(COVER_PIXELS*sizeof(uint32_t))))rc=STEAM_IO_LIMIT;
    if(!rc&&cover_image_decode_any(body,size,COVER_KIND_THUMB,pixels,&info))rc=STEAM_IO_PROTOCOL;
    memory_free(body);
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==generation&&!cancelled(c)&&c->pick_appid==appid&&c->pick_generation==pick_generation&&index>=0&&(unsigned)index<c->pick_count&&
       c->pick[index].state==COVER_LOADING){
        if(!rc){c->pick[index].pixels=pixels;pixels=NULL;c->pick[index].state=COVER_READY;
            c->pick[index].width=(uint16_t)(info.width>0?info.width:0);c->pick[index].height=(uint16_t)(info.height>0?info.height:0);}
        else c->pick[index].state=COVER_UNAVAILABLE;   /* e.g. the app has no such asset (404) */
        ++c->pick_revision;
    }
    c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);memory_free(pixels);
}
/* The apply job is still wanted (same login, not cancelled, not cleared): checked right before the choice is stored. */
static int apply_live(NetworkClient *c,unsigned generation,uint32_t appid){
    pthread_mutex_lock(&c->lock);int live=c->login_generation==generation&&!cancelled(c)&&c->apply_appid==appid&&c->apply_state==NET_APPLY_RUNNING;
    pthread_mutex_unlock(&c->lock);return live;
}
/* Apply / restore: decode the chosen (or Steam's default) image to the 420x630 master and the 180x270 thumbnail,
 * store both in the owner-bound disk caches and the choice in cover_choice, then swap the RAM thumbnail. */
static void native_cover_apply(NetworkClient *c,unsigned generation){
    char owner[PROVIDER_OWNER_MAX],ref[COVER_CHOICE_REF];uint32_t appid,index;int source;
    pthread_mutex_lock(&c->lock);appid=c->apply_appid;job_owner_locked(c,appid,owner);index=c->apply_index;source=c->apply_source;memcpy(ref,c->apply_ref,sizeof(ref));pthread_mutex_unlock(&c->lock);
    unsigned mw=0,mh=0;(void)cover_kind_size(COVER_KIND_DETAIL,&mw,&mh);
    uint32_t *master=memory_alloc((size_t)mw*mh*sizeof(uint32_t)),*thumb=memory_alloc(COVER_PIXELS*sizeof(uint32_t));
    int rc=0,stage=0,found=-1,restored_grid=0;CoverDecodeInfo decode={0};
    if(!master||!thumb)rc=STEAM_IO_LIMIT;
    else if(!native_cover_authorized(owner,appid))rc=STEAM_IO_PROTOCOL;
    else if(source==COVER_SOURCE_NONE&&auto_grid(c,appid,ref)){
        /* Restore of a GOG/Epic game while its automatic SteamGridDB cover is on: that grid is the default. */
        unsigned char *body=NULL;size_t size=0;
        rc=choice_fetch(appid,COVER_SOURCE_SGDB,ref,0,&c->cancelled,&body,&size);
        if(!rc&&(cover_image_decode_any(body,size,COVER_KIND_DETAIL,master,&decode)||cover_image_decode_any(body,size,COVER_KIND_THUMB,thumb,&decode)))rc=STEAM_IO_PROTOCOL;
        memory_free(body);
        if(!rc&&!apply_live(c,generation,appid))rc=STEAM_IO_CANCELLED;
        if(!rc&&cover_choice_remove(c->credential_directory,appid))rc=STEAM_IO_ERROR;
        if(!rc)restored_grid=1;
    }
    else if(source==COVER_SOURCE_NONE){
        /* Restore: Steam's default artwork, exactly as the normal jobs would fetch it. */
        rc=native_large_fetch(c,owner,appid,COVER_KIND_DETAIL,master,&stage,&decode,&found);
        unsigned char *body=NULL;size_t size=0;
        if(!rc)rc=artwork_cover(owner,appid,&c->cancelled,&body,&size);
        if(!rc&&decode_provider(appid,body,size,COVER_KIND_THUMB,thumb,&decode))rc=STEAM_IO_PROTOCOL;
        memory_free(body);
        if(!rc&&!apply_live(c,generation,appid))rc=STEAM_IO_CANCELLED;
        if(!rc&&cover_choice_remove(c->credential_directory,appid))rc=STEAM_IO_ERROR;
    }else{
        unsigned char *body=NULL;size_t size=0;
        rc=choice_fetch(appid,source,ref,0,&c->cancelled,&body,&size);
        if(!rc&&(cover_image_decode_any(body,size,COVER_KIND_DETAIL,master,&decode)||cover_image_decode_any(body,size,COVER_KIND_THUMB,thumb,&decode)))rc=STEAM_IO_PROTOCOL;
        memory_free(body);
        CoverChoice choice;memset(&choice,0,sizeof(choice));choice.appid=appid;choice.source=(uint8_t)source;memcpy(choice.ref,ref,sizeof(choice.ref));
        if(!rc&&!apply_live(c,generation,appid))rc=STEAM_IO_CANCELLED;
        if(!rc&&cover_choice_put(c->credential_directory,&choice))rc=STEAM_IO_ERROR;
    }
    /* The disk caches are read before the choice: an image that could not be stored must not leave the previous one
     * there (it would keep showing). Dropped instead; if even that fails the apply is reported as failed. */
    if(!rc){
        if(cover_cache_save_kind_if(c->credential_directory,owner,appid,COVER_KIND_DETAIL,master,native_cover_authorized)&&
           cover_cache_forget_kind(c->credential_directory,owner,appid,COVER_KIND_DETAIL))rc=STEAM_IO_ERROR;
        if(cover_cache_save_if(c->credential_directory,owner,appid,thumb,native_cover_authorized)&&
           cover_cache_forget_kind(c->credential_directory,owner,appid,COVER_KIND_THUMB))rc=STEAM_IO_ERROR;
        /* The automatic decision's record follows what the disk holds now: the grid again, or the player's/provider's image. */
        auto_mark(c,appid,restored_grid&&!rc?(uint8_t)(SGDB_APPLIED_THUMB|SGDB_APPLIED_MASTER):0);
    }
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==generation&&c->apply_appid==appid&&c->apply_state==NET_APPLY_RUNNING){
        if(!rc){
            unsigned slot=NETWORK_COVER_SLOTS;for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid)slot=i;
            if(slot==NETWORK_COVER_SLOTS)slot=cover_slot_locked(c);
            memory_free(c->covers[slot].pixels);c->covers[slot]=(CoverEntry){appid,++c->cover_clock,0,thumb,COVER_READY,0};thumb=NULL;++c->cover_revision;
            /* Details/carousel come again from the new master on the disk. */
            if(c->large_selected==appid&&c->large_state!=COVER_LOADING){memory_free(c->large_pixels);c->large_pixels=NULL;c->large_state=COVER_NONE;}
            for(unsigned i=0;i<8;++i)if(c->large_failed[i].appid==appid)c->large_failed[i].until=0;
            ++c->apply_epoch;c->apply_changed=appid;c->apply_state=NET_APPLY_DONE;
            if(c->pick_appid==appid){c->pick_custom=source!=COVER_SOURCE_NONE;for(unsigned i=0;i<c->pick_count;++i)c->pick[i].chosen=(uint8_t)(source&&i==index);++c->pick_revision;}
            diag_emit(DIAG_STEAM_RESULT,40,source);
        }else{c->apply_state=NET_APPLY_FAILED;diag_emit(DIAG_STEAM_RESULT,39,rc<0?-rc:0);}
        diag_emit(DIAG_COVER_RESULT,!rc?COVER_READY:COVER_UNAVAILABLE,native_phase(rc));
    }else if(c->apply_appid==appid&&c->apply_state==NET_APPLY_RUNNING)c->apply_state=NET_APPLY_FAILED;
    c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);
    secure_wipe(ref,sizeof(ref));memory_free(master);memory_free(thumb);
}
/* 180x270 thumbnail of appid into image (COVER_PIXELS): the disk cache first - public images, any account or none, also
 * of a provider that is signed out (docs/GAME_COVERS.md "Okładki na dysku") - else, only while owner may fetch it, the
 * chosen image or the provider's cover, then stored in the disk cache (Steam's default standing in for a chosen image
 * that is gone is not stored: the choice is tried again later). 0 or STEAM_IO_*; *stage 21 not authorized, 23 fetch,
 * 24 decode. Any worker thread (the images worker, the cover fetchers). */
static int thumb_fetch(NetworkClient *c,const char *owner,uint32_t appid,atomic_int *cancel,uint32_t *image,int *disk_hit,int *stage,CoverDecodeInfo *decode){
    *disk_hit=0;*stage=0;
    /* GOG/Epic without a chosen cover: the automatic SteamGridDB cover first (it also takes the grid back off when off). */
    {CoverChoice none;if(auto_provider(appid)&&cover_choice_get(c->credential_directory,appid,&none)==1&&!auto_cover(c,owner,appid,COVER_KIND_THUMB,cancel,image,decode,disk_hit))return 0;}
    if(!cover_cache_load(c->credential_directory,owner,appid,image)){*disk_hit=1;return 0;}
    if(!native_cover_authorized(owner,appid)){*stage=21;return STEAM_IO_PROTOCOL;}
    unsigned char *body=NULL;size_t size=0;CoverChoice choice;int chosen=!cover_choice_get(c->credential_directory,appid,&choice),fallback=0;
    int rc=chosen?choice_fetch(appid,choice.source,choice.ref,0,cancel,&body,&size):artwork_cover(owner,appid,cancel,&body,&size);
    /* The chosen image is gone (404/410): the provider's default, not cached - the choice is tried again later. */
    if(chosen&&rc==STEAM_IO_NOT_FOUND){chosen=0;fallback=1;memory_free(body);body=NULL;size=0;rc=artwork_cover(owner,appid,cancel,&body,&size);}
    if(rc)*stage=23;
    if(!rc&&(chosen?cover_image_decode_any(body,size,COVER_KIND_THUMB,image,decode):decode_provider(appid,body,size,COVER_KIND_THUMB,image,decode))){rc=STEAM_IO_PROTOCOL;*stage=24;}
    memory_free(body);
    if(!rc&&!fallback)(void)cover_cache_save_if(c->credential_directory,owner,appid,image,native_cover_authorized);
    return rc;
}
/* Konto Steam (docs/STEAM_LIBRARY_SYNC.md): the step of the running library sync and its counts reach NetworkStatus
 * (sync_step, sync_fetched/sync_total) while that sync is the current one. Counts only. */
_Static_assert(STEAM_SYNC_CONNECT==NET_SYNC_CONNECT&&STEAM_SYNC_LICENSES==NET_SYNC_LICENSES&&STEAM_SYNC_APPS==NET_SYNC_APPS&&
               STEAM_SYNC_PLAYTIME==NET_SYNC_PLAYTIME&&STEAM_SYNC_OWNED==NET_SYNC_OWNED,"Steam sync steps are network steps");
typedef struct {NetworkClient *client;unsigned generation;} SyncProgress;
/* A failed family query is not a revocation. Merge only this sign-in's previously
 * committed family games. Never replace the disk cache if this copy failed. */
static int retain_shared(SyncProgress *p,MetadataSnapshot *d){
    NetworkClient *c=p->client;int added=0;
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==p->generation&&c->steam_committed&&network_steam_known(&c->status))
        added=library_retain_family(&d->apps,&d->count,c->owned_apps,(uint32_t)c->owned_capacity,d->playtime_ready,d->family_allowed,d->family_allowed_count);
    pthread_mutex_unlock(&c->lock);
    if(added>0){
        LibraryMergeStats stats;library_merge_stats(d->apps,d->count,&stats);
        memcpy(d->counts,stats.counts,sizeof(d->counts));memcpy(d->playtime_counts,stats.playtime_counts,sizeof(d->playtime_counts));d->missing_names=stats.missing_names;
    }
    return added;
}
/* Make the complete personal library browsable before the first optional CM
 * request. The final transaction alone updates disk and ends the refresh. */
static void personal_preview(void *context,const MetadataSnapshot *personal){
    SyncProgress *p=context;NetworkClient *c=p->client;MetadataSnapshot d=*personal;CatalogBuild b={0};
    d.apps=memory_alloc((d.count?d.count:1)*sizeof(*d.apps));if(!d.apps)return;
    if(d.count)memcpy(d.apps,personal->apps,d.count*sizeof(*d.apps));
    if(retain_shared(p,&d)>=0&&!catalog_build(c,PROVIDER_STEAM,d.apps,d.count,&b)){
        pthread_mutex_lock(&c->lock);
        if(c->login_generation==p->generation&&!cancelled(c)&&c->ownership_loading&&network_steam_known(&c->status)&&
           !apply_metadata_locked(c,&d,PROVIDER_STEAM,&b,0)){
            c->status.refresh_state=REFRESH_LOADING;c->status.family_state=NET_FAMILY_CHECKING;
        }
        pthread_mutex_unlock(&c->lock);
    }
    catalog_build_release(&b);memory_free(d.apps);
}
static void sync_progress(void *context,unsigned step,uint32_t done,uint32_t total){
    SyncProgress *p=context;NetworkClient *c=p->client;if(step>=NET_SYNC_COUNT)return;
    pthread_mutex_lock(&c->lock);
    if(c->login_generation==p->generation&&c->ownership_loading&&(c->status.sync_step!=step||c->status.sync_fetched!=done||c->status.sync_total!=total)){
        c->status.sync_step=step;c->status.sync_fetched=done;c->status.sync_total=total;++c->status.revision;}
    pthread_mutex_unlock(&c->lock);
}
static void perform_native(NetworkClient *c,int mode,unsigned generation,const char *attempt){
    uint64_t start=np_milliseconds();int rc=0;
    if(mode==21){native_pick_list(c,generation);return;}
    if(mode==23){native_pick_preview(c,generation);return;}
    if(mode==22){native_cover_apply(c,generation);return;}
    if(mode==20){
        /* Large cover: master 420x630 (details, carousel derived) or hero 960x310, disk cache first. */
        char owner[PROVIDER_OWNER_MAX];uint32_t appid;int kind;pthread_mutex_lock(&c->lock);appid=c->large_job;job_owner_locked(c,appid,owner);kind=c->large_job_kind;pthread_mutex_unlock(&c->lock);
        int master=kind==COVER_KIND_HERO?COVER_KIND_HERO:COVER_KIND_DETAIL,stage=0,disk_hit=0,found=-1;unsigned mw=0,mh=0,ow=0,oh=0;
        uint32_t *image=NULL,*out=NULL;CoverDecodeInfo decode={0};CoverChoice choice;
        (void)cover_kind_size(master,&mw,&mh);
        /* The disk first (public images, also of a signed-out provider); the network only for an authorized owner. */
        if(cover_kind_size(kind,&ow,&oh)||!(image=memory_alloc((size_t)mw*mh*sizeof(uint32_t)))){rc=STEAM_IO_LIMIT;stage=32;}
        else if(master==COVER_KIND_DETAIL&&auto_provider(appid)&&cover_choice_get(c->credential_directory,appid,&choice)==1&&
                !auto_cover(c,owner,appid,COVER_KIND_DETAIL,&c->cancelled,image,&decode,&disk_hit)){}   /* the automatic SteamGridDB cover */
        else if(!cover_cache_load_kind(c->credential_directory,owner,appid,master,image))disk_hit=1;
        else if(!native_cover_authorized(owner,appid)){rc=STEAM_IO_PROTOCOL;stage=31;}
        else if(master==COVER_KIND_DETAIL&&!cover_choice_get(c->credential_directory,appid,&choice)){
            /* The player's cover (choice) instead of Steam's default; the hero background stays Steam's. */
            unsigned char *body=NULL;size_t size=0;
            rc=choice_fetch(appid,choice.source,choice.ref,0,&c->cancelled,&body,&size);if(rc)stage=33;
            if(!rc&&cover_image_decode_any(body,size,master,image,&decode)){rc=STEAM_IO_PROTOCOL;stage=34;}
            memory_free(body);
            if(!rc)(void)cover_cache_save_kind_if(c->credential_directory,owner,appid,master,image,native_cover_authorized);
            /* The chosen image is gone (deleted grid, unpublished asset): Steam's default, not cached - the choice is tried again later. */
            else if(rc==STEAM_IO_NOT_FOUND){stage=0;rc=native_large_fetch(c,owner,appid,master,image,&stage,&decode,&found);}
        }
        else{
            rc=native_large_fetch(c,owner,appid,master,image,&stage,&decode,&found);
            if(!rc)(void)cover_cache_save_kind_if(c->credential_directory,owner,appid,master,image,native_cover_authorized);
        }
        if(!rc&&kind==COVER_KIND_CAROUSEL){
            if(!(out=memory_alloc((size_t)ow*oh*sizeof(uint32_t)))||cover_image_resample(image,mw,mh,out,ow,oh)){rc=STEAM_IO_LIMIT;stage=32;memory_free(out);out=NULL;}
            memory_free(image);image=NULL;
        }else if(!rc){out=image;image=NULL;}
        pthread_mutex_lock(&c->lock);
        if(c->login_generation==generation&&!cancelled(c)&&c->large_selected==appid&&c->large_kind==kind&&c->large_state==COVER_LOADING){
            if(!rc){memory_free(c->large_pixels);c->large_pixels=out;out=NULL;c->large_state=COVER_READY;}
            else{c->large_state=COVER_UNAVAILABLE;large_fail_locked(c,appid,kind);}
            diag_emit(DIAG_STEAM_RESULT,30,disk_hit);
            if(found>=0)diag_emit(DIAG_STEAM_RESULT,35,found);
            if(rc)diag_emit(DIAG_STEAM_RESULT,stage,-rc);
            if(stage==34){diag_emit(DIAG_STEAM_RESULT,36,decode.reason);diag_emit(DIAG_STEAM_RESULT,37,(int)decode.detail);}
            diag_emit(DIAG_COVER_RESULT,!rc?COVER_READY:COVER_UNAVAILABLE,native_phase(rc));
        }else if(c->large_job==appid&&c->large_selected==appid&&c->large_kind==kind&&c->large_state==COVER_LOADING)c->large_state=COVER_NONE; /* cancelled: asked again */
        c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);memory_free(image);memory_free(out);return;
    }
    if(mode==19){
        char owner[PROVIDER_OWNER_MAX];uint32_t appid;pthread_mutex_lock(&c->lock);appid=c->cover_job;job_owner_locked(c,appid,owner);pthread_mutex_unlock(&c->lock);
        uint32_t *image=memory_alloc(COVER_PIXELS*sizeof(uint32_t));int disk_hit=0,failure_stage=0;CoverDecodeInfo decode={0};
        if(!image){rc=STEAM_IO_LIMIT;failure_stage=22;}
        else rc=thumb_fetch(c,owner,appid,&c->cancelled,image,&disk_hit,&failure_stage,&decode);
        pthread_mutex_lock(&c->lock);
        if(c->login_generation==generation&&!cancelled(c)){
            if(!rc){cover_store_locked(c,appid,image,COVER_READY,0,0);image=NULL;}
            else {cover_failure_locked(c,appid);for(unsigned i=0;i<NETWORK_COVER_SLOTS;++i)if(c->covers[i].appid==appid)c->covers[i].until=0;}
            diag_emit(DIAG_STEAM_RESULT,20,disk_hit);
            /* Optional artwork failure must not classify an otherwise healthy
             * session as an application error. Preserve only fixed IO codes. */
            if(rc)diag_emit(DIAG_STEAM_RESULT,failure_stage,-rc);
            if(failure_stage==24){diag_emit(DIAG_STEAM_RESULT,25,decode.reason);diag_emit(DIAG_STEAM_RESULT,26,decode.format);diag_emit(DIAG_STEAM_RESULT,27,(int)decode.detail);}
            diag_emit(DIAG_COVER_RESULT,!rc?COVER_READY:COVER_UNAVAILABLE,native_phase(rc));
        }
        c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);memory_free(image);return;
    }
    const ProviderOps *ops=c->provider_ops;
    if(!c->provider)c->provider=ops->create(&c->cancelled,c->credential_directory);
    if(!c->provider)rc=STEAM_IO_LIMIT;
    if(!rc&&mode!=18&&np_init())rc=STEAM_IO_ERROR;
    if(!rc&&(mode==11||mode==16)){int restored;
        if(mode==11&&ops->restore_saved){
            /* O1 (docs/research/PEERS_2026-12-12.md): the saved owner and its cached library first, then the CM (up to
             * 30 s): the same job, generation, logout and owner checks as the end of this job (load_metadata). */
            restored=ops->restore_saved(c->provider);
            if(restored==2){   /* read now: shown first; an earlier one keeps its retry schedule (login_poll below) */
                ProviderStatus early;native_state(c,&early);
                pthread_mutex_lock(&c->lock);
                int ok=early.state==7&&early.owner[0]&&c->login_generation==generation&&!cancelled(c)&&c->status.logout_state==LOGOUT_NONE&&!c->logout_requested;
                if(ok){native_publish_locked(c,&early,attempt);++c->status.revision;}
                pthread_mutex_unlock(&c->lock);native_wipe_state(&early);
                if(ok)load_metadata(c,native_cache_binding,generation);
                /* Logout, a new sign-in or cancel while the cache was read: no CM logon for this job. */
                pthread_mutex_lock(&c->lock);
                ok=ok&&c->login_generation==generation&&!cancelled(c)&&c->status.logout_state==LOGOUT_NONE&&!c->logout_requested;
                pthread_mutex_unlock(&c->lock);
                restored=ok?ops->reconnect(c->provider):0;
            }
        }else restored=ops->restore(c->provider);
        if(restored==1)mode=18;else if(restored<0)rc=restored;}
    if(!rc&&mode==18){
        rc=ops->logout(c->provider);
        /* The account's library goes; covers (public images, docs/GAME_COVERS.md "Okładki na dysku") and cover choices
         * (the player's decision) stay, as do the titles of installed games (titles.bin). */
        if(metadata_cache_clear(c->credential_directory))rc=STEAM_IO_ERROR;
        if(!rc&&ops->finish_logout(c->provider))rc=STEAM_IO_ERROR;
        diag_emit(rc?DIAG_METADATA_FAILED:DIAG_METADATA_CLEARED,rc?3:0,rc?(errno?errno:EIO):0);
    }
    if(!rc){
        if(mode==0)rc=ops->probe?ops->probe(&c->cancelled):0;
        else if(mode==8)rc=ops->login_begin(c->provider);
        else if(mode==9||mode==11)rc=ops->login_poll(c->provider);
        else if(mode==10||mode==17)ops->login_cancel(c->provider);
        else if(mode==16)rc=ops->reconnect(c->provider);
    }
    if(mode>=12&&mode<=15&&!rc){
        SyncProgress progress={c,generation};if(ops->library_progress)ops->library_progress(c->provider,sync_progress,&progress);
        SteamNative *native=provider_steam_native(c->provider);
        steam_native_set_preview(native,personal_preview,&progress);
        MetadataSnapshot data={0};rc=ops->library(c->provider,&data);CatalogBuild build={0};
        steam_native_set_preview(native,NULL,NULL);
        int retained=!rc&&data.family_unavailable?retain_shared(&progress,&data):0;
        if(!rc&&data.family_unavailable)diag_emit(DIAG_CATALOG_BREAKDOWN,80,retained<0?0:retained);
        memory_free(data.family_allowed);data.family_allowed=NULL;
        if(ops->library_progress)ops->library_progress(c->provider,NULL,NULL);
        if(!rc)sync_progress(&progress,NET_SYNC_SAVE,0,0);   /* the catalog is built and saved to metadata.bin */
        if(!rc&&catalog_build(c,(unsigned)ops->id,data.apps,data.count,&build))rc=STEAM_IO_LIMIT;
        pthread_mutex_lock(&c->lock);int valid=c->login_generation==generation&&!cancelled(c)&&c->ownership_loading;pthread_mutex_unlock(&c->lock);
        if(!valid&&!rc)rc=STEAM_IO_CANCELLED;
        int error=0;ProviderStatus state;native_state(c,&state);char owner[sizeof(c->metadata_owner)];memcpy(owner,state.owner,sizeof(owner));owner[sizeof(owner)-1]=0;native_wipe_state(&state);
        if(!rc&&retained>0){
            SteamArtwork *art=memory_calloc(data.count,sizeof(*art));
            if(art){for(uint32_t i=0;i<data.count;++i){
                art[i].appid=data.apps[i].appid;
                if(!steam_artwork_lookup(owner,art[i].appid,art[i].path))strcpy(art[i].path,"library_600x900.jpg");
            }if(steam_artwork_replace(owner,art,data.count))memory_free(art);}
        }
        if(!rc)error=retained<0?ENOMEM:metadata_cache_save(c->credential_directory,owner,native_cache_binding,&data)?(errno?errno:EIO):0;
        pthread_mutex_lock(&c->lock);
        if(c->login_generation==generation&&!cancelled(c)&&c->ownership_loading){
            if(!rc&&apply_metadata_locked(c,&data,(unsigned)ops->id,&build,0))rc=STEAM_IO_LIMIT;
            if(!rc){c->ownership_loading=0;c->ownership_cooldown=0;c->status.metadata_error=error;c->metadata_checked=1;
                memcpy(c->metadata_owner,owner,sizeof(c->metadata_owner));memcpy(c->metadata_binding,native_cache_binding,sizeof(c->metadata_binding));
                diag_emit(error?DIAG_METADATA_FAILED:DIAG_METADATA_SAVED,error?2:(int)data.count,error);diag_emit(DIAG_CATALOG_COMPLETE,(int)data.count,(int)data.packages);
            }else if(rc!=STEAM_IO_CANCELLED){
                int failure=rc==STEAM_IO_PROTOCOL?LIBERR_INCOMPLETE:rc==STEAM_IO_CERTIFICATE?LIBERR_CERTIFICATE:rc==STEAM_IO_LIMIT?LIBERR_MEMORY:LIBERR_STEAM;
                if((rc==STEAM_IO_ERROR||rc==STEAM_IO_TIMEOUT||rc==STEAM_IO_DNS)&&c->status.licenses_retries<LIBRARY_MAX_RETRIES){
                    ++c->status.licenses_retries;c->ownership_next=np_milliseconds()+(1000u<<c->status.licenses_retries);c->status.licenses_retry_seconds=(1000u<<c->status.licenses_retries)/1000;c->status.licenses_failure=failure;c->status.licenses_error=native_phase(rc);
                }else library_fail_locked(c,failure,native_phase(rc));
            }
        }
        pthread_mutex_unlock(&c->lock);catalog_build_release(&build);memory_free(data.apps);
    }
    ProviderStatus state;native_state(c,&state);
    if(rc&&mode>=12&&mode<=15&&state.state!=8&&c->provider){ops->interrupt(c->provider);native_state(c,&state);}
    if(state.state==8&&c->provider){ops->login_poll(c->provider);int error=metadata_cache_clear(c->credential_directory)?(errno?errno:EIO):0;if(!error&&ops->finish_logout(c->provider))error=errno?errno:EIO;diag_emit(error?DIAG_METADATA_FAILED:DIAG_METADATA_CLEARED,error?3:0,error);}
    if(rc&&mode==8){if(c->provider)ops->login_cancel(c->provider);state.state=9;}
    if(rc&&mode==9&&state.state==1){ops->login_cancel(c->provider);state.state=9;}
    pthread_mutex_lock(&c->lock);
    int valid=c->login_generation==generation&&!cancelled(c);
    if(valid){
        if(state.state==8)library_auth_locked(c,0);
        if(mode==18){wipe_account_locked(c,rc?LOGOUT_ERROR:LOGOUT_COMPLETE);c->status.metadata_error=rc?EIO:0;}
        else if(mode>=8){if(mode==8)c->status.logout_state=LOGOUT_NONE;native_publish_locked(c,&state,attempt);}
        c->status.native_backend=1;native_storage_locked(c);c->status.pairing=PAIR_GRANTED;
        c->status.phase=native_phase(rc);c->status.result=rc;c->status.elapsed_ms=(uint32_t)(np_milliseconds()-start);
        if(mode<8){c->status.auth_present=1;c->status.auth_state=state.state;}
    }
    if(!valid&&mode>=12&&mode<=15&&(state.state==3||state.state==7)&&!c->logout_requested&&!c->pending_start){c->session_watch=1;c->session_next=np_milliseconds()+1000;c->session_deadline=0;}
    ++c->status.revision;pthread_mutex_unlock(&c->lock);
    int state_signed_in=state.state==3||(state.state==7&&c->status.auth_steam_id[0]);native_wipe_state(&state);
    if(valid&&state_signed_in&&((mode>=8&&mode<=11)||mode==16))load_metadata(c,native_cache_binding,generation);   /* 16: reconnect after an error */
    pthread_mutex_lock(&c->lock);c->status.busy=0;++c->status.revision;pthread_mutex_unlock(&c->lock);
}
/* Native calls (network_native_call): CM operations requested by other
 * threads (download manager, Cloud) run here, between jobs, on the thread
 * that owns SteamNative. Only for the signed-in expected owner; the worker's
 * cancel flag is re-armed like for a queued job. */
static int native_call_ready_locked(NetworkClient *c,const NetworkNativeCall *call){
    if(atomic_load(&c->stopping)||!c->provider||c->provider_ops->id!=PROVIDER_STEAM)return 0;   /* Steam-typed calls (SteamNative) */
    if(c->status.auth_state!=3||c->status.logout_state!=LOGOUT_NONE||c->logout_requested||c->pending_start)return 0;
    if(call->owner[0]&&strcmp(call->owner,c->status.auth_steam_id))return 0;
    atomic_store(&c->cancelled,0);return 1;
}
/* A call that dropped the CM session (timeout/cancel/stream error interrupt
 * it, state 7; or logoff, state 8) reports OFFLINE: its partial result is not
 * trusted and the session watch (mode 11) reconnects or signs out. */
static int perform_native_call(NetworkClient *c,NetworkNativeCall *call){
    int rc=np_init()?STEAM_IO_ERROR:call->run(call->context,provider_steam_native(c->provider));
    ProviderStatus state;native_state(c,&state);int signed_in=state.state==3;native_wipe_state(&state);
    if(!signed_in){
        pthread_mutex_lock(&c->lock);
        if(!c->logout_requested&&c->status.logout_state==LOGOUT_NONE){c->session_watch=1;c->session_next=np_milliseconds();c->session_deadline=0;}
        ++c->status.revision;pthread_mutex_unlock(&c->lock);
        if(rc)rc=NETWORK_CALL_OFFLINE;
    }
    return rc;
}
