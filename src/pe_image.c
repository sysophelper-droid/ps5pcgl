/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Bounded PE32/PE32+ reader: sections, imports, TLS, CLR, graphics hints | Ograniczony czytnik PE32/PE32+: sekcje, importy, TLS, CLR, wskazówki grafiki */
#include "pe_image.h"
#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static uint16_t le16(const unsigned char *p){return (uint16_t)(p[0]|(unsigned)p[1]<<8);}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t le64(const unsigned char *p){return (uint64_t)le32(p)|(uint64_t)le32(p+4)<<32;}
static int fail(int error){errno=error;return -1;}
static char fold(char c){if(c>='A'&&c<='Z')return (char)(c-'A'+'a');return c=='\\'?'/':c;}

int pe_reader_file(PeReader *r,const char *path){
 if(!r)return fail(EINVAL);
 r->fd=-1;r->data=NULL;r->size=0;if(!path||!path[0])return fail(EINVAL);
 int fd=open(path,O_RDONLY|O_NOFOLLOW);if(fd<0)return -1;struct stat st;
 if(fstat(fd,&st)){int error=errno;close(fd);return fail(error);}
 if(!S_ISREG(st.st_mode)||st.st_size<0){close(fd);return fail(EINVAL);}
 r->fd=fd;r->size=(uint64_t)st.st_size;return 0;
}
void pe_reader_memory(PeReader *r,const void *data,size_t size){if(!r)return;r->fd=-1;r->data=data;r->size=data?size:0;}
void pe_reader_close(PeReader *r){if(!r)return;if(r->fd>=0){int error=errno;close(r->fd);errno=error;}r->fd=-1;r->data=NULL;r->size=0;}
int pe_reader_read(const PeReader *r,uint64_t offset,void *out,size_t size){
 if(!r||(!out&&size))return fail(EINVAL);
 if(offset>r->size||size>r->size-offset)return fail(EINVAL);
 if(!size)return 0;
 if(r->data){memcpy(out,r->data+offset,size);return 0;}
 if(r->fd<0)return fail(EBADF);
 unsigned char *p=out;
 for(size_t done=0;done<size;){
  ssize_t n=pread(r->fd,p+done,size-done,(off_t)(offset+done));
  if(n<0&&errno==EINTR)continue;
  if(n<=0)return fail(n?errno:EIO);
  done+=(size_t)n;
 }
 return 0;
}

/* File-backed extent of an RVA: offset and bytes available up to the end of
 * the containing section's mapped raw data (or the headers). */
static int map_rva(const PeImage *o,uint32_t rva,uint64_t *offset,uint64_t *available){
 for(uint32_t i=0;i<o->section_count;++i){
  const PeSection *s=&o->sections[i];
  uint32_t backed=s->virtual_size&&s->virtual_size<s->raw_size?s->virtual_size:s->raw_size;
  if(rva>=s->virtual_address&&rva-s->virtual_address<backed){
   *offset=(uint64_t)s->raw_offset+(rva-s->virtual_address);*available=backed-(rva-s->virtual_address);return 0;
  }
 }
 uint64_t headers=o->size_of_headers<o->file_size?o->size_of_headers:o->file_size;
 if(rva<headers&&(!o->section_count||rva<o->sections[0].virtual_address)){*offset=rva;*available=headers-rva;return 0;}
 return -1;
}
int pe_rva_to_offset(const PeImage *o,uint32_t rva,uint32_t size,uint64_t *offset){
 uint64_t at,available;if(!o||!offset||map_rva(o,rva,&at,&available)||size>available)return fail(EINVAL);
 *offset=at;return 0;
}
int pe_read_rva(const PeReader *r,const PeImage *o,uint32_t rva,void *out,size_t size){
 uint64_t at;if(size>UINT32_MAX||pe_rva_to_offset(o,rva,(uint32_t)size,&at))return fail(EINVAL);
 return pe_reader_read(r,at,out,size);
}
int pe_va_to_rva(const PeImage *o,uint64_t value,uint32_t *rva){
 if(!o||!rva||value<o->image_base||value-o->image_base>=o->size_of_image)return fail(EINVAL);
 *rva=(uint32_t)(value-o->image_base);return 0;
}
const PeSection *pe_section_by_rva(const PeImage *o,uint32_t rva){
 if(!o)return NULL;
 for(uint32_t i=0;i<o->section_count;++i){
  const PeSection *s=&o->sections[i];uint32_t extent=s->virtual_size?s->virtual_size:s->raw_size;
  if(rva>=s->virtual_address&&rva-s->virtual_address<extent)return s;
 }
 return NULL;
}
const PeSection *pe_section_by_name(const PeImage *o,const char *name){
 if(!o||!name)return NULL;
 for(uint32_t i=0;i<o->section_count;++i)if(!strcmp(o->sections[i].name,name))return &o->sections[i];
 return NULL;
}
int pe_section_is_code(const PeSection *s){return s&&(s->characteristics&(PE_SCN_CODE|PE_SCN_EXECUTE))!=0;}

