/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(local): Bounded resolution of local game batch wrappers | Ograniczony odczyt skryptów startowych gier lokalnych */
#include "local_batch.h"
#include "storage_targets.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define BATCH_MAX (16u*1024u)
#define BATCH_LINES_MAX 128u
#define BATCH_LINE_MAX 1024u

int local_game_open(const char *game,const char *relative,int directory){
    if(!game||!relative||(!*relative&&!directory)||(*relative&&storage_relative_path_check(relative))){errno=EINVAL;return -1;}
    /* Keep the game root known to the PS5 platform's relative openat calls (including offline markers). */
    int fd=openat(AT_FDCWD,game,O_RDONLY|O_DIRECTORY|O_NOFOLLOW);
    char path[STORAGE_PATH_MAX];memcpy(path,relative,strlen(relative)+1);
    for(char *part=path;fd>=0&&*part;){
        char *next=strchr(part,'/');if(next)*next++=0;
        int child=openat(fd,part,O_RDONLY|O_NONBLOCK|O_NOFOLLOW|((next||directory)?O_DIRECTORY:0));
        int error=errno;close(fd);fd=child;errno=error;if(!next)break;part=next;
    }
    if(fd>=0&&!directory){struct stat st;if(fstat(fd,&st)||!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}}
    return fd;
}

static char *space(char *p){while(*p==' '||*p=='\t')++p;return p;}
static int word(char **cursor,char *out,size_t cap){
    char *p=space(*cursor);int quoted=*p=='"';if(quoted)++p;size_t n=0;
    while(*p&&(quoted?*p!='"':*p!=' '&&*p!='\t')){
        if(*p=='"'||n+1>=cap)return -1;out[n++]=*p++;
    }
    if(quoted){if(*p!='"')return -1;++p;if(*p&&*p!=' '&&*p!='\t')return -1;}
    out[n]=0;*cursor=space(p);return 0;
}
static void parent(char *path){char *sep=strrchr(path,'/');if(sep)*sep=0;else *path=0;}

static int resolve(const char *game,const char *cwd,const char *script_dir,const char *word_in,char out[PE_PATH_MAX],int dir){
    const char *base=cwd,*p=word_in;
    if(!strncasecmp(p,"%~dp0",5)){base=script_dir;p+=5;while(*p=='/'||*p=='\\')++p;}
    else if(*p=='/'||*p=='\\')return -1;
    if(strlen(base)>=PE_PATH_MAX)return -1;strcpy(out,base);
    while(*p){
        size_t n=strcspn(p,"/\\");
        if(n==2&&!memcmp(p,"..",2)){if(!*out)return -1;parent(out);}
        else if(n&&!(n==1&&*p=='.')){
            if(storage_name_component_check(p,n)||memchr(p,'%',n))return -1;
            size_t used=strlen(out);if(used+(used!=0)+n>=PE_PATH_MAX)return -1;
            if(used)out[used++]='/';memcpy(out+used,p,n);out[used+n]=0;
        }
        p+=n;if(*p)++p;
    }
    int fd=local_game_open(game,out,dir);if(fd<0)return -1;close(fd);return 0;
}
static int command_characters(const char *p){
    int quote=0;for(;*p;++p){
        unsigned char c=(unsigned char)*p;
        if(c=='"')quote=!quote;
        if((c<32&&c!='\t')||c==127||c=='!'||c=='^'||(!quote&&strchr("&|<>()",c)))return -1;
    }
    return quote?-1:0;
}
static int parse(const char *game,const char *script,const char *initial,char *lines,LocalBatch *out){
    char script_dir[PE_PATH_MAX],cwd[PE_PATH_MAX];
    if(strlen(script)>=sizeof(script_dir)||strlen(initial)>=sizeof(cwd))return -2;
    strcpy(script_dir,script);parent(script_dir);strcpy(cwd,initial);
    int directory=local_game_open(game,cwd,1);if(directory<0)return -2;close(directory);
    unsigned count=0;int launched=0;
    for(char *line=lines;line;){
        if(++count>BATCH_LINES_MAX)return -1;
        char *next=strchr(line,'\n');if(next)*next++=0;
        size_t n=strlen(line);if(n&&line[n-1]=='\r')line[--n]=0;
        while(n&&(line[n-1]==' '||line[n-1]=='\t'))line[--n]=0;
        char *p=space(line);line=next;if(*p=='@')p=space(p+1);
        if(n>BATCH_LINE_MAX)return -1;
        if(!*p||!strncmp(p,"::",2)||(!strncasecmp(p,"rem",3)&&(!p[3]||p[3]==' '||p[3]=='\t')))continue;
        if(launched||command_characters(p))return -1;
        char token[PE_PATH_MAX],path[PE_PATH_MAX];
        int quoted=*p=='"';if(word(&p,token,sizeof(token)))return -1;
        if(!quoted&&!strcasecmp(token,"echo")&&!strcasecmp(p,"off"))continue;
        if(!quoted&&!strcasecmp(token,"cd")){
            if(word(&p,token,sizeof(token)))return -1;
            if(!strcasecmp(token,"/d")&&word(&p,token,sizeof(token)))return -1;
            if(!*token||*p)return -1;
            if(resolve(game,cwd,script_dir,token,path,1))return -2;strcpy(cwd,path);continue;
        }
        strcpy(out->working_dir,cwd);
        if(!quoted&&!strcasecmp(token,"start")){
            int title_seen=0,dir_seen=0;
            for(;;){
                quoted=*p=='"';if(word(&p,token,sizeof(token)))return -1;
                if(!title_seen&&quoted&&!*token){title_seen=1;continue;}
                if(!dir_seen&&!quoted&&!strcasecmp(token,"/d")){
                    if(word(&p,token,sizeof(token))||!*token)return -1;
                    if(resolve(game,cwd,script_dir,token,out->working_dir,1))return -2;dir_seen=1;continue;
                }
                /* Windows interprets a first quoted operand as the window title. */
                if(quoted&&!title_seen)return -1;
                break;
            }
        }
        const char *suffix=strrchr(token,'.');if(!suffix||strcasecmp(suffix,".exe")||strchr(p,'%')||strlen(p)>=sizeof(out->arguments))return -1;
        if(resolve(game,out->working_dir,script_dir,token,out->executable,0)){
            if(!strcmp(cwd,out->working_dir)||resolve(game,cwd,script_dir,token,out->executable,0))return -2;
        }
        strcpy(out->arguments,p);launched=1;
    }
    return launched?0:-1;
}

int local_batch_resolve(const char *game,const char *script,const char *cwd,LocalBatch *out){
    if(!out)return -1;memset(out,0,sizeof(*out));if(!local_batch_name(script))return 1;
    int fd=local_game_open(game,script,0);if(fd<0)return -2;
    char *text=memory_alloc(BATCH_MAX+2);if(!text){close(fd);return -1;}
    size_t n=0;int rc=-1;
    while(n<=BATCH_MAX){ssize_t got=read(fd,text+n,BATCH_MAX+1-n);if(got<0&&errno==EINTR)continue;if(got<=0){if(!got)rc=0;break;}n+=(size_t)got;}
    close(fd);
    if(!rc&&(n>BATCH_MAX||memchr(text,0,n)))rc=-1;
    if(!rc){text[n]=0;size_t bom=n>=3&&!memcmp(text,"\xef\xbb\xbf",3)?3:0;rc=parse(game,script,cwd?cwd:"",text+bom,out);}
    memory_free(text);if(rc)memset(out,0,sizeof(*out));return rc;
}
