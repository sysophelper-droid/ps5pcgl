/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "net_platform.h"
#include <stdio.h>
#include <string.h>
static size_t reply(const unsigned char *q,size_t qn,unsigned char *m,int cname,unsigned char rcode){
 memcpy(m,q,qn);m[2]=0x81;m[3]=0x80|rcode;m[6]=0;m[7]=cname?2:1;size_t p=qn;
 if(cname){static const unsigned char c[]={0xc0,12,0,5,0,1,0,0,0,60,0,6,3,'c','d','n',0xc0,20};memcpy(m+p,c,sizeof(c));p+=sizeof(c);
  const unsigned char a[]={0xc0,(unsigned char)(qn+12),0,1,0,1,0,0,0,60,0,4,93,184,216,34};memcpy(m+p,a,sizeof(a));p+=sizeof(a);}
 else{static const unsigned char a[]={0xc0,12,0,1,0,1,0,0,0,60,0,4,10,1,2,3};memcpy(m+p,a,sizeof(a));p+=sizeof(a);}
 return p;}
int main(void){unsigned char q[300],m[600];uint32_t addr=0;const unsigned char *b=(const unsigned char *)&addr;
 size_t qn=np_dns_build_query("Cloud-3.example.com.",0x1234,q,sizeof(q));
 int bad_name=(int)np_dns_build_query("a..b",1,q+0,0)+(int)np_dns_build_query("",1,m,sizeof(m))+(int)np_dns_build_query("x.example.com",1,m,10);
 size_t n=reply(q,qn,m,0,0);int plain=np_dns_parse_answer(q,qn,m,n,&addr);unsigned p0=b[0],p3=b[3];
 n=reply(q,qn,m,1,0);addr=0;int chain=np_dns_parse_answer(q,qn,m,n,&addr);unsigned c0=b[0],c3=b[3];
 m[1]^=1;int wrong_id=np_dns_parse_answer(q,qn,m,n,&addr);m[1]^=1;
 m[qn-6]^=1;int wrong_q=np_dns_parse_answer(q,qn,m,n,&addr);m[qn-6]^=1;
 m[14]^=0x20;int case_q=np_dns_parse_answer(q,qn,m,n,&addr);m[14]^=0x20;
 int truncated=np_dns_parse_answer(q,qn,m,n-3,&addr);
 n=reply(q,qn,m,0,3);int nxdomain=np_dns_parse_answer(q,qn,m,n,&addr);
 n=reply(q,qn,m,0,0);m[2]|=2;int tc=np_dns_parse_answer(q,qn,m,n,&addr);
 printf("{\"qn\":%zu,\"bad_name\":%d,\"plain\":%d,\"p\":\"%u.%u\",\"chain\":%d,\"c\":\"%u.%u\",\"wrong_id\":%d,\"wrong_q\":%d,\"case_q\":%d,\"truncated\":%d,\"nxdomain\":%d,\"tc\":%d,\"q2\":%u,\"q12\":%u}\n",
  qn,bad_name,plain,p0,p3,chain,c0,c3,wrong_id,wrong_q,case_q,truncated,nxdomain,tc,q[2],q[12]);return 0;}