static int read_string(const PeReader *r,const PeImage *o,uint32_t rva,char *out,size_t capacity){
 uint64_t at,available;if(capacity<2||map_rva(o,rva,&at,&available))return -1;
 size_t n=capacity-1;if(available<n)n=(size_t)available;
 if(pe_reader_read(r,at,out,n))return -1;
 out[n]=0;return memchr(out,0,n)?0:-1;
}
static const struct {const char *name;uint32_t flag;uint8_t prefix;} IMPORTS[]={
 {"d3d8.dll",PE_IMPORT_D3D8,0},{"d3d9.dll",PE_IMPORT_D3D9,0},{"d3dx9_",PE_IMPORT_D3D9,1},
 {"d3d10.dll",PE_IMPORT_D3D10,0},{"d3d10_1.dll",PE_IMPORT_D3D10,0},{"d3d10core.dll",PE_IMPORT_D3D10,0},{"d3dx10",PE_IMPORT_D3D10,1},
 {"d3d11.dll",PE_IMPORT_D3D11,0},{"d3dx11",PE_IMPORT_D3D11,1},{"d3d12.dll",PE_IMPORT_D3D12,0},{"dxgi.dll",PE_IMPORT_DXGI,0},
 {"opengl32.dll",PE_IMPORT_OPENGL,0},{"glu32.dll",PE_IMPORT_OPENGL,0},{"vulkan-1.dll",PE_IMPORT_VULKAN,0},{"ddraw.dll",PE_IMPORT_DDRAW,0},{"d3dim.dll",PE_IMPORT_DDRAW,0},{"d3dim700.dll",PE_IMPORT_DDRAW,0},{"d3drm.dll",PE_IMPORT_DDRAW,0},
 {"steam_api.dll",PE_IMPORT_STEAM_API,0},{"steam_api64.dll",PE_IMPORT_STEAM_API64,0},{"mscoree.dll",PE_IMPORT_MSCOREE,0},
 {"xinput",PE_IMPORT_XINPUT,1},{"dinput.dll",PE_IMPORT_DINPUT,0},{"dinput8.dll",PE_IMPORT_DINPUT,0},
 {"uplay_r1",PE_IMPORT_UBISOFT,1},{"uplay_r2",PE_IMPORT_UBISOFT,1},{"upc_r1_loader",PE_IMPORT_UBISOFT,1},{"upc_r2_loader",PE_IMPORT_UBISOFT,1},
 {"eossdk-",PE_IMPORT_EOS,1},{"galaxy.dll",PE_IMPORT_GOG_GALAXY,0},{"galaxy64.dll",PE_IMPORT_GOG_GALAXY,0},
 {"easyanticheat",PE_IMPORT_ANTICHEAT,1},{"beclient",PE_IMPORT_ANTICHEAT,1},
 {"sdl2.dll",PE_IMPORT_SDL,0},{"sdl3.dll",PE_IMPORT_SDL,0},{"libscepad",PE_IMPORT_SCE_PAD,1},
 {"amd_ags_x64.dll",PE_IMPORT_AMD_AGS,0},
};
int pe_import_flags_for_name(const char *name){
 if(!name)return 0;char lower[256];size_t n=strnlen(name,sizeof(lower));if(n>=sizeof(lower))return 0;
 for(size_t i=0;i<n;++i)lower[i]=fold(name[i]);lower[n]=0;
 uint32_t flags=0;
 for(size_t i=0;i<sizeof(IMPORTS)/sizeof(IMPORTS[0]);++i){
  size_t m=strlen(IMPORTS[i].name);
  if(IMPORTS[i].prefix?!strncmp(lower,IMPORTS[i].name,m):!strcmp(lower,IMPORTS[i].name))flags|=IMPORTS[i].flag;
 }
 return (int)flags;
}
/* Function names of a wintrust/imagehlp import (thunk table: INT, else IAT): signature-check functions. */
static int signature_dll(const char *name){char l[16];size_t n=strnlen(name,sizeof(l));if(n>=sizeof(l))return 0;for(size_t i=0;i<n;++i)l[i]=fold(name[i]);l[n]=0;return !strcmp(l,"wintrust.dll")||!strcmp(l,"imagehlp.dll");}
static int signature_function(const char *f){return !strcmp(f,"WinVerifyTrust")||!strcmp(f,"WinVerifyTrustEx")||!strcmp(f,"ImageEnumerateCertificates")||!strcmp(f,"ImageGetCertificateData");}
static void walk_functions(const PeReader *r,PeImage *o,uint32_t table,int va){
 int wide=o->optional_magic==0x20b;uint32_t step=wide?8u:4u;
 if(va){uint32_t converted;if(pe_va_to_rva(o,table,&converted))return;table=converted;}
 for(uint32_t i=0;i<PE_MAX_IMPORT_FUNCTIONS;++i){
  uint64_t at=(uint64_t)table+(uint64_t)i*step;unsigned char t[8];if(!table||at>UINT32_MAX-step||pe_read_rva(r,o,(uint32_t)at,t,step))return;
  uint64_t v=wide?le64(t):le32(t);if(!v)return;
  if(wide?(v>>63):(v>>31))continue;                     /* by ordinal */
  uint32_t hint=(uint32_t)(wide?(v&0x7fffffffu):v);
  if(va){uint32_t converted;if(pe_va_to_rva(o,v,&converted))continue;hint=converted;}
  char f[64];if(hint>UINT32_MAX-2||read_string(r,o,hint+2,f,sizeof(f)))continue;
  if(signature_function(f)){o->import_flags|=PE_IMPORT_SIGNATURE_CHECK;return;}
 }
}
static void walk_imports(const PeReader *r,PeImage *o,int delay){
 PeDirectory d=o->directories[delay?PE_DIR_DELAY_IMPORT:PE_DIR_IMPORT];
 if(!d.rva||!d.size||o->directory_count<=(uint32_t)(delay?PE_DIR_DELAY_IMPORT:PE_DIR_IMPORT))return;
 uint32_t entry=delay?32u:20u,*count=delay?&o->delay_dll_count:&o->import_dll_count;
 for(uint32_t i=0;;++i){
  if(i>=PE_MAX_IMPORT_DLLS){o->imports_truncated=1;return;}
  uint64_t rva=(uint64_t)d.rva+(uint64_t)i*entry;unsigned char e[32];
  if(rva>UINT32_MAX-entry||pe_read_rva(r,o,(uint32_t)rva,e,entry)){o->imports_valid=0;return;}
  int zero=1;for(uint32_t k=0;k<entry;++k)if(e[k]){zero=0;break;}
  uint32_t name=le32(e+(delay?4:12));if(zero||!name)return;
  if(delay&&!(le32(e)&1u)){uint32_t converted;if(pe_va_to_rva(o,name,&converted)){o->imports_valid=0;continue;}name=converted;}
  char text[256];if(read_string(r,o,name,text,sizeof(text))){o->imports_valid=0;continue;}
  o->import_flags|=(uint32_t)pe_import_flags_for_name(text);++*count;
  if(signature_dll(text)){uint32_t names=delay?le32(e+16):le32(e);if(!delay&&!names)names=le32(e+16);walk_functions(r,o,names,delay&&!(le32(e)&1u));}
 }
}
int pe_import_names(const PeReader *r,const PeImage *o,int (*fn)(void *ctx,const char *dll,int delay),void *ctx){
 if(!r||!o||!fn)return fail(EINVAL);
 for(int delay=0;delay<2;++delay){
  unsigned dir=delay?PE_DIR_DELAY_IMPORT:PE_DIR_IMPORT;if(o->directory_count<=dir)continue;
  PeDirectory d=o->directories[dir];if(!d.rva||!d.size)continue;uint32_t entry=delay?32u:20u;
  for(uint32_t i=0;i<PE_MAX_IMPORT_DLLS;++i){
   uint64_t rva=(uint64_t)d.rva+(uint64_t)i*entry;unsigned char e[32];
   if(rva>UINT32_MAX-entry)return fail(EINVAL);
   if(pe_read_rva(r,o,(uint32_t)rva,e,entry))return -1;
   int zero=1;for(uint32_t k=0;k<entry;++k)if(e[k]){zero=0;break;}
   uint32_t name=le32(e+(delay?4:12));if(zero||!name)break;
   if(delay&&!(le32(e)&1u)){uint32_t converted;if(pe_va_to_rva(o,name,&converted))continue;name=converted;}
   char text[256];errno=0;if(read_string(r,o,name,text,sizeof(text))){if(errno&&errno!=EINVAL)return -1;continue;}
   if(fn(ctx,text,delay))return 0;
  }
 }
 return 0;
}
int pe_export_name(const PeReader *r,const PeImage *o,char *out,size_t capacity){
 if(!r||!o||!out||!capacity)return fail(EINVAL);
 out[0]=0;if(o->directory_count<=PE_DIR_EXPORT||!o->directories[PE_DIR_EXPORT].rva||o->directories[PE_DIR_EXPORT].size<40)return 1;
 unsigned char e[40];if(pe_read_rva(r,o,o->directories[PE_DIR_EXPORT].rva,e,sizeof(e)))return -1;
 uint32_t name=le32(e+12);if(!name)return 1;
 return read_string(r,o,name,out,capacity)?-1:0;
}
/* Version resource (1.4.5). One directory level: the entry of id (UINT32_MAX: the first one), its offset relative to the
 * resource directory; sub = 1 for a subdirectory. 0, 1 none, -1 errno. */
