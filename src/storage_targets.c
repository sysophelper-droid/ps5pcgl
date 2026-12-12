/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Install targets: /data and USB exFAT drives with free space | Miejsca instalacji: /data i nośniki USB exFAT z wolnym miejscem */
#include "storage_targets.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "i18n.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <unistd.h>
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* fstatfs is exported only by libkernel_sys; the title's libkernel exports
 * the same system call as _fstatfs (FreeBSD 11 statfs layout, MNAMELEN 88). */
int _fstatfs(int fd,struct statfs *buffer);
#define fs_query _fstatfs
#else
#define fs_query fstatfs
#endif
#ifndef O_DIRECTORY
#define O_DIRECTORY 0
#endif

static char internal_root[STORAGE_ROOT_MAX]="/data";
static char usb_parent[STORAGE_ROOT_MAX]="/mnt";
static int require_mount=1;
/* Item 67: app_paths_rebrand_mount, set by the app (tests leave it NULL or set their own). */
static int (*rebrand_hook)(const char *mount);
void storage_targets_set_rebrand(int (*hook)(const char *mount)){rebrand_hook=hook;}
/* "<mount>/ps5pcgamelauncher", or "<mount>/ps5steam" while only that one exists
 * (app_paths_games_dir; never through a link). */
static void app_folder(const char *mount,char *out,size_t capacity){
 struct stat sn,so;char neu[STORAGE_ROOT_MAX+32],old[STORAGE_ROOT_MAX+32];
 snprintf(neu,sizeof(neu),"%s/" APP_PATHS_NAME,mount);snprintf(old,sizeof(old),"%s/" APP_PATHS_OLD_NAME,mount);
 int use_old=!(!lstat(neu,&sn)&&S_ISDIR(sn.st_mode))&&!lstat(old,&so)&&S_ISDIR(so.st_mode); /* new name: no real folder */
 snprintf(out,capacity,"%s",use_old?old:neu);
}

static void copy_root(char out[STORAGE_ROOT_MAX],const char *value,const char *fallback){
 const char *v=value?value:fallback;size_t n=strlen(v);
 /* Too long a test root disables the slot instead of truncating to a different path. */
 if(n>=STORAGE_ROOT_MAX-16)out[0]=0;else memcpy(out,v,n+1);
}
void storage_targets_set_roots_for_test(const char *internal_mount,const char *usb,int require_usb_mount){
 copy_root(internal_root,internal_mount,"/data");copy_root(usb_parent,usb,"/mnt");
 require_mount=(internal_mount||usb)?(require_usb_mount!=0):1;
}

