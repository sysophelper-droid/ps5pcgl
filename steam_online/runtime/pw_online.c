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
int pw_online_begin(PwOnline *s,const char *prefix)
{
    if(!s)return -1;
    *s=(PwOnline){.fd=-1,.pressed=1};
    if(!prefix||*prefix!='/')return -1;
    int p=open(prefix,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);if(p<0)return -1;
    int c=openat(p,"drive_c",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);close(p);if(c<0)return -1;
    s->fd=openat(c,"ps5pcgl",O_RDONLY|O_DIRECTORY|O_NOFOLLOW);close(c);
    if(s->fd<0)return -1;
    reset(s->fd);
    if(unlinkat(s->fd,"steam-host.ready",0)&&errno!=ENOENT){pw_online_end(s);return -1;}
    if(make(s->fd,BASE "say","")||make(s->fd,BASE "answer","")){pw_online_end(s);return -1;}
    return 0;
}
static size_t read_text(int dir,const char *name,size_t offset,char *text,size_t cap)
{
    int fd=openat(dir,name,O_RDONLY|O_NONBLOCK|O_NOFOLLOW);if(fd<0)return 0;
    struct stat st;ssize_t n=0;
    if(!fstat(fd,&st)&&S_ISREG(st.st_mode)&&st.st_nlink==1&&st.st_size<=1048576)
        n=pread(fd,text,cap,(off_t)offset);
    close(fd);return n>0?(size_t)n:0;
}
int pw_online_ready(const PwOnline *s,int helper_status)
{
    char buf[64];
    if(!s||s->fd<0||helper_status!=0)return 0;
    size_t n=read_text(s->fd,"steam-host.ready",0,buf,sizeof(buf));
    return n==3&&!memcmp(buf,"ok\n",3);
}
void pw_online_poll(PwOnline *s,uint64_t now,int both,int (*notify)(const char *))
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
void pw_online_end(PwOnline *s)
{
    if(s&&s->fd>=0){reset(s->fd);close(s->fd);s->fd=-1;}
}