static int res_entry(const PeReader *r,const PeImage *o,uint32_t base,uint32_t size,uint32_t at,uint32_t id,uint32_t *next,int *sub){
 unsigned char d[16],e[8];if(at>size||size-at<16||pe_read_rva(r,o,base+at,d,16))return fail(EINVAL);
 uint32_t named=le16(d+12),ids=le16(d+14),total=named+ids;
 if(total>(size-at-16)/8)return fail(EINVAL);
 for(uint32_t i=id==UINT32_MAX?0:named;i<total;++i){
  if(pe_read_rva(r,o,base+at+16+8*i,e,8))return -1;
  uint32_t name=le32(e),off=le32(e+4);
  if(id!=UINT32_MAX&&((name&0x80000000u)||name!=id))continue;
  *sub=(off&0x80000000u)!=0;*next=off&0x7fffffffu;return 0;
 }
 return 1;
}
/* One VS_VERSIONINFO block level of [at,end) in v: String blocks (depth 3, under StringFileInfo) named key. */
static int ver_walk(const unsigned char *v,size_t at,size_t end,unsigned depth,const char *key,char *out,size_t capacity,int cut){
 while(at+6<=end){
  size_t len=le16(v+at),stop=at+len;if(len<6||(stop>end&&!cut))return -1;
  if(stop>end)stop=end;   /* a resource read in part: the blocks it cuts end with it */
  size_t k=at+6,n=0;char name[32];int fits=1;
  while(k+1<stop&&(v[k]|v[k+1])){if(n+1<sizeof(name)&&!v[k+1])name[n++]=(char)v[k];else fits=0;k+=2;}
  name[n]=0;if(k+1>=stop&&depth<3)return -1;
  size_t value=(k+2+3)&~(size_t)3;
  if(depth==3){
   if(fits&&!strcmp(name,key)){size_t w=0;
    for(size_t c=value;c+1<stop&&(v[c]|v[c+1])&&w+1<capacity;c+=2){unsigned ch=le16(v+c);out[w++]=ch>=0x20&&ch<0x7f?(char)ch:'?';}
    out[w]=0;return 1;}
  }else if(depth<PE_VERSION_DEPTH-1u&&(depth!=1||(fits&&!strcmp(name,"StringFileInfo")))){
   size_t child=depth==0?((value+le16(v+at+2)+3)&~(size_t)3):value;   /* the root's value: VS_FIXEDFILEINFO (bytes) */
   if(child<stop){int rc=ver_walk(v,child,stop,depth+1,key,out,capacity,cut);if(rc)return rc;}
  }
  at=(stop+3)&~(size_t)3;
 }
 return 0;
}
int pe_version_string(const PeReader *r,const PeImage *o,const char *key,char *out,size_t capacity){
 if(out&&capacity)out[0]=0;
 if(!r||!o||!key||!key[0]||strlen(key)>=32||!out||!capacity)return fail(EINVAL);
 if(o->directory_count<=PE_DIR_RESOURCE||!o->directories[PE_DIR_RESOURCE].rva||o->directories[PE_DIR_RESOURCE].size<16)return 1;
 uint32_t base=o->directories[PE_DIR_RESOURCE].rva,size=o->directories[PE_DIR_RESOURCE].size,at=0;int sub=0,rc;
 static const uint32_t path[3]={16u /* RT_VERSION */,UINT32_MAX,UINT32_MAX};
 for(unsigned level=0;level<3;++level){
  if((rc=res_entry(r,o,base,size,at,path[level],&at,&sub)))return rc;
  if(sub!=(level<2))return fail(EINVAL);
 }
 unsigned char entry[16];if(at>size||size-at<16||pe_read_rva(r,o,base+at,entry,16))return fail(EINVAL);
 uint32_t data=le32(entry),length=le32(entry+4);
 if(length<6)return fail(EINVAL);
 int cut=length>PE_VERSION_MAX;if(cut)length=PE_VERSION_MAX;
 unsigned char v[PE_VERSION_MAX];if(pe_read_rva(r,o,data,v,length))return -1;
 rc=ver_walk(v,0,length,0,key,out,capacity,cut);
 if(rc<0){out[0]=0;return fail(EINVAL);}
 return rc?0:1;
}
static void read_tls(const PeReader *r,PeImage *o){
 if(o->directory_count<=PE_DIR_TLS||!o->directories[PE_DIR_TLS].rva||!o->directories[PE_DIR_TLS].size)return;
 o->has_tls=1;int wide=o->optional_magic==0x20b;unsigned char t[40],p[8];
 if(pe_read_rva(r,o,o->directories[PE_DIR_TLS].rva,t,wide?40:24))return;
 uint64_t table=wide?le64(t+24):le32(t+12);uint32_t rva,callback;
 if(!table||pe_va_to_rva(o,table,&rva)||pe_read_rva(r,o,rva,p,wide?8:4))return;
 uint64_t first=wide?le64(p):le32(p);
 if(first&&!pe_va_to_rva(o,first,&callback))o->tls_callback_rva=callback;
}

