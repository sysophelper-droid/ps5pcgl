/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "workshop_internal.h"
#include "host/core/shc.h"
#include "runtime/pw_online.h"
#include "diagnostics.h"
#include "menu.h"
#ifdef SO_TEST_FORK
#include "pw_children_helper.h"
#ifdef SO_TEST_CWD
#include "pw_wine_cwd.h"
#include "pw_wine_launch.h"
#endif
#endif
#include "steam_cdn.h"
#include <assert.h>
#include "fs_shim.h"
#include "release_fetch.h"
#include "host/core/client_build.h"
#include "host/core/client_pe.h"
#include <sys/wait.h>
#include <time.h>

#define OWNER UINT64_C(76561198000000001)
#define FRIEND (OWNER+1)
#define APP 440
#define SLICE(a) (SteamSlice){(const unsigned char *)(a),sizeof(a)-1}
#define MSG(w) (SteamSlice){(w).data,(w).size}
int unsupported;
char test_build[32]="release-1";
static SoPackage parsed;
static const char *manifest;
static unsigned manifest_calls;
static const char *package,*depot_file="depot";
static uint64_t client_space;
static int deny_space;
static int synthetic,space_error,chunk_reads,interrupted,deny_depot;
static uint64_t first_range=UINT64_MAX;
static int denied,fault,requests,changes,notifications,http_status;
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
int fake_space(const char *path,uint64_t need)
{
    if(need>=(512u<<20)){client_space=need;if(deny_space)return RELEASE_FETCH_E_SPACE;}
    if(space_error&&need==544)return space_error;
    return release_fetch_space(path,need);
}
int steam_http_get_persistent(const char *host,const char *path,const char *accept,const char *headers,size_t max,atomic_int *c,
                              unsigned char **out,size_t *size,int *status)
{
    (void)accept;assert(c==&cancel);int ugc=!strcmp(host,"cdn.steamusercontent.com");
    assert(ugc||!strcmp(host,"client-update.akamai.steamstatic.com"));
    if(!strcmp(path,"/steam_client_win64")){
        ++manifest_calls;assert(!strcmp(accept,"text/plain")&&!strcmp(headers,"User-Agent: Launcher/1\r\n")&&max==(1u<<20));
        *status=200;return file(manifest,0,max,out,size);
    }
    assert(ugc||(path[0]=='/'&&!strcmp(path+1,parsed.file)));
    uint64_t lo,hi;assert(sscanf(headers,"Range: bytes=%" SCNu64 "-%" SCNu64,&lo,&hi)==2&&hi-lo+1==max);
    assert(max<=256*1024);
    if(http_status){*status=http_status;return 0;}
    if(first_range==UINT64_MAX)first_range=lo;
    if(interrupted&&lo)return -1;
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
    char vdf[]="\"appinfo\" {\"depots\" {\"workshopdepot\" \"7001\"}}";
    if(!page.size)strcpy(strstr(vdf,"7001"),"0\"}}");
    *n=strlen(vdf)+1;*text=memory_alloc(*n);memcpy(*text,vdf,*n);return 0;
}
int steam_native_depot_key(SteamNative *s,uint32_t app,uint32_t depot,unsigned char key[32],int *result)
{
    assert(s==&session&&app==APP&&depot==7001);(void)result;
    const char *hex="44CE5C5297A415A1A6F69C856037A5A2FDD82CD474FA659EDFB4D59B2ABC55FC";
    for(unsigned i=0;i<32;++i)assert(sscanf(hex+2*i,"%2hhx",key+i)==1);
    return 0;
}
int steam_native_manifest_code(SteamNative *s,uint32_t app,uint32_t id,uint64_t gid,const char *branch,uint64_t *code,int *er)
{assert(s==&session&&app==APP&&id==7001&&gid==333&&!branch&&!er);*code=7;return deny_depot;}
int steam_native_cdn_servers(SteamNative *s,SteamCdnServer *out,unsigned cap,unsigned *count)
{assert(s==&session&&cap&&out);*count=1;return 0;}
SteamCdn *fake_create(const SteamCdnServer *s,atomic_int *c){assert(s&&c==&cancel);return (SteamCdn *)&session;}
void fake_destroy(SteamCdn *cdn){assert(cdn==(SteamCdn *)&session);}
int fake_get(SteamCdn *c,const char *path,size_t limit,unsigned char **out,size_t *n,int *status)
{
    assert(c==(SteamCdn *)&session);*status=200;
    int chunk=strstr(path,"/chunk/")!=NULL;if(chunk)++chunk_reads;file(chunk?"chunk":depot_file,0,limit,out,n);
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
    PwOnline channel=PW_ONLINE_INIT;assert(!pw_online_begin(&channel,prefix));
    assert(!pw_online_ready(&channel,0));
    put(HANDOFF "steam-host.ready","failed denied\n");assert(!pw_online_ready(&channel,0));
    assert(!pw_online_error(&channel));
    put(HANDOFF "steam-host.ready","failed 09\n");assert(pw_online_error(&channel)==9);
    put(HANDOFF "steam-host.ready","failed 14\n");assert(!pw_online_error(&channel));
    put(HANDOFF "steam-host.ready","failed 09\nextra");assert(!pw_online_error(&channel));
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
    assert(!so_friends_flush(f,&session,0,0)&&!requests&&!changes);
    assert(!so_friends_flush(f,&session,1,1)&&!so_friends_flush(f,&session,1,1)&&requests==1&&changes==1);
    assert(!so_friends_flush(f,&session,1,0)&&changes==2);
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,FRIEND);sw_var(&m,2,1);sw_var(&m,3,APP);
    sw_string(&m,15,"A\nB");sw_string(&m,55,"Test");sw_fixed(&m,73,1234);
    sw_init(&w,buf,sizeof(buf));sw_bytes(&w,2,m.data,m.size);
    sw_bytes(&w,2,"x",1);
    sw_init(&m,sub,sizeof(sub));sw_fixed(&m,1,FRIEND);sw_var(&m,2,UINT64_MAX);
    sw_bytes(&w,2,m.data,m.size);
    assert(!so_friends_event(f,OWNER,766,MSG(w)));
    assert(so_friends_event(f,OWNER,766,SLICE("\x12\x03\x00"))==SO_FORMAT);
    assert(so_friends_event(f,OWNER,767,SLICE("\x12\x06\x00"))==SO_FORMAT);
    size_t n;const SoFriend *p=so_friends_list(f,&n);
    assert(n==1&&p->id==FRIEND&&!strcmp(p->name,"A B")&&p->lobby==1234);
    return f;
}
static void check_platform(const char *base)
{
    char path[512],target[512],buf[16];
    snprintf(path,sizeof(path),"%s/mnt/usb0",base);
    assert(!mkdir("mnt",0700)&&!mkdir("mnt/usb0",0700));
    int usb=so_root(path);assert(usb>=0);
    int f=test_openat(usb,"STEAM_APPID.TXT",O_CREAT|O_EXCL|O_WRONLY|O_NOFOLLOW,0600);
    assert(f>=0&&!test_fsync(f));
    assert(test_fchmod(f,0600)<0&&errno==EPERM);
    assert(test_fchmodat(usb,"steam_appid.txt",0600,0)<0&&errno==EPERM);
    assert(!test_close(f)&&test_fsync(usb)<0&&errno==EINVAL);
    f=so_file(usb,"steam_appid.txt");assert(f>=0&&!test_close(f));
    assert(test_openat(usb,"steam_appid.txt",O_CREAT|O_EXCL|O_WRONLY,0600)<0&&errno==EEXIST);
    assert(!test_unlinkat(usb,"Steam_AppID.txt",0)&&!test_close(usb));
    snprintf(path,sizeof(path),"%s/probe",base);
    snprintf(target,sizeof(target),"%s/link",base);
    int root=so_root(base);assert(root>=0&&!test_fchmod(root,0700)&&!test_fsync(root));
    f=test_openat(root,"probe",O_RDWR|O_CREAT|O_EXCL,0600);assert(f>=0);
    assert(test_symlink(path,target)<0&&errno==EPERM);
    assert(test_link(path,target)<0&&errno==EOPNOTSUPP);
    assert(test_readlink(target,buf,sizeof(buf))<0&&errno==ENOENT);
    assert(test_readlink(path,buf,sizeof(buf))<0&&errno==EINVAL);
    assert(!symlink(path,target)); /* hostile fixture outside the shim */
    assert(test_readlink(target,buf,sizeof(buf))<0&&errno==EINVAL);
    assert(test_openat(root,"link",O_RDONLY|O_NOFOLLOW)<0&&errno==EMLINK);
    struct stat st;assert(!test_fstatat(root,"link",&st,AT_SYMLINK_NOFOLLOW)&&S_ISLNK(st.st_mode));
    assert(!test_access(path,F_OK)&&!test_access(path,R_OK|W_OK));
    assert(test_access(path,X_OK)<0&&errno==EACCES);
    assert(!test_fchmodat(root,"link",0700,AT_SYMLINK_NOFOLLOW)&&!test_access(path,X_OK));
    assert(!test_lstat(path,&st)&&!st.st_nlink);
    assert(!test_unlink(target));
    struct statvfs space;
    assert(!test_statvfs(path,&space)&&space.f_bsize==32768&&space.f_blocks==2097152);
    assert(!test_fstatvfs(f,&space)&&space.f_bavail==524288&&space.f_namemax==255);
    assert(test_posix_fallocate(f,0,0)==EINVAL&&test_posix_fallocate(root,0,1)==ENODEV);
    assert(test_write(f,"x",1)==1&&!test_posix_fallocate(f,8,16384));
    assert(!test_fstat(f,&st)&&st.st_size==16392&&pread(f,buf,2,0)==2&&buf[0]=='x'&&!buf[1]);
    struct timespec ts[2]={{1234567890,1234567},{1234567890,1234567}};
    assert(!test_futimens(f,ts)&&!test_utimensat(root,"probe",ts,0));
    assert(!test_fstat(f,&st)&&st.st_mtime==1234567890);
    ts[0].tv_nsec=UTIME_OMIT;assert(test_futimens(f,ts)<0&&errno==ENOSYS);
    ts[0].tv_nsec=ts[1].tv_nsec=UTIME_NOW;assert(!test_futimens(f,ts));
    assert(!test_fdopendir(f)&&errno==ENOTDIR&&!test_close(f));
    int copy=test_dup(root);DIR *d=test_fdopendir(copy);assert(d&&dirfd(d)==copy);
    assert(test_fstatat(dirfd(d),"probe",&st,0)<0&&errno==ENOSYS);
    assert(!test_closedir(d));
    d=test_fdopendir(root);assert(d&&dirfd(d)==root);
    assert(!test_fstatat(dirfd(d),"probe",&st,0)&&!test_closedir(d));
    d=test_opendir(base);assert(d&&!test_unlinkat(dirfd(d),"probe",0)&&!test_closedir(d));
    int opened[65],missing=0;
    for(unsigned i=0;i<65;++i){opened[i]=so_root(base);assert(opened[i]>=0);}
    for(unsigned i=0;i<65;++i){
        if(test_fstatat(opened[i],".",&st,0)){assert(errno==ENOSYS);++missing;}
        test_close(opened[i]);
    }
    assert(missing==1);
    root=so_root(base);assert(root>=0);
    char too_long[1024];memset(too_long,'a',1023);too_long[1023]=0;
    assert(test_openat(root,too_long,O_RDONLY)<0&&errno==ENAMETOOLONG);
    test_close(root);
}

