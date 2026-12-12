/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Parser of the runtime title's session state file | Parser pliku stanu sesji tytułu runtime */
#include "session_state.h"
#include "session_reason.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* Keys in the title's order (pw_session_state.c). */
enum {K_FORMAT,K_SESSION,K_STATE,K_REASON,K_WARNING,K_END,K_MODEL,K_RESIDENT,K_DIRECT,K_FLEXIBLE,K_WARNINGS,K_SUSPENSIONS,K_GAP,K_FRAMES,
      K_UPTIME,K_COUNT};
static const char *const KEYS[K_COUNT]={"format","session","state","reason","warning","end","model","resident_peak_mib","direct_free_min_mib",
    "flexible_free_min_mib","warnings","suspensions","longest_frame_gap_s","frames","uptime_s"};
static int word(const char *v,size_t n,const char *const *list,unsigned count){
 for(unsigned i=0;i<count;++i)if(strlen(list[i])==n&&!memcmp(v,list[i],n))return (int)i;
 return -1;
}
static int number(const char *v,size_t n,int dash,uint32_t *out){
 if(dash&&n==1&&v[0]=='-'){*out=SESSION_STATE_UNKNOWN;return 0;}
 if(!n||n>10)return -1;
 uint64_t x=0;for(size_t i=0;i<n;++i){if(v[i]<'0'||v[i]>'9')return -1;x=x*10u+(uint64_t)(v[i]-'0');}
 if(x>=SESSION_STATE_UNKNOWN)return -1;*out=(uint32_t)x;return 0;
}
int session_state_parse(const char *t,size_t size,SessionState *out){
 static const char *const states[]={"running","closing","ended"},*const reasons[]={"none","memory_resident","memory_direct","memory_flexible","no_frame"},
  *const ends[]={"-","wine-exit","close-timeout","start-failed","refused"},*const models[]={"ps5","pro"};
 SessionState s;memset(&s,0,sizeof(s));unsigned next=0;size_t at=0;
 if(!t||!out||size>SESSION_STATE_MAX)goto bad;
 while(at<size){
  const char *line=t+at,*nl=memchr(line,'\n',size-at);size_t n=nl?(size_t)(nl-line):size-at;at+=n+(nl?1u:0u);
  if(n&&line[n-1]=='\r')--n;
  if(!n)continue;
  const char *eq=memchr(line,'=',n);if(!eq||next>=K_COUNT)goto bad;
  size_t kn=(size_t)(eq-line),vn=n-kn-1;const char *v=eq+1;
  if(strlen(KEYS[next])!=kn||memcmp(line,KEYS[next],kn))goto bad;   /* fixed order, each key once */
  for(size_t i=0;i<vn;++i)if((unsigned char)v[i]<0x20u||(unsigned char)v[i]>0x7eu)goto bad;
  int w;uint32_t x;
  switch(next){
  case K_FORMAT:if(vn!=sizeof(SESSION_STATE_FORMAT)-1||memcmp(v,SESSION_STATE_FORMAT,vn))goto bad;break;
  case K_SESSION:if(!vn||vn>64)goto bad;break;   /* a uuid or "-": never kept */
  case K_STATE:if((w=word(v,vn,states,3))<0)goto bad;s.state=(uint8_t)(w+1);break;
  case K_REASON:if((w=word(v,vn,reasons,5))<0)goto bad;s.reason=(uint8_t)w;break;
  case K_WARNING:if((w=word(v,vn,reasons,4))<0)goto bad;s.warning=(uint8_t)w;break;
  case K_END:if((w=word(v,vn,ends,5))<0)goto bad;s.end=(uint8_t)w;break;
  case K_MODEL:if((w=word(v,vn,models,2))<0)goto bad;s.model=(uint8_t)(w+1);break;
  case K_RESIDENT:if(number(v,vn,1,&s.resident_peak_mib))goto bad;break;
  case K_DIRECT:if(number(v,vn,1,&s.direct_free_min_mib))goto bad;break;
  case K_FLEXIBLE:if(number(v,vn,1,&s.flexible_free_min_mib))goto bad;break;
  default:if(number(v,vn,0,&x))goto bad;
   *(next==K_WARNINGS?&s.warnings:next==K_SUSPENSIONS?&s.suspensions:next==K_GAP?&s.longest_frame_gap_s:next==K_FRAMES?&s.frames:&s.uptime_s)=x;break;
  }
  ++next;
 }
 if(next!=K_COUNT)goto bad;
 *out=s;return 0;
bad:if(out)memset(out,0,sizeof(*out));errno=EINVAL;return -1;
}
int session_state_read(const char *path,SessionState *out){
 if(!path||!out){errno=EINVAL;return -1;}
 int fd=open(path,O_RDONLY|O_NOFOLLOW);
 if(fd<0)return errno==ENOENT?1:-1;
 struct stat st;char buf[SESSION_STATE_MAX+1];
 if(fstat(fd,&st)){int e=errno;close(fd);errno=e;return -1;}
 if(!S_ISREG(st.st_mode)){close(fd);errno=EINVAL;return -1;}
 if(st.st_size>(off_t)SESSION_STATE_MAX){close(fd);errno=EFBIG;return -1;}
 size_t got=0;
 while(got<sizeof(buf)){ssize_t r=read(fd,buf+got,sizeof(buf)-got);if(r<0){if(errno==EINTR)continue;int e=errno;close(fd);errno=e;return -1;}if(!r)break;got+=(size_t)r;}
 close(fd);
 if(got>SESSION_STATE_MAX){errno=EFBIG;return -1;}
 return session_state_parse(buf,got,out);
}
int session_state_guard(const SessionState *s,uint32_t *seconds){
 if(seconds)*seconds=0;
 if(!s||s->state==SESSION_STATE_RUNNING)return SESSION_GUARD_NONE;
 if(s->reason==SESSION_STATE_REASON_NO_FRAME){if(seconds)*seconds=s->longest_frame_gap_s;return SESSION_GUARD_NO_FRAME;}
 return s->reason>=SESSION_STATE_REASON_RESIDENT&&s->reason<=SESSION_STATE_REASON_FLEXIBLE?SESSION_GUARD_MEMORY:SESSION_GUARD_NONE;
}
int session_state_diag(const SessionState *s){
 if(!s)return 0;
 return (int)s->reason+10*(int)(s->warnings<9?s->warnings:9)+(s->state==SESSION_STATE_RUNNING?100:0);
}
