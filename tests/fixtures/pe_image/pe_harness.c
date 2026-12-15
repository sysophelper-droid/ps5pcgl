/* SPDX-License-Identifier: GPL-3.0-or-later
 * Host harness for src/pe_image.c (built by tests/test_pe_image.py with ASan/UBSan). */
#include "pe_image.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void json_string(const char *s){
 putchar('"');
 for(;*s;++s){unsigned char c=(unsigned char)*s;if(c=='"'||c=='\\')printf("\\%c",c);else if(c<0x20)printf("\\u%04x",c);else putchar(c);}
 putchar('"');
}
static unsigned char *load(const char *path,size_t *size){
 FILE *f=fopen(path,"rb");if(!f)return NULL;fseek(f,0,SEEK_END);long n=ftell(f);fseek(f,0,SEEK_SET);
 unsigned char *p=malloc(n>0?(size_t)n:1);if(p&&fread(p,1,(size_t)n,f)!=(size_t)n){free(p);p=NULL;}fclose(f);*size=(size_t)n;return p;
}
static void print_image(int rc,const PeImage *o,const PeReader *r){
 printf("{\"rc\":%d,\"errno\":%d",rc,rc?errno:0);
 if(!rc){
  uint32_t sum=0;int ok=pe_compute_checksum(r,o->checksum_offset,&sum);
  printf(",\"machine\":%u,\"arch\":%u,\"magic\":%u,\"subsystem\":%u,\"is_dll\":%u,\"is_dotnet\":%u,\"has_tls\":%u,"
   "\"entry_rva\":%u,\"entry_mapped\":%u,\"size_of_image\":%u,\"image_base\":%llu,\"imports_valid\":%u,\"imports_truncated\":%u,"
   "\"import_flags\":%u,\"import_dll_count\":%u,\"delay_dll_count\":%u,\"tls_callback_rva\":%u,\"graphics\":%d,"
   "\"checksum\":%u,\"computed_checksum\":%u,\"checksum_rc\":%d,\"overlay\":%llu,\"sections\":[",
   o->machine,o->arch,o->optional_magic,o->subsystem,o->is_dll,o->is_dotnet,o->has_tls,o->entry_rva,o->entry_mapped,
   o->size_of_image,(unsigned long long)o->image_base,o->imports_valid,o->imports_truncated,o->import_flags,o->import_dll_count,
   o->delay_dll_count,o->tls_callback_rva,pe_recommend_graphics(o),o->checksum,sum,ok,(unsigned long long)o->overlay_offset);
  for(uint32_t i=0;i<o->section_count;++i){
   const PeSection *s=&o->sections[i];printf("%s{\"name\":",i?",":"");json_string(s->name);
   printf(",\"va\":%u,\"vsize\":%u,\"raw\":%u,\"raw_size\":%u,\"chars\":%u,\"code\":%d}",s->virtual_address,s->virtual_size,s->raw_offset,s->raw_size,s->characteristics,pe_section_is_code(s));
  }
  printf("]");
 }
 printf("}\n");
}
/* Tab-separated spec: L exe args wd os_windows os_other arch is_default beta | F path size */
static SteamAppInstallInfo info;
static int split(char *line,char **fields,int max){
 int n=0;char *p=line;
 while(n<max){fields[n++]=p;char *tab=strchr(p,'\t');if(!tab)break;*tab=0;p=tab+1;}
 char *nl=strchr(fields[n-1],'\n');if(nl)*nl=0;
 return n;
}
static int select_cmd(const char *spec,int prefer){
 FILE *f=fopen(spec,"r");if(!f)return 2;
 static PeInstallFile files[4096];static char names[4096][300];size_t count=0;char line[2048];
 memset(&info,0,sizeof(info));
 while(fgets(line,sizeof(line),f)){
  char *x[10];int n=split(line,x,10);
  if(x[0][0]=='L'&&n==9&&info.launch_count<STEAM_APPINFO_LAUNCH){
   SteamLaunchOption *l=&info.launch[info.launch_count++];
   snprintf(l->executable,sizeof(l->executable),"%s",x[1]);snprintf(l->arguments,sizeof(l->arguments),"%s",x[2]);
   snprintf(l->working_dir,sizeof(l->working_dir),"%s",x[3]);l->os_windows=(uint8_t)atoi(x[4]);l->os_other=(uint8_t)atoi(x[5]);
   l->arch=(uint8_t)atoi(x[6]);l->is_default=(uint8_t)atoi(x[7]);snprintf(l->beta_key,sizeof(l->beta_key),"%s",x[8]);
  }else if(x[0][0]=='F'&&n==3&&count<4096){
   snprintf(names[count],sizeof(names[count]),"%s",x[1]);files[count].path=names[count];files[count].size=strtoull(x[2],NULL,10);++count;
  }else if(x[0][0]=='N'&&count<4096){files[count].path=NULL;files[count].size=0;++count;}
 }
 fclose(f);
 PeLaunchChoice c;int rc=pe_select_launch(&info,files,count,prefer,&c);
 printf("{\"rc\":%d,\"launch_index\":%d,\"file_index\":%u,\"confidence\":%u,\"arch_hint\":%u,\"role\":%u,\"working_dir_fallback\":%u,\"executable\":",
  rc,c.launch_index,c.file_index,c.confidence,c.arch_hint,c.role,c.working_dir_fallback);
 json_string(c.executable);printf(",\"working_dir\":");json_string(c.working_dir);printf(",\"arguments\":");json_string(c.arguments);printf("}\n");
 return 0;
}
static uint64_t rng_state;
static uint32_t rnd(void){rng_state=rng_state*6364136223846793005ull+1442695040888963407ull;return (uint32_t)(rng_state>>33);}
static int fuzz(const char *path,unsigned iterations,unsigned seed,size_t from){   /* from: flips land at/after it (kind 2) */
 size_t size;unsigned char *base=load(path,&size);if(!base)return 2;
 unsigned char *work=malloc(size+64);if(!work){free(base);return 2;}
 rng_state=seed;unsigned parsed=0,version_found=0,version_errors=0;if(from>=size)from=0;
 for(unsigned it=0;it<iterations;++it){
  size_t n=size;memcpy(work,base,size);
  unsigned kind=rnd()%4;
  if(kind==0)n=rnd()%(size+1);
  else{unsigned flips=1+rnd()%16;for(unsigned k=0;k<flips;++k){size_t at=kind==1?rnd()%(size<1024?size:1024):from+rnd()%(size-from);work[at]=(unsigned char)rnd();}}
  if(kind==3){/* target header fields with extreme values */size_t at=0x80+(rnd()%240);if(at+4<=n){uint32_t v=rnd()%2?0xffffffffu:rnd();memcpy(work+at,&v,4);}}
  unsigned char *copy=malloc(n?n:1);if(!copy)break;memcpy(copy,work,n);
  PeReader r;pe_reader_memory(&r,copy,n);PeImage img;
  if(!pe_parse(&r,&img)){
   ++parsed;unsigned char tmp[64];uint64_t at;
   for(uint32_t i=0;i<img.section_count;++i){(void)pe_read_rva(&r,&img,img.sections[i].virtual_address,tmp,sizeof(tmp));(void)pe_section_by_rva(&img,img.sections[i].virtual_address);}
   char text[64];int v=pe_version_string(&r,&img,"ProductName",text,1+rnd()%sizeof(text));   /* 1.4.5 */
   if(v==0)++version_found;else if(v<0)++version_errors;
   (void)pe_rva_to_offset(&img,img.entry_rva,16,&at);uint32_t sum;(void)pe_compute_checksum(&r,img.checksum_offset,&sum);(void)pe_recommend_graphics(&img);
  }
  free(copy);
 }
 printf("{\"iterations\":%u,\"parsed\":%u,\"version_found\":%u,\"version_errors\":%u}\n",iterations,parsed,version_found,version_errors);free(work);free(base);return 0;
}
int main(int argc,char **argv){
 if(argc<2)return 2;
 if(!strcmp(argv[1],"parse")&&argc==3){
  PeReader r;PeImage img;int rc;
  if(pe_reader_file(&r,argv[2])){printf("{\"rc\":-1,\"errno\":%d,\"open\":1}\n",errno);return 0;}
  rc=pe_parse(&r,&img);print_image(rc,&img,&r);pe_reader_close(&r);return 0;
 }
 if(!strcmp(argv[1],"parsemem")&&argc==3){
  size_t size;unsigned char *p=load(argv[2],&size);if(!p)return 2;PeReader r;pe_reader_memory(&r,p,size);PeImage img;
  int rc=pe_parse(&r,&img);print_image(rc,&img,&r);free(p);return 0;
 }
 if(!strcmp(argv[1],"select")&&argc==4)return select_cmd(argv[2],atoi(argv[3]));
 if(!strcmp(argv[1],"classify")){printf("[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",pe_classify_path(argv[i]));printf("]\n");return 0;}
 if(!strcmp(argv[1],"version")&&argc>=4){   /* version <file> <capacity> <key>...: pe_version_string of each key */
  PeReader r;PeImage o;size_t cap=(size_t)strtoul(argv[3],NULL,10);if(cap>256)return 2;
  if(pe_reader_file(&r,argv[2])||pe_parse(&r,&o)){printf("{\"rc\":-2}\n");return 0;}
  printf("{");for(int i=4;i<argc;++i){char out[256];memset(out,'#',sizeof(out));int rc=pe_version_string(&r,&o,argv[i],out,cap);
   if(rc==1&&out[0])return 3;if(rc==-1&&cap&&out[0])return 4;
   printf("%s\"%s\":[%d,",i>4?",":"",argv[i],rc);json_string(rc==0?out:"");printf("]");}
  printf("}\n");pe_reader_close(&r);return 0;
 }
 if(!strcmp(argv[1],"markers")&&argc>=4){   /* markers <file> <limit> <needle>...: pe_scan_markers mask, then the same on a memory reader */
  PeReader r;if(pe_reader_file(&r,argv[2])){printf("{\"rc\":-1,\"errno\":%d}\n",errno);return 0;}
  int64_t a=pe_scan_markers(&r,strtoull(argv[3],NULL,10),(const char *const *)argv+4,(unsigned)(argc-4));int ea=errno;
  static unsigned char buf[1<<22];size_t n=(size_t)pread(r.fd,buf,sizeof(buf),0);pe_reader_close(&r);
  PeReader m;pe_reader_memory(&m,buf,n);int64_t b=pe_scan_markers(&m,strtoull(argv[3],NULL,10),(const char *const *)argv+4,(unsigned)(argc-4));
  printf("{\"rc\":%lld,\"errno\":%d,\"memory\":%lld}\n",(long long)a,a<0?ea:0,(long long)b);return 0;
 }
 if(!strcmp(argv[1],"hint_graphics")){printf("[");for(int i=2;i<argc;++i){PeImage o;memset(&o,0,sizeof(o));o.import_flags=(uint32_t)strtoul(argv[i],NULL,0);printf("%s%d",i>2?",":"",pe_recommend_graphics(&o));}printf("]\n");return 0;}
 if(!strcmp(argv[1],"imports")){printf("[");for(int i=2;i<argc;++i)printf("%s%d",i>2?",":"",pe_import_flags_for_name(argv[i]));printf("]\n");return 0;}
 if(!strcmp(argv[1],"normalize")){
  printf("[");
  for(int i=2;i<argc;++i){char out[PE_PATH_MAX];int rc=pe_normalize_path(argv[i],out,sizeof(out));printf("%s[%d,",i>2?",":"",rc);json_string(rc?"":out);printf("]");}
  printf("]\n");return 0;
 }
 if(!strcmp(argv[1],"normalize_small")&&argc==3){char out[8];int rc=pe_normalize_path(argv[2],out,sizeof(out));printf("{\"rc\":%d,\"errno\":%d}\n",rc,rc?errno:0);return 0;}
 if(!strcmp(argv[1],"fuzz")&&(argc==5||argc==6))return fuzz(argv[2],(unsigned)atoi(argv[3]),(unsigned)atoi(argv[4]),argc==6?(size_t)strtoul(argv[5],NULL,10):0);
 if(!strcmp(argv[1],"nulls")){
  PeImage img;PeReader r;pe_reader_memory(&r,NULL,0);
  int a=pe_parse(NULL,&img),b=pe_parse(&r,NULL),c=pe_reader_file(&r,""),d=pe_select_launch(NULL,NULL,0,0,NULL);
  PeLaunchChoice ch;int e=pe_select_launch(NULL,NULL,0,0,&ch),f=pe_select_launch(NULL,NULL,0,48,&ch);
  printf("[%d,%d,%d,%d,%d,%d,%d]\n",a,b,c,d,e,f,pe_section_by_name(NULL,".x")==NULL);return 0;
 }
 return 2;
}