#ifdef SO_TEST_CWD
/* Check what the title can see before handing argv to pw_child. Wine and
 * the PE process still need the console's credential and path checks. */
static void helper_paths(const PwHelperConfig *helper,const char *prefix,const char *parent,int ceg)
{
    char path[1024],expected[1024],wine[1024],overrides[256];
    assert(!strncmp(helper->program,"Z:\\",3));
    assert(!pw_wine_launch_host_dir(prefix,helper->program,path,sizeof(path)));
    snprintf(expected,sizeof(expected),"%s/client/%s",parent,ceg?"steam-ceg.exe":"steam.exe");
    assert(!strcmp(path,expected)&&!access(path,R_OK));
    strcpy(strrchr(path,'/')+1,ceg?".slots32":".slots64");
    assert(!access(path,R_OK));
    assert(!pw_wine_launch_host_dir(prefix,helper->ready,path,sizeof(path)));
    snprintf(expected,sizeof(expected),"%s/drive_c/ps5pcgl/steam-host.ready",prefix);
    assert(!strcmp(path,expected));
    snprintf(wine,sizeof(wine),"WINEPREFIX=%s",prefix);
    char *env[]={wine,"PW_CHILDREN=1","PW_HELPER=Z:/test.exe","PW_HELPER_READY=1:test","WINEDEBUG=-all",NULL};
    const char *child[16];
    int count=pw_helper_env(env,child,16,overrides,sizeof(overrides));
    assert(count==5&&!strcmp(child[0],wine)&&!strcmp(child[1],"WINEDEBUG=-all"));
    assert(!strcmp(child[3],"PW_CHILD=1")&&!strcmp(child[4],"WINE_PS5_HEADLESS=1")&&!child[5]);
}
#endif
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
    atomic_store(&cancel,1);
    assert(so_ceg_scan(spec.install_dir,&scan,&cancel)==SO_CANCEL&&!scan.count);
    atomic_store(&cancel,0);
    put("game/bad.exe","MZ DOS tool");put("game/odd?.txt","data");
    assert(!symlink("foo.exe","game/not-a-program"));
    const char *ignored[]={"game/.ps5steam","game/.ps5steam-cache","game/_CommonRedist","game/ReDiSt"};
    for(unsigned i=0;i<4;i++){
        char path[80];assert(!mkdir(ignored[i],0700));snprintf(path,sizeof(path),"%s/link.exe",ignored[i]);
        assert(!symlink("foo.exe",path));
    }
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&!scan.incomplete&&scan.count==1);
    assert(!unlink("game/not-a-program")&&!unlink("game/odd?.txt")&&!unlink("game/bad.exe"));
    for(unsigned i=0;i<4;i++){
        char path[80];snprintf(path,sizeof(path),"%s/link.exe",ignored[i]);
        assert(!unlink(path)&&!rmdir(ignored[i]));
    }
    assert(!symlink("foo.exe","game/link.exe"));
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&scan.count==1);assert(!unlink("game/link.exe"));
    assert(!link("game/foo.exe","game/hard.exe"));
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&!scan.count);
    assert(!unlink("game/hard.exe"));
    put("game/odd?.exe","unrepresentable");
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&scan.count==1);assert(!unlink("game/odd?.exe"));
    /* A real PE with a broken import RVA still contains a definite marker. */
    unsigned char *image;size_t bytes;
    file("game/foo.exe",0,1u<<20,&image,&bytes);
    size_t off=steam_le32(image+60)+24+112+8;assert(off+8<bytes);
    memset(image+off,0xff,8);
    FILE *bad=fopen("game/import.exe","wb");assert(bad&&fwrite(image,1,bytes,bad)==bytes&&!fclose(bad));memory_free(image);
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&scan.count==2);
    assert(!unlink("game/import.exe"));
    fail_exe_open=1;assert(so_ceg_scan(spec.install_dir,&scan,&cancel)==SO_IO&&!scan.count);fail_exe_open=0;
    char deep[100]="game";
    for(unsigned i=0;i<11;++i){strcat(deep,"/d");assert(!mkdir(deep,0700));}
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&scan.count==1);
    for(unsigned i=0;i<11;++i){assert(!rmdir(deep));*strrchr(deep,'/')=0;}
    char long_dir[256];memset(long_dir,'a',sizeof(long_dir)-1);long_dir[255]=0;
    assert(!chdir("game")&&!mkdir(long_dir,0700)&&!chdir(long_dir)&&!mkdir("next",0700)&&!chdir("../.."));
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.incomplete&&scan.count==1);
    assert(!chdir("game")&&!chdir(long_dir)&&!rmdir("next")&&!chdir("..")&&!rmdir(long_dir)&&!chdir(".."));
    assert(!so_ceg_scan(spec.install_dir,&scan,&cancel)&&scan.count==1&&!strcmp(scan.paths[0],"foo.exe"));
    assert(!so_get_options(parent,APP,&l.options)&&l.options.mode==SO_OFF);
    l.options=(SoOptions){.mode=SO_ONLINE,.keep=1,.invites=SO_ASK,.polish=1,.invisible=1};
    assert(!so_set_options(parent,APP,&l.options));
    assert(!so_get_options(parent,APP,&l.options)&&l.options.keep);
    spec.env_count=1;strcpy(spec.env[0],"PW_CHILDREN=0");
    assert(so_prepare(&session,&l,&spec)==SO_CONFLICT&&spec.env_count==1);
    spec.env_count=0;denied=1;assert(so_prepare(&session,&l,&spec)==SO_AUTH);denied=0;
    assert(access(HANDOFF "online-session.txt",F_OK));
    strcpy(spec.env[0],"PW_DEBUG_REGS=1");spec.env_count=1;
    assert(so_plan(&spec,&l)==SO_CONFLICT);spec.env_count=0;
    assert(!so_prepare(&session,&l,&spec)&&spec.env_count==4&&strstr(spec.env[1],"steam.exe"));
    char profile[32768];size_t used;
    assert(!runtime_profile_render(&spec,l.caps,profile,sizeof(profile),&used)&&used&&strstr(profile,"PW_HELPER_READY=90:"));