int pe_parse(const PeReader *r,PeImage *o){
 if(!r||!o)return fail(EINVAL);
 memset(o,0,sizeof(*o));o->file_size=r->size;
 unsigned char dos[64],nt[24],opt[240];
 if(r->size<sizeof(dos))return fail(EINVAL);
 if(pe_reader_read(r,0,dos,sizeof(dos)))return -1;
 if(dos[0]!='M'||dos[1]!='Z')return fail(EINVAL);
 uint32_t pe=le32(dos+0x3c);
 if(pe<sizeof(dos)||pe>PE_MAX_HEADER_OFFSET||pe>r->size||sizeof(nt)>r->size-pe)return fail(EINVAL);
 if(pe_reader_read(r,pe,nt,sizeof(nt)))return -1;
 if(memcmp(nt,"PE\0\0",4))return fail(EINVAL);
 o->pe_offset=pe;o->machine=le16(nt+4);uint32_t sections=le16(nt+6);o->timestamp=le32(nt+8);o->optional_size=le16(nt+20);o->characteristics=le16(nt+22);
 if(!sections||sections>PE_MAX_SECTIONS||o->optional_size<96)return fail(EINVAL);
 o->optional_offset=pe+24;size_t want=o->optional_size<sizeof(opt)?o->optional_size:sizeof(opt);
 if(o->optional_offset>r->size||want>r->size-o->optional_offset)return fail(EINVAL);
 if(pe_reader_read(r,o->optional_offset,opt,want))return -1;
 o->optional_magic=le16(opt);uint32_t dirs,rvas;
 if(o->optional_magic==0x10b){dirs=96;rvas=92;o->image_base=le32(opt+28);}
 else if(o->optional_magic==0x20b){if(o->optional_size<112)return fail(EINVAL);dirs=112;rvas=108;o->image_base=le64(opt+24);}
 else return fail(EINVAL);
 if(o->machine==PE_MACHINE_I386)o->arch=o->optional_magic==0x10b?32:0;
 else if(o->machine==PE_MACHINE_AMD64)o->arch=o->optional_magic==0x20b?64:0;
 if((o->machine==PE_MACHINE_I386||o->machine==PE_MACHINE_AMD64)&&!o->arch)return fail(EINVAL);
 o->entry_rva=le32(opt+16);o->section_alignment=le32(opt+32);o->file_alignment=le32(opt+36);
 o->size_of_image=le32(opt+56);o->size_of_headers=le32(opt+60);o->checksum=le32(opt+64);o->checksum_offset=o->optional_offset+64;
 o->subsystem=le16(opt+68);o->dll_characteristics=le16(opt+70);o->is_dll=(o->characteristics&0x2000)!=0;
 if(!o->size_of_image)return fail(EINVAL);
 uint32_t count=le32(opt+rvas);if(count>16)count=16;
 if(dirs+8u*count>want)count=(uint32_t)((want-dirs)/8u);
 o->directory_count=count;
 for(uint32_t i=0;i<count;++i){o->directories[i].rva=le32(opt+dirs+8*i);o->directories[i].size=le32(opt+dirs+8*i+4);}
 uint64_t table=(uint64_t)o->optional_offset+o->optional_size;
 if(table+40ull*sections>r->size)return fail(EINVAL);
 for(uint32_t i=0;i<sections;++i){
  unsigned char s[40];if(pe_reader_read(r,table+40ull*i,s,sizeof(s)))return -1;
  PeSection *x=&o->sections[i];memcpy(x->name,s,8);x->name[8]=0;
  x->virtual_size=le32(s+8);x->virtual_address=le32(s+12);x->raw_size=le32(s+16);x->raw_offset=le32(s+20);x->characteristics=le32(s+36);
  uint32_t extent=x->virtual_size>x->raw_size?x->virtual_size:x->raw_size;
  if((uint64_t)x->virtual_address+extent>0x100000000ull)return fail(EINVAL);
  if(x->raw_size&&(uint64_t)x->raw_offset+x->raw_size>r->size)return fail(EINVAL);
  if(i&&x->virtual_address<=o->sections[i-1].virtual_address)return fail(EINVAL);
  uint64_t end=x->raw_size?(uint64_t)x->raw_offset+x->raw_size:0;if(end>o->overlay_offset)o->overlay_offset=end;
 }
 o->section_count=sections;
 {uint64_t at;o->entry_mapped=o->entry_rva&&!pe_rva_to_offset(o,o->entry_rva,1,&at);}
 o->is_dotnet=o->directory_count>PE_DIR_CLR&&o->directories[PE_DIR_CLR].rva&&o->directories[PE_DIR_CLR].size;
 o->imports_valid=1;walk_imports(r,o,0);walk_imports(r,o,1);read_tls(r,o);
 if(pe_section_by_name(o,".xtext")&&pe_section_by_name(o,".xcode")&&pe_section_by_name(o,".srdata"))o->import_flags|=PE_HINT_DENUVO;
 {unsigned unnamed=0;int big_rwx=0;   /* Deathloop: Denuvo's own sections left without names, one of them a huge RWX blob */
  for(uint32_t i=0;i<o->section_count;++i){const PeSection *x=&o->sections[i];if(x->name[0])continue;++unnamed;
   uint32_t extent=x->virtual_size>x->raw_size?x->virtual_size:x->raw_size;
   if((x->characteristics&PE_DENUVO_RWX)==PE_DENUVO_RWX&&extent>=PE_DENUVO_RWX_MIN)big_rwx=1;}
  if(unnamed>=PE_DENUVO_UNNAMED_MIN&&big_rwx)o->import_flags|=PE_HINT_DENUVO;}
 errno=0;return 0;
}

int64_t pe_scan_markers(const PeReader *r,uint64_t limit,const char *const *needles,unsigned count){
 if(!r||!needles||count>32)return fail(EINVAL);
 size_t len[32],keep=0;
 for(unsigned i=0;i<count;++i){
  len[i]=needles[i]?strnlen(needles[i],PE_MARKER_MAX+1):0;if(!len[i]||len[i]>PE_MARKER_MAX)return fail(EINVAL);
  for(size_t k=0;k<len[i];++k)if(needles[i][k]<0x20||needles[i][k]>0x7e)return fail(EINVAL);
  if(2*len[i]>keep)keep=2*len[i];
 }
 /* Blocks overlap by the longest UTF-16 needle, so a marker across two reads is still seen. */
 unsigned char block[16384+2*PE_MARKER_MAX];uint32_t found=0,all=count==32?0xffffffffu:((1u<<count)-1u);
 uint64_t end=r->size<limit?r->size:limit;size_t held=0;
 for(uint64_t at=0;at<end&&found!=all;){
  size_t n=end-at<16384u?(size_t)(end-at):16384u;
  if(pe_reader_read(r,at,block+held,n))return -1;
  size_t total=held+n;
  for(unsigned i=0;i<count;++i){
   if(found&(1u<<i))continue;const char *t=needles[i];size_t m=len[i];char first=fold(t[0]);
   for(size_t p=0;p+m<=total;++p){
    if(fold((char)block[p])!=first)continue;
    size_t k=1;while(k<m&&fold((char)block[p+k])==fold(t[k]))++k;
    if(k==m){found|=1u<<i;break;}
    if(p+2*m<=total&&!block[p+1]){k=1;while(k<m&&fold((char)block[p+2*k])==fold(t[k])&&!block[p+2*k+1])++k;if(k==m){found|=1u<<i;break;}}
   }
  }
  held=total<keep?total:keep;memmove(block,block+total-held,held);at+=n;
 }
 return found;
}

int pe_compute_checksum(const PeReader *r,uint64_t checksum_offset,uint32_t *checksum){
 if(!r||!checksum)return fail(EINVAL);
 unsigned char block[16384];uint64_t sum=0;
 for(uint64_t at=0;at<r->size;){
  size_t n=r->size-at<sizeof(block)?(size_t)(r->size-at):sizeof(block);
  if(pe_reader_read(r,at,block,n))return -1;
  for(size_t i=0;i<n;++i)if(at+i>=checksum_offset&&at+i<checksum_offset+4)block[i]=0;
  size_t i=0;for(;i+1<n;i+=2){sum+=le16(block+i);sum=(sum&0xffffu)+(sum>>16);}
  if(i<n){sum+=block[i];sum=(sum&0xffffu)+(sum>>16);}
  at+=n;
 }
 sum=(sum&0xffffu)+(sum>>16);sum+=r->size;*checksum=(uint32_t)sum;return 0;
}

int pe_recommend_graphics(const PeImage *o){
 if(!o)return PE_GRAPHICS_AUTO;uint32_t f=o->import_flags;
 if(f&(PE_IMPORT_D3D12|PE_HINT_D3D12))return PE_GRAPHICS_D3D12;
 if(f&(PE_IMPORT_D3D8|PE_IMPORT_D3D9|PE_IMPORT_D3D10|PE_IMPORT_D3D11|PE_IMPORT_DXGI))return PE_GRAPHICS_DXVK;
 if(f&PE_IMPORT_OPENGL)return PE_GRAPHICS_OPENGL;
 /* DirectDraw / Direct3D 1-7 are not translated by DXVK: Wine's wined3d draws them
  * through OpenGL, which on the PS5 is Mesa Zink (prospero-win "graphics = opengl"). */
 if(f&PE_IMPORT_DDRAW)return PE_GRAPHICS_OPENGL;
 return PE_GRAPHICS_AUTO;
}
const char *pe_arch_name(int arch){return arch==32?"x86":arch==64?"x64":"?";}