/* ---- naming rules ---- */
/* Decodes one code point. Returns 1 valid, 0 invalid byte (out = 0x110000+byte). */
static int decode(const unsigned char *s,size_t n,size_t *at,uint32_t *out){
 unsigned c=s[*at];unsigned need;uint32_t v,min;
 if(c<0x80){*out=c;*at+=1;return 1;}
 if(c>=0xC2&&c<=0xDF){need=1;v=c&0x1Fu;min=0x80;}
 else if(c>=0xE0&&c<=0xEF){need=2;v=c&0x0Fu;min=0x800;}
 else if(c>=0xF0&&c<=0xF4){need=3;v=c&0x07u;min=0x10000;}
 else goto bad;
 if(n-*at<=need)goto bad;
 for(unsigned i=1;i<=need;++i){unsigned b=s[*at+i];if((b&0xC0)!=0x80)goto bad;v=(v<<6)|(b&0x3Fu);}
 if(v<min||v>0x10FFFF||(v>=0xD800&&v<=0xDFFF))goto bad;
 *out=v;*at+=need+1;return 1;
 bad:*out=0x110000u+c;*at+=1;return 0;
}
static uint32_t fold(uint32_t c){
 if(c>='A'&&c<='Z')return c+32;
 if(c<0xC0)return c;
 if(c<=0xDE)return c==0xD7?c:c+32;
 if(c==0x178)return 0xFF;
 if((c>=0x100&&c<=0x12F)||(c>=0x132&&c<=0x137)||(c>=0x14A&&c<=0x177))return (c&1)?c:c+1;
 if((c>=0x139&&c<=0x148)||(c>=0x179&&c<=0x17E))return (c&1)?c+1:c;
 if(c>=0x391&&c<=0x3A9&&c!=0x3A2)return c+32;
 if(c>=0x410&&c<=0x42F)return c+32;
 if(c>=0x400&&c<=0x40F)return c+80;
 return c;
}
int storage_name_compare_fold(const char *a,const char *b){
 const unsigned char *x=(const unsigned char *)(a?a:""),*y=(const unsigned char *)(b?b:"");
 size_t nx=strlen((const char *)x),ny=strlen((const char *)y),i=0,j=0;
 while(i<nx&&j<ny){uint32_t p,q;decode(x,nx,&i,&p);decode(y,ny,&j,&q);p=fold(p);q=fold(q);if(p!=q)return p<q?-1:1;}
 return (i<nx)-(j<ny);
}
uint32_t storage_name_hash_fold(const char *name){
 const unsigned char *s=(const unsigned char *)(name?name:"");size_t n=strlen((const char *)s),i=0;uint32_t h=2166136261u;
 while(i<n){uint32_t c;decode(s,n,&i,&c);c=fold(c);for(int k=0;k<4;++k){h^=(c>>(8*k))&255u;h*=16777619u;}}
 return h;
}
static int ascii_ieq(const char *a,size_t n,const char *b){
 if(strlen(b)!=n)return 0;for(size_t i=0;i<n;++i){char c=a[i];if(c>='a'&&c<='z')c=(char)(c-32);if(c!=b[i])return 0;}return 1;
}
static int reserved(const char *s,size_t n){
 size_t stem=0;while(stem<n&&s[stem]!='.')++stem;
 static const char *const fixed[]={"CON","PRN","AUX","NUL"};
 for(unsigned i=0;i<4;++i)if(ascii_ieq(s,stem,fixed[i]))return 1;
 if(stem==4&&s[3]>='1'&&s[3]<='9'&&(ascii_ieq(s,3,"COM")||ascii_ieq(s,3,"LPT")))return 1;
 return 0;
}
int storage_name_component_check(const char *name,size_t length){
 if(!name||!length)return STORAGE_NAME_EMPTY;
 if((length==1&&name[0]=='.')||(length==2&&name[0]=='.'&&name[1]=='.'))return STORAGE_NAME_DOT;
 const unsigned char *s=(const unsigned char *)name;size_t at=0,units=0;
 while(at<length){
  uint32_t c;if(!decode(s,length,&at,&c))return STORAGE_NAME_UTF8;
  if(c<0x20||c==0x7F)return STORAGE_NAME_CONTROL;
  if(c<0x80&&strchr("<>:\"/\\|?*",(int)c))return STORAGE_NAME_CHAR;
  units+=c>0xFFFF?2:1;
 }
 if(units>STORAGE_COMPONENT_UTF16_MAX)return STORAGE_NAME_TOO_LONG;
 if(name[length-1]==' '||name[length-1]=='.')return STORAGE_NAME_TRAILING;
 if(reserved(name,length))return STORAGE_NAME_RESERVED;
 return STORAGE_NAME_OK;
}
int storage_relative_path_check(const char *path){
 if(!path||!path[0])return STORAGE_NAME_EMPTY;
 if(path[0]=='/')return STORAGE_NAME_ABSOLUTE;
 size_t n=strnlen(path,STORAGE_PATH_MAX);if(n>=STORAGE_PATH_MAX)return STORAGE_NAME_PATH_TOO_LONG;
 for(size_t start=0;;){
  size_t end=start;while(end<n&&path[end]!='/')++end;
  int rc=storage_name_component_check(path+start,end-start);if(rc)return rc;
  if(end==n)return STORAGE_NAME_OK;
  start=end+1;if(start==n)return STORAGE_NAME_EMPTY;
 }
}
unsigned storage_name_error_key(int code){
 static const unsigned short key[STORAGE_NAME_COUNT]={
  I18N_MOD_STORAGE_NAME_OK,I18N_MOD_STORAGE_NAME_EMPTY,I18N_MOD_STORAGE_NAME_DOTS,
  I18N_MOD_STORAGE_NAME_CHARS,I18N_MOD_STORAGE_NAME_CONTROL,I18N_MOD_STORAGE_NAME_TRAILING,
  I18N_MOD_STORAGE_NAME_RESERVED,I18N_MOD_STORAGE_NAME_LONG,
  I18N_MOD_STORAGE_NAME_UTF8,I18N_MOD_STORAGE_NAME_PATH_LONG,I18N_MOD_STORAGE_NAME_ABSOLUTE};
 return code>=0&&code<STORAGE_NAME_COUNT?key[code]:I18N_MOD_STORAGE_NAME_UNKNOWN;
}
const char *storage_name_error_text(int code){return i18n_text(storage_name_error_key(code));}
unsigned storage_status_key(int status){
 switch(status){
  case STORAGE_STATUS_READY:return I18N_MOD_STORAGE_STATUS_READY;
  case STORAGE_STATUS_ABSENT:return I18N_MOD_STORAGE_STATUS_ABSENT;
  case STORAGE_STATUS_NOT_WRITABLE:return I18N_MOD_STORAGE_STATUS_NOT_WRITABLE;
  case STORAGE_STATUS_READ_ONLY:return I18N_MOD_STORAGE_STATUS_READ_ONLY;
  case STORAGE_STATUS_UNSUPPORTED:return I18N_MOD_STORAGE_STATUS_UNSUPPORTED;
  case STORAGE_STATUS_IO_ERROR:return I18N_MOD_STORAGE_STATUS_IO_ERROR;
  case STORAGE_STATUS_FULL:return I18N_MOD_STORAGE_STATUS_FULL;
  default:return I18N_MOD_STORAGE_STATUS_UNKNOWN;
 }
}
const char *storage_status_text(int status){return i18n_text(storage_status_key(status));}
/* The label of a target in lang (built-in table: any thread). */
static void label_in(int lang,unsigned index,char *out,size_t cap){
 if(index){I18nArg a=I18N_ARG_UINT("number",index);(void)i18n_builtin_format(lang,out,cap,I18N_MOD_STORAGE_TARGET_USB,&a,1);}
 else (void)i18n_builtin_format(lang,out,cap,I18N_MOD_STORAGE_TARGET_INTERNAL,NULL,0);
}
int storage_target_label(const StorageTarget *t,char *out,size_t cap){
 if(!t||!out||!cap){errno=EINVAL;return -1;}
 if(t->kind==STORAGE_KIND_USB){I18nArg a=I18N_ARG_UINT("number",(unsigned)t->slot+1u);return i18n_format(out,cap,I18N_MOD_STORAGE_TARGET_USB,&a,1)<0?-1:0;}
 return i18n_format(out,cap,I18N_MOD_STORAGE_TARGET_INTERNAL,NULL,0)<0?-1:0;
}

