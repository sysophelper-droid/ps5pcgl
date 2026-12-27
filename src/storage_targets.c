/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(install): Install targets: /data, USB exFAT drives and PS5 extended storage (M.2, /mnt/ext*) with free space | Miejsca instalacji: /data, nośniki USB exFAT i pamięć rozszerzona PS5 (M.2, /mnt/ext*) z wolnym miejscem */
#include "storage_targets.h"
#include "app_paths.h"
#include "diagnostics.h"
#include "i18n.h"
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/param.h>
#include <sys/stat.h>
#include <time.h>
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
#if defined(PS5PCGL_NATIVE_APP) && PS5PCGL_NATIVE_APP
/* openat: the title's libkernel exports the system call only as _openat (mkdirat, renameat, unlinkat are not exported:
 * those steps go by path and are checked through the descriptors afterwards). On the console (1.4.3, FW 13.60) _openat with
 * a directory descriptor fails with EINVAL for every flag set - the 1.4.3 probe reported /data and every USB drive
 * NOT_WRITABLE (storage.target 23/121, error 22) and the installed games vanished - so at_open falls back to the path. */
int _openat(int fd,const char *path,int flags,...);
#define sys_openat _openat
#else
#define sys_openat openat
#endif
/* Test faults (storage_targets_set_open_fault_for_test; DM_TEST_OPENAT_ERRNO / DM_TEST_OPENDIR_ERRNO in the download
 * manager build): every openat / every O_DIRECTORY open by path (the mount, the path fallback) fails with that errno. */
static int fault_openat,fault_opendir;
/* Test hook (storage_targets_set_probe_hook_for_test): runs between the folder checks and the creation of the probe file. */
static void (*probe_hook)(const char *dir);
void storage_targets_set_probe_hook_for_test(void (*hook)(const char *dir)){probe_hook=hook;}
#ifdef DOWNLOAD_MANAGER_TEST
static void env_faults(void){const char *a=getenv("DM_TEST_OPENAT_ERRNO"),*b=getenv("DM_TEST_OPENDIR_ERRNO");if(a&&*a)fault_openat=atoi(a);if(b&&*b)fault_opendir=atoi(b);}
#else
static void env_faults(void){}
#endif
/* Set once openat was refused as a call (not as a lookup): every later call goes by path at once (one diag event). */
static atomic_int openat_refused;
void storage_targets_set_open_fault_for_test(int openat_errno,int opendir_errno){
 fault_openat=openat_errno;fault_opendir=opendir_errno;atomic_store(&openat_refused,0);
}
static int refused(int e){return e==EINVAL||e==ENOSYS||e==EOPNOTSUPP||e==ENOTSUP;}
/* name below the directory dfd whose path is dir. openat when the platform takes it; else the path (O_NOFOLLOW kept: the
 * last component is never a link) after checking that dir is still a directory on the descriptor's file system (a mount
 * swapped in between is refused with EXDEV). An existing entry is looked at (lstat) before it is opened: a FIFO, device
 * or socket where a folder or a probe file is expected would block the open while the probe lock is held, so it is
 * refused before any open (ENOTDIR when a directory is asked for, else ENXIO; a link is ELOOP), and the open is
 * O_NONBLOCK against one swapped in meanwhile. A path open that refuses O_DIRECTORY retries without it: callers check
 * S_ISDIR / S_ISREG through fstat. The path mode cannot anchor a creation to dfd: write_probe verifies it afterwards. */
