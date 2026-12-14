/* SPDX-License-Identifier: GPL-3.0-or-later
 * The 1.4.2 profile reader (tests/test_game_profile.py): built from `git show v1.4.2:src/...`, it reads a record the current
 * app saved, like the app after a rollback ("Przywróć") would. "read <file>" decodes it; "resave <file>" also writes it back
 * the way 1.4.2 saves (a new file renamed over the record). */
#include "diagnostics.h"
#include "game_profile.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void diag_emit(diag_event event,int result,int error){(void)event;(void)result;(void)error;}
static void js(const char *s){
 putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');
}
int main(int argc,char **argv){
 if(argc!=3)return 2;
 unsigned char data[GAME_PROFILE_RECORD_MAX+1];FILE *f=fopen(argv[2],"rb");if(!f)return 3;
 size_t n=fread(data,1,sizeof(data),f);fclose(f);
 GameProfile p;memset(&p,0,sizeof(p));int rc=game_profile_decode(data,n,&p);int error=rc?errno:0;
 printf("{\"rc\":%d,\"errno\":%d,\"executable\":",rc,error);js(rc?"":p.executable);printf(",\"detected\":");js(rc?"":p.detected.executable);
 printf(",\"arguments\":");js(rc?"":p.arguments);printf(",\"overrides\":%u",rc?0u:(unsigned)p.overrides);
 if(!rc&&!strcmp(argv[1],"resave")){
  size_t size=0;int enc=game_profile_encode(&p,data,sizeof(data),&size);char tmp[4096];snprintf(tmp,sizeof(tmp),"%s.tmp",argv[2]);
  int wrote=-1;if(!enc&&(f=fopen(tmp,"wb"))){wrote=fwrite(data,1,size,f)==size?0:-1;if(fclose(f))wrote=-1;if(!wrote)wrote=chmod(tmp,0600);if(!wrote)wrote=rename(tmp,argv[2]);}   /* 0600 like private_store */
  printf(",\"resaved\":%d",enc?enc:wrote);
 }
 printf("}\n");return 0;
}
