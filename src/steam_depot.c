/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(steam): Install-time CM requests and PICS appinfo to install info | Żądania CM przy instalacji i appinfo PICS na dane instalacji
 * Install-time CM requests (task 41) and PICS appinfo -> SteamAppInstallInfo.
 * Protocol facts (field numbers, EMsgs, selection rules) follow
 * docs/research/STEAM_DEPOT_PROTOCOL.md: SteamKit 2049844f, DepotDownloader
 * 6396afe2, SteamDatabase/Protobufs 6c35e1ad. No code was copied.
 * Diagnostics (depot.stage / depot.failed) codes: docs/STEAM_DEPOTS.md. */
#include "steam_depot.h"
#include "steam_native_internal.h"
#include "steam_family.h"
#include "steam_vdf.h"
#include "memory_budget.h"
#include "diagnostics.h"
#include "net_platform.h"
#include <string.h>
#include <strings.h>

enum {STAGE_APPINFO=1,STAGE_APPINFO_READY=2,STAGE_OWNERSHIP=3,STAGE_OWNERSHIP_READY=4,STAGE_KEY=5,STAGE_CODE=6,STAGE_SERVERS=7,STAGE_TICKET=8};
#define OWNED_DEPOTS_MAX 262144u
#define PACKAGE_DEPOTS_MAX 65536u
#define PACKAGE_APPS_MAX 20000u
#define TICKET_MAX 16384u
#define SERVER_ENTRIES_MAX 256u
#define APPINFO_VALUE_LIMIT 4096u

/* A failed send/receive may have stopped inside a WebSocket frame; WebSocket
 * framing errors are STEAM_IO_PROTOCOL too, so the CM layer's broken flag
 * decides, not the code alone: never reuse such a stream. A rejected complete
 * frame, our own validation (PROTOCOL/NOT_FOUND) or an allocation failure
 * keeps the session. If a notification already moved the session out of
 * state 3 (logoff, invalid credentials), steam_native_poll owns that
 * transition and it must not be overwritten with state 7. */
static int transport(SteamNative *s,int rc){
    if(rc&&s->status.state==3&&(steam_cm_broken(s->cm)||(rc!=STEAM_IO_PROTOCOL&&rc!=STEAM_IO_NOT_FOUND&&rc!=STEAM_IO_LIMIT)))steam_native_interrupt(s);
    return rc;
}
static int failed(int stage,int rc,uint64_t eresult){diag_emit(DIAG_DEPOT_FAILED,stage,eresult>1&&eresult<=1000000?(int)eresult:rc);return rc;}
static void set_result(int *out,int value){if(out)*out=value;}

/* ---------- pure helpers ---------- */
static int u64_text(const char *v,uint64_t *out){
    uint64_t n=0;size_t i=0;if(!v||!v[0])return 0;
    for(;v[i];++i){unsigned d=(unsigned char)v[i]-'0';if(d>9||i>=20||n>(UINT64_MAX-d)/10)return 0;n=n*10+d;}
    *out=n;return 1;
}
static int u32_text(const char *v,uint32_t *out){uint64_t n;if(!u64_text(v,&n)||n>UINT32_MAX)return 0;*out=(uint32_t)n;return 1;}
static int flag_text(const char *v){return v[0]&&!(v[0]=='0'&&!v[1]);}
static int printable(const char *v){for(const unsigned char *p=(const unsigned char *)v;*p;++p)if(*p<32||*p==127)return 0;return 1;}
static int copy_text(char *out,size_t cap,const char *v,int truncated){size_t n=strlen(v);if(truncated||n>=cap||!printable(v))return 0;memcpy(out,v,n+1);return 1;}
/* UTF-8 safe cut for display-only text. */
static void copy_display(char *out,size_t cap,const char *v){
    size_t n=0;const unsigned char *p=(const unsigned char *)v;
    while(p[n]&&n+1<cap)++n;
    if(p[n])while(n&&(p[n]&0xc0)==0x80)--n;
    for(size_t i=0;i<n;++i)out[i]=p[i]<32||p[i]==127?' ':(char)p[i];
    out[n]=0;
}
static void os_list(const char *v,uint8_t *windows,uint8_t *other){
    *windows=*other=0;
    while(*v){
        while(*v==' '||*v=='\t'||*v==',')++v;const char *start=v;while(*v&&*v!=',')++v;const char *end=v;
        while(end>start&&(end[-1]==' '||end[-1]=='\t'))--end;size_t n=(size_t)(end-start);if(!n)continue;
        char word[16];if(n<sizeof(word)){memcpy(word,start,n);word[n]=0;}else word[0]=0;
        if(steam_vdf_key(word,"windows"))*windows=1;else *other=1;
    }
}
/* Steam "realm" of a depot: empty = the global realm, else a comma list that must name "steamglobal" (any case, blanks
 * around the names). Idea from Playden's RealmIsGlobal (leolobato/playden-ps5 98cb2d9 src/steam/backend/app_info.cpp,
 * reimplemented). */
int steam_depot_global_realm(const char *v){
    if(!v)return 1;int empty=1;
    while(*v){
        while(*v==' '||*v=='\t'||*v==',')++v;const char *start=v;while(*v&&*v!=',')++v;const char *end=v;
        while(end>start&&(end[-1]==' '||end[-1]=='\t'))--end;size_t n=(size_t)(end-start);if(!n)continue;empty=0;
        if(n==11&&!strncasecmp(start,"steamglobal",11))return 1;
    }
    return empty;
}
static uint8_t os_arch(const char *v){return !strcmp(v,"64")?STEAM_ARCH_64:!strcmp(v,"32")?STEAM_ARCH_32:STEAM_ARCH_ANY;}
/* Length of one valid UTF-8 scalar at p (no overlongs/surrogates), 0 if invalid. */
static unsigned utf8_scalar(const unsigned char *p){
    unsigned c=p[0];if(c<0x80)return 1;unsigned len=c>=0xc2&&c<=0xdf?2:c>=0xe0&&c<=0xef?3:c>=0xf0&&c<=0xf4?4:0;if(!len)return 0;
    uint32_t cp=c&(0x7fu>>len);for(unsigned k=1;k<len;++k){if((p[k]&0xc0)!=0x80)return 0;cp=(cp<<6)|(p[k]&63u);}
    return (len==3&&cp<0x800)||(len==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff)?0:len;
}
/* config/installdir -> one portable path component, "" if nothing usable. */
static void install_dir(char out[128],const char *v){
    size_t n=0;const unsigned char *p=(const unsigned char *)v;
    for(size_t i=0;p[i]&&n<127;){
        unsigned char c=p[i];unsigned len=utf8_scalar(p+i);
        if(!len){out[n++]='_';++i;continue;}
        if(len==1){out[n++]=c<32||c==127||strchr("<>:\"/\\|?*",c)?'_':(char)c;++i;continue;}
        if(n+len>127)break;memcpy(out+n,p+i,len);n+=len;i+=len;
    }
    while(n&&(out[n-1]==' '||out[n-1]=='.'))--n;
    size_t lead=0;while(lead<n&&out[lead]==' ')++lead;for(size_t i=lead;i<n;++i)out[i-lead]=out[i];n-=lead;out[n]=0;
}