static int at_open(int dfd,const char *dir,const char *name,int flags,int mode){
 if(!atomic_load(&openat_refused)){
  int fd;env_faults();
  if(fault_openat){fd=-1;errno=fault_openat;}else fd=sys_openat(dfd,name,flags,mode);
  if(fd>=0||!refused(errno))return fd;
  if(!atomic_exchange(&openat_refused,1))diag_emit(DIAG_STORAGE_TARGET,9900,errno);   /* 9900: openat refused, path fallback */
 }
 char p[STORAGE_ROOT_MAX+128];struct stat a,b,l;
 if(snprintf(p,sizeof(p),"%s/%s",dir,name)>=(int)sizeof(p)){errno=ENAMETOOLONG;return -1;}
 if(fstat(dfd,&a)||stat(dir,&b))return -1;
 if(!S_ISDIR(b.st_mode)||a.st_dev!=b.st_dev){errno=EXDEV;return -1;}
 if(!(flags&O_CREAT)){
  if(lstat(p,&l))return -1;
  if(S_ISLNK(l.st_mode)){errno=ELOOP;return -1;}
  if((flags&O_DIRECTORY)&&!S_ISDIR(l.st_mode)){errno=ENOTDIR;return -1;}
  if(!S_ISDIR(l.st_mode)&&!S_ISREG(l.st_mode)){errno=ENXIO;return -1;}
  flags|=O_NONBLOCK;
 }
 int fd;if(fault_opendir&&(flags&O_DIRECTORY)){fd=-1;errno=fault_opendir;}else fd=open(p,flags,mode);
 if(fd<0&&refused(errno)&&(flags&O_DIRECTORY))fd=open(p,flags&~O_DIRECTORY,mode);
 return fd;
}
/* The mount of a target as a directory descriptor (drive: never through a link). The O_DIRECTORY open; when the platform
 * refuses its flags, lstat (a drive slot that is a link is ELOOP) and a plain open checked to be the same directory. */
static int mount_open(const char *mount,int drive){
 int fd;env_faults();
 if(fault_opendir){fd=-1;errno=fault_opendir;}else fd=open(mount,O_RDONLY|O_DIRECTORY|(drive?O_NOFOLLOW:0));
 if(fd>=0||!refused(errno))return fd;
 struct stat l,s;memset(&l,0,sizeof(l));
 if(drive){if(lstat(mount,&l))return -1;if(S_ISLNK(l.st_mode)){errno=ELOOP;return -1;}if(!S_ISDIR(l.st_mode)){errno=ENOTDIR;return -1;}}
 if((fd=open(mount,O_RDONLY))<0)return -1;
 int e=fstat(fd,&s)?errno:!S_ISDIR(s.st_mode)?ENOTDIR:drive&&(s.st_dev!=l.st_dev||s.st_ino!=l.st_ino)?ELOOP:0;   /* swapped for a link meanwhile */
 if(e){close(fd);errno=e;return -1;}
 return fd;
}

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
/* /mnt/ext1 is the M.2 SSD, /mnt/ext0 the USB extended storage (docs/EXTENDED_STORAGE.md section 1). */
static unsigned ext_key(unsigned slot){return slot==STORAGE_EXT_SLOT_M2?I18N_STORAGE_EXT_M2:I18N_STORAGE_EXT_EXTENDED;}
/* The label of a target in lang (built-in table: any thread). */
static void label_in(int lang,unsigned index,char *out,size_t cap){
 if(index>=STORAGE_EXT_INDEX)(void)i18n_builtin_format(lang,out,cap,ext_key(index-STORAGE_EXT_INDEX),NULL,0);
 else if(index){I18nArg a=I18N_ARG_UINT("number",index);(void)i18n_builtin_format(lang,out,cap,I18N_MOD_STORAGE_TARGET_USB,&a,1);}
 else (void)i18n_builtin_format(lang,out,cap,I18N_MOD_STORAGE_TARGET_INTERNAL,NULL,0);
}
int storage_target_label(const StorageTarget *t,char *out,size_t cap){
 if(!t||!out||!cap){errno=EINVAL;return -1;}
 if(t->kind==STORAGE_KIND_USB){I18nArg a=I18N_ARG_UINT("number",(unsigned)t->slot+1u);return i18n_format(out,cap,I18N_MOD_STORAGE_TARGET_USB,&a,1)<0?-1:0;}
 if(t->kind==STORAGE_KIND_EXT)return i18n_format(out,cap,ext_key(t->slot),NULL,0)<0?-1:0;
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
 int rc=storage_space_fd(fd,free_bytes,total_bytes,block_size);
 int error=errno;close(fd);errno=error;return rc;
}
int storage_space_fd(int fd,uint64_t *free_bytes,uint64_t *total_bytes,uint32_t *block_size){
 return query(fd,free_bytes,total_bytes,block_size,NULL,0,NULL);
}
static int transfer(int fd,unsigned char *p,size_t n,int writing){
 for(size_t at=0;at<n;){ssize_t r=writing?write(fd,p+at,n-at):read(fd,p+at,n-at);if(r<0&&errno==EINTR)continue;if(r<=0){if(!r)errno=EIO;return -1;}at+=(size_t)r;}return 0;
}
/* A real directory name below the directory dir: no link followed, same device. fd, or -1 errno (ENOENT missing, ELOOP a link,
 * ENOTDIR not a directory, EXDEV another file system: a mount point or a stale mount). */
