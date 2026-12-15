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
/* the three paths of DLL i of architecture a: the runtime's 3.1.1 file, the template's, the prefix's */
static int paths(const char *rt,const char *tp,const char *px,int a,int i,char three[PATH],char tmpl[PATH],char dst[PATH])
{
    int n1=snprintf(three,PATH,"%s/" DXVK_SELECT_DIR "/%s/%s",rt,arches[a][0],dlls[i]);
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
/* FNV-1a 64 of a whole file (at most DXVK_SELECT_FILE_MAX bytes): tells our own copies apart in the marker; 0 or -1 errno */
static int file_digest(const char *p,Mark *m)
{
    if((m->size=file_size(p))<0)return -1;
    int fd=open(p,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;
    unsigned char b[CHUNK];uint64_t h=UINT64_C(0xcbf29ce484222325);long long total=0;ssize_t n;
    while((n=read_full(fd,b,CHUNK))>0){for(ssize_t k=0;k<n;++k){h^=b[k];h*=UINT64_C(0x100000001b3);}total+=n;
        if(total>(long long)DXVK_SELECT_FILE_MAX){n=-1;errno=EFBIG;break;}}
    {int e=errno;close(fd);errno=e;}if(n<0)return -1;
    m->size=total;m->digest=h;return 0;
}
/* 1 same bytes, 0 different, -1 errno */
static int same_file(const char *a,const char *b)
{
    long long sa=file_size(a),sb=file_size(b);if(sa<0||sb<0)return -1;if(sa!=sb)return 0;
    int fa=open(a,O_RDONLY|O_NOFOLLOW),fb=fa<0?-1:open(b,O_RDONLY|O_NOFOLLOW),rc=-1;if(fa<0||fb<0)goto done;
    unsigned char x[CHUNK],y[CHUNK];
    for(;;){ssize_t na=read_full(fa,x,CHUNK),nb=read_full(fb,y,CHUNK);if(na<0||nb<0)goto done;
        if(na!=nb||memcmp(x,y,(size_t)na)){rc=0;break;}if(!na){rc=1;break;}}
    done:{int e=errno;if(fa>=0)close(fa);if(fb>=0)close(fb);errno=e;}return rc;
}
static int copy_atomic(const char *from,const char *to)
{
    char tmp[PATH];if(snprintf(tmp,sizeof(tmp),"%s.ps5pcgl-new",to)>=(int)sizeof(tmp)){errno=ENAMETOOLONG;return -1;}
    if(file_size(from)<0)return -1;
    unlink(tmp);int in=open(from,O_RDONLY|O_NOFOLLOW),out=in<0?-1:open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0666),rc=-1;
    if(in<0||out<0)goto done;
    unsigned char b[CHUNK];
    for(;;){ssize_t n=read_full(in,b,CHUNK);if(n<0)goto done;if(!n)break;
        for(ssize_t w=0;w<n;){ssize_t k=write(out,b+w,(size_t)(n-w));if(k<0){if(errno==EINTR)continue;goto done;}w+=k;}}
    if(fchmod(out,0666)||fsync(out))goto done;
    if(close(out)){out=-1;goto done;}out=-1;
    if(rename(tmp,to))goto done;rc=0;
    done:{int e=errno;if(in>=0)close(in);if(out>=0)close(out);if(rc)unlink(tmp);errno=e;}return rc;
}
/* what the prefix has at dst: ST_*, -1 errno. three NULL: the runtime has no dxvk3 (rollback). mark: the marker's entries for
 * this file (size 0: none); a file is ours only by size and digest, never by its size alone. */
static int state(const char *dst,const char *three,const char *tmpl,const Mark mark[SLOTS])
{
    long long k=file_size(dst);
    if(k<0)return errno==ENOENT?ST_MISSING:(errno==EINVAL||errno==EFBIG)?ST_FOREIGN:-1;
    int s;if(three){if((s=same_file(dst,three))<0)return -1;if(s)return ST_THREE;}
    for(int j=0;j<SLOTS;++j)if(mark[j].size>0&&mark[j].size==k){Mark m;if(file_digest(dst,&m))return -1;
        for(int q=0;q<SLOTS;++q)if(m.size==mark[q].size&&m.digest==mark[q].digest)return ST_OURS;break;}
    s=same_file(dst,tmpl);if(s<0)return errno==ENOENT?ST_FOREIGN:-1;return s?ST_TEMPLATE:ST_FOREIGN;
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
static int marker_write(const char *prefix,const Mark mark[2][5][SLOTS],Marker *m)
{
    char p[PATH],tmp[PATH+16],text[MARKER_MAX];int n=snprintf(text,sizeof(text),"ps5pcgl-dxvk3/1\n");
    for(int a=0;a<2;++a)for(int i=0;i<5;++i)for(int j=0;j<SLOTS;++j)if(mark[a][i][j].size>0&&n>0&&n<(int)sizeof(text))
        n+=snprintf(text+n,sizeof(text)-(size_t)n,"%s/%s %lld %016" PRIx64 "\n",arches[a][0],dlls[i],mark[a][i][j].size,mark[a][i][j].digest);
    if(n<0||n>=(int)sizeof(text)){errno=EOVERFLOW;return -1;}
    if(marker_path(prefix,p)||snprintf(tmp,sizeof(tmp),"%s.new",p)>=(int)sizeof(tmp))return -1;
    unlink(tmp);   /* also a temporary file left by a start that stopped mid-write */
    if(m->n==n&&!memcmp(m->text,text,(size_t)n))return 0;   /* already so on disk */
    int fd=open(tmp,O_WRONLY|O_CREAT|O_EXCL|O_NOFOLLOW,0666),rc=-1;if(fd<0)return -1;
    if(write(fd,text,(size_t)n)==n&&!fchmod(fd,0666)&&!fsync(fd)){rc=close(fd);fd=-1;if(!rc)rc=rename(tmp,p);}
    {int e=errno;if(fd>=0)close(fd);if(rc)unlink(tmp);errno=e;}
    if(!rc){memcpy(m->text,text,(size_t)n);m->text[n]=0;m->n=n;}else m->n=-1;
    return rc;
}
int dxvk_select_apply(const char *runtime_dir,const char *template_dir,const char *prefix,int thin,int want,DxvkSelectReport *r)
{
    DxvkSelectReport z={0,0,0,0};if(r)*r=z;
    if(!runtime_dir||!template_dir||!prefix||runtime_dir[0]!='/'||template_dir[0]!='/'||prefix[0]!='/'||
       (want!=DXVK_SELECT_DEFAULT&&want!=DXVK_SELECT_3)){errno=EINVAL;return -1;}
    char three[PATH],tmpl[PATH],dst[PATH];unsigned char st[2][5];unsigned foreign=0;Mark mark[2][5][SLOTS],now[2][5];
    Marker mk;int marked=marker_read(prefix,mark,&mk);if(marked<0)return -1;
    /* The default with no marker: this module never wrote into the prefix - nothing is read or changed (every game that never
     * asked for DXVK 3 keeps its prefix exactly as the runtime made it). */
    if(want==DXVK_SELECT_DEFAULT&&!marked)return 0;
    /* pass 1: every source present, every target classified - nothing written yet. Without the runtime's 3.1.1 files (a
     * runtime without dxvk3) only the way back works, and the prefix's copies are known by the marker. */
    int no_three=0;memset(now,0,sizeof(now));
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        if(paths(runtime_dir,template_dir,prefix,a,i,three,tmpl,dst))return -1;
        if(file_size(three)<0){if(errno!=ENOENT||want!=DXVK_SELECT_DEFAULT)return -1;no_three=1;}
        else if(want==DXVK_SELECT_3&&file_digest(three,&now[a][i]))return -1;
        if(!thin&&file_size(tmpl)<0)return -1;
    }
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        if(paths(runtime_dir,template_dir,prefix,a,i,three,tmpl,dst))return -1;
        int s=state(dst,no_three?NULL:three,tmpl,mark[a][i]);if(s<0)return -1;
        st[a][i]=(unsigned char)s;foreign+=s==ST_FOREIGN;
    }
    if(r)r->foreign=foreign;
    if(foreign)return 1;
    /* pass 2. DXVK 3: the marker first (each new file, and an older copy of ours it replaces), then the copies. A marker already
     * with these bytes is not written again (O10), here and at the end. */
    if(want==DXVK_SELECT_3){
        for(int a=0;a<2;++a)for(int i=0;i<5;++i){Mark old={0,0};
            if(st[a][i]==ST_OURS){Mark d;if(paths(runtime_dir,template_dir,prefix,a,i,three,tmpl,dst)||file_digest(dst,&d))return -1;old=d;}
            mark[a][i][0]=now[a][i];mark[a][i][1]=old;}
        if(marker_write(prefix,mark,&mk))return -1;
    }
    for(int a=0;a<2;++a)for(int i=0;i<5;++i){
        int s=st[a][i];if(paths(runtime_dir,template_dir,prefix,a,i,three,tmpl,dst))return -1;
        if(want==DXVK_SELECT_3){
            if(s==ST_THREE){if(r)r->kept++;continue;}
            if(copy_atomic(three,dst))return -1;if(r)r->copied++;
        }else{
            if(s==ST_TEMPLATE||(s==ST_MISSING&&thin)){if(r)r->kept++;continue;}
            if(thin){if(unlink(dst)&&errno!=ENOENT)return -1;if(r)r->removed++;}
            else{if(copy_atomic(tmpl,dst))return -1;if(r)r->copied++;}
        }
    }
    if(want==DXVK_SELECT_3){Mark zero={0,0};for(int a=0;a<2;++a)for(int i=0;i<5;++i){mark[a][i][0]=now[a][i];mark[a][i][1]=zero;}
        return marker_write(prefix,mark,&mk);}
    char p[PATH];if(marker_path(prefix,p)||(unlink(p)&&errno!=ENOENT))return -1;
    return 0;
}
