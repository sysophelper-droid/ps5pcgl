/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(launch): SteamStub DRM wrapper detection and removal | Wykrywanie i usuwanie opakowania DRM SteamStub
 * SteamStub handling. 1.0 and 3.x: own implementation from public format facts (see header).
 * 3.x header: located immediately before the stub start, dword XOR chain
 * (out[i] = raw[i] ^ raw[i-1], out[0] = raw[0]); signature at +4.
 * Removal model: the code section was AES-256-CBC encrypted; its first
 * ciphertext block is stored in the header ("stolen" bytes) and the rest is
 * in the section. The IV is stored AES-256-ECB encrypted with the same key.
 * The OEP field is where the stub hands over control: the program entry for
 * an entry-point start, the original first TLS callback for a TLS start
 * (slot 0 of the callback array is restored; the entry point stays).
 *
 * 2.1 and 2.0 (x86): C port of the 2.x logic of Playden (leolobato/playden-ps5,
 * GPL-3.0, commit 41a52fcab0c5436c3777b189ad5d381a639b1b1c, src/runtime/steam_stub.cpp,
 * functions FindHeader21/SteamXor/DecryptDrmp/TailFields21/Inspect21/Inspect20/Apply),
 * ported 2026-11-01 by decision of the project owner (docs/STEAMSTUB.md section 2.2).
 * Playden reproduces the behaviour of Steamless (atom0s); no Steamless code was read
 * for this port. Our safeguards stay: licence check, work on a copy, verification of
 * the copy, explicit size limits and REASON_* refusals for ambiguous inputs. */
#include "steamstub.h"
#include "diagnostics.h"
#include "i18n_code.h"
#include "memory_budget.h"
#include <errno.h>
#include <fcntl.h>
#include <mbedtls/aes.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define COPY_BLOCK (1u<<20)
#define SCAN_BLOCK 16384u
#define SCAN_LIMIT (16u<<20)
enum {STAGE_DETECT=1,STAGE_ABSENT=2,STAGE_LICENCE=3,STAGE_UNSUPPORTED=4,STAGE_COPY=5,STAGE_DECRYPTED=6,STAGE_VERIFIED=7,STAGE_PUBLISHED=8,STAGE_VERIFY_FAILED=9,STAGE_IO=10};

/* TLS callback array as RVAs (0 = value outside the image), zero-terminated in the file. */
typedef struct {uint32_t array_rva,count,callbacks[STEAMSTUB_TLS_MAX_CALLBACKS];uint8_t overflow;} TlsTable;
/* io: first errno of a failed read that was not an out-of-range EINVAL (detection fails with it). */
/* xor_chain: info.encrypted code is a dword XOR chain from xor_key (2.0), not AES; zero_checksum: 2.x clears the
 * PE checksum (as Playden/Steamless do) instead of recomputing it. */
typedef struct {SteamStubInfo info;TlsTable tls;uint64_t tls_slot_offset;unsigned char key[32],iv[16],stolen[16];int io;
 uint8_t xor_chain,zero_checksum;uint32_t xor_key;} Detail;
static void wipe(void *p,size_t n){volatile unsigned char *v=p;while(n--)*v++=0;}
static uint32_t le32(const unsigned char *p){return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;}
static uint64_t le64(const unsigned char *p){return (uint64_t)le32(p)|(uint64_t)le32(p+4)<<32;}
static void put32(unsigned char *p,uint32_t v){p[0]=(unsigned char)v;p[1]=(unsigned char)(v>>8);p[2]=(unsigned char)(v>>16);p[3]=(unsigned char)(v>>24);}

#ifdef STEAMSTUB_TEST
#include <stdatomic.h>
static int (*write_hook)(unsigned);
static _Atomic unsigned write_count;
void steamstub_test_set_write_hook(int (*hook)(unsigned)){write_hook=hook;write_count=0;}
#endif
/* pe_read_rva that records real IO errors; EINVAL (unmapped/out of range) just means "no match". */
static int read_rva(const PeReader *r,const PeImage *img,uint32_t rva,void *out,size_t size,int *io){
 if(!pe_read_rva(r,img,rva,out,size))return 0;
 if(errno!=EINVAL&&!*io)*io=errno?errno:EIO;
 return -1;
}
static int write_at(int fd,const void *data,size_t size,uint64_t offset){
#ifdef STEAMSTUB_TEST
 if(write_hook&&write_hook(write_count++)){errno=EIO;return -1;}
#endif
 const unsigned char *p=data;
 for(size_t done=0;done<size;){
  ssize_t n=pwrite(fd,p+done,size-done,(off_t)(offset+done));
  if(n<0&&errno==EINTR)continue;
  if(n<=0){if(!n)errno=EIO;return -1;}
  done+=(size_t)n;
 }
 return 0;
}

