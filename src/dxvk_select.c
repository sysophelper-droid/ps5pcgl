/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): DXVK 3.1.1 or the template's DXVK in a game's prefix (C37, capability dxvk3) | DXVK 3.1.1 albo DXVK szablonu w prefiksie gry (C37, możliwość dxvk3) */
#include "dxvk_select.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define CHUNK (16u*1024u)
static const char *const dlls[]={"d3d8.dll","d3d9.dll","d3d10core.dll","d3d11.dll","dxgi.dll"};
static const char *const arches[2][2]={{"x64","system32"},{"x86","syswow64"}};
/* ST_OURS: a 3.x file this module wrote (the marker's size and digest) that is not the runtime's current one: an older dxvk3
 * build after a runtime update, or any of them under a runtime without dxvk3 (a rollback). */
enum {ST_MISSING,ST_TEMPLATE,ST_THREE,ST_OURS,ST_FOREIGN};
typedef struct {long long size;uint64_t digest;} Mark;
#define SLOTS 2   /* per file in the marker: the build being written and an older one it replaces */
#define MARKER_MAX 2048
static int beam_file(int arch,int dll){return !arch&&dll==3;}
static int selected(int want,int arch,int dll)
{return want==DXVK_SELECT_3||(want==DXVK_SELECT_BEAMNG&&beam_file(arch,dll));}
/* the three paths of DLL i of architecture a: the runtime's 3.1.1 file, the template's, the prefix's */
static int paths(const char *rt,const char *tp,const char *px,int a,int i,int want,char three[PATH],char tmpl[PATH],char dst[PATH])
{
    const char *dir=want==DXVK_SELECT_BEAMNG&&beam_file(a,i)?DXVK_BEAM_DIR:DXVK_SELECT_DIR;
    int n1=snprintf(three,PATH,"%s/%s/%s/%s",rt,dir,arches[a][0],dlls[i]);
    int n2=snprintf(tmpl,PATH,"%s/drive_c/windows/%s/%s",tp,arches[a][1],dlls[i]);
    int n3=snprintf(dst,PATH,"%s/drive_c/windows/%s/%s",px,arches[a][1],dlls[i]);
    return n1<0||n1>=PATH||n2<0||n2>=PATH||n3<0||n3>=PATH?(errno=ENAMETOOLONG,-1):0;
}
static ssize_t read_full(int fd,unsigned char *b,size_t n)
{size_t got=0;while(got<n){ssize_t r=read(fd,b+got,n-got);if(r<0){if(errno==EINTR)continue;return -1;}if(!r)break;got+=(size_t)r;}return (ssize_t)got;}
/* size of a regular file (no link), -1 errno (ENOENT missing, EINVAL not a file, EFBIG). */
static long long file_size(const char *p)
{struct stat st;if(lstat(p,&st))return -1;if(!S_ISREG(st.st_mode)){errno=EINVAL;return -1;}
 if((unsigned long long)st.st_size>DXVK_SELECT_FILE_MAX){errno=EFBIG;return -1;}return (long long)st.st_size;}