static int sub_dir(int dir,const char *path,const char *name,uint64_t dev){
 int fd=at_open(dir,path,name,O_RDONLY|O_DIRECTORY|O_NOFOLLOW,0);
 if(fd<0){if(errno==EMLINK)errno=ELOOP;return -1;}   /* FreeBSD: O_NOFOLLOW on a link is EMLINK */
 struct stat st;int e=0;
 if(fstat(fd,&st))e=errno;else if(!S_ISDIR(st.st_mode))e=ENOTDIR;else if((uint64_t)st.st_dev!=dev)e=EXDEV;
 if(e){close(fd);errno=e;return -1;}
 return fd;
}
/* Folders of ours below the launcher folder of a drive (untrusted content: prepared on a PC) must be real directories on the
 * drive itself, else installs, removals and preset exports would follow a link off it. 0 or -1 errno (ELOOP, ENOTDIR, EXDEV). */
static int own_dirs_safe(int app,const char *path,uint64_t dev){
 static const char *const names[]={"games","presets"};
 for(unsigned i=0;i<2;++i){int fd=sub_dir(app,path,names[i],dev);if(fd>=0)close(fd);else if(errno!=ENOENT)return -1;}
 return 0;
}
static int same_node(const struct stat *x,const struct stat *y){return x->st_dev==y->st_dev&&x->st_ino==y->st_ino;}
/* Removes path only while it still names the file st (dev+ino; never a file swapped in under that name). */
static int unlink_ours(const char *path,const struct stat *st){
 struct stat now;if(lstat(path,&now))return errno==ENOENT?0:-1;
 if(!same_node(st,&now)){errno=EEXIST;return -1;}
 return unlink(path)&&errno!=ENOENT?-1:0;
}
/* Leftover probe file name in dir (dirfd + its path): removed when it is a regular file, kept (EEXIST) when it is anything else. */
static int clear_probe(int dir,const char *path,const char *name){
 char p[STORAGE_ROOT_MAX+96];if(snprintf(p,sizeof(p),"%s/%s",path,name)>=(int)sizeof(p)){errno=ENAMETOOLONG;return -1;}
 int fd=at_open(dir,path,name,O_RDONLY|O_NOFOLLOW|O_NONBLOCK,0);
 if(fd<0){if(errno==ENOENT)return 0;if(errno==ELOOP||errno==EMLINK||errno==ENXIO)errno=EEXIST;return -1;}
 struct stat st;int reg=!fstat(fd,&st)&&S_ISREG(st.st_mode);close(fd);
 if(!reg){errno=EEXIST;return -1;}
 return unlink_ours(p,&st);
}
/* The folder below the mount checked component by component without following a link (the console has no usable openat to
 * anchor the probe, docs/EXTENDED_STORAGE.md): every part a real directory on the mount's device. The mount itself as
 * mount_open took it (a drive slot never a link; /data may be reached through one). v: the folder as verified. 0 or -1
 * errno (ELOOP a link, ENOTDIR, EXDEV another file system). */