/* ---------- appinfo text -> install info ---------- */
typedef struct {SteamAppInstallInfo *info;uint32_t appid;int depot,launch,cloud,bad;
    const char *branch;SteamBranchList *list;SteamBranch row;int blocked,found,unavailable,encrypted;
    int owner,has_manifests;SteamDepotInfo fallback; /* public manifest of the current depot, for depotfromapp only */
} AppParse;
static int at(const SteamVdfNode *n,unsigned i,const char *name){return n->depth>i&&steam_vdf_key(n->path[i],name);}
/* PICS may put pwdrequired last. Do not publish a row or accept a build until the closing brace. */
static int branch_event(AppParse *p,int event,const SteamVdfNode *n){
    if(n->depth==3&&event==STEAM_VDF_OPEN){
        memset(&p->row,0,sizeof(p->row));p->blocked=0;
        if(!n->truncated&&steam_branch_valid(n->key))strcpy(p->row.name,n->key);
    }else if(n->depth==4&&p->row.name[0]){
        if(steam_vdf_key(n->key,"pwdrequired")){
            if(event!=STEAM_VDF_VALUE||n->truncated||strcmp(n->value,"0"))p->blocked=1;
        }else if(event==STEAM_VDF_VALUE){
            if(steam_vdf_key(n->key,"buildid"))u32_text(n->value,&p->row.build);
            else if(steam_vdf_key(n->key,"timeupdated"))u32_text(n->value,&p->row.updated);
            else if(steam_vdf_key(n->key,"description")){
                copy_display(p->row.description,sizeof(p->row.description),n->value);
                if(steam_vdf_clean_name(p->row.description,n->truncated))p->row.description[0]=0;
            }
        }
    }else if(n->depth==3&&event==STEAM_VDF_CLOSE&&p->row.name[0]){
        int pub=steam_vdf_key(p->row.name,"public");
        if(pub)strcpy(p->row.name,"public");
        if(!pub&&steam_vdf_key(p->row.name,p->branch)&&strcmp(p->row.name,p->branch))p->unavailable=1;
        if(!strcmp(p->row.name,p->branch)){
            if(!pub&&(p->found||p->blocked))p->unavailable=1;
            p->found=1;p->info->build_id=p->row.build;
        }
        SteamBranchList *l=p->list;
        if(l&&pub)l->rows[0]=p->row;
        else if(l&&!p->blocked){
            for(unsigned i=1;i<l->count;++i)if(steam_vdf_key(l->rows[i].name,p->row.name))return -1;
            if(l->count<STEAM_BRANCH_MAX)l->rows[l->count++]=p->row;
        }
        p->row.name[0]=0;
    }
    return 0;
}
static int unconditional_base(const SteamDepotInfo *d){
    return (d->os_windows||!d->os_other)&&!d->lowviolence&&!d->optional&&!d->other_realm&&
        !d->shared_install&&!d->dlc_appid&&!d->language[0]&&d->arch!=STEAM_ARCH_32&&!d->depot_from_app;
}
/* Legacy encrypted manifests are another indication of a locked branch. They may precede
 * the branch dictionary. A second bounded walk only for a list with such depots avoids
 * keeping an unbounded set of names. */