static uint64_t digest_bytes(uint64_t hash,const unsigned char *data,size_t size)
{
    for(size_t i=0;i<size;++i){hash^=data[i];hash*=UINT64_C(0x100000001b3);}
    return hash;
}
/* FNV-1a 64 of a whole file (at most DXVK_SELECT_FILE_MAX bytes): tells our own copies apart in the marker; 0 or -1 errno */
static int file_digest(const char *p,Mark *m)
{
    if((m->size=file_size(p))<0)return -1;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
    unsigned char b[CHUNK];uint64_t h=UINT64_C(0xcbf29ce484222325);long long total=0;ssize_t n;
    while((n=read_full(fd,b,CHUNK))>0){h=digest_bytes(h,b,(size_t)n);total+=n;
        if(total>(long long)DXVK_SELECT_FILE_MAX){n=-1;errno=EFBIG;break;}}
    {int e=errno;close(fd);errno=e;}if(n<0)return -1;
    m->size=total;m->digest=h;return 0;
}
/* 1 same bytes, 0 different, -1 errno */
static int same_file(const char *a,const char *b,Mark *matched)
{
    long long sa=file_size(a),sb=file_size(b);if(sa<0||sb<0)return -1;if(sa!=sb)return 0;
    int fa=open(a,O_RDONLY|O_NOFOLLOW),fb=fa<0?-1:open(b,O_RDONLY|O_NOFOLLOW),rc=-1;if(fa<0||fb<0)goto done;
    unsigned char x[CHUNK],y[CHUNK];
    Mark m={0,UINT64_C(0xcbf29ce484222325)};
    for(;;){ssize_t na=read_full(fa,x,CHUNK),nb=read_full(fb,y,CHUNK);if(na<0||nb<0)goto done;
        if(na!=nb||memcmp(x,y,(size_t)na)){rc=0;break;}if(!na){
            if(m.size!=sa){errno=ESTALE;goto done;}
            if(matched)*matched=m;
            rc=1;break;
        }
        m.size+=na;
        if(m.size>sa){errno=ESTALE;goto done;}
        if(matched)m.digest=digest_bytes(m.digest,y,(size_t)na);
    }
    done:{int e=errno;if(fa>=0)close(fa);if(fb>=0)close(fb);errno=e;}return rc;
}
static int copy_atomic(const char *from,const char *to,const Mark *expected)
{
    char tmp[PATH];if(snprintf(tmp,sizeof(tmp),"%s.ps5pcgl-new",to)>=(int)sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
    if(file_size(from)<0)return -1;
    unlink(tmp);int in=open(from,O_RDONLY|O_NOFOLLOW),out=in<0?-1:open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0666),rc=-1;
    if(in<0||out<0)goto done;
    unsigned char b[CHUNK];
    Mark copied={0,UINT64_C(0xcbf29ce484222325)};
    for(;;){ssize_t n=read_full(in,b,CHUNK);if(n<0)goto done;if(!n)break;
        copied.size+=n;
        if(copied.size>DXVK_SELECT_FILE_MAX){errno=EFBIG;goto done;}
        if(expected)copied.digest=digest_bytes(copied.digest,b,(size_t)n);
        for(ssize_t w=0;w<n;){ssize_t k=write(out,b+w,(size_t)(n-w));if(k<0){if(errno==EINTR)continue;goto done;}if(!k){errno=EIO;goto done;}w+=k;}}
    if(expected&&(copied.size!=expected->size||copied.digest!=expected->digest)){errno=ESTALE;goto done;}
    if(fchmod(out,0666)||fsync(out))goto done;
    if(close(out)){out=-1;goto done;}out=-1;
    if(rename(tmp,to))goto done;rc=0;
    done:{int e=errno;if(in>=0)close(in);if(out>=0)close(out);if(rc)unlink(tmp);errno=e;}return rc;
}
/* what the prefix has at dst: ST_*, -1 errno. three NULL: the runtime has no dxvk3 (rollback). mark: the marker's entries for
 * this file (size 0: none); a file is ours only by size and digest, never by its size alone. */
static int state(const char *dst,const char *three,const char *tmpl,const Mark mark[SLOTS],Mark *matched)
{
    long long k=file_size(dst);
    if(k<0)return errno==ENOENT?ST_MISSING:(errno==EINVAL||errno==EFBIG)?ST_FOREIGN:-1;
    int s;if(three){if((s=same_file(dst,three,matched))<0)return -1;if(s)return ST_THREE;}
    for(int j=0;j<SLOTS;++j)if(mark[j].size>0&&mark[j].size==k){Mark m;if(file_digest(dst,&m))return -1;
        for(int q=0;q<SLOTS;++q)if(m.size==mark[q].size&&m.digest==mark[q].digest)return ST_OURS;break;}
    s=same_file(dst,tmpl,NULL);if(s<0)return errno==ENOENT?ST_FOREIGN:-1;return s?ST_TEMPLATE:ST_FOREIGN;
}
/* <prefix>/drive_c/windows/.ps5pcgl-dxvk3: "ps5pcgl-dxvk3/1" and one "<arch>/<dll> <size> <fnv1a64 hex>" line per 3.x file this
 * module puts into the prefix (two while a start replaces an older copy of ours: both are ours). Written before the first copy, so that whatever was copied is ours by the marker even when the
 * start stops halfway; read back so that the way back (and an update to another dxvk3 build) also finds copies the runtime no
 * longer carries. No marker: this module never wrote into the prefix, and the way back has nothing to do. */
static int marker_path(const char *prefix,char out[PATH])
{int n=snprintf(out,PATH,"%s/drive_c/windows/" DXVK_SELECT_MARKER,prefix);return n<0||n>=PATH?(errno=ENAMETOOLONG,-1):0;}
/* O10 (docs/research/PEERS_2026-12-12.md), partly: the marker's text as read, so that a start whose marker would be written with
 * the very same bytes writes nothing (no rename, no fsync). n -1: no marker, or one that is never equal (cut short at MARKER_MAX,
 * a NUL inside). Lines the parser does not know (a "stamp" line of a 1.4.4 test build) are ignored and go at a real rewrite. */