/* Name tables: match kinds 0 substring, 1 prefix, 2 exact. */
typedef struct {const char *text;uint8_t kind,role;} NameRule;
static const NameRule NAMES[]={
 {"easyanticheat",0,PE_ROLE_ANTICHEAT},{"start_protected_game",0,PE_ROLE_ANTICHEAT},{"beservice",0,PE_ROLE_ANTICHEAT},
 {"battleye",0,PE_ROLE_ANTICHEAT},{"eaanticheat",0,PE_ROLE_ANTICHEAT},{"xigncode",0,PE_ROLE_ANTICHEAT},{"gameguard",0,PE_ROLE_ANTICHEAT},
 {"nprotect",0,PE_ROLE_ANTICHEAT},{"vgc.exe",2,PE_ROLE_ANTICHEAT},{"mhyprot",0,PE_ROLE_ANTICHEAT},{"eosbootstrapper",0,PE_ROLE_ANTICHEAT},
 {"eadesktop",0,PE_ROLE_THIRD_PARTY},{"origin.exe",2,PE_ROLE_THIRD_PARTY},{"link2ea",0,PE_ROLE_THIRD_PARTY},
 {"eabackgroundservice",0,PE_ROLE_THIRD_PARTY},{"uplay",0,PE_ROLE_THIRD_PARTY},{"upc.exe",2,PE_ROLE_THIRD_PARTY},
 {"ubisoftconnect",0,PE_ROLE_THIRD_PARTY},{"ubisoftgamelauncher",0,PE_ROLE_THIRD_PARTY},{"rockstarservice",0,PE_ROLE_THIRD_PARTY},
 {"rockstarlauncher",0,PE_ROLE_THIRD_PARTY},{"playgtav.exe",2,PE_ROLE_THIRD_PARTY},{"socialclub",0,PE_ROLE_THIRD_PARTY},
 {"epicgameslauncher",0,PE_ROLE_THIRD_PARTY},{"battle.net",0,PE_ROLE_THIRD_PARTY},
 {"unins",1,PE_ROLE_TOOL},{"uninstall",0,PE_ROLE_TOOL},{"vcredist",0,PE_ROLE_TOOL},{"vc_redist",0,PE_ROLE_TOOL},
 {"dxsetup",0,PE_ROLE_TOOL},{"dxwebsetup",0,PE_ROLE_TOOL},{"crashreport",0,PE_ROLE_TOOL},{"crashhandler",0,PE_ROLE_TOOL},
 {"crash_reporter",0,PE_ROLE_TOOL},{"crash-reporter",0,PE_ROLE_TOOL},
 {"crashpad",0,PE_ROLE_TOOL},{"crashsender",0,PE_ROLE_TOOL},{"bugsplat",0,PE_ROLE_TOOL},{"bugreport",0,PE_ROLE_TOOL},
 {"breakpad",0,PE_ROLE_TOOL},{"bssndrpt.exe",2,PE_ROLE_TOOL},{"werfault.exe",2,PE_ROLE_TOOL},{"wargamingerrormonitor.exe",2,PE_ROLE_TOOL},
 {"errorreporter",0,PE_ROLE_TOOL},{"dotnetfx",0,PE_ROLE_TOOL},{"ndp4",1,PE_ROLE_TOOL},{"oalinst",0,PE_ROLE_TOOL},
 {"physx",0,PE_ROLE_TOOL},{"prereq",0,PE_ROLE_TOOL},{"touchup",0,PE_ROLE_TOOL},{"cleanup.exe",2,PE_ROLE_TOOL},
 {"setup.exe",2,PE_ROLE_TOOL},{"installer",0,PE_ROLE_TOOL},{"redist",0,PE_ROLE_TOOL},{"dxdiag",0,PE_ROLE_TOOL},
 {"webengineprocess",0,PE_ROLE_TOOL},{"subprocess",0,PE_ROLE_TOOL},{"cefprocess",0,PE_ROLE_TOOL},{"awesomium_process",0,PE_ROLE_TOOL},
 {"launcher",0,PE_ROLE_LAUNCHER},{"config",0,PE_ROLE_LAUNCHER},{"settings",0,PE_ROLE_LAUNCHER},
 /* Not the game, but usable when nothing else is installed (Trine: editor.exe, editor_initialize.exe). */
 {"editor",0,PE_ROLE_LAUNCHER},{"setup",0,PE_ROLE_LAUNCHER},{"crash",0,PE_ROLE_LAUNCHER},{"report",0,PE_ROLE_LAUNCHER},
};
static const char *const TOOL_DIRS[]={"_commonredist","commonredist","redist","_redist","redistributables","__installer","_installer",
 "installer","installers","directx","vcredist","dotnetfx","dotnet","prereqs","prerequisites","support","physx","ue4prereqs","crashreporter"};
static const char *const ANTICHEAT_DIRS[]={"easyanticheat","battleye","eac"};
static int name_matches(const char *name,const NameRule *rule){
 size_t n=strlen(name),m=strlen(rule->text);
 if(rule->kind==2)return !strcmp(name,rule->text);
 if(rule->kind==1)return n>=m&&!strncmp(name,rule->text,m);
 return strstr(name,rule->text)!=NULL;
}
int pe_crash_reporter_name(const char *path){
 static const NameRule reporters[]={
  {"breakpad_server.exe",2,0},{"breakpad.exe",2,0},{"crashpad_handler.exe",2,0},
  {"unitycrashhandler32.exe",2,0},{"unitycrashhandler64.exe",2,0},{"bssndrpt.exe",2,0},
  {"werfault.exe",2,0},{"wargamingerrormonitor.exe",2,0},
  {"crashreport",1,0},{"crash_reporter",1,0},{"crash-reporter",1,0},{"crashsender",1,0},
  {"bugsplat",1,0},{"bugreport",1,0},{"errorreporter",1,0},
 };
 if(!path)return 0;
 const char *base=strrchr(path,'/');base=base?base+1:path;
 char lower[PE_PATH_MAX];size_t n=strnlen(base,sizeof(lower));
 if(n<5||n>=sizeof(lower))return 0;
 for(size_t i=0;i<n;++i)lower[i]=fold(base[i]);lower[n]=0;
 if(strcmp(lower+n-4,".exe"))return 0;
 for(size_t i=0;i<sizeof(reporters)/sizeof(reporters[0]);++i)if(name_matches(lower,&reporters[i]))return 1;
 return 0;
}
int pe_classify_path(const char *path){
 if(!path)return PE_ROLE_TOOL;
 char lower[PE_PATH_MAX];size_t n=strnlen(path,sizeof(lower));if(n>=sizeof(lower))return PE_ROLE_TOOL;
 for(size_t i=0;i<n;++i)lower[i]=fold(path[i]);lower[n]=0;
 const char *base=strrchr(lower,'/');base=base?base+1:lower;
 for(char *dir=lower;dir<base;){
  char *slash=strchr(dir,'/');if(!slash||slash>=base)break;*slash=0;
  for(size_t i=0;i<sizeof(ANTICHEAT_DIRS)/sizeof(ANTICHEAT_DIRS[0]);++i)if(!strcmp(dir,ANTICHEAT_DIRS[i]))return PE_ROLE_ANTICHEAT;
  for(size_t i=0;i<sizeof(TOOL_DIRS)/sizeof(TOOL_DIRS[0]);++i)if(!strcmp(dir,TOOL_DIRS[i]))return PE_ROLE_TOOL;
  dir=slash+1;
 }
 for(size_t i=0;i<sizeof(NAMES)/sizeof(NAMES[0]);++i)if(name_matches(base,&NAMES[i]))return NAMES[i].role;
 return PE_ROLE_GAME;
}

