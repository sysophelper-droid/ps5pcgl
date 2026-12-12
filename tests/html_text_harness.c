/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Host harness of src/html_text.c (tests/test_html_text.py): html_text <file> <capacity> <flags> -> one JSON line
 * {"text","len","truncated","valid"}. The input is copied into an exact-size heap buffer without a NUL (ASan sees any
 * read past size). */
#include "html_text.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static void str(const char *s){putchar('"');for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}putchar('"');}
int main(int argc,char **argv){
    if(argc!=4)return 2;FILE *f=fopen(argv[1],"rb");if(!f)return 2;fseek(f,0,SEEK_END);long z=ftell(f);fseek(f,0,SEEK_SET);
    char *b=malloc(z?(size_t)z:1);size_t n=fread(b,1,(size_t)z,f);fclose(f);
    size_t cap=(size_t)strtoul(argv[2],NULL,10);char *out=malloc(cap?cap:1);int t=-1;
    size_t len=html_text_convert(b,n,out,cap,(unsigned)strtoul(argv[3],NULL,10),&t);
    printf("{\"text\":");str(cap?out:"");printf(",\"len\":%zu,\"strlen\":%zu,\"truncated\":%d,\"valid\":%d}\n",len,cap?strlen(out):0,t,cap?html_text_valid(out,strlen(out)):1);
    free(out);free(b);return 0;
}