typedef struct {char text[MARKER_MAX];int n;} Marker;
static int marker_read(const char *prefix,Mark mark[2][5][SLOTS],Marker *m)
{
    char p[PATH],*text=m->text;m->n=-1;memset(mark,0,sizeof(Mark)*10*SLOTS);if(marker_path(prefix,p))return -1;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return errno==ENOENT?0:-1;
    ssize_t n=read_full(fd,(unsigned char *)text,MARKER_MAX-1);{int e=errno;close(fd);errno=e;}if(n<0)return -1;text[n]=0;
    if(n<MARKER_MAX-1&&strlen(text)==(size_t)n)m->n=(int)n;
    if(strncmp(text,"ps5pcgl-dxvk3/1\n",16))return 1;   /* present but unreadable: still ours to clean up, by content only */
    for(char *l=strchr(text,'\n');l&&*++l;l=strchr(l,'\n'))for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        char name[64];int k=snprintf(name,sizeof(name),"%s/%s ",arches[a][0],dlls[i]);
        if(k<=0||strncmp(l,name,(size_t)k))continue;
        char *end;long long size=strtoll(l+k,&end,10);if(end==l+k||*end!=' '||size<=0||size>(long long)DXVK_SELECT_FILE_MAX)continue;
        char *e2;unsigned long long d=strtoull(end+1,&e2,16);if(e2==end+1||(*e2!='\n'&&*e2))continue;
        for(int j=0;j<SLOTS;++j)if(!mark[a][i][j].size){mark[a][i][j].size=size;mark[a][i][j].digest=(uint64_t)d;break;}
    }
    return 1;
}
/* Persist directory entries before shortening the marker, including a retry
 * where the previous process renamed DLLs but did not sync the directories. */