#ifdef SO_TEST_FORK
    assert(!spec.windows_dir[0]&&strstr(profile,"executable = Z:")&&strstr(profile,"working_directory = Z:"));
#ifdef SO_TEST_CWD
    if(shim_tracked){
        char common[512],via_c[1024],via_z[1024],resolved[1024],table[4096],windows[260];
        snprintf(common,sizeof(common),"%s/" RUNTIME_STEAM_COMMON,prefix);
        int fd=open("prefix/" RUNTIME_STEAM_COMMON "/.pw-symlinks",O_RDONLY|O_NOFOLLOW);
        assert(fd>=0);ssize_t n=read(fd,table,sizeof(table));close(fd);
        assert(n>0&&pw_cwd_links_parse(common,table,(size_t)n)==1);
        assert(!pw_wine_launch_host_dir(prefix,RUNTIME_STEAM_COMMON_WINDOWS "\\Example\\foo.exe",via_c,sizeof(via_c)));
        assert(access(via_c,F_OK)<0&&errno==ENOENT); /* native title sees no C: link */
        assert(!pw_cwd_follow(via_c,1,resolved,sizeof(resolved)));
        assert(!runtime_windows_path(spec.install_dir,"foo.exe",windows,sizeof(windows)));
        assert(!pw_wine_launch_host_dir(prefix,windows,via_z,sizeof(via_z)));
        assert(!strcmp(resolved,via_z)&&!access(via_z,R_OK));
    }
#endif
    PwHelperConfig helper;
    assert(pw_helper_parse(spec.env[1]+strlen("PW_HELPER="),spec.env[2]+strlen("PW_HELPER_READY="),&helper)==PW_HELPER_PARSE_OK);
#ifdef SO_TEST_CWD
    helper_paths(&helper,prefix,parent,0);
#endif
    assert(helper.wait_s==90&&!strcmp(helper.ready,"C:\\ps5pcgl\\steam-host.ready"));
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
    /* Shipped files: Trine has "35700" beside the game and an empty one beside a second Steam API. */
    static const struct {const char *text;int rc;} shipped[]={{"",0},{"440\r\n",0},{" 440 ",0},{"\n",0},{"none",0},
        {"441",SO_CONFLICT},{"4400",SO_CONFLICT}};
    for(unsigned i=0;i<sizeof(shipped)/sizeof(shipped[0]);++i){
        put("game/steam_appid.txt",shipped[i].text);
        assert(so_game_ids(&spec,0)==shipped[i].rc&&!so_game_ids(&spec,1));
        unsigned char *kept;size_t size;file("game/steam_appid.txt",0,64,&kept,&size);
        assert(size==strlen(shipped[i].text)&&!memcmp(kept,shipped[i].text,size));memory_free(kept);
    }
    put("game/steam_appid.txt","440");
    assert(!mkdir("game/second",0755));put("game/second/steam_api64.dll","MZ");
    char side[4][STEAMWORKS_PATH_MAX];unsigned sides=0;
    assert(!steamworks_find(spec.install_dir,side,4,&sides)&&sides>=1);
    put("game/second/steam_appid.txt","");
    assert(!so_game_ids(&spec,0)&&!so_game_ids(&spec,1)&&!access("game/second/steam_appid.txt",F_OK));
    put("game/second/steam_appid.txt","441");
    assert(!so_game_ids(&spec,0)&&!so_game_ids(&spec,1)&&!access("game/second/steam_appid.txt",F_OK));
    assert(access("game/second/.ps5pcgl-online-appid",F_OK));
    assert(!unlink("game/second/steam_appid.txt")&&!unlink("game/second/steam_api64.dll")&&!rmdir("game/second"));
    ShcWipeSession(&hand);memory_free(data);
    file(HANDOFF "online-launch.txt",0,1024,&data,&n);
    assert(ShcParseLaunch((char *)data,n,time(NULL),&launch)&&launch.connect_lobby==1234&&launch.invite_count==1);
    memory_free(data);check_channel(prefix);
    assert(!so_cleanup(prefix,parent,OWNER)&&access(HANDOFF "online-launch.txt",F_OK)&&!access(HANDOFF "online-session.txt",F_OK));
    assert(so_prepare_tile(OWNER,&l,&spec)==SO_AUTH);
    l.social=(SoSocial){0};
    l.options.polish=0;
    assert(!so_prepare_tile(OWNER,&l,&spec));
    file(HANDOFF "online-session.txt",0,12288,&data,&n);
    assert(ShcParseSession((char *)data,n,&hand)&&!hand.polish&&hand.keep);
    ShcWipeSession(&hand);steam_secure_zero(data,n);memory_free(data);
    assert(!so_cleanup(prefix,parent,FRIEND)&&access(HANDOFF "online-session.txt",F_OK));
    l.social=(SoSocial){0};l.options=(SoOptions){.mode=SO_CEG};l.ceg=&scan;spec.env_count=0;
    assert(so_prepare(&session,&l,&spec)==SO_RUNTIME);l.debug_registers=1;
    spec.env_count=1;strcpy(spec.env[0],"PW_TEST=1");
    assert(so_plan(&spec,&l)==SO_LIMIT&&spec.env_count==1);
    spec.env_count=0;
    assert(!so_prepare(&session,&l,&spec)&&strstr(spec.env[1],"steam-ceg.exe"));
    assert(spec.env_count==5&&!strcmp(spec.env[4],"PW_DEBUG_REGS=1"));
#ifdef SO_TEST_FORK
    assert(pw_helper_parse(spec.env[1]+strlen("PW_HELPER="),spec.env[2]+strlen("PW_HELPER_READY="),&helper)==PW_HELPER_PARSE_OK);
#ifdef SO_TEST_CWD
    helper_paths(&helper,prefix,parent,1);
#endif
    assert(helper.wait_s==120);
    const char *child[16];char overrides[512];char *environment[]={spec.env[4],NULL};
    assert(pw_helper_env(environment,child,16,overrides,sizeof(overrides))>0&&!strcmp(child[0],"PW_DEBUG_REGS=1"));
#endif
    file("prefix/" SO_APPS "/appmanifest_440.acf",0,4096,&data,&n);
    assert(strstr((char *)data,"checkguid")&&strstr((char *)data,"foo.exe"));memory_free(data);
    assert(!so_cleanup(prefix,parent,OWNER)&&access(HANDOFF "online-session.txt",F_OK));
    assert(!symlink("../../../../token",HANDOFF "online-session.txt"));
    assert(!so_cleanup(prefix,parent,0)&&!access("token",F_OK));
    char missing[300];snprintf(missing,sizeof(missing),"%s/gone",base);
    put("online/client/config/loginusers.vdf","x");put("online/client/config/config.vdf","x");
    assert(!so_cleanup(missing,parent,0)&&access("online/client/config/loginusers.vdf",F_OK)&&access("online/client/config/config.vdf",F_OK));
    assert(!so_cleanup(missing,missing,0));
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
/* Each child stops immediately after mutation N, without unwinding C cleanup.
 * The next call in the parent sees exactly the files left by the child. */