/* ---- space and detection ---- */
static int classify(const char *name){
 static const char *const exfat[]={"exfat","exfatfs"},*const fat[]={"msdos","msdosfs","vfat","fat32"},
  *const posix[]={"ufs","apfs","hfs","zfs","tmpfs","pfs","nullfs","ext4","xfs","btrfs"};
 for(unsigned i=0;i<2;++i)if(!strcmp(name,exfat[i]))return STORAGE_FS_EXFAT;
 for(unsigned i=0;i<4;++i)if(!strcmp(name,fat[i]))return STORAGE_FS_FAT;
 for(unsigned i=0;i<10;++i)if(!strcmp(name,posix[i]))return STORAGE_FS_POSIX;
 return STORAGE_FS_UNKNOWN;
}
static int query(int fd,uint64_t *free_bytes,uint64_t *total_bytes,uint32_t *block_size,char *name,size_t name_size,int *readonly){
 struct statfs fs;memset(&fs,0,sizeof(fs));
 if(fs_query(fd,&fs))return -1;
 uint64_t bsize=(uint64_t)fs.f_bsize,blocks=(uint64_t)fs.f_blocks;int64_t avail=(int64_t)fs.f_bavail;
 if(!bsize||bsize>(1u<<30)){errno=EIO;return -1;}
 if(avail<0)avail=0;
 if((uint64_t)avail>UINT64_MAX/bsize||blocks>UINT64_MAX/bsize){errno=EOVERFLOW;return -1;}
 if(free_bytes)*free_bytes=(uint64_t)avail*bsize;
 if(total_bytes)*total_bytes=blocks*bsize;
 if(block_size)*block_size=(uint32_t)bsize;
 if(name&&name_size){size_t i=0;for(;i+1<name_size&&i<sizeof(fs.f_fstypename)&&fs.f_fstypename[i];++i){char c=fs.f_fstypename[i];name[i]=(c>='A'&&c<='Z')?(char)(c+32):c;}name[i]=0;}
 if(readonly)*readonly=(fs.f_flags&MNT_RDONLY)!=0;
 return 0;
}
int storage_space(const char *path,uint64_t *free_bytes,uint64_t *total_bytes,uint32_t *block_size){
 if(!path||!path[0]){errno=EINVAL;return -1;}
 int fd=open(path,O_RDONLY);if(fd<0)return -1;
 int rc=query(fd,free_bytes,total_bytes,block_size,NULL,0,NULL);
 int error=errno;close(fd);errno=error;return rc;
}
static int transfer(int fd,unsigned char *p,size_t n,int writing){
 for(size_t at=0;at<n;){ssize_t r=writing?write(fd,p+at,n-at):read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0){if(!r)errno=EIO;return -1;}at+=(size_t)r;}return 0;
}
static int clear_probe(const char *path){
 struct stat st;if(lstat(path,&st))return errno==ENOENT?0:-1;
 if(!S_ISREG(st.st_mode)){errno=EEXIST;return -1;}
 return unlink(path);
}
/* Atomic replacement test: write+fsync a temporary, rename it, read it back, remove it. */
static int write_probe(const char *mount){
#ifdef DOWNLOAD_MANAGER_TEST
 /* Test only: a drive reported full (ENOSPC) by the write probe. */
 {const char *full=getenv("DM_TEST_FULL_MOUNT");if(full&&*full&&!strcmp(full,mount)){errno=ENOSPC;return -1;}}
#endif
 char dir[STORAGE_ROOT_MAX+32],tmp[STORAGE_ROOT_MAX+64],final[STORAGE_ROOT_MAX+64];struct stat st;
 app_folder(mount,dir,sizeof(dir));
 if(lstat(dir,&st)||!S_ISDIR(st.st_mode))snprintf(dir,sizeof(dir),"%s",mount); /* never through a link */
 /* Leftovers of the probe names before item 67 (only after a crash mid-probe). */
 snprintf(tmp,sizeof(tmp),"%s/.ps5steam-probe.tmp",dir);snprintf(final,sizeof(final),"%s/.ps5steam-probe",dir);(void)clear_probe(tmp);(void)clear_probe(final);
 snprintf(tmp,sizeof(tmp),"%s/.ps5pcgl-probe.tmp",dir);snprintf(final,sizeof(final),"%s/.ps5pcgl-probe",dir);
 if(clear_probe(tmp)||clear_probe(final))return -1;
 unsigned char data[512],back[512];for(unsigned i=0;i<sizeof(data);++i)data[i]=(unsigned char)(i*31u+7u);
 int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(fd<0)return -1;
 int rc=-1;
 if(transfer(fd,data,sizeof(data),1)||fsync(fd)){int e=errno;close(fd);unlink(tmp);errno=e;return -1;}
 if(close(fd)){int e=errno;unlink(tmp);errno=e;return -1;}
 if(rename(tmp,final)){int e=errno;unlink(tmp);errno=e;return -1;}
 fd=open(final,O_RDONLY|O_NOFOLLOW);
 if(fd>=0){if(!transfer(fd,back,sizeof(back),0)){if(!memcmp(back,data,sizeof(data)))rc=0;else errno=EIO;}int e=errno;close(fd);errno=e;}
 {int e=errno;if(unlink(final)&&!rc){rc=-1;e=errno;}errno=e;}
 return rc;
}
/* One fixed probe name per directory: concurrent probes (hot-plug refresh on
 * one thread, download manager on another) would delete each other's file
 * and report a writable drive as NOT_WRITABLE, so probes are serialized. */