static int sync_windows(const char *prefix,const char *suffix)
{
    char path[PATH];
    if(snprintf(path,sizeof(path),"%s/drive_c/windows%s",prefix,suffix)>=(int)sizeof(path)){errno=ENAMETOOLONG;return -1;}
    int fd;
    do fd=open(path,O_RDONLY|O_NOFOLLOW|O_NONBLOCK);while(fd<0&&errno==EINTR);
    if(fd<0)return errno==ENOENT&&*suffix?0:-1;
    int rc;
    do rc=fsync(fd);while(rc&&errno==EINTR);
    if(rc&&(errno==EINVAL||errno==ENOTSUP||errno==EOPNOTSUPP))rc=0;
    int e=errno;close(fd);errno=e;return rc;
}
static int sync_dll_dirs(const char *prefix)
{
    if(sync_windows(prefix,"/system32"))return -1;
    return sync_windows(prefix,"/syswow64");
}
static int marker_write(const char *prefix,const Mark mark[2][5][SLOTS],Marker *m,int before_copy,int after_copy)
{
    char p[PATH],tmp[PATH+16],text[MARKER_MAX];int n=snprintf(text,sizeof(text),"ps5pcgl-dxvk3/1\n");
    for(int a=0;a<2;++a)for(int i=0;i<5;++i)for(int j=0;j<SLOTS;++j)if(mark[a][i][j].size>0&&n>0&&n<(int)sizeof(text))
        n+=snprintf(text+n,sizeof(text)-(size_t)n,"%s/%s %lld %016" PRIx64 "\n",arches[a][0],dlls[i],mark[a][i][j].size,mark[a][i][j].digest);
    if(n<0||n>=(int)sizeof(text)){errno=EOVERFLOW;return -1;}
    if(marker_path(prefix,p)||snprintf(tmp,sizeof(tmp),"%s.new",p)>=(int)sizeof(tmp))return -1;
    unlink(tmp);   /* also a temporary file left by a start that stopped mid-write */
    /* Retry the directory sync if a previous attempt left the marker visible
     * but did not make its rename durable. An unchanged start needs no sync. */
    if(m->n==n&&!memcmp(m->text,text,(size_t)n)){
        if(after_copy)return sync_dll_dirs(prefix);
        return before_copy?sync_windows(prefix,""):0;
    }
    if(sync_dll_dirs(prefix))return -1;
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0666),rc=-1;if(fd<0)return -1;
    if(write(fd,text,(size_t)n)==n&&!fchmod(fd,0666)&&!fsync(fd)){rc=close(fd);fd=-1;if(!rc)rc=rename(tmp,p);}
    {int e=errno;if(fd>=0)close(fd);if(rc)unlink(tmp);errno=e;}
    if(!rc)rc=sync_windows(prefix,"");
    if(!rc){memcpy(m->text,text,(size_t)n);m->text[n]=0;m->n=n;}else m->n=-1;
    return rc;
}
int dxvk_select_apply(const char *runtime_dir,const char *template_dir,const char *prefix,int thin,int want,DxvkSelectReport *r)
{
    DxvkSelectReport z={0,0,0,0};if(r)*r=z;
    if(!runtime_dir||!template_dir||!prefix||runtime_dir[0]!='/'||template_dir[0]!='/'||prefix[0]!='/'||
       (want!=DXVK_SELECT_DEFAULT&&want!=DXVK_SELECT_3&&want!=DXVK_SELECT_BEAMNG)){errno=EINVAL;return -1;}
    char three[PATH],tmpl[PATH],dst[PATH];unsigned char st[2][5];unsigned foreign=0;Mark mark[2][5][SLOTS],now[2][5]={0};
    Marker mk;int marked=marker_read(prefix,mark,&mk);if(marked<0)return -1;
    if(want==DXVK_SELECT_BEAMNG){
        if(paths(runtime_dir,template_dir,prefix,0,3,want,three,tmpl,dst))return -1;
        long long size=file_size(three);
        if(size<0&&errno==ENOENT)want=DXVK_SELECT_DEFAULT;
        else if(size<=0){if(!size)errno=EINVAL;return -1;}
    }
    /* The default with no marker: this module never wrote into the prefix - nothing is read or changed (every game that never
     * asked for DXVK 3 keeps its prefix exactly as the runtime made it). */
    if(want==DXVK_SELECT_DEFAULT&&!marked)return 0;
    /* pass 1: every source present, every target classified - nothing written yet. Without the runtime's 3.1.1 files (a
     * runtime without dxvk3) only the way back works, and the prefix's copies are known by the marker. */
    int no_three=0,needs_copy=0;memset(now,0,sizeof(now));
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        if(paths(runtime_dir,template_dir,prefix,a,i,want,three,tmpl,dst))return -1;
        if(file_size(three)<0){if(errno!=ENOENT||want!=DXVK_SELECT_DEFAULT)return -1;no_three=1;}
        if(!thin&&file_size(tmpl)<0)return -1;
    }
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        if(paths(runtime_dir,template_dir,prefix,a,i,want,three,tmpl,dst))return -1;
        /* An equal pair provides the marker digest in the comparison pass. */
        Mark *matched=selected(want,a,i)?&now[a][i]:NULL;
        int s=state(dst,no_three?NULL:three,tmpl,mark[a][i],matched);if(s<0)return -1;
        if(matched&&s!=ST_THREE&&file_digest(three,matched))return -1;
        if(matched ? s!=ST_THREE : s==ST_THREE||s==ST_OURS||(!thin&&s==ST_MISSING))needs_copy=1;
        st[a][i]=(unsigned char)s;foreign+=s==ST_FOREIGN;
    }
    if(r)r->foreign=foreign;
    if(foreign)return 1;
    /* pass 2. DXVK 3: the marker first (each new file, and an older copy of ours it replaces), then the copies. A marker already
     * with these bytes is not written again (O10), here and at the end. */
    if(want!=DXVK_SELECT_DEFAULT){
        for(int a=0;a<2;++a)for(int i=0;i<5;++i){Mark old={0,0};
            /* Keep earlier ownership records until the other DLLs have
             * been restored, even if a copy is interrupted. */
            if(!selected(want,a,i))continue;
            if(st[a][i]==ST_OURS){Mark d;if(paths(runtime_dir,template_dir,prefix,a,i,want,three,tmpl,dst)||file_digest(dst,&d))return -1;old=d;}
            mark[a][i][0]=now[a][i];mark[a][i][1]=old;}
        if(marker_write(prefix,mark,&mk,needs_copy,0))return -1;
    }
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        int s=st[a][i];if(paths(runtime_dir,template_dir,prefix,a,i,want,three,tmpl,dst))return -1;
        if(selected(want,a,i)){
            if(s==ST_THREE){if(r)r->kept++;continue;}
            if(copy_atomic(three,dst,&now[a][i]))return -1;if(r)r->copied++;
        }else{
            if(s==ST_TEMPLATE||(s==ST_MISSING&&thin)){if(r)r->kept++;continue;}
            if(thin){if(unlink(dst)&&errno!=ENOENT)return -1;if(r)r->removed++;}
            else{if(copy_atomic(tmpl,dst,NULL))return -1;if(r)r->copied++;}
        }
    }
    if(want!=DXVK_SELECT_DEFAULT){Mark zero={0,0};for(int a=0;a<2;++a)for(int i=0;i<5;++i){mark[a][i][0]=now[a][i];mark[a][i][1]=zero;}
        return marker_write(prefix,mark,&mk,0,needs_copy);}
    char p[PATH];if(marker_path(prefix,p)||sync_dll_dirs(prefix)||(unlink(p)&&errno!=ENOENT))return -1;
    return sync_windows(prefix,"");
}