const char *steamstub_variant_name(int v){
 static const char *const names[]={"","1.0","2.0","2.1","3.0","3.1","?"};
 return v>=0&&v<=STEAMSTUB_UNKNOWN?names[v]:"?";
}
unsigned steamstub_reason_key(int reason){
 static const unsigned short keys[]={I18N_KEY_COUNT,I18N_MOD_STEAMSTUB_REASON_VARIANT,I18N_MOD_STEAMSTUB_REASON_TLS,I18N_MOD_STEAMSTUB_REASON_FLAGS,
  I18N_MOD_STEAMSTUB_REASON_UNKNOWN,I18N_MOD_STEAMSTUB_REASON_LAYOUT};
 return reason>=0&&reason<=STEAMSTUB_REASON_LAYOUT?keys[reason]:I18N_KEY_COUNT;
}
const char *steamstub_reason_text(int reason){unsigned k=steamstub_reason_key(reason);return k<I18N_KEY_COUNT?i18n_text(k):"";}
int steamstub_describe_code(const SteamStubInfo *s,I18nCode *out){
 if(!s||!out){errno=EINVAL;return -1;}
 if(s->variant==STEAMSTUB_NONE){i18n_code_set(out,I18N_MOD_STEAMSTUB_DESCRIBE_NONE);return 0;}
 if(s->variant==STEAMSTUB_UNKNOWN){i18n_code_set(out,I18N_MOD_STEAMSTUB_DESCRIBE_UNKNOWN);i18n_code_str(out,"arch",pe_arch_name(s->arch));return 0;}
 i18n_code_set(out,s->unwrap_supported?(s->via_tls?I18N_MOD_STEAMSTUB_DESCRIBE_SUPPORTED_TLS:I18N_MOD_STEAMSTUB_DESCRIBE_SUPPORTED):
  (s->via_tls?I18N_MOD_GAME_NOTE_STEAMSTUB_TLS:I18N_MOD_GAME_NOTE_STEAMSTUB));
 i18n_code_str(out,"variant",steamstub_variant_name(s->variant));i18n_code_str(out,"arch",pe_arch_name(s->arch));
 return 0;
}
int steamstub_describe(const SteamStubInfo *s,char *out,size_t capacity){
 if(!s||!out||!capacity){errno=EINVAL;return -1;}
 I18nCode c;if(steamstub_describe_code(s,&c))return -1;
 char line[256];int n=i18n_code_builtin(I18N_LANG_PL,&c,line,sizeof(line));
 if(n<0||(size_t)n>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 memcpy(out,line,(size_t)n+1);return 0;
}
int steamstub_licence_allows(const SteamStubLicence *l,uint32_t stub){
 if(!l||l->confirmed!=1||!l->appid||l->owned_count>STEAMSTUB_LICENCE_IDS)return 0;
 if(!stub||stub==l->appid)return 1;
 for(unsigned i=0;i<l->owned_count;++i)if(l->owned[i]&&l->owned[i]==stub)return 1;
 return 0;
}

static int is_code_outside(const PeImage *img,const PeSection *bind,uint32_t rva){
 const PeSection *s=pe_section_by_rva(img,rva);uint64_t at;
 return s&&s!=bind&&pe_section_is_code(s)&&!pe_rva_to_offset(img,rva,1,&at);
}
/* Value stored as VA or RVA -> RVA inside the image (VA reading first). */
/* The stub header stores the OEP as an RVA (Steamless writes it to AddressOfEntryPoint unchanged); a value that is only valid
 * as a VA is still read so. Both readings pointing at code (large x86 images): the RVA wins — Car Mechanic Simulator 2015
 * (SteamStub 3.1 x86, base 0x400000, OEP field 0x4A5E23) crashed at once when the VA reading (0xA5E23, inside a Unity
 * function) was used (decision D5 revised 2026-11-02, docs/STEAMSTUB.md). */
static int to_rva(const PeImage *img,const PeSection *bind,uint64_t value,uint32_t *rva,uint8_t *ambiguous){
 uint32_t va;int as_rva=value&&value<img->size_of_image,va_ok=!pe_va_to_rva(img,value,&va);
 if(as_rva&&is_code_outside(img,bind,(uint32_t)value)){
  if(va_ok&&(uint32_t)value!=va&&is_code_outside(img,bind,va))*ambiguous=1;
  *rva=(uint32_t)value;return 0;
 }
 if(va_ok){*rva=va;return 0;}
 if(as_rva){*rva=(uint32_t)value;return 0;}
 return -1;
}
static size_t pointer_size(const PeImage *img){return img->optional_magic==0x20b?8u:4u;}
/* Bounded walk of the TLS callback array. Parts that are unmapped or not backed
 * by file data end the table (as in pe_parse); real read errors go to *io. */
static void read_tls_table(const PeReader *r,const PeImage *img,TlsTable *t,int *io){
 memset(t,0,sizeof(*t));
 if(img->directory_count<=PE_DIR_TLS||!img->directories[PE_DIR_TLS].rva||!img->directories[PE_DIR_TLS].size)return;
 size_t ptr=pointer_size(img);unsigned char dir[40],p[8];uint32_t array;
 if(read_rva(r,img,img->directories[PE_DIR_TLS].rva,dir,ptr==8?40:24,io))return;
 uint64_t table=ptr==8?le64(dir+24):le32(dir+12);
 if(!table||pe_va_to_rva(img,table,&array))return;
 t->array_rva=array;
 for(uint32_t i=0;;++i){
  if(i>=STEAMSTUB_TLS_MAX_CALLBACKS){t->overflow=1;return;}
  uint64_t at=(uint64_t)array+(uint64_t)i*ptr;uint32_t callback;
  if(at>UINT32_MAX-ptr||read_rva(r,img,(uint32_t)at,p,ptr,io))return;
  uint64_t value=ptr==8?le64(p):le32(p);
  if(!value)return;
  t->callbacks[t->count++]=pe_va_to_rva(img,value,&callback)?0:callback;
 }
}
/* 1 when a TLS callback from index first on starts inside .bind (or the table could not be walked). */
static int tls_reaches_bind(const PeImage *img,const PeSection *bind,const TlsTable *t,uint32_t first){
 if(t->overflow)return 1;
 if(!bind)return 0;
 for(uint32_t i=first;i<t->count;++i)if(t->callbacks[i]&&pe_section_by_rva(img,t->callbacks[i])==bind)return 1;
 return 0;
}
static void check_v3(const PeImage *img,const PeSection *bind,Detail *d){
 SteamStubInfo *s=&d->info;
 if(s->flags&~STEAMSTUB_KNOWN_FLAGS){s->reason=STEAMSTUB_REASON_FLAGS;return;}
 if(!s->oep_rva||!is_code_outside(img,bind,s->oep_rva)){s->reason=STEAMSTUB_REASON_LAYOUT;return;}
 if(s->encrypted){
  const PeSection *code=NULL;
  for(uint32_t i=0;i<img->section_count;++i)if(img->sections[i].virtual_address==s->code_rva)code=&img->sections[i];
  /* Two size conventions, told apart by the header value alone: "bytes after the stolen block" (our model,
   * confirmed on PS5 with Kao the Kangaroo 3.1, size+16 <= SizeOfRawData) and "the whole section" (Playden
   * 41a52fca Inspect3/Apply: size == SizeOfRawData; the stolen block plus the first size-16 section bytes
   * decrypt to size bytes; Beyond: Two Souls 3.1 x64). The latter is stored as size-16, the same CBC path. */
  if(code&&code!=bind&&s->code_size&&s->code_size==code->raw_size&&s->code_size>=16&&!(s->code_size%16))s->code_size-=16u;
  if(!code||code==bind||!s->code_size||s->code_size%16||code->raw_size<16||s->code_size>code->raw_size-16u){s->reason=STEAMSTUB_REASON_LAYOUT;return;}
 }
 /* After removal nothing may still start the stub: other TLS callbacks into .bind are not handled. */
 if(tls_reaches_bind(img,bind,&d->tls,s->via_tls?1:0)){s->reason=STEAMSTUB_REASON_LAYOUT;return;}
 if(s->via_tls){
  /* The program entry must be ordinary code; the stub hands over to the original first callback,
   * which must differ from the entry point and from the remaining callbacks (otherwise the stub
   * may have prepended itself or kept the callback elsewhere - not determinable from the facts). */
  if(!img->entry_rva||!is_code_outside(img,bind,img->entry_rva)){s->reason=STEAMSTUB_REASON_LAYOUT;return;}
  if(s->oep_rva==img->entry_rva){s->reason=STEAMSTUB_REASON_TLS;return;}
  for(uint32_t i=1;i<d->tls.count;++i)if(d->tls.callbacks[i]==s->oep_rva){s->reason=STEAMSTUB_REASON_TLS;return;}
  uint64_t at;
  if(pe_rva_to_offset(img,d->tls.array_rva,(uint32_t)pointer_size(img),&at)){s->reason=STEAMSTUB_REASON_LAYOUT;return;}
  d->tls_slot_offset=at;s->tls_array_rva=d->tls.array_rva;
 }
 s->unwrap_supported=1;
}
static int try_v3(const PeReader *r,const PeImage *img,const PeSection *bind,Detail *d){
 static const struct {uint32_t size,signature;uint8_t variant;} KINDS[]={{0xF0,0xC0DEC0DFu,STEAMSTUB_V31},{0xD0,0xC0DEC0DEu,STEAMSTUB_V30},{0xB0,0xC0DEC0DEu,STEAMSTUB_V30}};
 SteamStubInfo *s=&d->info;
 for(size_t k=0;k<sizeof(KINDS)/sizeof(KINDS[0]);++k){
  unsigned char h[0xF0];uint32_t size=KINDS[k].size;
  if(s->stub_rva<size||read_rva(r,img,s->stub_rva-size,h,size,&d->io)){wipe(h,sizeof(h));continue;}
  uint32_t previous=0;
  for(uint32_t i=0;i<size;i+=4){uint32_t raw=le32(h+i);put32(h+i,raw^previous);previous=raw;}
  if(le32(h+4)!=KINDS[k].signature){wipe(h,sizeof(h));continue;}
  s->variant=KINDS[k].variant;s->header_rva=s->stub_rva-size;s->header_size=size;
  uint64_t oep,code;
  if(s->variant==STEAMSTUB_V31){
   oep=le64(h+0x20);s->app_id=le32(h+0x38);s->flags=le32(h+0x3C);code=le64(h+0x48);s->code_size=le64(h+0x50);
   memcpy(d->key,h+0x58,32);memcpy(d->iv,h+0x78,16);memcpy(d->stolen,h+0x88,16);
  }else{
   oep=le32(h+28);s->app_id=le32(h+48);s->flags=le32(h+52);code=le32(h+64);s->code_size=le32(h+68);
   memcpy(d->key,h+72,32);memcpy(d->iv,h+104,16);memcpy(d->stolen,h+120,16);
  }
  wipe(h,sizeof(h));
  s->encrypted=!(s->flags&STEAMSTUB_FLAG_NO_ENCRYPTION);
  uint32_t rva;
  if(!to_rva(img,bind,oep,&rva,&s->oep_ambiguous))s->oep_rva=rva;
  if(code<=UINT32_MAX)s->code_rva=(uint32_t)code;else s->code_rva=0;
  check_v3(img,bind,d);
  return 1;
 }
 return 0;
}
/* --- 2.x (x86 only), ported from Playden (see the top of the file) -------------------------------------------
 * Both start in .bind right after a 0xC0DEC0DE marker with push ebx/ecx/edx/esi/edi/ebp; mov ebp,esp;
 * sub esp,0x1000. 2.0 continues with "mov esi, <header VA>", 2.1 with "mov dword [m], imm32".
 * 2.1: the start function names an XOR-chained header, the header an XOR-chained payload, the payload an
 * XTEA-encrypted SteamDRMP.dll; the DLL's own code says where in the payload the OEP, code section, flags and
 * AES key/IV are. 2.0: the XOR-chained header holds the OEP and, with flag 0x4, the key of a dword XOR chain
 * over the code section (found through BaseOfCode). */
static const unsigned char V2_PROLOGUE[14]={0x53,0x51,0x52,0x56,0x57,0x55,0x8B,0xEC,0x81,0xEC,0x00,0x10,0x00,0x00};
#define V2_START_BYTES 4096u           /* bytes of the 2.1 start function walked */
#define V21_HEADER_MIN 72u             /* last field read: +68 (u32) */
#define V21_HEADER_MAX (64u<<10)
#define V21_PAYLOAD_MAX (256u<<10)
#define V21_DRMP_MIN 1024u
#define V21_DRMP_MAX (16u<<20)         /* SteamDRMP.dll decrypted in managed memory */
#define V21_KNOWN_FLAGS 0x36u          /* 0x02 0x04 0x10 0x20; 0x04 = code not encrypted */
#define V20_FLAG_XOR_CODE 0x4u
#define PATTERN_MAX 80u
/* SteamDRMP.dll: five "mov reg,[payload+x]; mov [y],reg" field loads (flags, app id, OEP, code VA, code size),
 * then "lea reg,[payload+key]" and "add eax,iv". The third form stores some fields with "mov [abs],eax" (A3). */
static const char *const DRMP_PATTERNS[3]={
 "8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? "
 "8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8D ?? ?? ?? ?? ?? 05",
 "8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? "
 "8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B",
 "8B ?? ?? ?? ?? ?? 89 ?? ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? A3 ?? ?? ?? ?? 8B ?? ?? ?? ?? ?? A3 ?? ?? ?? ?? "
 "8B ?? ?? ?? ?? ?? A3 ?? ?? ?? ?? 8B"};

/* Length of a ModRM operand with SIB and displacement; 0 when it runs past left. */
static size_t modrm_length(const unsigned char *p,size_t left){
 if(!left)return 0;unsigned mod=p[0]>>6,rm=p[0]&7;size_t n=1;
 if(mod!=3&&rm==4){if(left<2)return 0;++n;if(!mod&&(p[1]&7)==5)n+=4;}
 if(!mod&&rm==5)n+=4;if(mod==1)n+=1;if(mod==2)n+=4;
 return n<=left?n:0;
}
/* 2.1 start function: the first "mov dword [m],imm32" stores the header VA, the second its XOR key, and a
 * "mov reg,imm32" its size in dwords. Only the few instructions the stub uses are stepped over. */
static int v21_site(const unsigned char *c,size_t size,uint32_t *va,uint32_t *bytes,uint32_t *key){
 uint32_t a=0,n=0,k=0;
 for(size_t at=0;at<size;){
  const unsigned char *op=c+at;size_t left=size-at,length,m;
  if((op[0]>=0x50&&op[0]<=0x5F)||op[0]==0x90||op[0]==0xFC||op[0]==0xA5||op[0]==0xAB)length=1;
  else if(op[0]==0xF3&&left>=2&&(op[1]==0xA4||op[1]==0xA5||op[1]==0xAB))length=2;
  else if(op[0]>=0xB8&&op[0]<=0xBF&&left>=5){n=le32(op+1)*4u;length=5;}
  else if(op[0]==0xC7&&left>=2&&!((op[1]>>3)&7)){
   if(!(m=modrm_length(op+1,left-1))||left<1+m+4)return -1;
   uint32_t value=le32(op+1+m);
   if(op[1]>>6==3)n=value*4u;else if(!a)a=value;else k=value;
   length=1+m+4;
  }else if(op[0]==0x81||op[0]==0x83||op[0]==0xC1){if(!(m=modrm_length(op+1,left-1)))return -1;length=1+m+(op[0]==0x81?4:1);}
  else if(memchr("\x01\x03\x09\x0B\x21\x23\x29\x2B\x31\x33\x39\x3B\x85\x89\x8B\x8D",op[0],16)){if(!(m=modrm_length(op+1,left-1)))return -1;length=1+m;}
  else return -1;
  if(left<length)return -1;
  at+=length;
  if(a&&n&&k){*va=a;*bytes=n;*key=k;return 0;}
 }
 return -1;
}
/* Dword XOR chain: each dword XORed with the stored dword before it, the first one with key; returns the next key. */
static uint32_t xor_chain(unsigned char *p,size_t size,uint32_t key){
 for(size_t at=0;at+4<=size;at+=4){uint32_t stored=le32(p+at);put32(p+at,stored^key);key=stored;}
 return key;
}
/* SteamDRMP.dll: XTEA (32 rounds) per 8-byte block, XORed with the previous stored block (0x55555555 first). */
static void drmp_decrypt(unsigned char *p,size_t size,const uint32_t k[4]){
 uint32_t c1=0x55555555u,c2=0x55555555u;
 for(size_t at=0;at+8<=size;at+=8){
  uint32_t d1=le32(p+at),d2=le32(p+at+4),v1=d1,v2=d2,sum=0x9E3779B9u*32u;
  for(int round=0;round<32;++round){v2-=(((v1<<4)^(v1>>5))+v1)^(sum+k[(sum>>11)&3]);sum-=0x9E3779B9u;v1-=(((v2<<4)^(v2>>5))+v2)^(sum+k[sum&3]);}
  put32(p+at,v1^c1);put32(p+at+4,v2^c2);c1=d1;c2=d2;
 }
}
static unsigned hex_digit(char c){return c<='9'?(unsigned)(c-'0'):(unsigned)((c|0x20)-'a'+10);}
/* First offset of a "8B ?? 89 ..." pattern (?? = any byte); -1 when absent. */
static int find_pattern(const unsigned char *p,size_t size,const char *text,size_t *found){
 uint16_t pattern[PATTERN_MAX];size_t n=0;
 for(const char *t=text;t[0]&&t[1]&&n<PATTERN_MAX;t+=t[2]?3:2)pattern[n++]=t[0]=='?'?0x100:(uint16_t)(hex_digit(t[0])<<4|hex_digit(t[1]));
 for(size_t at=0;n&&at+n<=size;++at){size_t k=0;while(k<n&&(pattern[k]>0xff||p[at+k]==pattern[k]))++k;if(k==n){*found=at;return 0;}}
 return -1;
}
/* After the fifth field load: "lea reg,[payload+disp32]" = key offset, then "add eax,imm32" = IV offset. Some
 * builds push registers and load a global in between; those are stepped over, anything else ends the walk. */
static int v21_tail(const unsigned char *t,size_t size,int32_t *key_at,int32_t *iv_at){
 int key=0,iv=0;
 for(size_t at=0;at+6<=size&&!(key&&iv);){
  unsigned char op=t[at];
  if(op>=0x50&&op<=0x5F){at+=1;continue;}
  if(op==0x31||op==0x33||op==0x8A){at+=2;continue;}
  if(op==0xA3||op==0xA1){at+=5;continue;}
  if(op==0x05){if(key&&!iv){*iv_at=(int32_t)le32(t+at+1);iv=1;}at+=5;continue;}
  if(op==0x89||op==0x8B||op==0x8D){
   unsigned char m=t[at+1];int disp32=(m&0xC0)==0x80,absolute=(m&0xC7)==0x05;
   if(op==0x8D&&!key&&disp32){*key_at=(int32_t)le32(t+at+2);key=1;}
   at+=disp32||absolute?6:(m&0xC0)==0x40?3:2;continue;
  }
  break;
 }
 return key&&iv;
}
/* Managed buffer with the bytes at a VA inside the image (size bounded by the caller). NULL: not mapped or not
 * backed by file data (no match), or d->io set (read error / out of memory). */
static unsigned char *read_va(const PeReader *r,const PeImage *img,uint32_t va,uint32_t size,Detail *d){
 uint32_t rva;uint64_t at;
 if(!size||pe_va_to_rva(img,va,&rva)||pe_rva_to_offset(img,rva,size,&at))return NULL;
 unsigned char *p=memory_alloc(size);if(!p){d->io=ENOMEM;return NULL;}
 if(pe_reader_read(r,at,p,size)){if(!d->io)d->io=errno?errno:EIO;memory_free(p);return NULL;}
 return p;
}
static void release(unsigned char *p,size_t size){if(p){wipe(p,size);memory_free(p);}}
static int in_payload(int64_t at,uint64_t size,uint32_t payload){return at>=0&&(uint64_t)at+size<=payload;}
static void v21(const PeReader *r,const PeImage *img,const PeSection *bind,Detail *d){
 SteamStubInfo *s=&d->info;unsigned char start[V2_START_BYTES],*header=NULL,*payload=NULL,*drmp=NULL;
 uint32_t into=s->stub_rva-bind->virtual_address,site_va,header_size=0,payload_size=0,drmp_size=0,key,rva;
 s->reason=STEAMSTUB_REASON_LAYOUT;
 size_t n=bind->raw_size>into?bind->raw_size-into:0;if(n>sizeof(start))n=sizeof(start);
 if(!n||read_rva(r,img,s->stub_rva,start,n,&d->io)||v21_site(start,n,&site_va,&header_size,&key))return;
 if(header_size<V21_HEADER_MIN||header_size>V21_HEADER_MAX||!(header=read_va(r,img,site_va,header_size,d)))return;
 key=xor_chain(header,header_size,key);
 /* A 0xD0-dword header lacks one import (LoadLibraryW): the later fields sit one dword earlier. */
 size_t shift=header_size/4==0xD0?4:0;
#define FIELD(at) le32(header+(at)-shift)
 s->header_rva=site_va-(uint32_t)img->image_base;s->header_size=header_size;s->app_id=FIELD(44);
 uint32_t payload_va=FIELD(36),drmp_va_at=FIELD(60),drmp_size_at=FIELD(64),xtea_at=FIELD(68);payload_size=FIELD(40);
#undef FIELD
 if(payload_size>V21_PAYLOAD_MAX||!(payload=read_va(r,img,payload_va,payload_size,d)))goto done;
 key=xor_chain(payload,payload_size,key);
 if(!in_payload(drmp_va_at,4,payload_size)||!in_payload(drmp_size_at,4,payload_size)||!in_payload(xtea_at,16,payload_size))goto done;
 uint32_t drmp_va=le32(payload+drmp_va_at),keys[4];drmp_size=le32(payload+drmp_size_at);
 if(drmp_size<V21_DRMP_MIN||drmp_size>V21_DRMP_MAX||drmp_size%8||!(drmp=read_va(r,img,drmp_va,drmp_size,d))){drmp_size=0;goto done;}
 for(int i=0;i<4;++i)keys[i]=le32(payload+xtea_at+4*i);
 drmp_decrypt(drmp,drmp_size,keys);wipe(keys,sizeof(keys));
 size_t found=0;int form=0;
 while(form<3&&find_pattern(drmp,drmp_size,DRMP_PATTERNS[form],&found))++form;
 int a3=form==2;   /* the A3 form stores some fields with shorter instructions: operands move */
 if(form==3||found+1024>drmp_size){s->reason=STEAMSTUB_REASON_VARIANT;goto done;}
 const unsigned char *block=drmp+found;
 int32_t flags_at=(int32_t)le32(block+2),entry_at=(int32_t)le32(block+(a3?25:26)),code_at=(int32_t)le32(block+(a3?36:38)),
  size_at=(int32_t)le32(block+(a3?47:50)),key_at=(int32_t)le32(block+(a3?61:62)),iv_at=(int32_t)le32(block+(a3?72:67));
 if(!a3&&!v21_tail(block+54,64,&key_at,&iv_at)){s->reason=STEAMSTUB_REASON_VARIANT;goto done;}
 if(!in_payload(flags_at,4,payload_size)||!in_payload(entry_at,4,payload_size))goto done;
 s->flags=le32(payload+flags_at);
 if(s->flags&~V21_KNOWN_FLAGS){s->reason=STEAMSTUB_REASON_FLAGS;goto done;}
 s->encrypted=!(s->flags&STEAMSTUB_FLAG_NO_ENCRYPTION);
 /* Without encryption only the OEP matters (the code fields may not even be read by SteamDRMP.dll). */
 if(s->encrypted&&(!in_payload(code_at,4,payload_size)||!in_payload(size_at,4,payload_size)||!in_payload(key_at,32,payload_size)||
  !in_payload(iv_at,32,payload_size)))goto done;
 if(pe_va_to_rva(img,le32(payload+entry_at),&rva)||!is_code_outside(img,bind,rva))goto done;
 s->oep_rva=rva;
 if(s->encrypted){
  /* AES-256-CBC over the first code_size bytes of the code section; the first cipher block is kept in the
   * payload after the (ECB-encrypted) IV. Stricter than Playden: the code VA must be the section start. */
  uint32_t code_size=le32(payload+size_at);const PeSection *code;
  if(pe_va_to_rva(img,le32(payload+code_at),&rva)||!(code=pe_section_by_rva(img,rva))||code==bind||rva!=code->virtual_address||
   code_size<16||code_size%16||code_size>code->raw_size)goto done;
  s->code_rva=rva;s->code_size=code_size-16u;
  memcpy(d->key,payload+key_at,32);memcpy(d->iv,payload+iv_at,16);memcpy(d->stolen,payload+iv_at+16,16);
 }
 if(tls_reaches_bind(img,bind,&d->tls,0))goto done;
 d->zero_checksum=1;s->unwrap_supported=1;s->reason=STEAMSTUB_REASON_NONE;
done:
 release(header,header_size);release(payload,payload_size);release(drmp,drmp_size);wipe(start,sizeof(start));
}
static void v20(const PeReader *r,const PeImage *img,const PeSection *bind,Detail *d){
 SteamStubInfo *s=&d->info;unsigned char start[64],h[952],boc[4];uint32_t into=s->stub_rva-bind->virtual_address,header,rva;
 s->reason=STEAMSTUB_REASON_LAYOUT;
 size_t n=bind->raw_size>into?bind->raw_size-into:0;if(n>sizeof(start))n=sizeof(start);
 if(n<24||read_rva(r,img,s->stub_rva,start,n,&d->io))return;
 /* mov esi,<header VA> right after the prologue; the next "mov reg,imm32" is the size in dwords. */
 uint32_t dwords=0;for(size_t at=19;at+5<=n&&!dwords;++at)if(start[at]>=0xB8&&start[at]<=0xBF)dwords=le32(start+at+1);
 uint32_t bytes=dwords*4u;
 if((bytes!=856&&bytes!=884&&bytes!=952)||pe_va_to_rva(img,le32(start+15),&header)||read_rva(r,img,header,h,bytes,&d->io))return;
 uint32_t previous=0;for(uint32_t i=0;i<bytes;i+=4){uint32_t raw=le32(h+i);put32(h+i,raw^previous);previous=raw;}
 size_t shift=bytes==856?0:4;   /* the 856-byte header has one import fewer before the flags */
 s->header_rva=header;s->header_size=bytes;s->flags=le32(h+20+shift);s->app_id=le32(h+56+shift);
 uint32_t entry=le32(h+40+shift),size=le32(h+48+shift)&~3u,key=le32(h+52+shift);wipe(h,sizeof(h));
 if(pe_va_to_rva(img,entry,&rva)||!is_code_outside(img,bind,rva))return;
 s->oep_rva=rva;
 if(s->flags&V20_FLAG_XOR_CODE){
  /* Code section XOR-chained from its start (size bytes, dwords); the section is the one holding BaseOfCode. */
  if(pe_reader_read(r,(uint64_t)img->optional_offset+20,boc,4)){if(!d->io)d->io=errno?errno:EIO;return;}
  const PeSection *code=pe_section_by_rva(img,le32(boc));
  if(!code||code==bind||!size||size>code->raw_size)return;
  s->encrypted=1;d->xor_chain=1;d->xor_key=key;s->code_rva=code->virtual_address;s->code_size=size;
 }
 if(tls_reaches_bind(img,bind,&d->tls,0))return;
 d->zero_checksum=1;s->unwrap_supported=1;s->reason=STEAMSTUB_REASON_NONE;
}
static int try_v2(const PeReader *r,const PeImage *img,const PeSection *bind,Detail *d){
 SteamStubInfo *s=&d->info;unsigned char head[4+14+1];
 if(s->stub_rva<4||read_rva(r,img,s->stub_rva-4,head,sizeof(head),&d->io))return 0;
 if(le32(head)!=0xC0DEC0DEu||memcmp(head+4,V2_PROLOGUE,sizeof(V2_PROLOGUE)))return 0;
 if(head[18]==0xC7){s->variant=STEAMSTUB_V21;v21(r,img,bind,d);}
 else if(head[18]==0xBE){s->variant=STEAMSTUB_V20;v20(r,img,bind,d);}
 else return 0;
 return 1;
}
/* First match of pattern (0x100 in mask = wildcard) inside a section's raw data. */
static int scan(const PeReader *r,const PeSection *sec,const uint16_t *pattern,size_t length,uint64_t *found,Detail *d){
 unsigned char block[SCAN_BLOCK+32];uint64_t size=sec->raw_size<SCAN_LIMIT?sec->raw_size:SCAN_LIMIT;
 for(uint64_t at=0;at+length<=size;at+=SCAN_BLOCK){
  size_t n=(size_t)(size-at<sizeof(block)?size-at:sizeof(block));
  if(pe_reader_read(r,(uint64_t)sec->raw_offset+at,block,n)){if(!d->io)d->io=errno?errno:EIO;return -1;}
  for(size_t i=0;i+length<=n&&i<SCAN_BLOCK;++i){
   size_t k=0;while(k<length&&(pattern[k]>0xff||block[i+k]==pattern[k]))++k;
   if(k==length){*found=at+i;return 0;}
  }
 }
 return -1;
}
static int try_v1(const PeReader *r,const PeImage *img,const PeSection *bind,Detail *d){
 static const uint16_t START[]={0x60,0x81,0xEC,0x00,0x10,0x00,0x00,0xBE,0x100,0x100,0x100,0x100,0xB9,0x100,0x00,0x00,0x00};
 static const uint16_t JUMP[]={0x61,0xB8,0x100,0x100,0x100,0x100,0xFF,0xE0};
 SteamStubInfo *s=&d->info;uint64_t at;unsigned char bytes[17];
 if(scan(r,bind,START,sizeof(START)/sizeof(START[0]),&at,d))return 0;
 if(pe_reader_read(r,bind->raw_offset+at,bytes,sizeof(bytes))){if(!d->io)d->io=errno?errno:EIO;return 0;}
 if(bytes[13]!=0x6A&&bytes[13]!=0x6B)return 0;
 s->variant=STEAMSTUB_V10;
 uint32_t header;if(!pe_va_to_rva(img,le32(bytes+8),&header)){s->header_rva=header;s->header_size=bytes[13]*4u;}
 if(!scan(r,bind,JUMP,sizeof(JUMP)/sizeof(JUMP[0]),&at,d)){
  if(pe_reader_read(r,bind->raw_offset+at,bytes,8)){if(!d->io)d->io=errno?errno:EIO;return 1;}
  uint32_t rva;if(!pe_va_to_rva(img,le32(bytes+2),&rva))s->oep_rva=rva;
 }
 if(!s->oep_rva||!is_code_outside(img,bind,s->oep_rva)||tls_reaches_bind(img,bind,&d->tls,0))s->reason=STEAMSTUB_REASON_LAYOUT;
 else s->unwrap_supported=1;
 return 1;
}
static int detect(const PeReader *r,const PeImage *img,Detail *d){
 memset(d,0,sizeof(*d));
 if(!r||!img){errno=EINVAL;return -1;}
 SteamStubInfo *s=&d->info;s->arch=img->arch;
 const PeSection *bind=pe_section_by_name(img,".bind");if(!bind)return 0;
 s->has_bind=1;
 read_tls_table(r,img,&d->tls,&d->io);
 int found=0;
 if(!d->io){
  uint32_t first=d->tls.count?d->tls.callbacks[0]:0;
  if(img->entry_rva&&pe_section_by_rva(img,img->entry_rva)==bind)s->stub_rva=img->entry_rva;
  else if(first&&pe_section_by_rva(img,first)==bind){s->stub_rva=first;s->via_tls=1;}
  else return 0;
  found=try_v3(r,img,bind,d);
  if(!found&&!d->io&&!s->via_tls&&img->arch==32)found=try_v2(r,img,bind,d)||(!d->io&&try_v1(r,img,bind,d));
  if(!found){s->variant=STEAMSTUB_UNKNOWN;s->reason=STEAMSTUB_REASON_UNKNOWN;}
 }
 /* A read error must not turn into "no stub"/"unknown": report it instead. */
 if(d->io){int error=d->io;memset(d,0,sizeof(*d));errno=error;return -1;}
 return 0;
}
int steamstub_detect(const PeReader *r,const PeImage *img,SteamStubInfo *out){
 if(!out){errno=EINVAL;return -1;}
 Detail d;int rc=detect(r,img,&d);*out=d.info;wipe(&d,sizeof(d));return rc;
}

/* Shannon entropy in bits/byte x1000 with integer fixed-point log2. */
static uint64_t log2_q16(uint64_t x){
 if(!x)return 0;int msb=63-__builtin_clzll(x);uint64_t result=(uint64_t)msb<<16;
 uint64_t m=msb>=31?x>>(msb-31):x<<(31-msb);
 for(int bit=15;bit>=0;--bit){m=(m*m)>>31;if(m>=(1ull<<32)){m>>=1;result|=1ull<<bit;}}
 return result;
}
static uint32_t entropy_milli(const uint64_t counts[256],uint64_t total){
 if(!total)return 0;uint64_t weighted=0;
 for(int i=0;i<256;++i)if(counts[i])weighted+=counts[i]*log2_q16(counts[i]);
 uint64_t h=log2_q16(total)-weighted/total;return (uint32_t)((h*1000u)>>16);
}
static void count_bytes(uint64_t counts[256],const unsigned char *p,size_t n){for(size_t i=0;i<n;++i)++counts[p[i]];}

static int same_file(const struct stat *a,const char *path){
 struct stat b;return !lstat(path,&b)&&a->st_dev==b.st_dev&&a->st_ino==b.st_ino;
}
static int sync_parent(const char *path){
 char dir[1100];const char *slash=strrchr(path,'/');size_t n=slash?(size_t)(slash-path):1;
 if(slash==path)n=1;if(n>=sizeof(dir)){errno=ENAMETOOLONG;return -1;}
 memcpy(dir,slash?path:".",n);dir[n]=0;
 int fd=open(dir,O_RDONLY|O_DIRECTORY);if(fd<0)return -1;
 int rc=fsync(fd);if(rc&&(errno==EINVAL||errno==ENOTSUP))rc=0;
 int error=errno;close(fd);errno=error;return rc;
}
static void emit(int stage,int error){diag_emit(DIAG_STEAMSTUB_STAGE,stage,error);}

/* Re-reads the written copy: valid PE, same layout, entry/TLS hand-over as expected and no
 * remaining start inside .bind. 0 ok, a verify_failure code (1, 2, 5), or -1+errno on IO. */
static int verify_copy(int fd,uint64_t size,const PeImage *img,const Detail *d,SteamStubResult *out){
 PeReader copy={fd,NULL,size};PeImage check;TlsTable tls;int io=0;
 if(pe_parse(&copy,&check)){if(errno!=EINVAL)return -1;return 1;}
 if(check.arch!=img->arch||check.section_count!=img->section_count||check.image_base!=img->image_base)return 1;
 const PeSection *bind=pe_section_by_name(&check,".bind"),*s=pe_section_by_rva(&check,check.entry_rva);
 uint32_t entry=d->info.via_tls?img->entry_rva:d->info.oep_rva;
 if(check.entry_rva!=entry||!check.entry_mapped||!pe_section_is_code(s)||s==bind)return 2;
 read_tls_table(&copy,&check,&tls,&io);
 if(io){errno=io;return -1;}
 if(tls_reaches_bind(&check,bind,&tls,0))return 5;
 if(d->info.via_tls){
  if(!tls.count||tls.callbacks[0]!=d->info.oep_rva||check.tls_callback_rva!=d->info.oep_rva||!is_code_outside(&check,bind,tls.callbacks[0]))return 5;
  out->tls_callback_rva=tls.callbacks[0];
 }
 out->entry_rva=check.entry_rva;
 return 0;
}

/* One unwrap at a time per process: every run for a destination uses the same "<destination>.tmp"
 * (so a run interrupted by a crash is cleaned up by the next one). Without this lock a second run
 * would unlink the first run's temporary file and the first run's rename would publish the second
 * run's partly written, unverified copy. */
static pthread_mutex_t unwrap_lock=PTHREAD_MUTEX_INITIALIZER;
static int unwrap_locked(const char *source,const char *destination,const SteamStubLicence *licence,SteamStubResult *out){
 char temporary[1100];
 if(snprintf(temporary,sizeof(temporary),"%s.tmp",destination)>=(int)sizeof(temporary)){errno=ENAMETOOLONG;return -1;}
 PeReader r;PeImage img;Detail d;memset(&d,0,sizeof(d));
 int rc=-1,fd=-1,created=0;unsigned char *buffer=NULL;mbedtls_aes_context aes;mbedtls_aes_init(&aes);
 uint64_t counts[256];memset(counts,0,sizeof(counts));
 if(pe_reader_file(&r,source)){emit(STAGE_IO,errno);mbedtls_aes_free(&aes);return -1;}
 if(pe_parse(&r,&img)||detect(&r,&img,&d))goto io;
 out->info=d.info;emit(STAGE_DETECT,d.info.variant);
 if(d.info.variant==STEAMSTUB_NONE){emit(STAGE_ABSENT,0);rc=STEAMSTUB_NOT_PRESENT;goto done;}
 if(!steamstub_licence_allows(licence,d.info.app_id)){emit(STAGE_LICENCE,0);rc=STEAMSTUB_LICENCE_REFUSED;goto done;}
 if(!d.info.unwrap_supported){emit(STAGE_UNSUPPORTED,d.info.reason);rc=STEAMSTUB_UNSUPPORTED;goto done;}
 {
  struct stat src;if(fstat(r.fd,&src))goto io;
  if(same_file(&src,destination)||same_file(&src,temporary)){errno=EINVAL;goto io;}
 }
 if(unlink(temporary)&&errno!=ENOENT)goto io;      /* stale file from an interrupted run */
 fd=open(temporary,O_RDWR|O_CREAT|O_EXCL|O_NOFOLLOW,0644);if(fd<0)goto io;created=1;
 emit(STAGE_COPY,0);
 buffer=memory_alloc(COPY_BLOCK);if(!buffer)goto io;
 for(uint64_t at=0;at<r.size;){
  size_t n=r.size-at<COPY_BLOCK?(size_t)(r.size-at):COPY_BLOCK;
  if(pe_reader_read(&r,at,buffer,n)||write_at(fd,buffer,n,at))goto io;
  at+=n;
 }
 uint64_t measured=0;
 if(d.info.encrypted&&d.xor_chain){
  /* 2.0: dword XOR chain over the first code_size bytes of the code section, decoded in place in the copy. */
  const PeSection *code=NULL;
  for(uint32_t i=0;i<img.section_count;++i)if(img.sections[i].virtual_address==d.info.code_rva)code=&img.sections[i];
  if(!code||d.info.code_size>code->raw_size){out->verify_failure=4;goto verify_failed;}
  uint32_t key=d.xor_key;
  for(uint64_t at=0;at<d.info.code_size;){
   size_t n=d.info.code_size-at<COPY_BLOCK?(size_t)(d.info.code_size-at):COPY_BLOCK;
   if(pe_reader_read(&r,(uint64_t)code->raw_offset+at,buffer,n))goto io;
   key=xor_chain(buffer,n,key);
   if(write_at(fd,buffer,n,(uint64_t)code->raw_offset+at))goto io;
   count_bytes(counts,buffer,n);measured+=n;at+=n;
  }
  wipe(&key,sizeof(key));
 }else if(d.info.encrypted){
  const PeSection *code=NULL;
  for(uint32_t i=0;i<img.section_count;++i)if(img.sections[i].virtual_address==d.info.code_rva)code=&img.sections[i];
  if(!code){out->verify_failure=4;goto verify_failed;}
  unsigned char iv[16];
  if(mbedtls_aes_setkey_dec(&aes,d.key,256)||mbedtls_aes_crypt_ecb(&aes,MBEDTLS_AES_DECRYPT,d.iv,iv)){wipe(iv,sizeof(iv));errno=EIO;goto io;}
  uint64_t source_at=code->raw_offset,remaining=d.info.code_size,written=0;
  memcpy(buffer,d.stolen,16);size_t prefix=16;
  while(prefix||remaining){
   size_t n=remaining<COPY_BLOCK-prefix?(size_t)remaining:COPY_BLOCK-prefix;
   if(pe_reader_read(&r,source_at,buffer+prefix,n)){wipe(iv,sizeof(iv));goto io;}
   size_t length=prefix+n;
   if(mbedtls_aes_crypt_cbc(&aes,MBEDTLS_AES_DECRYPT,length,iv,buffer,buffer)){wipe(iv,sizeof(iv));errno=EIO;goto io;}
   if(write_at(fd,buffer,length,(uint64_t)code->raw_offset+written)){wipe(iv,sizeof(iv));goto io;}
   count_bytes(counts,buffer,length);measured+=length;written+=length;source_at+=n;remaining-=n;prefix=0;
  }
  wipe(iv,sizeof(iv));
 }else{
  const PeSection *code=pe_section_by_rva(&img,d.info.oep_rva);
  if(!code){out->verify_failure=4;goto verify_failed;}
  for(uint64_t at=0;at<code->raw_size;){
   size_t n=code->raw_size-at<COPY_BLOCK?(size_t)(code->raw_size-at):COPY_BLOCK;
   if(pe_reader_read(&r,(uint64_t)code->raw_offset+at,buffer,n))goto io;
   count_bytes(counts,buffer,n);measured+=n;at+=n;
  }
 }
 out->entropy_milli=entropy_milli(counts,measured);emit(STAGE_DECRYPTED,(int)out->entropy_milli);
 if(measured>=4096&&out->entropy_milli>STEAMSTUB_MAX_CODE_ENTROPY){out->verify_failure=3;goto verify_failed;}
 {
  unsigned char field[8];
  if(d.info.via_tls){
   /* TLS start: slot 0 of the callback array gets the original callback back (as a VA, so an
    * existing base relocation for the slot stays valid); the entry point is left alone. */
   uint64_t va=img.image_base+d.info.oep_rva;size_t ptr=pointer_size(&img);
   if(ptr==4&&va>UINT32_MAX){out->verify_failure=4;goto verify_failed;}
   put32(field,(uint32_t)va);put32(field+4,(uint32_t)(va>>32));
   if(write_at(fd,field,ptr,d.tls_slot_offset))goto io;
  }else{
   put32(field,d.info.oep_rva);
   if(write_at(fd,field,4,(uint64_t)img.optional_offset+16))goto io;
  }
  /* 2.x: checksum cleared (as Playden/Steamless do); 3.x and 1.0: recomputed. */
  PeReader copy={fd,NULL,r.size};uint32_t sum=0;
  if(!d.zero_checksum&&pe_compute_checksum(&copy,img.checksum_offset,&sum))goto io;
  put32(field,sum);if(write_at(fd,field,4,img.checksum_offset)||fsync(fd))goto io;
  int verified=verify_copy(fd,r.size,&img,&d,out);
  if(verified<0)goto io;
  if(verified){out->verify_failure=(uint8_t)verified;goto verify_failed;}
 }
 emit(STAGE_VERIFIED,0);
 {
  /* Publish only the file this run wrote and verified: if "<destination>.tmp" was replaced meanwhile
   * (another process), it is not ours to publish or to delete. */
  struct stat mine;if(fstat(fd,&mine))goto io;
  if(close(fd)){fd=-1;goto io;}
  fd=-1;
  if(!same_file(&mine,temporary)){created=0;errno=EBUSY;goto io;}
 }
 if(rename(temporary,destination))goto io;
 created=0;
 if(sync_parent(destination))goto io;
 emit(STAGE_PUBLISHED,d.info.variant);rc=STEAMSTUB_UNWRAPPED;goto done;
verify_failed:
 emit(STAGE_VERIFY_FAILED,out->verify_failure);rc=STEAMSTUB_VERIFY_FAILED;goto done;
io:
 {int error=errno?errno:EIO;emit(STAGE_IO,error);errno=error;}rc=-1;
done:
 {
  int error=errno;
  if(fd>=0)close(fd);
  if(created)unlink(temporary);
  if(buffer){wipe(buffer,COPY_BLOCK);memory_free(buffer);}
  mbedtls_aes_free(&aes);wipe(&d,sizeof(d));wipe(counts,sizeof(counts));pe_reader_close(&r);
  errno=error;
 }
 return rc;
}

int steamstub_unwrap_file(const char *source,const char *destination,const SteamStubLicence *licence,SteamStubResult *out){
 SteamStubResult local;if(!out)out=&local;memset(out,0,sizeof(*out));
 if(!source||!destination||!source[0]||!destination[0]){errno=EINVAL;return -1;}
 int locked=pthread_mutex_lock(&unwrap_lock);if(locked){errno=locked;return -1;}
 int rc=unwrap_locked(source,destination,licence,out),error=errno;
 pthread_mutex_unlock(&unwrap_lock);errno=error;return rc;
}

int steamstub_unwrapped_path(const char *source,char *out,size_t capacity){
 if(!source||!out||!capacity||!source[0]){errno=EINVAL;return -1;}
 size_t n=strlen(source);
 if(n>4&&source[n-4]=='.'&&(source[n-3]|0x20)=='e'&&(source[n-2]|0x20)=='x'&&(source[n-1]|0x20)=='e')n-=4;
 const char *slash=strrchr(source,'/');if(slash&&(size_t)(slash-source)+1>=n){errno=EINVAL;return -1;}
 int written=snprintf(out,capacity,"%.*s.ps5steam.exe",(int)n,source);
 if(written<0||(size_t)written>=capacity){out[0]=0;errno=ENAMETOOLONG;return -1;}
 return 0;
}