static void client_result(const char *,const SoClient *,char);
enum Operation { REPLACE, ADD, UPDATE, REMOVE, FAILED_TRANSFER, EXPORT };
static unsigned sweep(enum Operation op,const char *parent,const char *hosts,SoWorkshop *job,SoSubscriptions *l)
{
    SoClient client;SoReport report;
    for(unsigned step=1;step<300;step++){
        SoOffer offer={.available=1,.required=3,.package=parsed};
        if(op==REPLACE){
            assert(!so_client_check(parent,&client));strcpy(offer.installed,client.version);
            snprintf(offer.package.version,24,"%u",1800000000u+step);
        }
        if(op==ADD||op==FAILED_TRANSFER)assert(!so_workshop_remove(job,1));
        if(op==UPDATE||op==REMOVE||op==EXPORT){
            assert(!so_workshop_sync(job,&session,l,&report));
            if(op==UPDATE)++l->items[0].updated;
        }
        pid_t child=fork();assert(child>=0);
        if(!child){
            cut_after=step;
            if(op==REPLACE)assert(!so_client_apply(parent,hosts,&offer,&cancel,NULL,NULL,NULL,&client));
            else if(op==REMOVE)assert(!so_workshop_remove(job,1));
            else if(op==EXPORT)assert(!so_workshop_export(job,NULL));
            else{
                fault=op==FAILED_TRANSFER;
                assert(so_workshop_sync(job,&session,l,&report)==(fault?SO_VERIFY:0));
            }
            _exit(0);
        }
        int status;assert(waitpid(child,&status,0)==child&&WIFEXITED(status));
        assert(WEXITSTATUS(status)==0||WEXITSTATUS(status)==77);
        if(op==REPLACE){
            assert(!so_client_check(parent,&client));
            assert(!strcmp(client.version,offer.installed)||!strcmp(client.version,offer.package.version));
            assert(!so_client_install(parent,hosts,&cancel,NULL,NULL,&client));
            assert(!so_client_check(parent,&client));
            if(!strcmp(client.version,offer.package.version)){
                assert(!access("online/.client-prior",F_OK));
                client_result(parent,&client,'A');
                assert(!so_client_recover(parent)&&!access("online/.client-prior",F_OK));
                client_result(parent,&client,'B');assert(!so_client_recover(parent));
            }
            assert(access("online/.client-prior",F_OK)&&access("online/.client-trash",F_OK)&&access("online/.client-stage",F_OK));
        }else if(op==EXPORT){
            /* Remove immediately, without an intervening repair export. */
            assert(!so_workshop_remove(job,1)&&!so_workshop_export(job,NULL));
            if(!access(WS "appworkshop_440.acf",F_OK)){
                unsigned char *data;size_t n;
                file(WS "appworkshop_440.acf",0,8192,&data,&n);
                assert(!strstr((char *)data,"\"manifest\""));memory_free(data);
            }
        }else{
            SoLocal entry;unsigned count;
            assert(!so_workshop_list(job,&entry,1,&count));
            if(op==UPDATE)assert(count==1&&!access(ITEM "1/Data/level.txt",F_OK));
            assert(access(ITEM SO_WS_OLD,F_OK)&&access(ITEM SO_WS_STAGE,F_OK)&&access(ITEM SO_WS_TRASH,F_OK));
            if(op==REMOVE)assert(!so_workshop_remove(job,1)&&access(ITEM "1",F_OK));
            else assert(!so_workshop_sync(job,&session,l,&report)&&!access(ITEM "1/Data/level.txt",F_OK));
        }
        if(!WEXITSTATUS(status)){assert(step>2);return step-1;}
    }
    assert(0);return 0;
}
static void power_cuts(const char *base,const char *parent,const char *hosts)
{
    char prefix[256];snprintf(prefix,sizeof(prefix),"%s/prefix",base);
    SoWorkshop job={.app=APP,.owner=OWNER,.prefix=prefix,.cancel=&cancel};
    SteamWriter w;sw_init(&w,answer,sizeof(answer));sw_var(&w,1,1);item(&w,1,333,0);
    page=MSG(w);
    SoSubscriptions *l=NULL;assert(!so_subscriptions(&session,APP,&l));
    unsigned cuts=0;
    for(enum Operation op=REPLACE;op<=EXPORT;++op)cuts+=sweep(op,parent,hosts,&job,l);
    printf("Recovered %u interrupted mutations (%s)\n",cuts,shim_tracked?"tracked":"native");
    so_subscriptions_free(l);
}
static void check_workshop(const char *base)
{
    char prefix[256],settings[256];snprintf(prefix,sizeof(prefix),"%s/prefix",base);snprintf(settings,sizeof(settings),"%s/settings",base);
    SoWorkshop job={.app=APP,.owner=OWNER,.prefix=prefix,.cancel=&cancel};
    SteamWriter w;sw_init(&w,answer,sizeof(answer));sw_var(&w,1,2);item(&w,1,333,0);item(&w,2,444,1);
    page=MSG(w);
    SoSubscriptions *l=NULL;assert(!so_subscriptions(&session,APP,&l)&&l->complete&&l->depot==7001&&l->count==2);
    SoReport report;
    const char *bad[]={"bad0","bad1","bad2","bad3","bad4"};
    for(unsigned k=0;k<5;++k){
        depot_file=bad[k];chunk_reads=0;
        assert(so_workshop_sync(&job,&session,l,&report)==SO_FORMAT&&report.failed==1&&report.downloaded==1&&!chunk_reads);
        assert(!so_workshop_remove(&job,2));
    }
    depot_file="depot";deny_depot=1;
    assert(so_workshop_sync(&job,&session,l,&report)==SO_AUTH&&report.downloaded==1&&report.failed==1);
    assert(!so_workshop_remove(&job,2));deny_depot=0;
    l->items[0].bytes=SO_WS_LIMIT+1;
    assert(so_workshop_sync(&job,&session,l,&report)==SO_LIMIT&&report.downloaded==1&&report.failed==1);
    assert(!so_workshop_remove(&job,2));l->items[0].bytes=544;
    space_error=RELEASE_FETCH_E_SPACE;
    assert(so_workshop_sync(&job,&session,l,&report)==SO_LIMIT&&report.downloaded==1&&report.failed==1);
    assert(!so_workshop_remove(&job,2));
    space_error=RELEASE_FETCH_E_IO;
    assert(so_workshop_sync(&job,&session,l,&report)==SO_IO&&!report.downloaded&&report.failed==1);
    space_error=0;
    put(ITEM ".ps5pcgl-aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d.part","he");
    first_range=UINT64_MAX;
    int rc=so_workshop_sync(&job,&session,l,&report);
    assert(first_range==2);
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
    const char *partial=ITEM ".ps5pcgl-aaf4c61ddcc5e8a2dabede0f3b482cd9aea9434d.part";
    const char *stale=ITEM ".ps5pcgl-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.part";
    const char *manual=ITEM ".ps5pcgl-other.part";
    put(partial,"he");put(stale,"abandoned");put(manual,"user");
    l->complete=0;assert(!so_workshop_sync(&job,&session,l,&report)&&!access(stale,F_OK));
    l->complete=1;
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.kept==2);
    assert(access(stale,F_OK)&&!access(partial,F_OK)&&!access(manual,F_OK));
    put(stale,"old");
    assert(!so_workshop_remove(&job,2)&&!so_workshop_prune(&job,l,2));
    assert(access(stale,F_OK)&&access(partial,F_OK)&&!access(manual,F_OK));
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.downloaded==1);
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
    sw_init(&w,answer,sizeof(answer));item(&w,1,333,0);
    SoSubscriptions *empty=memory_calloc(1,sizeof(*empty));assert(empty);
    assert(so_page(empty,MSG(w))==SO_FORMAT);so_subscriptions_free(empty);
    page=(SteamSlice){0};
    assert(!so_subscriptions(&session,APP,&l)&&l->complete&&l->depot==APP&&!l->count);
    assert(!so_workshop_sync(&job,&session,l,&report)&&report.removed==1&&access(ITEM "1",F_OK));
    assert(!access(ITEM "2/manual",F_OK));so_subscriptions_free(l);
    assert(!mkdir(ITEM SO_WS_STAGE,0700));put(ITEM SO_WS_STAGE "/manual","keep");
    assert(so_workshop_list(&job,entries,4,&count)==SO_CONFLICT&&!access(ITEM SO_WS_STAGE "/manual",F_OK));
}