static int node_at(const char *path,int follow,struct stat *s){return follow?stat(path,s):lstat(path,s);}
static int folder_chain(const char *mount,const char *dir,uint64_t dev,int drive,struct stat *v){
 size_t m=strlen(mount),n=strlen(dir);char p[STORAGE_ROOT_MAX+32];
 if(n>=sizeof(p)||strncmp(dir,mount,m)||(dir[m]&&dir[m]!='/')){errno=EXDEV;return -1;}
 memcpy(p,dir,n+1);
 for(size_t end=m;;){
  char c=p[end];p[end]=0;int e=node_at(p,end==m&&!drive,v)?errno:S_ISLNK(v->st_mode)?ELOOP:!S_ISDIR(v->st_mode)?ENOTDIR:(uint64_t)v->st_dev!=dev?EXDEV:0;
  p[end]=c;if(e){errno=e;return -1;}
  if(end==n)return 0;
  for(++end;end<n&&p[end]!='/';)++end;
 }
}
/* The folder path still names the verified folder v (dev+ino, same lookup as folder_chain). */
static int folder_same(const char *mount,const char *dir,int drive,const struct stat *v){
 struct stat now;return !node_at(dir,!drive&&!strcmp(dir,mount),&now)&&S_ISDIR(now.st_mode)&&same_node(v,&now);
}
/* The launcher folder of a drive, opened below the verified mount descriptor mfd (docs/EXTENDED_STORAGE.md section 9):
 * "ps5pcgamelauncher", on USB "ps5steam" while only that one exists (item 67); extended storage uses only the canonical
 * name and gets it created when create. dir: its path. fd, -1 with ENOENT (none: USB probes in the root) or another errno. */
static int app_dir(const StorageTarget *t,int mfd,uint64_t dev,int create,char *dir,size_t cap){
 const char *name=APP_PATHS_NAME;int fd=sub_dir(mfd,t->mount,name,dev);
 if(fd<0&&errno==ENOENT&&t->kind!=STORAGE_KIND_EXT){name=APP_PATHS_OLD_NAME;fd=sub_dir(mfd,t->mount,name,dev);}
 if(fd<0&&errno==ENOENT&&t->kind==STORAGE_KIND_EXT&&create){
  name=APP_PATHS_NAME;if(snprintf(dir,cap,"%s/%s",t->mount,name)>=(int)cap){errno=ENAMETOOLONG;return -1;}
  if(mkdir(dir,0777)&&errno!=EEXIST)return -1;
  fd=sub_dir(mfd,t->mount,name,dev);   /* the folder must be the one below the verified mount, not one a vanished mount left behind */
 }
 if(fd<0)return -1;
 if(snprintf(dir,cap,"%s/%s",t->mount,name)>=(int)cap){close(fd);errno=ENAMETOOLONG;return -1;}
 return fd;
}
/* Atomic replacement test in the launcher folder (or the drive root while a USB drive has none): write+fsync a temporary of a
 * name unique to this process (O_EXCL, relative to the folder's descriptor), rename it, read it back by descriptor (content
 * unique to this probe: the renamed file is the one in this folder; exFAT inode numbers change on rename), remove it.
 * Extended storage is the console's own drive: nothing of ours in its root, not even for a moment. write_test 0: only the
 * folder checks (a read-only drive whose games are still listed). */