static pthread_mutex_t probe_lock=PTHREAD_MUTEX_INITIALIZER;
static int write_probe_locked(const char *mount){
 pthread_mutex_lock(&probe_lock);int rc=write_probe(mount),e=errno;pthread_mutex_unlock(&probe_lock);errno=e;return rc;
}
static int probe(StorageTarget *t,int write_test);
int storage_target_probe(StorageTarget *t){return probe(t,1);}
/* write_test 0 (storage_targets_presence): mount, statfs and read-only flag only - nothing is written to the drive. */
static int probe(StorageTarget *t,int write_test){
 if(!t){errno=EINVAL;return -1;}
 t->free_bytes=t->total_bytes=0;t->block_size=0;t->fs=STORAGE_FS_UNKNOWN;t->fs_name[0]=0;t->error=0;
 struct stat st,parent;
 if(!t->mount[0]){t->status=STORAGE_STATUS_ABSENT;t->error=ENAMETOOLONG;errno=ENOENT;return -1;}
 t->dev=0;
 if(stat(t->mount,&st)){t->error=errno;t->status=(errno==ENOENT||errno==ENOTDIR)?STORAGE_STATUS_ABSENT:STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
 if(!S_ISDIR(st.st_mode)){t->status=STORAGE_STATUS_ABSENT;t->error=errno=ENOTDIR;return -1;}
 t->dev=(uint64_t)st.st_dev;
 if(t->kind==STORAGE_KIND_USB&&require_mount){
  /* /mnt/usbN may linger as an empty directory after unplugging. */
  if(stat(usb_parent,&parent)){t->error=errno;t->status=STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
  if(parent.st_dev==st.st_dev){t->status=STORAGE_STATUS_ABSENT;t->error=errno=ENXIO;return -1;}
 }
 int fd=open(t->mount,O_RDONLY|O_DIRECTORY);
 if(fd<0){t->error=errno;t->status=errno==ENOENT?STORAGE_STATUS_ABSENT:STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
 int readonly=0,rc=query(fd,&t->free_bytes,&t->total_bytes,&t->block_size,t->fs_name,sizeof(t->fs_name),&readonly);
 int error=errno;close(fd);
 if(rc){t->error=error;t->status=STORAGE_STATUS_IO_ERROR;errno=error;return -1;}
 t->fs=(uint8_t)classify(t->fs_name);
 if(t->fs==STORAGE_FS_FAT){t->status=STORAGE_STATUS_UNSUPPORTED;t->error=errno=EFBIG;return -1;}
 if(readonly){t->status=STORAGE_STATUS_READ_ONLY;t->error=errno=EROFS;return -1;}
 if(!write_test){t->status=STORAGE_STATUS_READY;return 0;}
 /* A full drive (console: /data filled by DiRT Rally) is not "not writable": its games must stay visible. */
 if(write_probe_locked(t->mount)){t->error=errno?errno:EIO;t->status=t->error==ENOSPC||t->error==EDQUOT?STORAGE_STATUS_FULL:STORAGE_STATUS_NOT_WRITABLE;errno=t->error;return -1;}
 /* Free space after the probe (the probe itself is removed again). */
 fd=open(t->mount,O_RDONLY|O_DIRECTORY);
 if(fd>=0){(void)query(fd,&t->free_bytes,&t->total_bytes,&t->block_size,NULL,0,NULL);close(fd);}
 t->status=STORAGE_STATUS_READY;return 0;
}
static void setup(StorageTarget *t,unsigned index){
 memset(t,0,sizeof(*t));
 t->kind=index?STORAGE_KIND_USB:STORAGE_KIND_INTERNAL;t->slot=(uint8_t)(index?index-1:0);
 t->id=index?STORAGE_ID_USB(index-1):STORAGE_ID_INTERNAL;
 int n=index?(usb_parent[0]?snprintf(t->mount,sizeof(t->mount),"%s/usb%u",usb_parent,index-1):-1)
            :(internal_root[0]?snprintf(t->mount,sizeof(t->mount),"%s",internal_root):-1);
 if(n<0||(size_t)n>=sizeof(t->mount))t->mount[0]=0;
 else{char app[STORAGE_ROOT_MAX+32];app_folder(t->mount,app,sizeof(app));snprintf(t->games,sizeof(t->games),"%s/games",app);}
 label_in(I18N_LANG_PL,index,t->label,sizeof(t->label));   /* deprecated Polish label: the UI uses storage_target_label */
}
int storage_targets_refresh(StorageTargetList *l){
 if(!l){errno=EINVAL;return -1;}
 int changed=0;uint32_t ready=0;
 for(unsigned i=0;i<STORAGE_TARGET_MAX;++i){
  StorageTarget n;setup(&n,i);(void)storage_target_probe(&n);
  StorageTarget *o=&l->targets[i];
  /* Item 67: a USB drive just detected gets its folder renamed before anything scans it
   * (serialized with the write probes: two lists refreshed on two threads). Only on detection (first
   * refresh, or the slot was ABSENT): a drive already present (FULL/NOT_WRITABLE -> READY) may have a
   * download writing into the old folder, so its rename waits for the next start or re-plug. */
  if(rebrand_hook&&n.kind==STORAGE_KIND_USB&&n.status==STORAGE_STATUS_READY&&
     (l->count!=STORAGE_TARGET_MAX||o->status==STORAGE_STATUS_ABSENT||strcmp(o->mount,n.mount))){
   pthread_mutex_lock(&probe_lock);(void)rebrand_hook(n.mount);pthread_mutex_unlock(&probe_lock);
   char app[STORAGE_ROOT_MAX+32];app_folder(n.mount,app,sizeof(app));snprintf(n.games,sizeof(n.games),"%s/games",app);
  }
  if(l->count!=STORAGE_TARGET_MAX||o->id!=n.id||o->status!=n.status||o->fs!=n.fs||strcmp(o->mount,n.mount)){
   changed=1;uint64_t gib=n.free_bytes>>30;
   /* result: slot*100 + status*10 + fs; error: free GiB when ready, else errno. */
   diag_emit(DIAG_STORAGE_TARGET,(int)(i*100u+n.status*10u+n.fs),n.status==STORAGE_STATUS_READY?(int)(gib>1000000u?1000000u:gib):n.error);
  }
  *o=n;if(n.status==STORAGE_STATUS_READY)++ready;
 }
 l->count=STORAGE_TARGET_MAX;l->ready=ready;if(changed)++l->generation;
 return (int)ready;
}
int storage_targets_presence(StorageTargetList *l){
 if(!l){errno=EINVAL;return -1;}
 int changed=0;uint32_t ready=0;
 for(unsigned i=0;i<STORAGE_TARGET_MAX;++i){
  StorageTarget n;setup(&n,i);(void)probe(&n,0);StorageTarget *o=&l->targets[i];
  /* A drive swapped in the same slot between two calls: another device or another size. */
  if(l->count!=STORAGE_TARGET_MAX||o->id!=n.id||o->status!=n.status||o->fs!=n.fs||strcmp(o->mount,n.mount)||o->dev!=n.dev||o->total_bytes!=n.total_bytes)changed=1;
  *o=n;if(n.status==STORAGE_STATUS_READY)++ready;
 }
 l->count=STORAGE_TARGET_MAX;l->ready=ready;if(changed)++l->generation;
 return (int)ready;
}
const StorageTarget *storage_targets_find(const StorageTargetList *l,uint32_t id){
 if(!l||!id)return NULL;
 for(uint32_t i=0;i<l->count&&i<STORAGE_TARGET_MAX;++i)if(l->targets[i].id==id)return &l->targets[i];
 return NULL;
}
/* The console keeps 50-60 GB of /data for itself (app_paths.h): space checks of the UI subtract it as
 * download_manager's console_reserve does before a job, so /data is not picked for an install bound to fail. */
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
static uint64_t internal_reserve=APP_PATHS_CONSOLE_RESERVE;
#else
static uint64_t internal_reserve=0;
#endif
void storage_targets_set_internal_reserve(uint64_t bytes){internal_reserve=bytes;}
uint64_t storage_target_usable(const StorageTarget *t){
 if(!t)return 0;uint64_t r=t->kind==STORAGE_KIND_INTERNAL?internal_reserve:0;return t->free_bytes>r?t->free_bytes-r:0;
}
int storage_targets_default(const StorageTargetList *l,uint32_t preferred,uint64_t required){
 if(!l){errno=EINVAL;return -1;}
 int any=0,best=-1;uint32_t n=l->count<STORAGE_TARGET_MAX?l->count:STORAGE_TARGET_MAX;
 for(uint32_t i=0;i<n;++i){
  const StorageTarget *t=&l->targets[i];if(t->status!=STORAGE_STATUS_READY)continue;any=1;
  if(required&&storage_target_usable(t)<required)continue;
  if(preferred&&t->id==preferred)return (int)i;
 }
 if(n&&l->targets[0].status==STORAGE_STATUS_READY&&(!required||storage_target_usable(&l->targets[0])>=required))return 0;
 for(uint32_t i=1;i<n;++i){
  const StorageTarget *t=&l->targets[i];
  if(t->status==STORAGE_STATUS_READY&&(!required||storage_target_usable(t)>=required)&&(best<0||storage_target_usable(t)>storage_target_usable(&l->targets[best])))best=(int)i;
 }
 if(best<0)errno=any?ENOSPC:ENOENT;
 return best;
}
