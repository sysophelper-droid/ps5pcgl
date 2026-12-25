/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "workshop_internal.h"
#include "host/core/shc.h"
#include "runtime/pw_online.h"
#include "diagnostics.h"
#include "menu.h"
#ifdef SO_TEST_FORK
#include "pw_children_helper.h"
#endif
#include "steam_cdn.h"
#include <assert.h>
#include <time.h>

#define OWNER UINT64_C(76561198000000001)
#define FRIEND (OWNER+1)
#define APP 440
#define SLICE(a) (SteamSlice){(const unsigned char *)(a),sizeof(a)-1}
#define MSG(w) (SteamSlice){(w).data,(w).size}
static const char *package,*manifest;
static int denied,fault,requests,changes,notifications;
static SteamNative session;
static atomic_int cancel;
static unsigned char answer[8192];
static SteamSlice page;
static int file(const char *path,uint64_t at,size_t max,unsigned char **out,size_t *size)
{
    FILE *f=fopen(path,"rb");assert(f);
    assert(!fseek(f,0,SEEK_END));long len=ftell(f);assert(len>=0&&at<(uint64_t)len);
    *size=(size_t)(len-at);if(*size>max)*size=max;
    *out=memory_alloc(*size+1);assert(*out);(*out)[*size]=0;
    assert(!fseek(f,at,SEEK_SET));assert(fread(*out,1,*size,f)==*size);fclose(f);return 0;
}
static void put(const char *path,const char *s)
{
    FILE *f=fopen(path,"wb");assert(f);assert(fputs(s,f)>=0);assert(!fclose(f));
}
void diag_emit(diag_event event,int result,int err){(void)event;(void)result;(void)err;}
int steam_native_ready(SteamNative *s){return s!=&session||s->status.state!=3||atomic_load(&cancel);}
int steam_native_keepalive(SteamNative *s){return steam_native_ready(s);}
int steam_native_owns_app(SteamNative *s,uint32_t app){return !denied&&s==&session&&app==APP;}
int steam_http_get(const char *host,const char *path,size_t max,atomic_int *c,unsigned char **out,size_t *size,int *status)
{
    assert(!strcmp(host,"client-update.akamai.steamstatic.com")&&!strcmp(path,"/steam_client_win64"));
    assert(c==&cancel);*status=200;return file(manifest,0,max,out,size);
}
int steam_http_get_persistent(const char *host,const char *path,const char *accept,const char *headers,size_t max,atomic_int *c,
                              unsigned char **out,size_t *size,int *status)
{
    (void)accept;assert(c==&cancel);int ugc=!strcmp(host,"cdn.steamusercontent.com");
    assert(ugc||(!strcmp(host,"client-update.akamai.steamstatic.com")&&!strncmp(path,"/bins_win64.zip.",16)));
    uint64_t lo,hi;assert(sscanf(headers,"Range: bytes=%" SCNu64 "-%" SCNu64,&lo,&hi)==2&&hi-lo+1==max);
    *status=206;file(ugc?"legacy":package,lo,max,out,size);
    if(fault)(*out)[0]^=1;return 0;
}
int steam_cm_send(SteamCM *cm,unsigned kind,SteamSlice msg,uint64_t id,const char *method)
{
    assert(cm==session.cm&&!id&&!method);uint64_t v=0;
    if(kind==716){assert(sr_u64(msg,1,&v)==1&&(v==1||v==7));++changes;}
    else {assert(kind==815&&sr_u64(msg,2,&v)==1&&v==FRIEND);++requests;}
    return 0;
}
int steam_cm_request(SteamCM *cm,unsigned kind,SteamSlice msg,const char *method,unsigned ms,SteamSlice *out,int *result)
{
    uint64_t owner=0,app=0;char type[64];assert(cm==session.cm&&kind==151&&ms&&
        !strcmp(method,"PublishedFile.GetUserFiles#1")&&sr_u64(msg,1,&owner)==1&&owner==OWNER&&
        sr_u64(msg,2,&app)==1&&app==APP&&sr_string(msg,6,type,sizeof(type))==1&&!strcmp(type,"mysubscriptions"));
    *out=page;*result=1;return 0;
}
void steam_cm_forget_reply(SteamCM *cm){assert(cm==session.cm);}
int steam_cm_broken(const SteamCM *cm){(void)cm;return 0;}
int steam_native_app_info_text_ex(SteamNative *s,uint32_t app,unsigned char **text,size_t *n,int reuse)
{
    assert(s==&session&&app==APP&&reuse);
    const char vdf[]="\"appinfo\" {\"depots\" {\"workshopdepot\" \"7001\"}}";
    *n=sizeof(vdf);*text=memory_alloc(*n);memcpy(*text,vdf,*n);return 0;
}
int steam_native_depot_key(SteamNative *s,uint32_t app,uint32_t depot,unsigned char key[32],int *result)
{
    assert(s==&session&&app==APP&&depot==7001);(void)result;
    const char *hex="44CE5C5297A415A1A6F69C856037A5A2FDD82CD474FA659EDFB4D59B2ABC55FC";
    for(unsigned i=0;i<32;++i)assert(sscanf(hex+2*i,"%2hhx",key+i)==1);
    return 0;
}
int steam_native_manifest_code(SteamNative *s,uint32_t app,uint32_t id,uint64_t gid,const char *branch,uint64_t *code,int *er)
{assert(s==&session&&app==APP&&id==7001&&gid==333&&!branch&&!er);*code=7;return 0;}
int steam_native_cdn_servers(SteamNative *s,SteamCdnServer *out,unsigned cap,unsigned *count)
{assert(s==&session&&cap&&out);*count=1;return 0;}
SteamCdn *fake_create(const SteamCdnServer *s,atomic_int *c){assert(s&&c==&cancel);return (SteamCdn *)&session;}
void fake_destroy(SteamCdn *cdn){assert(cdn==(SteamCdn *)&session);}
int fake_get(SteamCdn *c,const char *path,size_t limit,unsigned char **out,size_t *n,int *status)
{
    assert(c==(SteamCdn *)&session);*status=200;
    int chunk=strstr(path,"/chunk/")!=NULL;file(chunk?"chunk":"depot",0,limit,out,n);
    if(fault&&chunk)(*out)[0]^=1;
    return 0;
}
uint64_t np_milliseconds(void){return 1;}
void steam_cm_destroy(SteamCM *cm){(void)cm;assert(0);}
static int notify(const char *msg){assert(msg&&*msg);notifications++;return 0;}
#define HANDOFF "prefix/drive_c/ps5pcgl/"
#define WS "prefix/" SO_WS "/"
#define ITEM WS "content/440/"
static void check_channel(const char *prefix)
{
    PwOnline channel;assert(!pw_online_begin(&channel,prefix));
    assert(!pw_online_ready(&channel,0));
    put(HANDOFF "steam-host.ready","failed denied\n");assert(!pw_online_ready(&channel,0));
    put(HANDOFF "steam-host.ready","ok\n");assert(pw_online_ready(&channel,0)&&!pw_online_ready(&channel,2));
    put(HANDOFF "steam-host.ready.say","Achievement\n");
    put(HANDOFF "steam-host.ready.ask","42 15 Invitation\n");
    pw_online_poll(&channel,1,1,notify);assert(notifications==2&&channel.open==42);
    pw_online_poll(&channel,100,1,notify);assert(channel.open==42);
    pw_online_poll(&channel,110,0,notify);pw_online_poll(&channel,120,1,notify);
    assert(!channel.open);
    unsigned char *data;size_t n;uint64_t id;int accepted;
    file(HANDOFF "steam-host.ready.answer",0,256,&data,&n);
    assert(ShcParseAnswer((char *)data,n,&id,&accepted)&&id==42&&accepted);memory_free(data);
    put(HANDOFF "steam-host.ready.ask","43 1 Again\n");
    pw_online_poll(&channel,300,0,notify);pw_online_poll(&channel,1300,1,notify);
    file(HANDOFF "steam-host.ready.answer",0,256,&data,&n);
    assert(ShcParseAnswer((char *)data,n,&id,&accepted)&&id==43&&!accepted);memory_free(data);
    pw_online_end(&channel);assert(access(HANDOFF "steam-host.ready.say",F_OK));
}
static SoFriends *friends(void)
{
    SoFriends *f=so_friends_create(OWNER);assert(f);
    unsigned char buf[512],sub[256];SteamWriter w,m;
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,FRIEND);sw_var(&m,2,3);
    sw_init(&w,buf,sizeof(buf));sw_bytes(&w,2,m.data,m.size);
    assert(so_friends_event(f,FRIEND,767,MSG(w))==SO_AUTH);
    assert(!so_friends_event(f,OWNER,767,MSG(w)));
    assert(!so_friends_flush(f,&session,1)&&!so_friends_flush(f,&session,1)&&requests==1&&changes==1);
    assert(!so_friends_flush(f,&session,0)&&changes==2);
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,FRIEND);sw_var(&m,2,1);sw_var(&m,3,APP);
    sw_string(&m,15,"A\nB");sw_string(&m,55,"Test");sw_fixed(&m,73,1234);
    sw_init(&w,buf,sizeof(buf));sw_bytes(&w,2,m.data,m.size);
    assert(!so_friends_event(f,OWNER,766,MSG(w)));
    assert(so_friends_event(f,OWNER,767,SLICE("\x12\x06\x00"))==SO_FORMAT);
    size_t n;const SoFriend *p=so_friends_list(f,&n);
    assert(n==1&&p->id==FRIEND&&!strcmp(p->name,"A B")&&p->lobby==1234);
    return f;
}
static void check_launch(const char *base,const char *parent)
{
    unsigned char buf[512];SteamWriter w;SoAccount a;
    sw_init(&w,buf,sizeof(buf));sw_string(&w,3,session.token);sw_string(&w,6,"user");
    assert(so_account_from_poll(&a,MSG(w),FRIEND)==SO_AUTH&&!a.name[0]);
    assert(!so_account_from_poll(&a,MSG(w),OWNER));
    assert(!so_account_store(parent,&a));so_account_clear(&a);
    assert(so_account_load(parent,FRIEND,&a)==SO_AUTH&&!a.name[0]);
    assert(!so_account_load(parent,OWNER,&a)&&!strcmp(a.name,"user"));
    assert(!so_account_store(parent,NULL));
    SoFriends *f=friends();
    SoMenu menu={.owner=OWNER,.app=APP};const char *prompt=NULL;
    assert(so_menu_change(&menu,SO_MENU_MODE,0,&prompt)==1&&prompt&&menu.options.mode==SO_OFF);
    assert(!so_menu_change(&menu,SO_MENU_MODE,1,&prompt)&&menu.options.mode==SO_ONLINE);
    assert(so_menu_change(&menu,SO_MENU_KEEP,0,&prompt)==1&&prompt&&!menu.options.keep);
    assert(!so_menu_change(&menu,SO_MENU_KEEP,1,&prompt)&&!so_menu_row(&menu,SO_MENU_CHAIN).enabled);
    const SoFriend *friend=so_friends_list(f,NULL);
    assert(!so_menu_friend(&menu,OWNER,friend,1)&&menu.social.join_friend==FRIEND);
    assert(!so_menu_friend(&menu,OWNER,friend,0)&&menu.social.count==1);
    assert(!so_menu_friend(&menu,OWNER,friend,0)&&!menu.social.count);
    assert(!so_menu_change(&menu,SO_MENU_MODE,0,&prompt)&&!menu.social.join_friend&&!menu.options.keep);
    menu.ceg=1;
    assert(!so_menu_change(&menu,SO_MENU_MODE,1,&prompt)&&menu.options.mode==SO_CEG&&!so_menu_row(&menu,SO_MENU_INVITES).enabled);
    char prefix[256];snprintf(prefix,sizeof(prefix),"%s/prefix",base);
    SoLaunch l={.account=&a,.prefix=prefix,.parent=parent,.installdir="Example",.language="polish",.friends=f,
        .options={.mode=SO_ONLINE,.keep=1,.invites=SO_ASK,.polish=1,.invisible=1},
        .social={.join_friend=FRIEND,.count=2,.invites={FRIEND,FRIEND}},.caps=RUNTIME_CAP_CHILD_PROCESSES};
    RuntimeLaunchSpec spec;runtime_spec_init(&spec);spec.appid=APP;strcpy(spec.name,"Game");strcpy(spec.executable,"foo.exe");
    snprintf(spec.install_dir,sizeof(spec.install_dir),"%s/game",base);
    SoCeg scan;
    assert(!so_ceg_scan(spec.install_dir,&scan)&&scan.count==1&&!strcmp(scan.paths[0],"foo.exe"));
    assert(!so_get_options(parent,APP,&l.options)&&l.options.mode==SO_OFF);
    l.options=(SoOptions){.mode=SO_ONLINE,.keep=1,.invites=SO_ASK,.polish=1,.invisible=1};
    assert(!so_set_options(parent,APP,&l.options));
    assert(!so_get_options(parent,APP,&l.options)&&l.options.keep);
    spec.env_count=1;strcpy(spec.env[0],"PW_CHILDREN=0");
    assert(so_prepare(&session,&l,&spec)==SO_CONFLICT&&spec.env_count==1);
    spec.env_count=0;denied=1;assert(so_prepare(&session,&l,&spec)==SO_AUTH);denied=0;
    assert(access(HANDOFF "online-session.txt",F_OK));
    assert(!so_prepare(&session,&l,&spec)&&spec.env_count==4&&strstr(spec.env[1],"steam.exe"));
    char profile[32768];size_t used;
    assert(!runtime_profile_render(&spec,l.caps,profile,sizeof(profile),&used)&&used&&strstr(profile,"PW_HELPER_READY=60:"));
#ifdef SO_TEST_FORK
    PwHelperConfig helper;
    assert(pw_helper_parse(spec.env[1]+strlen("PW_HELPER="),spec.env[2]+strlen("PW_HELPER_READY="),&helper)==PW_HELPER_PARSE_OK);
    assert(helper.wait_s==60&&!strcmp(helper.ready,"C:\\ps5pcgl\\steam-host.ready"));
#endif
    assert(!strstr(profile,session.token)&&!strstr(profile,"online-session.txt"));
    struct stat st;assert(!stat(HANDOFF "online-session.txt",&st)&&(st.st_mode&0777)==0600);
    assert(!stat(HANDOFF,&st)&&(st.st_mode&0777)==0700);
    assert(!access("prefix/" SO_APPS "/appmanifest_440.acf",F_OK));
    unsigned char *data;size_t n;ShcSession hand;ShcLaunch launch;
    file(HANDOFF "online-session.txt",0,12288,&data,&n);
    assert(ShcParseSession((char *)data,n,&hand)&&hand.keep&&hand.polish&&hand.persona==7&&
        hand.invites==SHC_INVITES_ASK&&!strcmp(hand.token,session.token)&&hand.client_sha256[0]);
    assert(ShcSessionFresh(&hand,time(NULL)+100000));hand.keep=0;
    assert(ShcSessionFresh(&hand,time(NULL))&&!ShcSessionFresh(&hand,time(NULL)+181));
    assert(!access("game/steam_appid.txt",F_OK));
    assert(!so_game_ids(&spec,1)&&access("game/steam_appid.txt",F_OK));
    put("game/steam_appid.txt","440");
    assert(!so_game_ids(&spec,0)&&!so_game_ids(&spec,1)&&!access("game/steam_appid.txt",F_OK));
    ShcWipeSession(&hand);memory_free(data);
    file(HANDOFF "online-launch.txt",0,1024,&data,&n);
    assert(ShcParseLaunch((char *)data,n,time(NULL),&launch)&&launch.connect_lobby==1234&&launch.invite_count==1);
    memory_free(data);check_channel(prefix);
    assert(!so_cleanup(prefix,parent,OWNER)&&access(HANDOFF "online-launch.txt",F_OK)&&!access(HANDOFF "online-session.txt",F_OK));
    assert(so_prepare_tile(OWNER,&l,&spec)==SO_AUTH);
    l.social=(SoSocial){0};
    assert(!so_prepare_tile(OWNER,&l,&spec));
    assert(!so_cleanup(prefix,parent,FRIEND)&&access(HANDOFF "online-session.txt",F_OK));
    l.social=(SoSocial){0};l.options=(SoOptions){.mode=SO_CEG};l.ceg=&scan;spec.env_count=0;
    assert(so_prepare(&session,&l,&spec)==SO_RUNTIME);l.debug_registers=1;
    assert(!so_prepare(&session,&l,&spec)&&strstr(spec.env[1],"steam-ceg.exe"));
#ifdef SO_TEST_FORK
    assert(pw_helper_parse(spec.env[1]+strlen("PW_HELPER="),spec.env[2]+strlen("PW_HELPER_READY="),&helper)==PW_HELPER_PARSE_OK);
    assert(helper.wait_s==120);
#endif
    file("prefix/" SO_APPS "/appmanifest_440.acf",0,4096,&data,&n);
    assert(strstr((char *)data,"checkguid")&&strstr((char *)data,"foo.exe"));memory_free(data);
    assert(!so_cleanup(prefix,parent,OWNER)&&access(HANDOFF "online-session.txt",F_OK));
    assert(!symlink("../../../../token",HANDOFF "online-session.txt"));
    assert(!so_cleanup(prefix,parent,0)&&!access("token",F_OK));
    so_friends_destroy(f);so_account_clear(&a);assert(!a.owner&&!a.name[0]);
}
static void item( SteamWriter *w,uint64_t id,uint64_t gid,int legacy)
{
    unsigned char sub[512];SteamWriter m;sw_init(&m,sub,sizeof(sub));
    sw_var(&m,1,1);sw_var(&m,2,id);sw_var(&m,5,APP);sw_fixed(&m,14,gid);sw_string(&m,16,"A \"title\"");
    sw_var(&m,8,legacy?5:544);sw_var(&m,20,7);
    if(legacy){sw_string(&m,10,"https://cdn.steamusercontent.com/ugc/123/aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d/");
        sw_string(&m,7,"item.vpk");}
    assert(!m.error);sw_bytes(w,3,m.data,m.size);
}
static void check_workshop(const char *base)
{
    char prefix[256],settings[256];snprintf(prefix,sizeof(prefix),"%s/prefix",base);snprintf(settings,sizeof(settings),"%s/settings",base);
    SoWorkshop job={.app=APP,.owner=OWNER,.prefix=prefix,.cancel=&cancel};
    SteamWriter w;sw_init(&w,answer,sizeof(answer));sw_var(&w,1,2);item(&w,1,333,0);item(&w,2,444,1);
    page=MSG(w);
    SoSubscriptions *l=NULL;assert(!so_subscriptions(&session,APP,&l)&&l->complete&&l->depot==7001&&l->count==2);
    SoReport report;int rc=so_workshop_sync(&job,&session,l,&report);
    if(rc)fprintf(stderr,"Workshop sync %d %u %u\n",rc,report.failed,report.downloaded);
    assert(!rc&&report.downloaded==2);
    assert(!access(ITEM "1/Data/level.txt",F_OK)&&!access(ITEM "2/item.vpk",F_OK));
    assert(!so_workshop_export(&job,settings));
    put(WS "appworkshop_440.acf","\"AppWorkshop\" { \"appid\" \"440\" \"ValveField\" \"keep\" "
        "\"WorkshopItemsInstalled\" { \"99\" {\"size\" \"5\"} } }");
    assert(!so_workshop_export(&job,settings));
    assert(!so_workshop_export(&job,settings));
    unsigned char *data;size_t n;
    file(WS "appworkshop_440.acf",0,8192,&data,&n);
    assert(strstr((char *)data,"ValveField")&&strstr((char *)data,"\"99\"")&&strstr((char *)data,"\"554\""));
    memory_free(data);
    file("settings/mods.json",0,8192,&data,&n);
    assert(!runtime_json_validate((char *)data,n)&&strstr((char *)data,"\"88\":{}")&&strstr((char *)data,"item.vpk"));memory_free(data);
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.kept==2);
    fault=1;l->items[0].updated++;l->items[1].updated++;
    assert(so_workshop_sync(&job,&session,l,&report)==SO_VERIFY&&report.failed==2);
    fault=0;assert(!access(ITEM "1/Data/level.txt",F_OK)&&!access(ITEM "2/item.vpk",F_OK));
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.updated==2);
    assert(!rename(ITEM "1",ITEM SO_WS_OLD));
    SoLocal entries[4];unsigned count=0;assert(!so_workshop_list(&job,entries,4,&count)&&count==2);
    int enabled;assert(!so_workshop_enable(&job,2,0)&&access(ITEM "2/item.vpk",F_OK));
    assert(!so_workshop_enabled(&job,2,&enabled)&&!enabled);
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.skipped==1&&report.kept==1);
    assert(!so_workshop_enable(&job,2,1));
    strcpy(l->items[1].url,"https://evilsteamusercontent.com/ugc/123/aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d/");
    assert(so_workshop_sync(&job,&session,l,&report)==SO_FORMAT);
    assert(!mkdir(ITEM "2",0700));put(ITEM "2/manual","keep");
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.manual==1);
    assert(so_workshop_remove(&job,2)==SO_CONFLICT);
    put("settings/mods.json","{}");assert(so_workshop_export(&job,settings)==SO_CONFLICT);
    so_subscriptions_free(l);
    sw_init(&w,answer,sizeof(answer));sw_var(&w,1,1);page=MSG(w);
    assert(!so_subscriptions(&session,APP,&l)&&!l->complete);
    assert(!so_workshop_sync(&job,&session,l,&report)&&!report.removed&&!access(ITEM "1",F_OK));
    so_subscriptions_free(l);
    sw_init(&w,answer,sizeof(answer));sw_var(&w,1,0);page=MSG(w);
    assert(!so_subscriptions(&session,APP,&l)&&l->complete);
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.removed==1&&access(ITEM "1",F_OK));
    assert(!access(ITEM "2/manual",F_OK));so_subscriptions_free(l);
    assert(!mkdir(ITEM SO_WS_STAGE,0700));put(ITEM SO_WS_STAGE "/manual","keep");
    assert(so_workshop_list(&job,entries,4,&count)==SO_CONFLICT&&!access(ITEM SO_WS_STAGE "/manual",F_OK));
}

int main(int argc,char **argv)
{
    assert(argc==5);manifest=argv[3];package=argv[4];session.cancelled=&cancel;
    session.steamid=OWNER;session.cm=(SteamCM *)&session;session.status.state=3;
    unsigned char *token;size_t len;file("token",0,8192,&token,&len);strcpy(session.token,(char *)token);memory_free(token);
    char parent[256];snprintf(parent,sizeof(parent),"%s/online",argv[1]);
    SoClient client;int rc=so_client_install(parent,argv[2],&cancel,NULL,NULL,&client);
    if(rc)fprintf(stderr,"install returned %d\n",rc);assert(!rc);
    assert(!so_client_check(parent,&client));
    printf("Verified client %s\n",client.version);
    check_launch(argv[1],parent);
    check_workshop(argv[1]);
    put("online/client/steamclient64.dll","damaged");
    assert(so_client_check(parent,&client)==SO_VERIFY);
    fault=1;assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_VERIFY);
    assert(!access("online/client/steam.exe",F_OK));
    atomic_store(&cancel,1);
    assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_CANCEL);
    MemoryStats m;memory_stats(&m);assert(!m.current);
    return 0;
}
