/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* PS5 PC Game Launcher. Companion to the existing PW_HELPER in the title. */
#include "pw_online.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#define BASE "steam-host.ready."
#define TMP ".steam-host.ready.answer.new"
static int make(int dir,const char *name,const char *data)
{
    int fd=openat(dir,name,O_NOFOLLOW|O_WRONLY|O_EXCL|O_CREAT,0600);
    if(fd<0)return -1;
    size_t n=strlen(data);
    int ok=!n||write(fd,data,n)==(ssize_t)n;
    if(close(fd)||!ok){unlinkat(dir,name,0);return -1;}
    return 0;
}
static void reset(int dir)
{
    const char *names[]={BASE "ask",BASE "ask.tmp",BASE "answer",BASE "say",TMP};
    for(size_t i=0;i<sizeof(names)/sizeof(names[0]);++i)unlinkat(dir,names[i],0);
}
static void close_channel(PwOnline *s)
{
    if(s->fd>=0){reset(s->fd);close(s->fd);s->fd=-1;}
}
static int begin_locked(PwOnline *s,const char *prefix)
{
    close_channel(s);
    s->pressed=1;s->next=s->seen=s->open=s->until=s->offset=0;
    s->limit=(PwHelperSayLimit){0};
    if(!prefix||*prefix!='/')return -1;
    int p=openat(AT_FDCWD,prefix,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(p<0)return -1;
    int c=openat(p,"drive_c",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);close(p);if(c<0)return -1;
    s->fd=openat(c,"ps5pcgl",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);close(c);
    if(s->fd<0)return -1;
    reset(s->fd);
    if(unlinkat(s->fd,"steam-host.ready",0)&&errno!=ENOENT){close_channel(s);return -1;}
    if(make(s->fd,BASE "say","")||make(s->fd,BASE "answer","")){close_channel(s);return -1;}
    return 0;
}
int pw_online_begin(PwOnline *s,const char *prefix)
{
    if(!s)return -1;
    pthread_mutex_lock(&s->lock);
    int rc=begin_locked(s,prefix);
    pthread_mutex_unlock(&s->lock);
    return rc;
}
static size_t read_text(int dir,const char *name,size_t offset,char *text,size_t cap)
{
    int fd=openat(dir,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);if(fd<0)return 0;
    struct stat st;ssize_t n=0;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink<=1&&st.st_size<=1048576)
        n=pread(fd,text,cap,(off_t)offset);
    close(fd);return n>0?(size_t)n:0;
}
static size_t response(PwOnline *s,char *buf,size_t cap)
{
    if(!s)return 0;
    pthread_mutex_lock(&s->lock);
    size_t n=s->fd<0?0:read_text(s->fd,"steam-host.ready",0,buf,cap);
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
        char buf[1024],line[PW_HELPER_NOTIFY_TEXT];size_t at=0;
        size_t n=read_text(s->fd,BASE "ask",0,buf,sizeof(buf));
        PwHelperQuestion q;
        if(n&&pw_helper_question_parse(buf,n,&q)&&q.id>s->seen){
            s->seen=q.id;s->open=0;edge=0;
            if(pw_helper_say_allowed(&s->limit,now)&&notify(q.text)==0){
                s->open=q.id;s->until=now+1000u*q.seconds;
            }
        }
        n=read_text(s->fd,BASE "say",s->offset,buf,sizeof(buf));
        while(pw_helper_next_line(buf,n,&at,line,sizeof(line)))
            if(pw_helper_say_allowed(&s->limit,now))notify(line);
        s->offset+=at?at:(n==sizeof(buf)?n:0);
    }
    if(s->open&&(now>=s->until||edge)){
        char answer[48];pw_helper_answer_text(s->open,edge&&now<s->until,answer,sizeof(answer));
        if(!make(s->fd,TMP,answer))renameat(s->fd,TMP,s->fd,BASE "answer");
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