static void client_result(const char *root,const SoClient *c,char result)
{
    char path[512],rec[66];
    snprintf(path,sizeof(path),"%s/client/.client-result",root);
    snprintf(rec,sizeof(rec),"%c%s",result,strchr("aASPLI",result)?c->dll64:c->dll32);
    put(path,rec);
}
static void malformed(void)
{
    SoPackage p;
    const char *invalid[]={"0","01","-1","1/2","4294967296","18446744073709551616","1\" \"version\" \"2"};
    char buf[500];
    for(unsigned i=0;i<sizeof(invalid)/sizeof(*invalid);i++){
        snprintf(buf,sizeof(buf),"\"win64\" {\"version\" \"%s\" \"bins_win64\" {\"file\" \"" SHC_ARCHIVE
                 "\" \"size\" \"1\" \"sha2\" \"" SHC_ARCHIVE_SHA "\"}}",invalid[i]);
        assert(so_package_parse((SteamSlice){(unsigned char *)buf,strlen(buf)},&p)==SO_FORMAT);
    }
    const char *fields[]={"\"size\" \"0\"","\"size\" \"536870913\"","\"size\" \"1\" \"size\" \"2\"",
        "\"size\" \"1\" \"file\" \"bad\"","\"size\" \"1\" \"sha2\" \"dead\"","\"size\" \"1\"} \"bins_win64\" {"};
    for(unsigned i=0;i<sizeof(fields)/sizeof(*fields);i++){
        snprintf(buf,sizeof(buf),"\"win64\" {\"version\" \"1\" \"bins_win64\" {\"file\" \"" SHC_ARCHIVE
                 "\" \"sha2\" \"" SHC_ARCHIVE_SHA "\" %s}}",fields[i]);
        assert(so_package_parse((SteamSlice){(unsigned char *)buf,strlen(buf)},&p)==SO_FORMAT);
    }
    snprintf(buf,sizeof(buf),"\"win64\" {\"version\" \"1\" \"bins_win64\" {\"file\" \"../" SHC_ARCHIVE
             "\" \"size\" \"1\" \"sha2\" \"" SHC_ARCHIVE_SHA "\"}}");
    assert(so_package_parse((SteamSlice){(unsigned char *)buf,strlen(buf)},&p)==SO_FORMAT);
}
static void pe_tests(const SoClient *c,const char *parent)
{
    static const char *paths[]={"online/client/steamclient64.dll","online/client/steamclient.dll","online/client/bin/SteamService.dll"};
    for(unsigned i=0;i<3;i++){
        unsigned char *p;size_t n;file(paths[i],0,64u<<20,&p,&n);
        ShcSlots t={0};assert(!so_pe_read(p,n,i,&t));
        if(i<2){
            Image im;ShcGate gate;
            assert(ShcResolve(&im,p,n,i,&t));
            uint64_t v[]={im.engine,table(&im,".?AVIClientUserMap@@"),table(&im,".?AVIClientFriendsMap@@"),
                table(&im,".?AVIClientUtilsMap@@"),table(&im,".?AVIClientSharedConnectionMap@@")};
            for(unsigned k=0;k<SHC_OBJECTS;k++)v[k]+=im.base;
            assert(ShcBeforeLogin(&im,&t,v,1,1,&gate));
            uint16_t known[]={2,8,13,14,69,0,2,18,19,1,3,4,44,49,50,56,71,5,194,181};
            if(!strcmp(c->version,"1797911173"))known[kOwnershipProbe]=182;
            assert(sizeof(known)==sizeof(t.index)&&!memcmp(t.index,known,sizeof(known)));
            strcpy(t.client,i?c->dll32:c->dll64);if(i)strcpy(t.service,c->service);
            for(unsigned j=0;j<sizeof(t);j++){
                ShcSlots other=t;((unsigned char *)&other)[j]^=1;
                assert(!ShcTableValid(&other,t.client,t.service,i));
            }
        }
        for(unsigned j=0;j<25&&(1u<<j)<n/2;j++)assert(so_pe_read(p,1u<<j,i,&t)==SO_UNSUPPORTED);
        unsigned pe=steam_le32(p+60),first=pe+24+p[pe+20]+256u*p[pe+21];
        unsigned offsets[]={0,60,pe,pe+4,pe+20,pe+24,first+8,first+12,first+16,first+20};
        for(unsigned j=0;j<sizeof(offsets)/sizeof(*offsets);j++){
            unsigned char old[4];memcpy(old,p+offsets[j],4);memset(p+offsets[j],255,4);
            assert(so_pe_read(p,n,i,&t)==SO_UNSUPPORTED);memcpy(p+offsets[j],old,4);
        }
        const char *tags[]={"CLIENTENGINE_INTERFACE_VERSION005",".?AVIClientUserMap@@","SetLoginToken","SteamService_StartThread"};
        for(unsigned j=i==2?3:0;j<(i==2?4:3);j++){
            size_t len=strlen(tags[j])+1,pos[256];unsigned count=0;
            for(size_t a=0;a+len<=n;a++)if(p[a]==tags[j][0]&&!memcmp(p+a,tags[j],len)){
                assert(count<256);pos[count++]=a;p[a]^=1;
            }
            assert(count&&so_pe_read(p,n,i,&t)==SO_UNSUPPORTED);
            while(count)p[pos[--count]]^=1;
        }
        /* New digest and unchanged ABI: eligible, pending the live object gate. */
        int root=so_root(parent),dir=so_dir(root,"client",0);assert(dir>=0);
        FILE *f=fopen(paths[i],"ab");assert(f&&fputc(1,f)!=EOF&&!fclose(f));
        assert(!so_resolve(dir,i!=0,&t,&cancel));
        assert(!so_resolve(dir,i==0,&t,&cancel));
        assert(!truncate(paths[i],(off_t)n));test_close(dir);test_close(root);
        memory_free(p);
    }
}
/* A synthetic future release. Never substitute the fallback silently, never
 * fetch a rejected archive twice, allow a different mode to pass separately. */
