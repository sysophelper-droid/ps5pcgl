/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* PS5 PC Game Launcher. Companion to the existing PW_HELPER in the title. */
#include "pw_online.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
enum { READY, SAY, ASK, ASK_TMP, ANSWER, ANSWER_TMP };
static const char *const names[]={
    "steam-host.ready","steam-host.ready.say","steam-host.ready.ask",
    "steam-host.ready.ask.tmp","steam-host.ready.answer",".steam-host.ready.answer.new"
};
_Static_assert(sizeof(names)/sizeof(names[0])==PW_ONLINE_FILES,"channel paths");

static int fail(int error){errno=error;return -1;}

/* A title has no relative descriptor calls. Check every component before
 * opening the real directory. Its fd pins the identity, never a path base. */
static int paths(PwOnline *s,const char *prefix)
{
    if(!prefix||prefix[0]!='/'||!prefix[1])return fail(EINVAL);
    int n=snprintf(s->directory,sizeof(s->directory),"%s/drive_c/ps5pcgl",prefix);
    if(n<0||(size_t)n>=sizeof(s->directory))return fail(ENAMETOOLONG);
    char *start=s->directory+1;
    for(char *p=start;;++p){
        if(*p&&*p!='/')continue;
        char end=*p;*p=0;
        if(!*start||!strcmp(start,".")||!strcmp(start,".."))return fail(EINVAL);
        struct stat st;
        if(lstat(s->directory,&st))return -1;
        if(!S_ISDIR(st.st_mode))return fail(ENOTDIR);
        if(!end)break;
        *p=end;start=p+1;
    }
    for(unsigned i=0;i<PW_ONLINE_FILES;++i){
        n=snprintf(s->path[i],sizeof(s->path[i]),"%s/%s",s->directory,names[i]);
        if(n<0||(size_t)n>=sizeof(s->path[i]))return fail(ENAMETOOLONG);
    }
    return 0;
}
static int current(const PwOnline *s)
{
    struct stat held,now;
    return s->fd>=0&&!fstat(s->fd,&held)&&!lstat(s->directory,&now)&&S_ISDIR(now.st_mode)&&
           held.st_dev==now.st_dev&&held.st_ino==now.st_ino;
}
static int make(const char *path,const char *data)
{
    int fd=open(path,O_NOFOLLOW|O_WRONLY|O_EXCL|O_CREAT|O_CLOEXEC,0600);
    if(fd<0)return -1;
    struct stat st;
    size_t n=strlen(data);
    int error=0;
    if(fstat(fd,&st))error=errno;
    else if(!S_ISREG(st.st_mode)||st.st_nlink>1)error=EINVAL;
    else if(n){
        ssize_t wrote=write(fd,data,n);
        if(wrote!=(ssize_t)n)error=wrote<0?errno:EIO;
    }
    if(close(fd)&&!error)error=errno;
    if(error){unlink(path);return fail(error);}
    return 0;
}
static void reset(const PwOnline *s)
{
    for(unsigned i=SAY;i<PW_ONLINE_FILES;++i)unlink(s->path[i]);
}
static void close_channel(PwOnline *s)
{
    if(s->fd<0)return;
    if(current(s))reset(s);
    close(s->fd);s->fd=-1;
}
static int begin_locked(PwOnline *s,const char *prefix)
{
    close_channel(s);
    s->pressed=1;s->next=s->seen=s->open=s->until=s->offset=0;
    s->limit=(PwHelperSayLimit){0};
    if(paths(s,prefix))return -1;
    s->fd=open(s->directory,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    if(s->fd<0)return -1;
    if(!current(s)){close(s->fd);s->fd=-1;return fail(ENOTDIR);}
    reset(s);
    if((unlink(s->path[READY])&&errno!=ENOENT)||make(s->path[SAY],"")||make(s->path[ANSWER],"")){
        int error=errno;close_channel(s);return fail(error);
    }
    return 0;
}
int pw_online_begin(PwOnline *s,const char *prefix)
{
    if(!s)return fail(EINVAL);
    pthread_mutex_lock(&s->lock);
    int rc=begin_locked(s,prefix),error=errno;
    pthread_mutex_unlock(&s->lock);
    if(rc)errno=error;
    return rc;
}
static size_t read_text(const char *path,size_t offset,char *text,size_t cap)
{
    int fd=open(path,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|O_CLOEXEC);if(fd<0)return 0;
    struct stat st;ssize_t n=0;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink<=1&&st.st_size>=0&&st.st_size<=1048576)
        n=pread(fd,text,cap,(off_t)offset);
    close(fd);return n>0?(size_t)n:0;
}
static size_t response(PwOnline *s,char *buf,size_t cap)
{
    if(!s)return 0;
    pthread_mutex_lock(&s->lock);
    size_t n=current(s)?read_text(s->path[READY],0,buf,cap):0;
    pthread_mutex_unlock(&s->lock);
    return n;
}
int pw_online_ready(PwOnline *s,int helper_status)
{
    char buf[4];
    return !helper_status&&response(s,buf,sizeof(buf))==3&&!memcmp(buf,"ok\n",3);
}
int pw_online_error(PwOnline *s)
{
    char buf[11];
    if(response(s,buf,sizeof(buf))!=10||memcmp(buf,"failed ",7)||buf[9]!='\n'||
       buf[7]<'0'||buf[7]>'1'||buf[8]<'0'||buf[8]>'9')return 0;
    int code=(buf[7]-'0')*10+buf[8]-'0';
    return code<=13?code:0;
}
static void poll_locked(PwOnline *s,uint64_t now,int both,int (*notify)(const char *))
{
    if(!s||s->fd<0||!notify)return;
    int edge=both&&!s->pressed;s->pressed=!!both;
    if(now>=s->next){
        s->next=now+200;
        if(!current(s))return;
        char buf[1024],line[PW_HELPER_NOTIFY_TEXT];size_t at=0;
        size_t n=read_text(s->path[ASK],0,buf,sizeof(buf));
        PwHelperQuestion q;
        if(n&&pw_helper_question_parse(buf,n,&q)&&q.id>s->seen){
            s->seen=q.id;s->open=0;edge=0;
            if(pw_helper_say_allowed(&s->limit,now)&&notify(q.text)==0){
                s->open=q.id;s->until=now+1000u*q.seconds;
            }
        }
        n=read_text(s->path[SAY],s->offset,buf,sizeof(buf));
        while(pw_helper_next_line(buf,n,&at,line,sizeof(line)))
            if(pw_helper_say_allowed(&s->limit,now))notify(line);
        s->offset+=at?at:(n==sizeof(buf)?n:0);
    }
    if(s->open&&(now>=s->until||edge)){
        char answer[48];pw_helper_answer_text(s->open,edge&&now<s->until,answer,sizeof(answer));
        if(current(s)&&!make(s->path[ANSWER_TMP],answer)&&rename(s->path[ANSWER_TMP],s->path[ANSWER]))
            unlink(s->path[ANSWER_TMP]);
        s->open=0;
    }
}
void pw_online_poll(PwOnline *s,uint64_t now,int both,int (*notify)(const char *))
{
    if(!s||pthread_mutex_trylock(&s->lock))return;
    poll_locked(s,now,both,notify);
    pthread_mutex_unlock(&s->lock);
}
void pw_online_end(PwOnline *s)
{
    if(!s)return;
    pthread_mutex_lock(&s->lock);
    close_channel(s);
    pthread_mutex_unlock(&s->lock);
}