static int write_probe(const StorageTarget *t,int mfd,uint64_t dev,int write_test){
#ifdef DOWNLOAD_MANAGER_TEST
 /* Test only: a drive reported full (ENOSPC) by the write probe. */
 if(write_test){const char *full=getenv("DM_TEST_FULL_MOUNT");if(full&&*full&&!strcmp(full,t->mount)){errno=ENOSPC;return -1;}}
#endif
 char dir[STORAGE_ROOT_MAX+32],tmp[STORAGE_ROOT_MAX+96],final[STORAGE_ROOT_MAX+96],tn[48],fn[48];struct stat v,f,g;
 int drive=storage_kind_drive(t->kind),dfd=app_dir(t,mfd,dev,write_test,dir,sizeof(dir));
 /* A drive's folder that is a link or another file system: NOT_WRITABLE (never through it); /data keeps its old root fallback. */
 if(dfd<0&&drive&&(errno!=ENOENT||t->kind==STORAGE_KIND_EXT)){if(errno==ENOENT&&!write_test)return 0;if(errno==ELOOP||errno==EXDEV)errno=ENOTDIR;return -1;}
 if(dfd>=0&&drive&&own_dirs_safe(dfd,dir,dev)){int e=errno;close(dfd);errno=e;return -1;}
 if(dfd>=0&&folder_chain(t->mount,dir,dev,drive,&v)){int e=errno;close(dfd);errno=e==ELOOP||e==EXDEV?ENOTDIR:e;return -1;}
 if(!write_test){if(dfd>=0)close(dfd);return 0;}
 if(dfd<0){if((dfd=dup(mfd))<0)return -1;snprintf(dir,sizeof(dir),"%s",t->mount);
  if(folder_chain(t->mount,dir,dev,drive,&v)){int e=errno;close(dfd);errno=e==ELOOP||e==EXDEV?ENOTDIR:e;return -1;}}
 /* Leftovers of the fixed probe names before 1.4.2 (only after a crash mid-probe). */
 (void)clear_probe(dfd,dir,".ps5steam-probe.tmp");(void)clear_probe(dfd,dir,".ps5steam-probe");
 (void)clear_probe(dfd,dir,".ps5pcgl-probe.tmp");(void)clear_probe(dfd,dir,".ps5pcgl-probe");
 snprintf(tn,sizeof(tn),".ps5pcgl-probe-%ld.tmp",(long)getpid());snprintf(fn,sizeof(fn),".ps5pcgl-probe-%ld",(long)getpid());
 snprintf(tmp,sizeof(tmp),"%s/%s",dir,tn);snprintf(final,sizeof(final),"%s/%s",dir,fn);
 if(clear_probe(dfd,dir,tn)||clear_probe(dfd,dir,fn)){int e=errno;close(dfd);errno=e;return -1;}
 static unsigned serial;unsigned char data[512],back[512];
 uint64_t mark=((uint64_t)(unsigned long)getpid()<<32)^((uint64_t)++serial<<16)^(uint64_t)time(NULL);
 for(unsigned i=0;i<sizeof(data);++i)data[i]=(unsigned char)(i*31u+7u+(unsigned)(mark>>((i&7)*8)));
 if(probe_hook)probe_hook(dir);
 int fd=at_open(dfd,dir,tn,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0644),rc=-1;
 if(fd<0){int e=errno;close(dfd);errno=e;return -1;}
 /* Anchoring (docs/EXTENDED_STORAGE.md section 9): the console's path fallback cannot create relative to dfd, so before a
  * byte is written the new file must be a regular file on the drive, still at its path, in the folder verified above. If
  * anything moved, the empty file is removed by path only while that path still names it, and the drive's writability
  * stays unverified (ESTALE: NOT_WRITABLE - listed when its folders pass the read checks, never an install target). */
 int have=!fstat(fd,&f);
 {struct stat at;if(!have||!S_ISREG(f.st_mode)||(uint64_t)f.st_dev!=dev||!folder_same(t->mount,dir,drive,&v)||lstat(tmp,&at)||!same_node(&f,&at)){
   close(fd);if(have)(void)unlink_ours(tmp,&f);close(dfd);errno=ESTALE;return -1;}}
 if(transfer(fd,data,sizeof(data),1)||fsync(fd)){int e=errno;close(fd);(void)unlink_ours(tmp,&f);close(dfd);errno=e;return -1;}
 if(close(fd)){int e=errno;(void)unlink_ours(tmp,&f);close(dfd);errno=e;return -1;}
 if(rename(tmp,final)){int e=errno;(void)unlink_ours(tmp,&f);close(dfd);errno=e;return -1;}
 /* Read back (exFAT inode numbers change on rename: the content unique to this probe says it is ours), then the same
  * checks again: the file at the path, the folder unchanged; removed only while the path names the file read. */
 fd=at_open(dfd,dir,fn,O_RDONLY|O_NOFOLLOW|O_NONBLOCK,0);
 if(fd<0){int e=errno;close(dfd);errno=e;return -1;}
 int ours=0,e=0;
 if(fstat(fd,&g))e=errno;else if(!S_ISREG(g.st_mode)||(uint64_t)g.st_dev!=dev)e=ESTALE;
 else if(!transfer(fd,back,sizeof(back),0)){ours=!memcmp(back,data,sizeof(data));if(!ours)e=EIO;}else e=errno;
 close(fd);
 {struct stat at;if(!e&&(!folder_same(t->mount,dir,drive,&v)||lstat(final,&at)||!same_node(&g,&at)))e=ESTALE;}
 if(ours&&unlink_ours(final,&g)&&!e)e=errno;
 if(!e)rc=0;
 close(dfd);errno=e;return rc;
}
/* One probe name per process and directory: concurrent probes (hot-plug refresh on one thread, download manager on another)
 * would delete each other's file and report a writable drive as NOT_WRITABLE, so probes are serialized. */