int pe_normalize_path(const char *in,char *out,size_t capacity){
 if(!in||!out||!capacity)return fail(EINVAL);
 out[0]=0;
 if(in[0]=='/'||in[0]=='\\'||(((in[0]|0x20)>='a'&&(in[0]|0x20)<='z')&&in[1]==':'))return fail(EINVAL);
 size_t n=0;const char *p=in;
 while(*p){
  const char *s=p;
  for(;*p&&*p!='/'&&*p!='\\';++p){unsigned char c=(unsigned char)*p;if(c<0x20||c==0x7f||c==':'){out[0]=0;return fail(EINVAL);}}
  size_t len=(size_t)(p-s);
  if(len==2&&s[0]=='.'&&s[1]=='.'){out[0]=0;return fail(EINVAL);}
  if(len&&!(len==1&&s[0]=='.')){
   if(n+(n?1:0)+len>=capacity){out[0]=0;return fail(ENAMETOOLONG);}
   if(n)out[n++]='/';memcpy(out+n,s,len);n+=len;
  }
  if(*p)++p;
 }
 out[n]=0;return 0;
}

static int ci_equal(const char *a,const char *b){for(;*a&&*b;++a,++b)if(fold(*a)!=fold(*b))return 0;return !*a&&!*b;}
static int ends_exe(const char *s){size_t n=strlen(s);return n>4&&ci_equal(s+n-4,".exe");}
static uint32_t depth(const char *s){uint32_t d=0;for(;*s;++s)d+=*s=='/'||*s=='\\';return d;}
static long find_file(const PeInstallFile *files,size_t count,const char *name){
 for(size_t i=0;i<count;++i)if(files[i].path&&ci_equal(files[i].path,name))return (long)i;
 return -1;
}
static int bounded_copy(char *out,size_t capacity,const char *in,size_t length){if(length>=capacity)return -1;memcpy(out,in,length);out[length]=0;return 0;}
static void directory_of(const char *path,char *out,size_t capacity){
 const char *slash=strrchr(path,'/');size_t n=slash?(size_t)(slash-path):0;
 if(bounded_copy(out,capacity,path,n))out[0]=0;
}
/* Exact-case directory prefix from the installed files, 0 found. */
static int find_directory(const PeInstallFile *files,size_t count,const char *dir,char *out,size_t capacity){
 size_t n=strlen(dir);
 for(size_t i=0;i<count;++i){
  const char *p=files[i].path;if(!p||strlen(p)<=n||(p[n]!='/'&&p[n]!='\\'))continue;
  size_t k=0;while(k<n&&fold(p[k])==fold(dir[k]))++k;
  if(k==n&&!bounded_copy(out,capacity,p,n)){for(size_t j=0;j<n;++j)if(out[j]=='\\')out[j]='/';return 0;}
 }
 return -1;
}
static int role_rank(int role){return role==PE_ROLE_GAME?0:role==PE_ROLE_LAUNCHER?1:2;}
static int blocked_role(int role){return role==PE_ROLE_THIRD_PARTY||role==PE_ROLE_ANTICHEAT||role==PE_ROLE_TOOL;}
/* A debug build can be much larger than the game. Keep it when it is the only build.
 * Detect AoW3's game even when its tools win the size ranking. Guest setup is decided at launch. */
long pe_release_sibling(const PeInstallFile *files,size_t count,const char *chosen){
 char path[PE_PATH_MAX];
 if(!files||pe_normalize_path(chosen,path,sizeof(path)))return -1;
 char *base=strrchr(path,'/');base=base?base+1:path;
 size_t n=strlen(base),suffix=sizeof("_debug.exe")-1;
 if(n>suffix&&ci_equal(base+n-suffix,"_debug.exe"))strcpy(base+n-suffix,".exe");
 else if(ci_equal(base,"aow3launcher.exe")||ci_equal(base,"aow3_editor.exe")||ci_equal(base,"aow3_packagemanager.exe")||
         ci_equal(base,"modcontented.exe")||ci_equal(base,"modresourceed.exe"))strcpy(base,"AoW3.exe");
 else return -1;
 return pe_classify_path(path)==PE_ROLE_GAME?find_file(files,count,path):-1;
}
/* The game behind a launcher/configurator option: prospero-win runs one process (no
 * CreateProcess), so the launcher's "Start" would only exit. Installed .exe files of the
 * game role: sharing the launcher's name stem ("trine1" of trine1_launcher.exe), then the
 * largest, then in the launcher's folder. -1 none. */
static void name_stem(const char *path,char *out,size_t capacity){
 const char *b=strrchr(path,'/');b=b?b+1:path;size_t n=0;
 for(;b[n]&&n+1<capacity;++n)out[n]=fold(b[n]);out[n]=0;
 if(n>4&&!strcmp(out+n-4,".exe"))out[n-=4]=0;
 static const char *const WORDS[]={"launcher","configurator","config","settings","setup"};
 for(size_t i=0;i<sizeof(WORDS)/sizeof(WORDS[0]);++i){char *w=strstr(out,WORDS[i]);if(w){*w=0;n=(size_t)(w-out);break;}}
 while(n&&(out[n-1]=='_'||out[n-1]=='-'||out[n-1]==' '||out[n-1]=='.'))out[--n]=0;
}
static int stem_matches(const char *path,const char *stem){
 size_t m=strlen(stem);if(!m)return 0;const char *b=strrchr(path,'/');b=b?b+1:path;
 size_t k=0;while(k<m&&b[k]&&fold(b[k])==stem[k])++k;
 if(k<m)return 0;char c=fold(b[k]);return !((c>='a'&&c<='z')||(c>='0'&&c<='9'))||ci_equal(b+k,".exe");
}
static long game_for_launcher(const PeInstallFile *files,size_t count,const char *launcher){
 long release=pe_release_sibling(files,count,launcher);if(release>=0)return release;
 char stem[PE_PATH_MAX],dir[PE_PATH_MAX],norm[PE_PATH_MAX],cand[PE_PATH_MAX];name_stem(launcher,stem,sizeof(stem));directory_of(launcher,dir,sizeof(dir));
 long chosen=-1;int key[2]={0,0};uint64_t size=0;
 for(size_t i=0;i<count;++i){
  const char *p=files[i].path;
  if(!p||pe_normalize_path(p,norm,sizeof(norm))||!ends_exe(norm)||pe_classify_path(norm)!=PE_ROLE_GAME)continue;
  directory_of(norm,cand,sizeof(cand));int k[2]={stem_matches(norm,stem),ci_equal(cand,dir)};
  int better=chosen<0||k[0]>key[0]||(k[0]==key[0]&&(files[i].size>size||(files[i].size==size&&(k[1]>key[1]||(k[1]==key[1]&&strcmp(p,files[chosen].path)<0)))));
  if(better){chosen=(long)i;key[0]=k[0];key[1]=k[1];size=files[i].size;}
 }
 if(chosen>=0)release=pe_release_sibling(files,count,files[chosen].path);
 return release>=0?release:chosen;
}
/* "<stem>.exe" next to "<stem>_game.exe" is a bootstrapper (Trine 4: the EOS bootstrapper reads
 * <stem>.ini and starts <stem>_game.exe with CreateProcess, which prospero-win cannot do); next to
 * "<stem>Sub.exe" a launcher (Fahrenheit: a Qt launcher whose DLLs sit in Fahrenheit.exe.local/). */