static int trace;
void pw_online_trace(int on){__atomic_store_n(&trace,!!on,__ATOMIC_RELEASE);}
static int starts(const char *text,const char *prefix){return !strncmp(text,prefix,strlen(prefix));}
/* Only the category crosses the private log boundary. Even a perfectly
 * formed prefix can be followed by arbitrary client output. */
int pw_online_trace_line(const char *line)
{
    if(!line||!__atomic_load_n(&trace,__ATOMIC_ACQUIRE))return 0;
    if(starts(line,"PW_CHILDREN started pid="))return 1;
    if(starts(line,"PW_CHILDREN ended pid="))return 2;
    if(!starts(line,"PW_CHILD "))return 0;
    const char *text=line+9;
    size_t n=strspn(text,"0123456789");
    if(!n||n>10||!starts(text+n,": "))return 0;
    text+=n+2;
    if(starts(text,"pw_child ")&&strspn(text+9,"0123456789abcdef")==8){
        if(starts(text+17,": at "))return 3;
        if(starts(text+17,": exit status "))return 4;
    }
    if(starts(text,"wine: Unhandled page fault"))return 5;
    n=strspn(text,"0123456789abcdef");
    if(n<4||n>8)return 0;
    if(starts(text+n,":err:module:"))return 6;
    if(starts(text+n,":err:process:"))return 7;
    if(starts(text+n,":err:seh:"))return 8;
    if(starts(text+n,":err:virtual:"))return 9;
    return 0;
}