static pthread_mutex_t probe_lock=PTHREAD_MUTEX_INITIALIZER;
static int write_probe_locked(const StorageTarget *t,int mfd,uint64_t dev,int write_test){
 pthread_mutex_lock(&probe_lock);int rc=write_probe(t,mfd,dev,write_test),e=errno;pthread_mutex_unlock(&probe_lock);errno=e;return rc;
}
static int probe(StorageTarget *t,int write_test);
int storage_target_probe(StorageTarget *t){return probe(t,1);}
static int describe_mount(StorageTarget *t,int fd,int *readonly){
 if(query(fd,&t->free_bytes,&t->total_bytes,&t->block_size,t->fs_name,sizeof(t->fs_name),readonly)){
  t->status=STORAGE_STATUS_IO_ERROR;t->error=errno;return -1;}
 t->fs=(uint8_t)classify(t->fs_name);
 if(t->fs==STORAGE_FS_FAT){t->status=STORAGE_STATUS_UNSUPPORTED;t->error=errno=EFBIG;return -1;}
 return 0;
}
int storage_target_presence_fd(StorageTarget *t,int fd,int parent){
 struct stat st,up;int readonly=0;
 if(fstat(fd,&st)||(storage_kind_drive(t->kind)&&require_mount&&fstat(parent,&up))){
  t->status=STORAGE_STATUS_IO_ERROR;t->error=errno;return -1;}
 if(!S_ISDIR(st.st_mode)||(storage_kind_drive(t->kind)&&require_mount&&st.st_dev==up.st_dev)){
  t->status=STORAGE_STATUS_ABSENT;t->error=errno=ENXIO;return -1;}
 t->dev=(uint64_t)st.st_dev;
 if(describe_mount(t,fd,&readonly))return -1;
 t->readable=1;t->status=readonly?STORAGE_STATUS_READ_ONLY:STORAGE_STATUS_READY;
 return 0;
}
/* write_test 0 (storage_targets_presence, local-game readers of <mount>/Games): mount, statfs and read-only flag only -
 * nothing is written, the launcher folder is not looked at. */