static long game_sibling(const PeInstallFile *files,size_t count,const char *chosen){
 char stem[PE_PATH_MAX],dir[PE_PATH_MAX],want[PE_PATH_MAX],norm[PE_PATH_MAX],cand[PE_PATH_MAX];
 name_stem(chosen,stem,sizeof(stem));directory_of(chosen,dir,sizeof(dir));
 static const char *const SUFFIX[]={"_game.exe","sub.exe"};size_t n=strlen(stem);
 for(size_t s=0;s<sizeof(SUFFIX)/sizeof(SUFFIX[0]);++s){
  size_t k=strlen(SUFFIX[s]);if(!n||n+k+1>sizeof(want))return -1;memcpy(want,stem,n);memcpy(want+n,SUFFIX[s],k+1);
  for(size_t i=0;i<count;++i){
   const char *p=files[i].path;const char *l;
   if(!p||pe_normalize_path(p,norm,sizeof(norm))||pe_classify_path(norm)!=PE_ROLE_GAME)continue;
   directory_of(norm,cand,sizeof(cand));l=strrchr(norm,'/');l=l?l+1:norm;
   if(ci_equal(cand,dir)&&ci_equal(l,want))return (long)i;
  }
 }
 return -1;
}
/* Unreal Engine: "<name>.exe" in the install root is a bootstrap that CreateProcess-es
 * "<Project>/Binaries/<Platform>/<Project>-<Platform>-Shipping.exe" (Demon of the Dark: a small error
 * window only). The shipping build is chosen, Win64 first, then the largest. -1 none. */
static long unreal_shipping(const PeInstallFile *files,size_t count,const char *chosen){
 char norm[PE_PATH_MAX];if(pe_normalize_path(chosen,norm,sizeof(norm))||depth(norm))return -1;
 long best=-1;int best_win64=0;uint64_t size=0;
 for(size_t i=0;i<count;++i){
  const char *p=files[i].path;char *c[4];
  if(!p||pe_normalize_path(p,norm,sizeof(norm))||depth(norm)!=3||pe_classify_path(norm)!=PE_ROLE_GAME)continue;
  c[0]=norm;for(int k=1;k<4;++k){c[k]=strchr(c[k-1],'/');*c[k]++=0;}
  size_t pl=strlen(c[0]),fl=strlen(c[3]),sl=sizeof("-shipping.exe")-1;
  if(!ci_equal(c[1],"binaries")||fl<=pl+sl||c[3][pl]!='-'||!ci_equal(c[3]+fl-sl,"-shipping.exe"))continue;
  {char head[PE_PATH_MAX];memcpy(head,c[3],pl);head[pl]=0;if(!ci_equal(head,c[0]))continue;}
  int w=ci_equal(c[2],"win64");
  if(best<0||w>best_win64||(w==best_win64&&files[i].size>size)){best=(long)i;best_win64=w;size=files[i].size;}
 }
 return best;
}
/* dir + '/' + name (dir "" = the install root); -1 too long. */
static int dir_join(char *out,size_t capacity,const char *dir,const char *name){
 size_t a=strlen(dir),b=strlen(name),s=a?1:0;if(a+s+b+1>capacity)return -1;
 memcpy(out,dir,a);if(s)out[a]='/';memcpy(out+a+s,name,b+1);return 0;
}
/* Known starters (night 2026-11-16, PEERS A24; prospero-win-profiles gtaiv, PC5 known_games): a program that only hands over
 * to a store's launcher, beside the game's own program in the same folder - GTA IV's PlayGTAIV.exe (the Rockstar Games
 * Launcher stub; the Steam option) and its older LaunchGTAIV.exe / LaunchEFLC.exe (Games for Windows Live). 1.4.8 (#13): Control
 * Ultimate Edition's Control.exe, which starts one of its two programs; the Direct3D 11 one plays; BeamNG.drive.exe (#8),
 * whose engine is one folder down. -1 none. */
static long known_starter(const PeInstallFile *files,size_t count,const char *chosen){
 static const char *const PAIRS[][2]={{"playgtaiv.exe","gtaiv.exe"},{"launchgtaiv.exe","gtaiv.exe"},{"launcheflc.exe","eflc.exe"},
  {"control.exe","control_dx11.exe"},{"beamng.drive.exe","bin64/beamng.drive.x64.exe"}};
 char norm[PE_PATH_MAX],dir[PE_PATH_MAX],want[PE_PATH_MAX];
 if(pe_normalize_path(chosen,norm,sizeof(norm)))return -1;
 const char *l=strrchr(norm,'/');l=l?l+1:norm;directory_of(norm,dir,sizeof(dir));
 for(size_t i=0;i<sizeof(PAIRS)/sizeof(PAIRS[0]);++i){
  if(!ci_equal(l,PAIRS[i][0]))continue;
  if(dir_join(want,sizeof(want),dir,PAIRS[i][1]))return -1;
  for(size_t k=0;k<count;++k){if(files[k].path&&!pe_normalize_path(files[k].path,norm,sizeof(norm))&&ci_equal(norm,want))return (long)k;}
 }
 return -1;
}
/* Prefix p (case-blind) of path; the rest after it, else NULL. */
static const char *ci_prefix(const char *path,const char *p){size_t n=strlen(p);for(size_t i=0;i<n;++i)if(fold(path[i])!=fold(p[i]))return NULL;return path+n;}
/* Unity bootstrap (night 2026-11-16, PEERS A22; Playden's UnityPlayerBeside, written anew): a program beside UnityPlayer.dll
 * without its own "<stem>_Data" folder is a bootstrap or launcher that starts the player as a child process (SUPERHOT.exe in
 * front of SH.exe), which prospero-win cannot do. The one other .exe of that folder whose "<stem>_Data" folder holds Unity's
 * data (globalgamemanagers, data.unity3d, mainData, Managed/ or il2cpp_data/) is chosen. -1 none: the chosen file is a player
 * itself, no UnityPlayer.dll beside it, no player or more than one. At most 16 programs of the folder are looked at. */