static void unsupported_tests(const char *base,const char *hosts)
{
    char root[320];snprintf(root,sizeof(root),"%s/empty",base);assert(!mkdir(root,0700));
    const char *saved=manifest;
    unsigned char *data;size_t n;file(manifest,0,4096,&data,&n);
    char *v=strstr((char *)data,SHC_BUILD);assert(v);memcpy(v,"1899999999",10);
    manifest="future.vdf";put(manifest,(char *)data);
    SoClient c;SoOffer o;
    unsupported=1;
    assert(so_client_install(root,hosts,&cancel,NULL,NULL,&c)==SO_FALLBACK);
    assert(access("empty/client",F_OK));
    first_range=UINT64_MAX;
    assert(!so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel)&&o.fallback&&o.available&&!strcmp(o.package.version,SHC_BUILD));
    assert(so_client_install(root,hosts,&cancel,NULL,NULL,&c)==SO_UNSUPPORTED&&first_range==UINT64_MAX);
    assert(!so_client_ensure(root,hosts,SO_CEG,&cancel,NULL,NULL,&c));
    assert(!so_client_verify(root,&c,SO_CEG,NULL)&&so_client_verify(root,&c,SO_ONLINE,NULL)==SO_UNSUPPORTED);
    snprintf(root,sizeof(root),"%s/fallback",base);assert(!mkdir(root,0700));
    assert(so_client_install(root,hosts,&cancel,NULL,NULL,&c)==SO_FALLBACK);
    assert(!so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel)&&o.fallback);
    unsupported=0;
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c)&&!strcmp(c.version,SHC_BUILD));
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&!o.available);
    assert(so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)==SO_UNSUPPORTED&&!o.available);
    /* A new launcher may know this ABI. */
    FILE *f=fopen("fallback/.client-policy","r+b");assert(f&&fputc('X',f)!=EOF&&!fclose(f));
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&o.available&&o.untested);
    assert(!so_client_query(root,SO_SKIP,&o,&cancel)&&!o.available);
    f=fopen("fallback/.client-policy","r+b");assert(f&&fputc('X',f)!=EOF&&!fclose(f));
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&!o.available);
    memcpy(v,"1900000000",10);put(manifest,(char *)data);
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.available);
    /* The helper can still veto a statically acceptable first install.
     * Permit the exact fallback only and keep the other mode eligible. */
    snprintf(root,sizeof(root),"%s/first",base);assert(!mkdir(root,0700));
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    client_result(root,&c,'a');assert(!so_client_recover(root));
    assert(so_client_verify(root,&c,SO_ONLINE,NULL)==SO_UNSUPPORTED);
    assert(!so_client_verify(root,&c,SO_CEG,NULL));
    assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.fallback&&o.available&&o.incompatible);
    SoOffer fake=o;fake.package.sha[0]^=1;
    assert(so_client_apply(root,hosts,&fake,&cancel,NULL,NULL,NULL,&c)!=0);
    fake=o;fake.fallback=0;
    assert(so_client_apply(root,hosts,&fake,&cancel,NULL,NULL,NULL,&c)==SO_CONFLICT);
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c)&&!strcmp(c.version,SHC_BUILD));
    assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&!o.available);
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&!o.available);
    client_result(root,&c,'a');assert(!so_client_recover(root));
    assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&!o.available&&o.incompatible);
    memory_free(data);manifest=saved;first_range=UINT64_MAX;
}
static int lock_held,entered,blocked,progress_calls;
static int take_lock(int acquire)
{
    if(acquire){
        assert(!lock_held);entered++;
        if(entered==blocked||(blocked<0&&entered>=2))return 1;
    }else assert(lock_held);
    lock_held=acquire;return 0;
}
static void unlocked_progress(void *ctx,uint64_t done,uint64_t size)
{
    (void)ctx;assert(!lock_held&&done<=size);progress_calls++;
}
static void cancel_commit(void){assert(!lock_held);atomic_store(&cancel,1);}
static void change_install(void)
{
    assert(!lock_held);
    assert(!rename("repair/client","repair/moved"));
}
static void regression(const char *base,const char *hosts)
{
    char root[360];SoOffer o;SoClient c;
    snprintf(root,sizeof(root),"%s/repair",base);assert(!mkdir(root,0700));
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    for(unsigned i=0;i<2;i++){
        const char *path=i?"repair/client/.slots32":"repair/client/.slots64";
        FILE *f=fopen(path,"r+b");ShcSlots original;
        assert(f&&fread(&original,1,sizeof(original),f)==sizeof(original));
        for(unsigned j=0;j<kSlotCount;j++){
            ShcSlots changed=original;changed.index[j]=(uint16_t)(320+j);
            if(j>=kSharedAllocate)assert(ShcTableValid(&changed,original.client,original.service,i));
            rewind(f);assert(fwrite(&changed,1,sizeof(changed),f)==sizeof(changed)&&!fflush(f));
            assert(so_client_check(root,&c)==SO_VERIFY);
        }
        rewind(f);assert(fwrite(&original,1,sizeof(original),f)==sizeof(original)&&!fclose(f));
    }
    assert(!so_client_check(root,&c));
    put("repair/client/.client-result","torn");
    assert(!so_client_recover(root)&&access("repair/client/.client-result",F_OK));
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    client_result(root,&c,'?');assert(!so_client_recover(root));
    put("repair/client/steamclient64.dll","rot");
    assert(so_client_install(root,hosts,&cancel,NULL,NULL,&c)==SO_VERIFY);
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.repair&&o.available);
    assert(!strcmp(o.installed,o.package.version));
    o.exclusive=take_lock;
    assert(!so_client_apply(root,hosts,&o,&cancel,unlocked_progress,NULL,NULL,&c));
    assert(!lock_held&&progress_calls&&entered==2&&!so_client_check(root,&c));
    assert(so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c)==SO_CONFLICT);
    assert(!unlink("repair/client/.ps5pcgl-client"));
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.available&&o.repair);
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
    o=(SoOffer){.required=1,.package=parsed,.available=1,.exclusive=take_lock};
    strcpy(o.package.version,"1900000000");strcpy(o.installed,c.version);
    entered=0;blocked=-1;
    assert(so_client_apply(root,hosts,&o,&cancel,unlocked_progress,NULL,NULL,&c)==SO_CONFLICT);
    assert(entered==22&&!lock_held&&!so_client_check(root,&c));
    blocked=0;entered=0;
    assert(so_client_apply(root,hosts,&o,&cancel,NULL,NULL,change_install,&c)==SO_CONFLICT);
    assert(!lock_held&&!rename("repair/moved","repair/client"));
    /* An interrupted earlier release may have published an orphan receipt.
     * With no prior both-mode client, x64 alone is sufficient to stage. */
    char empty[360];snprintf(empty,sizeof(empty),"%s/orphan",base);assert(!mkdir(empty,0700));
    SoOffer orphan=o;orphan.installed[0]=0;
    unsupported=2;
    assert(so_client_apply(empty,hosts,&orphan,&cancel,NULL,NULL,cancel_commit,&c)==SO_CANCEL);
    atomic_store(&cancel,0);unsupported=0;
    put("orphan/.receipt-1900000000","orphan");
    assert(!so_client_apply(empty,hosts,&orphan,&cancel,NULL,NULL,NULL,&c));
    assert(!so_client_verify(empty,&c,SO_CEG,NULL));
    entered=progress_calls=0;blocked=2;
    assert(!so_client_apply(root,hosts,&o,&cancel,unlocked_progress,NULL,NULL,&c));
    assert(entered==3&&!lock_held&&progress_calls==2);
    blocked=0;
    assert(!so_client_verify(root,&c,SO_CEG,NULL));
    client_result(root,&c,'A');assert(!so_client_recover(root));
    assert(!access("repair/.client-prior",F_OK)&&!so_client_check(root,&c));
    client_result(root,&c,'b');assert(!so_client_recover(root));
    assert(!so_client_verify(root,&c,SO_CEG,NULL)&&!strcmp(c.version,SHC_BUILD));
    assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.restored);
    /* A single-mode client offers a way back. A newer resolver can instead
     * upgrade the local receipt without any network request. */
    snprintf(root,sizeof(root),"%s/single",base);assert(!mkdir(root,0700));
    o=(SoOffer){.required=1,.package=parsed,.available=1};
    strcpy(o.package.version,"1900000000");unsupported=2;
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
    assert(so_client_ensure(root,hosts,SO_CEG,&cancel,NULL,NULL,&c)==SO_FALLBACK);
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.fallback&&o.required==SO_CEG);
    assert(!so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel)&&o.available);
    unsigned calls=manifest_calls;unsupported=0;test_build[8]='2';
    assert(!so_client_ensure(root,hosts,SO_CEG,&cancel,NULL,NULL,&c)&&calls==manifest_calls);
    assert(!so_client_verify(root,&c,SO_ONLINE,NULL));
    client_result(root,&c,'a');assert(!so_client_recover(root));
    assert(so_client_verify(root,&c,SO_ONLINE,NULL)==SO_UNSUPPORTED);
    test_build[8]='3';assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    /* A verdict from a previous app must not be attributed to this one
     * even if the old helper finished just before the app was upgraded. */
    client_result(root,&c,'a');test_build[8]='4';
    assert(!so_client_recover(root)&&!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    client_result(root,&c,'L');assert(!so_client_recover(root));
    assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.fallback&&o.load_failed);
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c)&&!strcmp(c.version,SHC_BUILD));
    const char *saved=manifest;manifest="future.vdf";
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&!o.available&&*o.package.version);
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.available&&o.failed_before);
    test_build[8]='1';
    assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&o.available&&!o.failed_before);
    manifest=saved;

    snprintf(root,sizeof(root),"%s/local",base);assert(!mkdir(root,0700));
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    put("local/client/steam.exe","older helper");
    assert(so_client_check(root,&c)==SO_VERIFY);
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&!o.repair&&!o.available);
    assert(!truncate("local/.receipt-" SHC_BUILD,sizeof(SoClient)+66));
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&!o.repair&&!o.available);
    calls=manifest_calls;
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c)&&calls==manifest_calls&&!so_client_check(root,&c));
    assert(!unlink("local/.receipt-" SHC_BUILD));
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&!o.repair&&!o.available);
    assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
    put("local/client/steamclient64.dll","rot");
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.repair&&o.available);
    http_status=404;
    assert(so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c)==SO_PACKAGE_GONE);
    http_status=0;first_range=UINT64_MAX;
    assert(so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)==SO_PACKAGE_GONE&&!o.available);
    manifest="future.vdf";
    assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.repair&&o.available&&
           !strcmp(o.package.version,"1900000000")&&first_range==UINT64_MAX);
    assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
    assert(!so_client_check(root,&c)&&!strcmp(c.version,"1900000000"));
    manifest=saved;first_range=UINT64_MAX;
}
static void trials(const char *base,const char *hosts)
{
    /* Re-run every prefix of the success, rollback and first-rescue transactions.
     * A child _exit never executes the normal unwinding code. */
    unsigned cuts=0;
    for(unsigned op=0;op<11;op++)for(unsigned step=1;step<220;step++){
        char root[360],prior[420];snprintf(root,sizeof(root),"%s/trial-%u-%u",base,op,step);
        snprintf(prior,sizeof(prior),"%s/.client-prior",root);
        assert(!mkdir(root,0700));SoClient c;SoOffer o={.package=parsed,.available=1,.required=3};
        if(op<2||op>=4){
            assert(!so_client_install(root,hosts,&cancel,NULL,NULL,&c));
            strcpy(o.installed,c.version);
        }
        strcpy(o.package.version,"1900000000");
        assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
        if(op<2||op>=4)assert(!access(prior,F_OK));
        if(op==0){client_result(root,&c,'B');assert(!so_client_recover(root));}
        if(op==5||op==6){
            client_result(root,&c,'S');assert(!so_client_recover(root)&&!access(prior,F_OK));
        }
        if(op==8)for(unsigned j=0;j<2;j++){
            client_result(root,&c,'A');assert(!so_client_recover(root)&&!access(prior,F_OK));
        }
        if(op==10){
            /* Per mode. Passing the gate resets the earlier pair. */
            for(const char *p="IIJPIJI";*p;p++){
                client_result(root,&c,*p);
                assert(!so_client_recover(root)&&!access(prior,F_OK));
            }
        }
        static const char codes[]={'A','b','a','a','S','S','P','M','A','I','I'};
        client_result(root,&c,codes[op]);
        if(op==3){
            assert(!so_client_recover(root));
            assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.fallback);
        }
        pid_t child=fork();assert(child>=0);
        if(!child){
            cut_after=step;
            if(op==3)assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
            else assert(!so_client_recover(root));
            _exit(0);
        }
        int status;assert(waitpid(child,&status,0)==child&&WIFEXITED(status));
        assert(WEXITSTATUS(status)==0||WEXITSTATUS(status)==77);
        assert(!so_client_recover(root)&&!so_client_recover(root));
        assert(!so_client_check(root,&c));
        if(op==4||op==6||op==9){
            assert(!access(prior,F_OK));
            client_result(root,&c,'S');assert(!so_client_recover(root));
            assert((access(prior,F_OK)!=0)==(op==4));
        }else assert(access(prior,F_OK));
        if(op==5||op==7||op==10){
            assert(!strcmp(c.version,SHC_BUILD));
            assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.restored);
            snprintf(prior,sizeof(prior),"%s/.incompatible-1900000000",root);
            assert(access(prior,F_OK));
            const char *saved=manifest;manifest="future.vdf";
            assert(!so_client_query(root,SO_QUERY_START,&o,&cancel)&&!o.available&&*o.package.version);
            assert(!so_client_query(root,SO_QUERY_MANUAL,&o,&cancel)&&o.available&&o.failed_before);
            manifest=saved;
        }
        if(op==8)assert(!strcmp(c.version,"1900000000"));
        if(op==0)assert(!strcmp(c.version,"1900000000"));
        if(op==1){
            assert(!strcmp(c.version,SHC_BUILD));
            assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.restored);
            assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&!o.restored);
        }
        if(op==2)assert(!so_client_query(root,SO_QUERY_LOCAL,&o,&cancel)&&o.fallback);
        if(op==3&&strcmp(c.version,SHC_BUILD)){
            assert(!so_client_query(root,SO_QUERY_FALLBACK,&o,&cancel)&&o.fallback);
            assert(!so_client_apply(root,hosts,&o,&cancel,NULL,NULL,NULL,&c));
            assert(!strcmp(c.version,SHC_BUILD));
        }
        if(!WEXITSTATUS(status)){assert(step>2);cuts+=step-1;break;}
        assert(step<219);
    }
    printf("Recovered %u trial mutations (%s)\n",cuts,shim_tracked?"tracked":"native");
    char root[360],zip[420],list[420];struct stat st;
    snprintf(root,sizeof(root),"%s/large",base);assert(!mkdir(root,0700));
    snprintf(zip,sizeof(zip),"%s/synthetic/large.zip",hosts);
    snprintf(list,sizeof(list),"%s/client/.ps5pcgl-files",root);
    SoOffer big={.package=parsed,.available=1,.required=3};SoClient c;
    unsigned char *bytes;size_t n;file(zip,0,1u<<20,&bytes,&n);
    unsigned char hash[32];runtime_sha256(bytes,n,hash);runtime_sha256_hex(hash,big.package.sha);
    memory_free(bytes);big.package.size=n;
    const char *save=package;package=zip;
    assert(!so_client_apply(root,hosts,&big,&cancel,NULL,NULL,NULL,&c)&&!so_client_check(root,&c));
    assert(!stat(list,&st)&&st.st_size>8192);
    package=save;first_range=UINT64_MAX;
}
int main(int argc,char **argv)
{
    assert(argc==7||argc==9);manifest=argv[6];shim_tracked=!strcmp(argv[3],"tracked");package=argv[4];synthetic=!strcmp(argv[5],"synthetic");session.cancelled=&cancel;
    session.steamid=OWNER;session.cm=(SteamCM *)&session;session.status.state=3;
    unsigned char *token;size_t len;file("token",0,8192,&token,&len);strcpy(session.token,(char *)token);memory_free(token);
    char parent[256];snprintf(parent,sizeof(parent),"%s/online",argv[1]);
    SoClient client;
    unsigned char *vdf;size_t bytes;
    file(manifest,0,1u<<20,&vdf,&bytes);
    assert(!so_package_parse((SteamSlice){vdf,bytes},&parsed));memory_free(vdf);
    malformed();if(synthetic){unsupported_tests(argv[1],argv[2]);regression(argv[1],argv[2]);trials(argv[1],argv[2]);}
    SoOffer offer={0};
    unsigned initial=manifest_calls;
    assert(!so_client_query(parent,SO_QUERY_START,&offer,&cancel)&&manifest_calls==initial&&!offer.off);
    assert(!so_client_query(parent,SO_TOGGLE,&offer,&cancel)&&offer.off);
    assert(!so_client_query(parent,SO_QUERY_START,&offer,&cancel)&&manifest_calls==initial);
    int dir=so_root(parent);assert(dir>=0);
    put("online/file","x");assert(!link("online/file","online/hard"));
    assert(so_file(dir,"file")<0&&so_atomic(dir,"file","z",1)==SO_CONFLICT);
    test_close(dir);
    if(shim_tracked){
        check_platform(argv[1]);
        int root=so_root(parent),copy=dup(root);assert(root>=0&&copy>=0);
        assert(test_openat(copy,".",O_RDONLY|O_DIRECTORY)<0&&errno==ENOSYS);close(copy);test_close(root);
        int untracked=open(parent,O_RDONLY|O_DIRECTORY);assert(untracked>=0);
        assert(test_openat(untracked,".",O_RDONLY|O_DIRECTORY)<0&&errno==ENOSYS);close(untracked);
    }
    if(synthetic){
        /* Corruption inside the retained prefix must fail the final digest. */
        put("online/." SHC_ARCHIVE ".part","garbage");
        assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_VERIFY);
        assert(first_range==7&&access("online/." SHC_ARCHIVE ".part",F_OK));
        first_range=UINT64_MAX;
    }
    const char *old_part="online/.bins_win64.zip.aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.part";
    const char *foreign="online/.bins_win64.zip.custom.part";
    put(old_part,"old");put(foreign,"user");
    assert(!strcmp(so_message(SO_PACKAGE_GONE),"online.package_gone"));
    http_status=404;assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_PACKAGE_GONE);
    http_status=410;assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_PACKAGE_GONE);
    http_status=503;assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_NET);
    http_status=0;assert(access(old_part,F_OK)&&!access(foreign,F_OK));
    interrupted=1;
    assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_NET&&first_range==0);
    interrupted=0;first_range=UINT64_MAX;
    int rc=so_client_install(parent,argv[2],&cancel,NULL,NULL,&client);
    assert(first_range==256*1024);
    if(rc)fprintf(stderr,"install returned %d\n",rc);assert(!rc);
    assert(!so_client_check(parent,&client));
    assert(!strcmp(client.version,parsed.version));
    if(!synthetic&&!shim_tracked)pe_tests(&client,parent);
    if(!synthetic){
        char path[128];snprintf(path,sizeof(path),"online/.incompatible-%s",client.version);
        client_result(parent,&client,'a');assert(!so_client_recover(parent));
        assert(access(path,F_OK)&&!so_client_verify(parent,&client,SO_ONLINE,NULL));
        assert(!so_client_query(parent,SO_QUERY_FALLBACK,&offer,&cancel)&&!offer.available);
        client_result(parent,&client,'A');assert(!so_client_recover(parent));
    }
    /* Existing receipt, byte-sized indices from the previous launcher. */
    assert(!truncate("online/client/.slots64",130+kSlotCount));
    assert(!so_client_ensure(parent,argv[2],SO_ONLINE|SO_LOCAL_ONLY,&cancel,NULL,NULL,&client));
    unsigned before=manifest_calls;
    if(synthetic){
        assert(!unlink("online/.receipt-" SHC_BUILD)&&!unlink("online/client/.slots64"));
        put("online/client/steam.exe","old host");
        assert(!so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)&&manifest_calls==before);
    }
    assert(!rename("online/client/.slots64","online/table"));
    put("online/client/.slots64","bad");
    assert(so_client_check(parent,&client)==SO_VERIFY&&!so_client_verify(parent,&client,SO_CEG,NULL));
    assert(!rename("online/table","online/client/.slots64")&&!so_client_check(parent,&client));
    assert(!so_client_query(parent,SO_QUERY_START,&offer,&cancel)&&manifest_calls==before);
    assert(!so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)&&manifest_calls==before);
    assert(!so_client_query(parent,SO_TOGGLE,&offer,&cancel)&&!offer.off);
    assert(!so_client_query(parent,SO_QUERY_START,&offer,&cancel)&&!offer.available&&manifest_calls==before+1);
    assert(!so_client_query(parent,SO_QUERY_START,&offer,&cancel)&&manifest_calls==before+1);
    if(argc==9){
        manifest=argv[7];package=argv[8];first_range=UINT64_MAX;
        assert(!so_client_query(parent,SO_QUERY_MANUAL,&offer,&cancel)&&offer.available&&first_range==UINT64_MAX);
        assert(!offer.untested);
        assert(!strcmp(offer.installed,SHC_BUILD)&&!strcmp(offer.package.version,"1797911173"));
        assert(!so_client_query(parent,SO_SKIP,&offer,&cancel)&&!offer.available);
        assert(!so_client_query(parent,SO_QUERY_MANUAL,&offer,&cancel)&&offer.available&&first_range==UINT64_MAX);
        parsed=offer.package;
        assert(!so_client_apply(parent,argv[2],&offer,&cancel,NULL,NULL,NULL,&client));
        assert(!strcmp(client.version,parsed.version)&&!so_client_check(parent,&client));
        assert(so_client_apply(parent,argv[2],&offer,&cancel,NULL,NULL,NULL,&client)==SO_CONFLICT);
        assert(!so_client_check(parent,&client));
    }
    if(synthetic){
        offer=(SoOffer){.available=1,.required=3,.package=parsed};
        strcpy(offer.installed,client.version);strcpy(offer.package.version,"1899999999");
        deny_space=1;client_space=0;
        assert(so_client_apply(parent,argv[2],&offer,&cancel,NULL,NULL,NULL,&client)==SO_IO);
        assert(client_space>=parsed.size+(512u<<20)&&!so_client_check(parent,&client));
        deny_space=0;unsupported=2;
        assert(so_client_apply(parent,argv[2],&offer,&cancel,NULL,NULL,NULL,&client)==SO_UNSUPPORTED);
        assert(!so_client_check(parent,&client)&&!strcmp(client.version,SHC_BUILD));
        unsupported=0;
    }
    if(!synthetic){
        assert(ShcClientAccepted(client.dll64,NULL,0)&&ShcClientAccepted(client.dll32,client.service,1));
    }
    if(argc==9){
        assert(!access("online/.client-prior",F_OK));
        client_result(parent,&client,'A');assert(!so_client_recover(parent)&&!access("online/.client-prior",F_OK));
        client_result(parent,&client,'B');assert(!so_client_recover(parent)&&access("online/.client-prior",F_OK));
    }
    if(synthetic)power_cuts(argv[1],parent,argv[2]);
    check_launch(argv[1],parent);
    check_workshop(argv[1]);
    put(synthetic?"online/client/bin/shaders/example":"online/client/bin/service_current_versions.vdf","rewritten");
    first_range=UINT64_MAX;
    assert(!so_client_check(parent,&client)&&!so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)&&first_range==UINT64_MAX);
    const char *injected[]={"online/client/unknown.DlL","online/client/new.exe","online/client/bin/steam.exe","online/client/bin/extra.dll"};
    for(unsigned i=0;i<4;++i){
        put(injected[i],"unexpected");assert(so_client_check(parent,&client)==SO_VERIFY);
        assert(so_client_verify(parent,&client,SO_ONLINE,&cancel)==SO_VERIFY);
        assert(!unlink(injected[i]));
    }
    assert(!symlink("steamclient64.dll","online/client/link.dll"));
    assert(so_client_check(parent,&client)==SO_VERIFY&&!unlink("online/client/link.dll"));
    cancel_hash=&cancel;
    assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_CANCEL&&first_range==UINT64_MAX);
    atomic_store(&cancel,0);
    assert(!so_client_verify(parent,&client,SO_CEG,&cancel)&&!atomic_load(&cancel));
    assert(so_client_verify(parent,&client,SO_ONLINE,&cancel)==SO_CANCEL);
    cancel_hash=NULL;atomic_store(&cancel,0);
    assert(!so_client_verify(parent,&client,SO_ONLINE,&cancel));
    /* Selected DLLs only at handoff. Full preflight still detects unrelated tampering. */
    assert(!rename("online/client/steamclient.dll","online/client32"));
    put("online/client/steamclient.dll","damaged");
    assert(!so_client_verify(parent,&client,SO_ONLINE,&cancel)&&client.dll64[0]&&!client.dll32[0]);
    assert(so_client_verify(parent,&client,SO_CEG,&cancel)==SO_VERIFY);
    assert(so_client_check(parent,&client)==SO_VERIFY);
    assert(!rename("online/client32","online/client/steamclient.dll"));
    /* A rewritten marker cannot override the independently protected inventory. */
    assert(!rename("online/client/.ps5pcgl-client","online/saved"));
    SoClient other={0};strcpy(other.version,"1797911173");
    strcpy(other.dll64,"86733271337f4da121be79dbf1112373ffe1dc96484e4f5d8882f4bdafe0a8b1");
    FILE *marker=fopen("online/client/.ps5pcgl-client","wb");
    assert(marker&&fwrite(&other,1,sizeof(other),marker)==sizeof(other)&&!fclose(marker));
    assert(so_client_check(parent,&client)==SO_VERIFY);
    assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_VERIFY);
    assert(!rename("online/saved","online/client/.ps5pcgl-client")&&!so_client_check(parent,&client));
    /* Corrupt a DLL while leaving the trusted list intact. */
    assert(!rename("online/client/steamclient64.dll","online/original"));
    put("online/client/steamclient64.dll","damaged");
    assert(!so_client_verify(parent,&client,SO_CEG,&cancel)&&client.dll32[0]&&client.service[0]&&!client.dll64[0]);
    assert(so_client_verify(parent,&client,SO_ONLINE,&cancel)==SO_VERIFY);
    assert(so_client_check(parent,&client)==SO_VERIFY);
    assert(!rename("online/original","online/client/steamclient64.dll"));
    put("online/client/.ps5pcgl-files","short");
    assert(so_client_check(parent,&client)==SO_VERIFY);
    fault=1;assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_VERIFY);
    assert(!access("online/client/steam.exe",F_OK));
    atomic_store(&cancel,1);
    assert(so_client_install(parent,argv[2],&cancel,NULL,NULL,&client)==SO_CANCEL);
    MemoryStats m;memory_stats(&m);assert(!m.current);
    return 0;
}
