/* SPDX-License-Identifier: GPL-3.0-or-later
 * ASan/UBSan harness for src/gog_playtime.c with a scripted transport. One JSON line per op, last {"memory_current":N}.
 * Ops: begin <dir> <id> <product> <session> <now> | end <dir> <session> <id> <start> <end> <now> | info <dir> <now>
 * | script <status,...> (answers of the next requests; 0 = transport error) | flush <dir> <now> | read <product> <body>
 * | parse <json> */
#include "gog_playtime.h"
#include "memory_budget.h"
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static int script[32];static unsigned script_n,script_at;static const char *answer_body="{}";
static int fake(atomic_int *cancel,const char *method,const char *host,const char *path,const char *headers,const unsigned char *body,size_t size,size_t limit,int *status,unsigned char **out,size_t *out_size){
 (void)cancel;(void)limit;printf("{\"request\":\"%s\",\"host\":\"%s\",\"path\":\"%s\",\"auth\":%d,\"body\":\"",method,host,path,strstr(headers,"Authorization: Bearer tok")!=NULL);
 for(size_t i=0;i<size;++i){if(body[i]=='"')putchar('\\');putchar(body[i]);}printf("\"}\n");
 int st=script_at<script_n?script[script_at++]:200;if(!st)return -5;*status=st;size_t n=strlen(answer_body);*out=memory_alloc(n+1);memcpy(*out,answer_body,n+1);*out_size=n;return 0;
}
int main(int argc,char **argv){
 gog_playtime_set_transport(fake);GogToken t;memset(&t,0,sizeof(t));strcpy(t.access_token,"tok");strcpy(t.user_id,"48628349957132247");
 for(int i=1;i<argc;){const char *op=argv[i++];
  if(!strcmp(op,"begin")){int rc=gog_playtime_begin(argv[i],(uint32_t)strtoul(argv[i+1],0,10),strtoull(argv[i+2],0,10),argv[i+3],strtoull(argv[i+4],0,10));i+=5;printf("{\"op\":\"begin\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"end")){int rc=gog_playtime_end(argv[i],argv[i+1],(uint32_t)strtoul(argv[i+2],0,10),strtoull(argv[i+3],0,10),strtoull(argv[i+4],0,10),strtoull(argv[i+5],0,10));i+=6;printf("{\"op\":\"end\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"info")){GogPlaytimeQueueInfo q;int rc=gog_playtime_queue_info(argv[i],strtoull(argv[i+1],0,10),&q);i+=2;printf("{\"op\":\"info\",\"rc\":%d,\"open\":%u,\"closed\":%u}\n",rc,q.open,q.closed);}
  else if(!strcmp(op,"script")){script_n=script_at=0;for(char *p=argv[i++];*p&&script_n<32;){script[script_n++]=atoi(p);p=strchr(p,',');if(!p)break;++p;}printf("{\"op\":\"script\"}\n");}
  else if(!strcmp(op,"flush")){int rc=gog_playtime_flush(argv[i],&t,NULL,strtoull(argv[i+1],0,10));i+=2;printf("{\"op\":\"flush\",\"rc\":%d}\n",rc);}
  else if(!strcmp(op,"read")){uint32_t m=0;answer_body=argv[i+1];int rc=gog_playtime_read(&t,strtoull(argv[i],0,10),NULL,&m);i+=2;answer_body="{}";printf("{\"op\":\"read\",\"rc\":%d,\"minutes\":%u}\n",rc,m);}
  else if(!strcmp(op,"parse")){uint32_t m=0;int rc=gog_playtime_parse(argv[i],strlen(argv[i]),&m);++i;printf("{\"op\":\"parse\",\"rc\":%d,\"minutes\":%u}\n",rc,m);}
  else return 2;
 }
 MemoryStats s;memory_stats(&s);printf("{\"memory_current\":%llu}\n",(unsigned long long)s.current);return 0;
}