#define UNITY_CANDIDATES 16
static long unity_player(const PeInstallFile *files,size_t count,const char *chosen){
 char norm[PE_PATH_MAX],dir[PE_PATH_MAX],want[PE_PATH_MAX],stem[PE_PATH_MAX];
 if(pe_normalize_path(chosen,norm,sizeof(norm))||!ends_exe(norm))return -1;
 directory_of(norm,dir,sizeof(dir));
 if(dir_join(want,sizeof(want),dir,"UnityPlayer.dll")||find_file(files,count,want)<0)return -1;
 long cand[UNITY_CANDIDATES];char stems[UNITY_CANDIDATES][PE_PATH_MAX];unsigned nc=0;int players[UNITY_CANDIDATES]={0},self=0;
 {size_t n=strlen(norm)-4;memcpy(stem,norm,n);stem[n]=0;}
 for(size_t i=0;i<count&&nc<UNITY_CANDIDATES;++i){
  char c[PE_PATH_MAX],cd[PE_PATH_MAX];
  if(!files[i].path||pe_normalize_path(files[i].path,c,sizeof(c))||!ends_exe(c)||ci_equal(c,norm))continue;
  directory_of(c,cd,sizeof(cd));if(!ci_equal(cd,dir)||pe_classify_path(c)==PE_ROLE_TOOL)continue;
  size_t n=strlen(c)-4;memcpy(stems[nc],c,n);stems[nc][n]=0;cand[nc++]=(long)i;
 }
 for(size_t i=0;i<count;++i){
  char c[PE_PATH_MAX];if(!files[i].path||pe_normalize_path(files[i].path,c,sizeof(c)))continue;
  for(unsigned k=0;k<=nc;++k){
   const char *s=k<nc?stems[k]:stem,*rest=ci_prefix(c,s);
   if(!rest||!(rest=ci_prefix(rest,"_Data/")))continue;
   int unity=ci_equal(rest,"globalgamemanagers")||ci_equal(rest,"data.unity3d")||ci_equal(rest,"mainData")||ci_prefix(rest,"Managed/")||ci_prefix(rest,"il2cpp_data/");
   if(!unity)continue;
   if(k<nc)players[k]=1;else self=1;
  }
 }
 if(self)return -1;
 long found=-1;
 for(unsigned k=0;k<nc;++k)if(players[k]){if(found>=0)return -1;found=cand[k];}
 return found;
}
long pe_launch_instead(const PeInstallFile *files,size_t count,const char *chosen){
 if(!files||!chosen)return -1;
 long f=pe_release_sibling(files,count,chosen);if(f<0)f=known_starter(files,count,chosen);
 return f>=0?f:unity_player(files,count,chosen);
}
static void copy_arguments(char *out,size_t capacity,const char *in,size_t limit){
 size_t n=strnlen(in,limit),start=0;while(start<n&&(in[start]==' '||(unsigned char)in[start]<0x20||in[start]==0x7f))++start;
 size_t k=0;for(size_t i=start;i<n&&k+1<capacity;++i){unsigned char c=(unsigned char)in[i];out[k++]=c<0x20||c==0x7f?' ':(char)c;}
 while(k&&out[k-1]==' ')--k;out[k]=0;
}
int pe_select_launch(const SteamAppInstallInfo *info,const PeInstallFile *files,size_t count,int prefer_arch,PeLaunchChoice *out){
 if(out){memset(out,0,sizeof(*out));out->launch_index=-1;}
 if(!out||(!files&&count)||(prefer_arch!=0&&prefer_arch!=32&&prefer_arch!=64)){errno=EINVAL;return -1;}
 int best=-1,explicit_dir=0;long best_file=-1;int best_key[5]={0};
 uint32_t options=info?info->launch_count:0;if(options>STEAM_APPINFO_LAUNCH)options=STEAM_APPINFO_LAUNCH;
 for(uint32_t i=0;i<options;++i){
  const SteamLaunchOption *l=&info->launch[i];char exe[PE_PATH_MAX];
  if(strnlen(l->executable,sizeof(l->executable))>=sizeof(l->executable)||strnlen(l->beta_key,sizeof(l->beta_key))>=sizeof(l->beta_key))continue;
  if(l->beta_key[0]||(l->os_other&&!l->os_windows))continue;
  if(pe_normalize_path(l->executable,exe,sizeof(exe))||!ends_exe(exe))continue;
  long f=find_file(files,count,exe);if(f<0)continue;
  int role=pe_classify_path(files[f].path);
  /* If Steam lists both builds, keep the game's own option (including its arguments and working directory). */
  if(role==PE_ROLE_GAME&&pe_release_sibling(files,count,exe)>=0)role=PE_ROLE_LAUNCHER;
  int arch=prefer_arch?(l->arch==prefer_arch?0:l->arch==STEAM_ARCH_ANY?1:2):0;
  int key[5]={blocked_role(role),role_rank(role),!l->is_default,arch,(int)i};   /* a game option beats a default launcher */
  int better=best<0;for(int k=0;!better&&k<5;++k){if(key[k]!=best_key[k]){better=key[k]<best_key[k];break;}}
  if(better){best=(int)i;best_file=f;memcpy(best_key,key,sizeof(key));}
 }
 long behind=best>=0&&!best_key[0]&&best_key[1]==role_rank(PE_ROLE_LAUNCHER)?game_for_launcher(files,count,files[best_file].path):-1;
 if(behind<0&&best>=0&&!best_key[0]){long sibling=game_sibling(files,count,files[best_file].path);if(sibling>=0)behind=sibling;}
 if(behind<0&&best>=0&&!best_key[0])behind=unreal_shipping(files,count,files[best_file].path);
 if(behind<0&&best>=0&&!best_key[0])behind=pe_launch_instead(files,count,files[best_file].path);   /* starter / Unity bootstrap */
 if(behind>=0){best_file=behind;out->confidence=1;out->arch_hint=STEAM_ARCH_ANY;}   /* launcher/bootstrapper option: its game, no launcher arguments */
 else if(best>=0&&!best_key[0]){
  const SteamLaunchOption *l=&info->launch[best];
  out->launch_index=best;out->confidence=2;out->arch_hint=l->arch;
  char wd[PE_PATH_MAX];
  if(l->working_dir[0]){
   if(strnlen(l->working_dir,sizeof(l->working_dir))>=sizeof(l->working_dir)||pe_normalize_path(l->working_dir,wd,sizeof(wd)))out->working_dir_fallback=1;
   else if(!wd[0])explicit_dir=1; /* "." = install root */
   else if(find_directory(files,count,wd,out->working_dir,sizeof(out->working_dir))){out->working_dir_fallback=1;out->working_dir[0]=0;}
   else explicit_dir=1;
  }
  copy_arguments(out->arguments,sizeof(out->arguments),l->arguments,sizeof(l->arguments));
 }else{
  /* No usable launch option: installed executables by role, depth, size. */
  long chosen=-1;int chosen_rank=0;uint32_t chosen_depth=0;uint64_t chosen_size=0;
  for(size_t i=0;i<count;++i){
   const char *p=files[i].path;char norm[PE_PATH_MAX];
   if(!p||pe_normalize_path(p,norm,sizeof(norm))||!ends_exe(norm))continue;
   int role=pe_classify_path(norm);if(role==PE_ROLE_TOOL)continue;
   int rank=role_rank(role);uint32_t d=depth(norm);
   int better=chosen<0||rank<chosen_rank||(rank==chosen_rank&&(d<chosen_depth||(d==chosen_depth&&(files[i].size>chosen_size||
    (files[i].size==chosen_size&&strcmp(p,files[chosen].path)<0)))));
   if(better){chosen=(long)i;chosen_rank=rank;chosen_depth=d;chosen_size=files[i].size;}
  }
  if(chosen<0&&best<0){errno=ENOENT;return 1;}
  if(chosen<0||(best>=0&&chosen_rank>=2)){ /* only blocked candidates: report the launch option one */
   if(best<0){errno=ENOENT;return 1;}
   const SteamLaunchOption *l=&info->launch[best];out->launch_index=best;out->confidence=2;out->arch_hint=l->arch;
   copy_arguments(out->arguments,sizeof(out->arguments),l->arguments,sizeof(l->arguments));
  }else{long ue=unreal_shipping(files,count,files[chosen].path);if(ue<0)ue=pe_launch_instead(files,count,files[chosen].path);
   best_file=ue>=0?ue:chosen;out->confidence=1;out->arch_hint=STEAM_ARCH_ANY;}
 }
 const char *path=files[best_file].path;
 if(pe_normalize_path(path,out->executable,sizeof(out->executable))){memset(out,0,sizeof(*out));out->launch_index=-1;errno=EINVAL;return 1;}
 out->file_index=(uint32_t)best_file;out->role=(uint8_t)pe_classify_path(out->executable);
 if(!explicit_dir)directory_of(out->executable,out->working_dir,sizeof(out->working_dir));
 return 0;
}