static int hide_encrypted(void *ctx,int event,const SteamVdfNode *n){
    AppParse *p=ctx;SteamBranchList *l=p->list;uint32_t id;
    if(event==STEAM_VDF_CLOSE||n->depth!=4||!at(n,1,"depots")||!at(n,3,"encryptedmanifests")||!u32_text(n->path[2],&id))return 0;
    /* Only hide unconditional Windows content here. The planner knows which
     * DLC, language, architecture and licensed depots this player needs. */
    const SteamDepotInfo *d=NULL;
    for(unsigned i=0;i<p->info->depot_count;++i)if(p->info->depots[i].depot_id==id)d=&p->info->depots[i];
    if(!d||!unconditional_base(d))return 0;
    for(unsigned i=1;i<l->count;++i)if(steam_vdf_key(n->key,l->rows[i].name)){
        --l->count;memmove(l->rows+i,l->rows+i+1,(l->count-i)*sizeof(*l->rows));break;}
    return 0;
}
static int depot_open(AppParse *p,const char *key){
    SteamAppInstallInfo *in=p->info;uint32_t id;if(!u32_text(key,&id)||!id)return 0; /* branches, baselanguages, ... */
    for(uint32_t i=0;i<in->depot_count;++i)if(in->depots[i].depot_id==id)return -1;
    if(in->depot_count>=STEAM_APPINFO_DEPOTS){if(in->branch[0])return STEAM_IO_PROTOCOL;in->truncated=1;p->depot=-1;return 0;}
    p->has_manifests=0;if(p->owner)memset(&p->fallback,0,sizeof(p->fallback));
    memset(&in->depots[in->depot_count],0,sizeof(SteamDepotInfo));in->depots[in->depot_count].depot_id=id;p->depot=1;p->bad=0;return 0;
}
static void depot_value(AppParse *p,const SteamVdfNode *n){
    SteamDepotInfo *d=&p->info->depots[p->info->depot_count];const char *k=n->key,*v=n->value;unsigned depth=n->depth;
    if(depth==3){
        if(steam_vdf_key(k,"dlcappid")){if(!u32_text(v,&d->dlc_appid))p->bad=1;}
        else if(steam_vdf_key(k,"depotfromapp")){if(!u32_text(v,&d->depot_from_app))p->bad=1;}
        else if(steam_vdf_key(k,"sharedinstall"))d->shared_install=(uint8_t)flag_text(v);
        else if(steam_vdf_key(k,"systemdefined"))d->system_defined=(uint8_t)flag_text(v);
        else if(steam_vdf_key(k,"name"))d->vc_redist=v&&!strncasecmp(v,"VC ",3)&&strstr(v,"Redist");
        /* Depot-level "optional" (console: Trine 2 depot 35724, no dlcappid/oslist): opt-in content that
         * no package grants; Steam refuses its key (EResult 15), so it is never base content. */
        else if(steam_vdf_key(k,"optional"))d->optional|=(uint8_t)flag_text(v);
    }else if(depth==4&&at(n,3,"config")){
        if(steam_vdf_key(k,"oslist"))os_list(v,&d->os_windows,&d->os_other);
        else if(steam_vdf_key(k,"osarch"))d->arch=os_arch(v);
        else if(steam_vdf_key(k,"language")){if(!copy_text(d->language,sizeof(d->language),v,n->truncated))strcpy(d->language,"?");for(char *c=d->language;*c;++c)if(*c>='A'&&*c<='Z')*c+=32;}
        else if(steam_vdf_key(k,"lowviolence"))d->lowviolence=(uint8_t)flag_text(v);
        else if(steam_vdf_key(k,"realm"))d->other_realm=(uint8_t)!steam_depot_global_realm(v);
        else if(steam_vdf_key(k,"optionaldlc"))d->optional|=(uint8_t)flag_text(v);
    }else if((depth==4||depth==5)&&at(n,3,"manifests")){
        const char *name=depth==4?k:n->path[4];
        if(!steam_vdf_key(name,p->branch)){
            if(!p->owner||!steam_vdf_key(name,"public"))return;
            d=&p->fallback;
        }
        if(depth==4||steam_vdf_key(k,"gid")){if(!u64_text(v,&d->manifest_gid))p->bad=1;}
        else if(steam_vdf_key(k,"size")){if(!u64_text(v,&d->size))d->size=0;}
        else if(steam_vdf_key(k,"download")){if(!u64_text(v,&d->download))d->download=0;}
    }
}
static void launch_value(AppParse *p,const SteamVdfNode *n){
    SteamLaunchOption *l=&p->info->launch[p->info->launch_count];const char *k=n->key,*v=n->value;
    if(n->depth==4){
        if(steam_vdf_key(k,"executable")){if(!copy_text(l->executable,sizeof(l->executable),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"arguments")){if(!copy_text(l->arguments,sizeof(l->arguments),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"workingdir")){if(!copy_text(l->working_dir,sizeof(l->working_dir),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"description"))copy_display(l->description,sizeof(l->description),v);
        else if(steam_vdf_key(k,"type"))l->is_default=!v[0]||steam_vdf_key(v,"default");
    }else if(n->depth==5&&at(n,4,"config")){
        if(steam_vdf_key(k,"oslist"))os_list(v,&l->os_windows,&l->os_other);
        else if(steam_vdf_key(k,"osarch"))l->arch=os_arch(v);
        else if(steam_vdf_key(k,"betakey")){
            /* The picker skips beta-only rows. Release only this branch's entry, even for a 64-byte name. */
            if(p->info->branch[0]&&!n->truncated&&!strcmp(v,p->branch))l->beta_key[0]=0;
            else if(!copy_text(l->beta_key,sizeof(l->beta_key),v,n->truncated))p->bad=1;
        }
    }
}
static void cloud_value(AppParse *p,const SteamVdfNode *n){
    SteamCloudRule *r=&p->info->cloud[p->info->cloud_count];const char *k=n->key,*v=n->value;
    if(n->depth==4){
        if(steam_vdf_key(k,"root")){if(!copy_text(r->root,sizeof(r->root),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"path")){if(!copy_text(r->path,sizeof(r->path),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"pattern")){if(!copy_text(r->pattern,sizeof(r->pattern),v,n->truncated))p->bad=1;}
        else if(steam_vdf_key(k,"recursive"))r->recursive=(uint8_t)flag_text(v);
    }else if(n->depth==5&&at(n,4,"platforms")){
        if(steam_vdf_key(v,"windows")||steam_vdf_key(v,"all"))r->os_windows=1;else if(v[0])r->os_other=1;
    }
}
static int appinfo_visit(void *ctx,int event,const SteamVdfNode *n){
    AppParse *p=ctx;SteamAppInstallInfo *in=p->info;unsigned d=n->depth;
    if(d>=3&&at(n,1,"depots")&&at(n,2,"branches"))return branch_event(p,event,n);
    if(d==4&&p->depot==1&&(at(n,3,"manifests")||at(n,3,"encryptedmanifests"))){
        SteamDepotInfo *dep=&in->depots[in->depot_count];
        p->has_manifests=1;
        if(at(n,3,"encryptedmanifests")){
            p->encrypted=1;
            if(steam_vdf_key(n->key,p->branch))dep->encrypted=1;
        }
    }
    if(event==STEAM_VDF_OPEN){
        if(!d)return steam_vdf_key(n->key,"appinfo")?0:-1;
        if(d==1&&steam_vdf_key(n->key,"ufs"))in->has_cloud=1;
        if(d==2&&at(n,1,"depots"))return depot_open(p,n->key);
        if(d==3&&at(n,1,"config")&&at(n,2,"launch")){
            if(in->launch_count>=STEAM_APPINFO_LAUNCH){in->truncated=1;p->launch=-1;return 0;}
            SteamLaunchOption *l=&in->launch[in->launch_count];memset(l,0,sizeof(*l));l->is_default=1;p->launch=1;p->bad=0;
        }
        if(d==3&&at(n,1,"ufs")&&at(n,2,"savefiles")){
            if(in->cloud_count>=STEAM_APPINFO_CLOUD){in->truncated=1;p->cloud=-1;return 0;}
            memset(&in->cloud[in->cloud_count],0,sizeof(SteamCloudRule));p->cloud=1;p->bad=0;
        }
        return 0;
    }
    if(event==STEAM_VDF_CLOSE){
        if(d==2&&at(n,1,"depots")&&p->depot){
            if(p->depot==1&&in->branch[0]){
                SteamDepotInfo *dep=&in->depots[in->depot_count];
                if(p->bad)return STEAM_IO_PROTOCOL;
                if(p->owner&&!dep->manifest_gid&&!dep->encrypted){
                    dep->manifest_gid=p->fallback.manifest_gid;dep->size=p->fallback.size;dep->download=p->fallback.download;
                    dep->public_manifest=dep->manifest_gid!=0;
                }
                if(!p->owner&&dep->encrypted&&unconditional_base(dep))p->unavailable=1;
                /* Leave headroom for all 64 depots in the aggregate size fields. */
                if(dep->size>UINT64_MAX/STEAM_APPINFO_DEPOTS||dep->download>UINT64_MAX/STEAM_APPINFO_DEPOTS)return STEAM_IO_PROTOCOL;
            }
            if(p->depot==1&&!p->bad){
                SteamDepotInfo *dep=&in->depots[in->depot_count++];
                /* Public keeps its rule: any reference without a public manifest asks the owner. */
                dep->needs_owner=dep->depot_from_app&&dep->depot_from_app!=in->appid&&(in->branch[0]?!p->has_manifests:!dep->manifest_gid);
            }else if(p->depot==1)in->truncated=1;
            p->depot=0;
        }
        if(d==3&&at(n,1,"config")&&at(n,2,"launch")&&p->launch){
            if(p->launch==1){if(!p->bad&&in->launch[in->launch_count].executable[0])++in->launch_count;else if(p->bad)in->truncated=1;}
            p->launch=0;
        }
        if(d==3&&at(n,1,"ufs")&&at(n,2,"savefiles")&&p->cloud){
            if(p->cloud==1){if(!p->bad&&in->cloud[in->cloud_count].root[0])++in->cloud_count;else if(p->bad)in->truncated=1;}
            p->cloud=0;
        }
        return 0;
    }
    const char *k=n->key,*v=n->value;
    if(d==1&&steam_vdf_key(k,"appid")){uint32_t id;return u32_text(v,&id)&&id==p->appid?0:-1;}
    if(d==2&&at(n,1,"common")&&steam_vdf_key(k,"name")){
        char name[257];size_t len=strlen(v);int cut=n->truncated||len>256;if(len>256)len=256;memcpy(name,v,len);name[len]=0;
        if(!steam_vdf_clean_name(name,cut))memcpy(in->name,name,strlen(name)+1);
        return 0;
    }
    if(d==2&&at(n,1,"config")&&steam_vdf_key(k,"installdir")){install_dir(in->install_dir,v);return 0;}
    if(d>=3&&at(n,1,"depots")&&p->depot==1){depot_value(p,n);return 0;}
    if(d>=4&&at(n,1,"config")&&at(n,2,"launch")&&p->launch==1){launch_value(p,n);return 0;}
    if(at(n,1,"ufs")){
        if(d==2&&steam_vdf_key(k,"quota")){if(!u64_text(v,&in->cloud_quota))in->cloud_quota=0;}
        else if(d==2&&steam_vdf_key(k,"maxnumfiles")){if(!u32_text(v,&in->cloud_max_files))in->cloud_max_files=0;}
        else if(d>=4&&at(n,2,"savefiles")&&p->cloud==1)cloud_value(p,n);
    }
    return 0;
}
int steam_appinfo_parse(const unsigned char *text,size_t size,uint32_t appid,SteamAppInstallInfo *out){
    return steam_appinfo_branch(text,size,appid,out,NULL,NULL);
}
static int parse_branch(const unsigned char *text,size_t size,uint32_t appid,SteamAppInstallInfo *out,const char *branch,SteamBranchList *list,int owner){
    if(!out)return STEAM_IO_PROTOCOL;memset(out,0,sizeof(*out));
    if(!branch||!*branch)branch="public";
    if(!steam_branch_valid(branch))return STEAM_IO_PROTOCOL;
    if(strcmp(branch,"public"))strcpy(out->branch,branch);
    if(list){memset(list,0,sizeof(*list));list->count=1;strcpy(list->rows[0].name,"public");}
    if(!text||!size||!appid||size>STEAM_VDF_TEXT_LIMIT)return STEAM_IO_PROTOCOL;
    out->appid=appid;AppParse p={.info=out,.appid=appid,.branch=branch,.list=list,.owner=owner};
    int rc=steam_vdf_walk((SteamSlice){text,size},APPINFO_VALUE_LIMIT,appinfo_visit,&p);
    if(!rc&&list&&p.encrypted)rc=steam_vdf_walk((SteamSlice){text,size},APPINFO_VALUE_LIMIT,hide_encrypted,&p);
    if(!rc&&out->branch[0]&&!owner&&(!p.found||p.unavailable))rc=STEAM_BRANCH_UNAVAILABLE;
    if(!rc&&owner&&p.unavailable)for(unsigned i=0;i<out->depot_count;++i){
        SteamDepotInfo *d=&out->depots[i];if(d->manifest_gid&&!d->public_manifest)d->encrypted=1;
    }
    if(rc){memset(out,0,sizeof(*out));return rc==STEAM_BRANCH_UNAVAILABLE?rc:STEAM_IO_PROTOCOL;}
    /* A "ufs" section without quota, file limit or save locations (Cloud switched off) is no Cloud. */
    if(out->has_cloud&&!out->cloud_quota&&!out->cloud_max_files&&!out->cloud_count&&!out->truncated)out->has_cloud=0;
    return 0;
}

int steam_appinfo_branch(const unsigned char *text,size_t size,uint32_t appid,SteamAppInstallInfo *out,const char *branch,SteamBranchList *list){
    return parse_branch(text,size,appid,out,branch,list,0);
}

/* ---------- depot selection (pure) ---------- */
static int windows_depot(const SteamDepotInfo *d){return d->os_windows||!d->os_other;}
int steam_depot_vc_redist(const SteamDepotInfo *d){
    if(!d||!d->shared_install||d->depot_from_app!=STEAM_REDIST_APP)return 0;
    if(d->size>STEAM_REDIST_DEPOT_MAX)return 0;
    return d->vc_redist||(d->depot_id>=STEAM_REDIST_VC_FIRST&&d->depot_id<=STEAM_REDIST_VC_LAST);
}
int steam_depot_select(const SteamAppInstallInfo *info,const char *language,int (*owned_dlc)(void *ctx,uint32_t appid),void *ctx,uint32_t *out,unsigned capacity){
    if(!info||(!out&&capacity)||info->depot_count>STEAM_APPINFO_DEPOTS)return -1;
    unsigned char base[STEAM_APPINFO_DEPOTS]={0};const char *wanted=language&&language[0]?language:"english";int wanted_found=0,has64=0;
    for(uint32_t i=0;i<info->depot_count;++i){
        const SteamDepotInfo *d=&info->depots[i];
        if(!windows_depot(d)||d->lowviolence||d->optional||d->other_realm||(d->shared_install&&!steam_depot_vc_redist(d))||(!d->manifest_gid&&!d->encrypted&&!(info->branch[0]?d->needs_owner!=0:d->depot_from_app!=0)))continue;
        if(d->dlc_appid&&!(owned_dlc&&owned_dlc(ctx,d->dlc_appid)>0))continue;
        base[i]=1;if(d->language[0]&&steam_vdf_key(d->language,wanted))wanted_found=1;
    }
    /* A language the game lacks: English (callers pass steamworks_language_effective of the game's languages, which
     * also falls back to English). No English depot either: no language depot (English lives in the base depots;
     * another language depot may overwrite base files with its translation). */
    if(!wanted_found)wanted="english";
    for(uint32_t i=0;i<info->depot_count;++i){const SteamDepotInfo *d=&info->depots[i];if(base[i]&&d->language[0]&&!steam_vdf_key(d->language,wanted))base[i]=0;if(base[i]&&d->arch==STEAM_ARCH_64)has64=1;}
    unsigned count=0;
    for(uint32_t i=0;i<info->depot_count;++i){
        if(!base[i]||(has64&&info->depots[i].arch==STEAM_ARCH_32))continue;
        if(count>=capacity)return -1;out[count++]=i;
    }
    return (int)count;
}

/* ---------- authenticated requests ---------- */
typedef struct {uint32_t appid;unsigned char *text;size_t size;uint64_t change;int state,seen;} AppText;
static int app_text_part(void *ctx,uint32_t id,int state,uint64_t change,SteamSlice buffer){
    AppText *a=ctx;if(id!=a->appid||a->seen++)return STEAM_IO_PROTOCOL;a->state=state;a->change=change;
    if(state!=STEAM_PICS_FOUND)return 0;
    if(!buffer.size||buffer.size>STEAM_VDF_TEXT_LIMIT)return STEAM_IO_PROTOCOL;
    a->text=memory_alloc(buffer.size+1);if(!a->text)return STEAM_IO_LIMIT;memcpy(a->text,buffer.data,buffer.size);a->text[buffer.size]=0;a->size=buffer.size;return 0;
}
static int app_text(SteamNative *s,uint32_t appid,AppText *a,int *eresult,int reuse){
    *a=(AppText){.appid=appid};set_result(eresult,0);if(!appid)return STEAM_IO_PROTOCOL;
    int rc=steam_native_ready(s);if(rc)return rc;
    /* O2: launch requests (reuse) share this sign-in's last answer for the same app (depot.stage 1 value 1 = reused);
     * installs, update checks and other apps' lookups always ask and never replace it. An expired copy goes first. */
    uint64_t now=np_milliseconds();
    if(s->app_cache_text&&(now<s->app_cache_at||now-s->app_cache_at>=STEAM_APP_CACHE_MS||s->app_cache_owner!=s->steamid)){memory_free(s->app_cache_text);s->app_cache_text=NULL;s->app_cache_size=0;s->app_cache_id=0;}
    if(reuse&&s->app_cache_text&&s->app_cache_id==appid&&s->steamid){
        a->text=memory_alloc(s->app_cache_size+1);if(!a->text)return STEAM_IO_LIMIT;memcpy(a->text,s->app_cache_text,s->app_cache_size);a->text[s->app_cache_size]=0;
        a->size=s->app_cache_size;a->change=s->app_cache_change;a->state=STEAM_PICS_FOUND;a->seen=1;diag_emit(DIAG_DEPOT_STAGE,STAGE_APPINFO,1);set_result(eresult,1);return 0;}
    diag_emit(DIAG_DEPOT_STAGE,STAGE_APPINFO,0);
    uint64_t token=0;unsigned char denied=0;rc=steam_pics_access_tokens(s,&appid,1,&token,&denied);
    if(rc)return failed(STAGE_APPINFO,transport(s,rc),0);
    if(denied){set_result(eresult,15);return failed(STAGE_APPINFO,STEAM_IO_PROTOCOL,15);}
    rc=steam_pics_product(s,0,&appid,&token,1,app_text_part,a);token=0;
    if(!rc&&!a->seen)rc=STEAM_IO_PROTOCOL;
    if(!rc&&a->state==STEAM_PICS_UNKNOWN){set_result(eresult,1);rc=STEAM_IO_NOT_FOUND;}
    else if(!rc&&a->state==STEAM_PICS_MISSING_TOKEN){set_result(eresult,15);memory_free(a->text);a->text=NULL;return failed(STAGE_APPINFO,STEAM_IO_PROTOCOL,15);}
    if(rc){memory_free(a->text);a->text=NULL;a->size=0;return failed(STAGE_APPINFO,transport(s,rc),0);}
    /* Remember it for the next request of the same "Graj" (best effort: no copy, no reuse). */
    if(reuse){memory_free(s->app_cache_text);s->app_cache_text=NULL;s->app_cache_size=0;s->app_cache_id=0;}
    if(reuse&&a->text&&(s->app_cache_text=memory_alloc(a->size+1))){memcpy(s->app_cache_text,a->text,a->size+1);s->app_cache_size=a->size;s->app_cache_id=appid;s->app_cache_change=a->change;s->app_cache_at=now;s->app_cache_owner=s->steamid;}
    set_result(eresult,1);return 0;
}
int steam_native_app_info_text_ex(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size,int reuse){
    if(!text||!size)return STEAM_IO_PROTOCOL;*text=NULL;*size=0;AppText a;int rc=app_text(s,appid,&a,NULL,reuse);if(rc)return rc;
    *text=a.text;*size=a.size;return 0;
}
int steam_native_app_info_text(SteamNative *s,uint32_t appid,unsigned char **text,size_t *size){return steam_native_app_info_text_ex(s,appid,text,size,0);}
int steam_native_app_info(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult){return steam_native_app_info_ex(s,appid,out,eresult,0);}
int steam_native_app_info_ex(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse){
    return steam_native_app_branch(s,appid,out,eresult,reuse,NULL,NULL);
}
int steam_native_app_branch(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,int *eresult,int reuse,const char *branch,SteamBranchList *list){
    if(!out)return STEAM_IO_PROTOCOL;memset(out,0,sizeof(*out));AppText a;int rc=app_text(s,appid,&a,eresult,reuse);if(rc)return rc;
    rc=steam_appinfo_branch(a.text,a.size,appid,out,branch,list);memory_free(a.text);
    if(rc)return failed(STAGE_APPINFO,rc,0);
    out->change_number=a.change;diag_emit(DIAG_DEPOT_STAGE,STAGE_APPINFO_READY,(int)out->depot_count);return 0;
}

/* Shared depots are selected individually from one PICS response. The owner's
 * branch list need not include the game's version. */
int steam_native_depot_owner(SteamNative *s,uint32_t appid,SteamAppInstallInfo *out,const char *branch){
    if(!branch||!*branch||appid==STEAM_REDIST_APP)return steam_native_app_info(s,appid,out,NULL);
    unsigned char *text;size_t size;int rc=steam_native_app_info_text(s,appid,&text,&size);
    if(rc)return rc;
    rc=parse_branch(text,size,appid,out,branch,NULL,1);memory_free(text);return rc;
}

/* Owned-depot set: union of depotids over every licensed package. */
static void sift32(uint32_t *v,size_t n,size_t root){for(;;){size_t c=root*2+1;if(c>=n)return;if(c+1<n&&v[c]<v[c+1])++c;if(v[root]>=v[c])return;uint32_t t=v[root];v[root]=v[c];v[c]=t;root=c;}}
static size_t sort_unique(uint32_t *v,size_t n){
    for(size_t i=n/2;i>0;--i)sift32(v,n,i-1);for(size_t i=n;i>1;--i){uint32_t t=v[0];v[0]=v[i-1];v[i-1]=t;sift32(v,i-1,0);}
    size_t m=0;for(size_t i=0;i<n;++i)if(!m||v[m-1]!=v[i])v[m++]=v[i];return m;
}
typedef struct {uint32_t *depots;size_t count,capacity;uint32_t *apps,*scratch;unsigned skipped;uint32_t *owned_apps;size_t app_count,app_capacity;} Owned;
static int owned_part(void *ctx,uint32_t id,int state,uint64_t change,SteamSlice buffer){
    Owned *o=ctx;(void)change;
    /* An unknown/tokenless package grants nothing; it can never add a depot. */
    if(state!=STEAM_PICS_FOUND){++o->skipped;return 0;}
    size_t apps=0,depots=0;if(steam_kv_package_ids(buffer,id,o->apps,PACKAGE_APPS_MAX,&apps,o->scratch,PACKAGE_DEPOTS_MAX,&depots))return STEAM_IO_PROTOCOL;
    for(size_t i=0;i<apps;++i){
        if(o->app_count==o->app_capacity){
            o->app_count=sort_unique(o->owned_apps,o->app_count);
            if(o->app_count>o->app_capacity-o->app_capacity/4&&o->app_capacity<OWNED_DEPOTS_MAX){
                size_t next=o->app_capacity*2>OWNED_DEPOTS_MAX?OWNED_DEPOTS_MAX:o->app_capacity*2;
                uint32_t *grown=memory_realloc(o->owned_apps,next*sizeof(uint32_t));if(!grown)return STEAM_IO_LIMIT;o->owned_apps=grown;o->app_capacity=next;
            }
            if(o->app_count==o->app_capacity)return STEAM_IO_LIMIT;
        }
        o->owned_apps[o->app_count++]=o->apps[i];
    }
    for(size_t i=0;i<depots;++i){
        if(o->count==o->capacity){
            o->count=sort_unique(o->depots,o->count);
            if(o->count>o->capacity-o->capacity/4&&o->capacity<OWNED_DEPOTS_MAX){
                size_t next=o->capacity*2>OWNED_DEPOTS_MAX?OWNED_DEPOTS_MAX:o->capacity*2;
                uint32_t *grown=memory_realloc(o->depots,next*sizeof(uint32_t));if(!grown)return STEAM_IO_LIMIT;o->depots=grown;o->capacity=next;
            }
            if(o->count==o->capacity)return STEAM_IO_LIMIT;
        }
        o->depots[o->count++]=o->scratch[i];
    }
    return 0;
}
static int owned_depots(SteamNative *s){
    int rc=steam_native_ready(s);if(rc)return rc;
    rc=steam_native_wait_licenses(s,30000);if(rc)return transport(s,rc);
    if(s->owned_depot_ready&&s->owned_depot_generation==s->license_generation)return 0;
    unsigned generation=s->license_generation;size_t licenses=s->license_count;
    diag_emit(DIAG_DEPOT_STAGE,STAGE_OWNERSHIP,(int)licenses);
    uint32_t *ids=memory_calloc(licenses?licenses:1,sizeof(uint32_t));uint64_t *tokens=memory_calloc(licenses?licenses:1,sizeof(uint64_t));
    Owned o={.capacity=4096,.app_capacity=4096};o.depots=memory_alloc(o.capacity*sizeof(uint32_t));o.owned_apps=memory_alloc(o.app_capacity*sizeof(uint32_t));o.apps=memory_alloc(PACKAGE_APPS_MAX*sizeof(uint32_t));o.scratch=memory_alloc(PACKAGE_DEPOTS_MAX*sizeof(uint32_t));
    if(!ids||!tokens||!o.depots||!o.owned_apps||!o.apps||!o.scratch){rc=STEAM_IO_LIMIT;goto done;}
    for(size_t i=0;i<licenses;++i){ids[i]=s->licenses[i].id;tokens[i]=s->licenses[i].token;}
    for(size_t first=0;first<licenses&&!rc;first+=STEAM_PICS_BATCH){
        size_t n=licenses-first<STEAM_PICS_BATCH?licenses-first:STEAM_PICS_BATCH;
        rc=steam_pics_product(s,1,ids+first,tokens+first,n,owned_part,&o);
        if(!rc&&s->license_generation!=generation)rc=STEAM_IO_PROTOCOL; /* licenses changed mid-scan: caller retries */
    }
    if(rc){rc=transport(s,rc);goto done;}
    o.count=sort_unique(o.depots,o.count);
    {uint32_t *exact=o.count?memory_realloc(o.depots,o.count*sizeof(uint32_t)):NULL;if(exact)o.depots=exact;}
    memory_free(s->owned_depots);s->owned_depots=o.count?o.depots:NULL;if(!o.count)memory_free(o.depots);o.depots=NULL;
    o.app_count=sort_unique(o.owned_apps,o.app_count);
    memory_free(s->owned_pkg_apps);s->owned_pkg_apps=o.app_count?o.owned_apps:NULL;s->owned_pkg_app_count=o.app_count;if(!o.app_count)memory_free(o.owned_apps);o.owned_apps=NULL;
    s->owned_depot_count=o.count;s->owned_depot_generation=generation;s->owned_depot_ready=1;
    diag_emit(DIAG_DEPOT_STAGE,STAGE_OWNERSHIP_READY,(int)(o.count>1000000?1000000:o.count));
 done:
    if(tokens)steam_secure_zero(tokens,(licenses?licenses:1)*sizeof(uint64_t));
    memory_free(ids);memory_free(tokens);memory_free(o.depots);memory_free(o.owned_apps);memory_free(o.apps);memory_free(o.scratch);
    return rc?failed(STAGE_OWNERSHIP,rc,0):0;
}
int steam_native_owns_depot(SteamNative *s,uint32_t depot_id){
    if(!depot_id)return STEAM_IO_PROTOCOL;int rc=steam_native_ready(s);if(!rc)rc=owned_depots(s);if(rc)return rc;
    size_t lo=0,hi=s->owned_depot_count;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(s->owned_depots[mid]<depot_id)lo=mid+1;else hi=mid;}
    return lo<s->owned_depot_count&&s->owned_depots[lo]==depot_id;
}

int steam_native_personal_app(SteamNative *s,uint32_t appid){
    if(!appid)return STEAM_IO_PROTOCOL;int rc=steam_native_ready(s);if(!rc)rc=owned_depots(s);if(rc)return rc;
    size_t lo=0,hi=s->owned_pkg_app_count;while(lo<hi){size_t mid=lo+(hi-lo)/2;if(s->owned_pkg_apps[mid]<appid)lo=mid+1;else hi=mid;}
    return lo<s->owned_pkg_app_count&&s->owned_pkg_apps[lo]==appid;
}

int steam_native_owns_app(SteamNative *s,uint32_t appid){
    int own=steam_native_personal_app(s,appid);if(own)return own;
    int rc=steam_family_refresh(s);return rc?rc:steam_family_owner(s,appid)!=0;
}
int steam_native_access(SteamNative *s,uint32_t appid,int family,int playing,uint32_t *owner){
    *owner=0;
    if(family<=0)return 0; /* The ordinary path needs neither a licence rescan nor a free play session. */
    /* A confirmed grant already excludes personal packages of this generation. */
    if(!steam_family_owner(s,appid)){
        int own=steam_native_personal_app(s,appid);
        if(own<0)return STEAM_ACCESS_UNKNOWN;
        if(own)return 0; /* acquired since the saved catalog */
        if(playing&&s->playing_blocked)return STEAM_ACCESS_BLOCKED;
        if(steam_family_refresh(s))return STEAM_ACCESS_UNKNOWN;
    }
    if(playing&&s->playing_blocked)return STEAM_ACCESS_BLOCKED;
    *owner=steam_family_owner(s,appid);
    return *owner?0:STEAM_ACCESS_LOST;
}
int steam_native_copy_content(SteamNative *s,uint32_t appid,uint32_t dlc,uint32_t depot){
    uint32_t owner=steam_family_owner(s,appid);if(!owner)return 0;
    const SteamFamily *f=&s->family;unsigned mask=0;
    for(unsigned i=0;i<STEAM_FAMILY_MEMBERS;++i)if(f->owners[i]==owner)mask=1u<<i;
    const FamilyGrant *d=steam_family_find(f->depots,f->depot_count,depot);
    if(!dlc)return d&&(d->owners&mask);
    const FamilyGrant *a=steam_family_find(f->apps,f->count,dlc);
    return a&&a->dlc&&(a->owners&mask)&&((a->licensed&mask)||(d&&(d->owners&mask)));
}

int steam_native_depot_key(SteamNative *s,uint32_t appid,uint32_t depot_id,unsigned char key[32],int *eresult){
    set_result(eresult,0);if(!key)return STEAM_IO_PROTOCOL;steam_secure_zero(key,32);if(!appid||!depot_id)return STEAM_IO_PROTOCOL;
    int rc=steam_native_ready(s);if(rc)return failed(STAGE_KEY,rc,0);rc=steam_native_keepalive(s);if(rc)return failed(STAGE_KEY,transport(s,rc),0);
    unsigned char body[16];SteamWriter w;sw_init(&w,body,sizeof(body));sw_var(&w,1,depot_id);sw_var(&w,2,appid);if(w.error)return STEAM_IO_LIMIT;
    SteamSlice reply;int header=2;rc=steam_cm_request(s->cm,5438,(SteamSlice){body,w.size},NULL,20000,&reply,&header);
    if(rc)return failed(STAGE_KEY,transport(s,rc),0);
    /* Body eresult (field 1, default 2) is authoritative; the header may omit it. */
    uint64_t result=2,depot=0;SteamSlice secret={0};
    if(sr_u64(reply,1,&result)<0||sr_u64(reply,2,&depot)<0||sr_slice(reply,3,&secret)<0||!result||result>1000000)rc=STEAM_IO_PROTOCOL;
    else{set_result(eresult,(int)result);if(result!=1||depot!=depot_id||secret.size!=32)rc=STEAM_IO_PROTOCOL;else memcpy(key,secret.data,32);}
    steam_cm_forget_reply(s->cm);
    if(rc){steam_secure_zero(key,32);return failed(STAGE_KEY,rc,rc==STEAM_IO_PROTOCOL&&result<=1000000?result:0);}
    diag_emit(DIAG_DEPOT_STAGE,STAGE_KEY,0);return 0;
}
int steam_native_manifest_code(SteamNative *s,uint32_t appid,uint32_t depot_id,uint64_t gid,const char *branch,uint64_t *code,int *eresult){
    set_result(eresult,0);if(!code)return STEAM_IO_PROTOCOL;*code=0;if(!appid||!depot_id||!gid)return STEAM_IO_PROTOCOL;
    int public_branch=!branch||!branch[0]||!strcmp(branch,"public");if(!public_branch&&!steam_branch_valid(branch))return STEAM_IO_PROTOCOL;
    int rc=steam_native_ready(s);if(rc)return failed(STAGE_CODE,rc,0);rc=steam_native_keepalive(s);if(rc)return failed(STAGE_CODE,transport(s,rc),0);
    unsigned char body[128];SteamWriter w;sw_init(&w,body,sizeof(body));sw_var(&w,1,appid);sw_var(&w,2,depot_id);sw_var(&w,3,gid);if(!public_branch)sw_string(&w,4,branch);if(w.error)return STEAM_IO_LIMIT;
    SteamSlice reply;int result=2;rc=steam_cm_request(s->cm,151,(SteamSlice){body,w.size},"ContentServerDirectory.GetManifestRequestCode#1",20000,&reply,&result);
    if(rc)return failed(STAGE_CODE,transport(s,rc),0);
    set_result(eresult,result);uint64_t value=0;int has=0;
    if(result!=1)rc=STEAM_IO_PROTOCOL;
    else if((has=sr_u64(reply,1,&value))<0)rc=STEAM_IO_PROTOCOL;   /* malformed reply */
    /* OK without a code (absent or 0) = no access: fatal for this depot, reported as
     * AccessDenied so callers never retry it as a network error (research 2.2). */
    else if(!has||!value){rc=STEAM_IO_PROTOCOL;result=15;set_result(eresult,15);}
    steam_cm_forget_reply(s->cm);
    if(rc)return failed(STAGE_CODE,rc,result>1&&result<=1000000?(uint64_t)result:0);
    *code=value;diag_emit(DIAG_DEPOT_STAGE,STAGE_CODE,0);return 0;
}

static int host_name(char *v){
    size_t n=strlen(v);if(!n||n>=128||v[0]=='.'||v[0]=='-'||v[n-1]=='.')return 0;
    for(size_t i=0;i<n;++i){char c=v[i];if(c>='A'&&c<='Z')v[i]=c=(char)(c+32);if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='.')||(c=='.'&&v[i+1]=='.'))return 0;}
    return 1;
}
/* https_support: "mandatory"/"optional" -> https 1; field absent -> kept with
 * https 0 (sorted last, tried only when no HTTPS host is usable); "unavailable"
 * -> dropped (the CDN client only speaks HTTPS). */
static int server_parse(SteamSlice m,SteamCdnServer *out){
    memset(out,0,sizeof(*out));uint64_t value=0;SteamSlice ignored;char https[16]={0};
    if(sr_string(m,1,out->type,sizeof(out->type))!=1||(strcmp(out->type,"CDN")&&strcmp(out->type,"SteamCache")))return 0;
    if(sr_string(m,8,out->host,sizeof(out->host))!=1||!host_name(out->host))return 0;
    int vhost=sr_string(m,9,out->vhost,sizeof(out->vhost));if(vhost<0)return 0;if(vhost==0||!out->vhost[0])memcpy(out->vhost,out->host,sizeof(out->host));else if(!host_name(out->vhost))return 0;
    if(sr_u64(m,7,&value)<0||value)return 0;                      /* steam_china_only */
    if(sr_u64(m,10,&value)<0||value)return 0;                     /* use_as_proxy */
    if(sr_slice(m,13,&ignored)!=0)return 0;                        /* allowed_app_ids, any encoding: app-restricted host */
    int has=sr_string(m,12,https,sizeof(https));if(has<0||(has&&!strcmp(https,"unavailable")))return 0;
    out->https=has&&(!strcmp(https,"mandatory")||!strcmp(https,"optional"));
    value=0;if(sr_u64(m,3,&value)<0)return 0;out->cell_id=(uint32_t)value;
    value=0;has=sr_u64(m,5,&value);if(has<0)return 0;
    if(has){uint32_t bits=(uint32_t)value;float load;memcpy(&load,&bits,4);out->weighted_load=!(load>=0)?UINT32_MAX:load>=4294967040.0f?UINT32_MAX:(uint32_t)(load+.5f);}
    else out->weighted_load=UINT32_MAX;
    return 1;
}
int steam_native_cdn_servers(SteamNative *s,SteamCdnServer *out,unsigned capacity,unsigned *count){
    if(!count)return STEAM_IO_PROTOCOL;*count=0;if(!out||!capacity)return STEAM_IO_PROTOCOL;
    int rc=steam_native_ready(s);if(rc)return failed(STAGE_SERVERS,rc,0);rc=steam_native_keepalive(s);if(rc)return failed(STAGE_SERVERS,transport(s,rc),0);
    unsigned char body[32];SteamWriter w;sw_init(&w,body,sizeof(body));sw_var(&w,1,s->cell_id);sw_var(&w,2,20);if(w.error)return STEAM_IO_LIMIT;
    SteamSlice reply;int result=2;rc=steam_cm_request(s->cm,151,(SteamSlice){body,w.size},"ContentServerDirectory.GetServersForSteamPipe#1",20000,&reply,&result);
    if(rc)return failed(STAGE_SERVERS,transport(s,rc),0);
    if(result!=1){steam_cm_forget_reply(s->cm);return failed(STAGE_SERVERS,STEAM_IO_PROTOCOL,result>1&&result<=1000000?(uint64_t)result:0);}
    SteamCdnServer *list=memory_calloc(SERVER_ENTRIES_MAX,sizeof(*list));if(!list){steam_cm_forget_reply(s->cm);return failed(STAGE_SERVERS,STEAM_IO_LIMIT,0);}
    unsigned n=0,entries=0;SteamReader r;sr_init(&r,reply);
    while(sr_next(&r)>0)if(r.field==1){
        if(r.wire!=2||!sr_valid(r.bytes)||++entries>SERVER_ENTRIES_MAX){rc=STEAM_IO_PROTOCOL;break;}
        SteamCdnServer candidate;if(!server_parse(r.bytes,&candidate))continue;
        int duplicate=0;for(unsigned i=0;i<n;++i)if(!strcmp(list[i].vhost,candidate.vhost))duplicate=1;if(duplicate)continue;
        /* Stable insertion: HTTPS-capable first, then by weighted load. */
        unsigned at=n;while(at&&(list[at-1].https<candidate.https||(list[at-1].https==candidate.https&&list[at-1].weighted_load>candidate.weighted_load))){list[at]=list[at-1];--at;}
        list[at]=candidate;++n;
    }
    if(!rc&&r.error)rc=STEAM_IO_PROTOCOL;
    if(!rc&&!n)rc=STEAM_IO_NOT_FOUND;
    if(!rc){unsigned m=n<capacity?n:capacity;memcpy(out,list,m*sizeof(*out));*count=m;}
    memory_free(list);steam_cm_forget_reply(s->cm);
    if(rc)return failed(STAGE_SERVERS,rc,0);
    diag_emit(DIAG_DEPOT_STAGE,STAGE_SERVERS,(int)*count);return 0;
}

int steam_native_ownership_ticket(SteamNative *s,uint32_t appid,unsigned char **ticket,size_t *size,int *eresult){
    set_result(eresult,0);if(!ticket||!size)return STEAM_IO_PROTOCOL;*ticket=NULL;*size=0;if(!appid)return STEAM_IO_PROTOCOL;
    int rc=steam_native_ready(s);if(rc)return failed(STAGE_TICKET,rc,0);rc=steam_native_keepalive(s);if(rc)return failed(STAGE_TICKET,transport(s,rc),0);
    unsigned char body[16];SteamWriter w;sw_init(&w,body,sizeof(body));sw_var(&w,1,appid);if(w.error)return STEAM_IO_LIMIT;
    SteamSlice reply;int header=2;rc=steam_cm_request(s->cm,857,(SteamSlice){body,w.size},NULL,20000,&reply,&header);
    if(rc)return failed(STAGE_TICKET,transport(s,rc),0);
    uint64_t result=2,app=appid;SteamSlice data={0};unsigned char *copy=NULL;
    if(sr_u64(reply,1,&result)<0||sr_u64(reply,2,&app)<0||sr_slice(reply,3,&data)<0||!result||result>1000000)rc=STEAM_IO_PROTOCOL;
    else{set_result(eresult,(int)result);if(result!=1||app!=appid||!data.size||data.size>TICKET_MAX)rc=STEAM_IO_PROTOCOL;
        else if(!(copy=memory_alloc(data.size)))rc=STEAM_IO_LIMIT;else memcpy(copy,data.data,data.size);}
    steam_cm_forget_reply(s->cm);
    if(rc)return failed(STAGE_TICKET,rc,rc==STEAM_IO_PROTOCOL&&result<=1000000?result:0);
    *ticket=copy;*size=data.size;diag_emit(DIAG_DEPOT_STAGE,STAGE_TICKET,0);return 0;
}