static int probe(StorageTarget *t,int write_test){
 if(!t){errno=EINVAL;return -1;}
 t->free_bytes=t->total_bytes=0;t->block_size=0;t->fs=STORAGE_FS_UNKNOWN;t->fs_name[0]=0;t->error=0;t->readable=0;
 struct stat st,parent;
 if(!t->mount[0]){t->status=STORAGE_STATUS_ABSENT;t->error=ENAMETOOLONG;errno=ENOENT;return -1;}
 t->dev=0;int drive=storage_kind_drive(t->kind);
 /* A drive slot is opened without following a link; everything below goes through this descriptor. */
 int fd=mount_open(t->mount,drive);
 if(fd<0){t->error=errno==EMLINK?ELOOP:errno;t->status=(t->error==ENOENT||t->error==ENOTDIR||t->error==ELOOP)?STORAGE_STATUS_ABSENT:STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
 if(fstat(fd,&st)){t->error=errno;close(fd);t->status=STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
 if(!S_ISDIR(st.st_mode)){close(fd);t->status=STORAGE_STATUS_ABSENT;t->error=errno=ENOTDIR;return -1;}
 t->dev=(uint64_t)st.st_dev;
 if(drive&&require_mount){
  /* /mnt/usbN (and /mnt/extN) may linger as an empty directory after unplugging: the opened directory must be a mount. */
  if(stat(usb_parent,&parent)){t->error=errno;close(fd);t->status=STORAGE_STATUS_IO_ERROR;errno=t->error;return -1;}
  if(parent.st_dev==st.st_dev){close(fd);t->status=STORAGE_STATUS_ABSENT;t->error=errno=ENXIO;return -1;}
 }
 int readonly=0;if(describe_mount(t,fd,&readonly)){close(fd);errno=t->error;return -1;}
 /* A full drive (console: /data filled by DiRT Rally) is not "not writable": its games must stay visible. A read-only drive
  * gets only the folder checks (its games stay listed). */
 if(write_test&&write_probe_locked(t,fd,t->dev,!readonly)){
  t->error=errno?errno:EIO;
  t->status=t->error==ENOSPC||t->error==EDQUOT?STORAGE_STATUS_FULL:STORAGE_STATUS_NOT_WRITABLE;
  /* Not writable: its games stay listed when the folder checks alone pass (nothing written). */
  t->readable=t->status==STORAGE_STATUS_FULL||!write_probe_locked(t,fd,t->dev,0);
  close(fd);errno=t->error;return -1;}
 t->readable=1;
 if(readonly){close(fd);t->status=STORAGE_STATUS_READ_ONLY;t->error=errno=EROFS;return -1;}
 /* Free space after the probe (the probe itself is removed again). */
 if(write_test)(void)query(fd,&t->free_bytes,&t->total_bytes,&t->block_size,NULL,0,NULL);
 close(fd);t->status=STORAGE_STATUS_READY;return 0;
}
static void setup_location(StorageTarget *t,unsigned index){
 memset(t,0,sizeof(*t));int ext=index>=STORAGE_EXT_INDEX;
 t->kind=ext?STORAGE_KIND_EXT:index?STORAGE_KIND_USB:STORAGE_KIND_INTERNAL;t->slot=(uint8_t)(ext?index-STORAGE_EXT_INDEX:index?index-1:0);
 t->id=ext?STORAGE_ID_EXT(t->slot):index?STORAGE_ID_USB(index-1):STORAGE_ID_INTERNAL;
 int n=index?(usb_parent[0]?snprintf(t->mount,sizeof(t->mount),ext?"%s/ext%u":"%s/usb%u",usb_parent,(unsigned)t->slot):-1)
            :(internal_root[0]?snprintf(t->mount,sizeof(t->mount),"%s",internal_root):-1);
 if(n<0||(size_t)n>=sizeof(t->mount))t->mount[0]=0;
 t->status=STORAGE_STATUS_ABSENT;
}
int storage_data_access(void){
 StorageTarget t;setup_location(&t,0);
 return probe(&t,0);
}
static void setup(StorageTarget *t,unsigned index){
 setup_location(t,index);
 label_in(I18N_LANG_PL,index,t->label,sizeof(t->label));   /* deprecated Polish label: the UI uses storage_target_label */
 if(!t->mount[0])return;
 if(t->kind==STORAGE_KIND_EXT)snprintf(t->games,sizeof(t->games),"%s/" APP_PATHS_NAME "/games",t->mount);   /* never the legacy folder */
 else{char app[STORAGE_ROOT_MAX+32];app_folder(t->mount,app,sizeof(app));snprintf(t->games,sizeof(t->games),"%s/games",app);}
}
void storage_targets_locations(StorageTargetList *l){
 memset(l,0,sizeof(*l));l->count=STORAGE_TARGET_MAX;
 for(unsigned i=0;i<STORAGE_TARGET_MAX;++i)setup_location(&l->targets[i],i);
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
  if(l->count!=STORAGE_TARGET_MAX||o->id!=n.id||o->status!=n.status||o->fs!=n.fs||o->readable!=n.readable||strcmp(o->mount,n.mount)){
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
static atomic_uint_fast64_t internal_reserve=APP_PATHS_CONSOLE_RESERVE,ext_reserve=STORAGE_EXT_RESERVE;
#else
static atomic_uint_fast64_t internal_reserve=0,ext_reserve=0;
#endif
void storage_targets_set_internal_reserve(uint64_t bytes){internal_reserve=bytes;}
void storage_targets_set_ext_reserve(uint64_t bytes){ext_reserve=bytes;}
uint64_t storage_target_reserve(const StorageTarget *t){
 return !t?0:t->kind==STORAGE_KIND_INTERNAL?internal_reserve:t->kind==STORAGE_KIND_EXT?ext_reserve:0;
}
uint64_t storage_target_usable(const StorageTarget *t){
 if(!t)return 0;uint64_t r=storage_target_reserve(t);return t->free_bytes>r?t->free_bytes-r:0;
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
