/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Includes the production cover_cache.c (its static parse_index) and compares it with two references on generated and
 * mutated index files: the pairwise scan of earlier builds (523 776 comparisons at 1024 slots) and the open-addressing
 * hash set of 1.4.3; every 8th file also goes through load_index (a private store in <directory>): on any rejection the
 * whole Index is cleared and carries the public key. id_sort is checked against a reference on adversarial inputs.
 * savefail: a save that runs out of memory at any allocation leaves the old image and index readable.
 * Usage: diff <seed> <iterations> <directory> | sort <seed> | bench <repetitions> | savefail <directory>. */
/* Allocation failure injection into cover_cache.c only (savefail mode): the Nth allocation after arming fails. */
#define memory_alloc(size) inject_alloc(size)
#define memory_calloc(count,size) inject_calloc(count,size)
#include "../src/cover_cache.c"
#undef memory_alloc
#undef memory_calloc
void *memory_alloc(size_t size);void *memory_calloc(size_t count,size_t size);
static unsigned inject_countdown,inject_fired;   /* countdown 0 = off */
static int inject_fail(void){if(!inject_countdown)return 0;if(--inject_countdown)return 0;++inject_fired;return 1;}
void *inject_alloc(size_t size){return inject_fail()?NULL:memory_alloc(size);}
void *inject_calloc(size_t count,size_t size){return inject_fail()?NULL:memory_calloc(count,size);}
#include <assert.h>
#include <inttypes.h>
#include <stdlib.h>

typedef int (*Parse)(const Layout *,const unsigned char *,size_t,Index *);
/* Shared header and entry checks of every variant, then the variant's duplicate check (0 none, -2 duplicate). */
static int parse_common(const Layout *l,const unsigned char *bytes,size_t size,Index *index,unsigned *slots_out){
 unsigned slots=size>=INDEX_HEADER?(unsigned)get(bytes+12,4):0;
 if(size<INDEX_HEADER||memcmp(bytes,l->index_magic,8)||get(bytes+8,4)!=1||(slots!=l->slots&&(!l->legacy||slots!=l->legacy))||
    size!=INDEX_HEADER+(size_t)slots*ENTRY_SIZE)return -2;
 unsigned char hash[32];mbedtls_sha256(bytes+INDEX_HEADER,size-INDEX_HEADER,hash,0);
 if(memcmp(hash,bytes+56,32)||get(bytes+88,8))return -2;
 memcpy(index->key,bytes+16,32);index->clock=get(bytes+48,8);if(index->clock==UINT64_MAX)return -2;
 *slots_out=slots;return 0;
}
static int entry_invalid(const Index *index,const Entry *e){return (e->appid&&(!e->used||e->used>index->clock||!e->stored||e->stored>253402300799ULL))||(!e->appid&&(e->used||e->stored));}
static void entry_read(const unsigned char *bytes,unsigned i,Entry *e){const unsigned char *p=bytes+INDEX_HEADER+i*ENTRY_SIZE;e->appid=(uint32_t)get(p,4);e->used=get(p+4,8);e->stored=get(p+12,8);memcpy(e->digest,p+20,32);}
/* Earlier builds: every entry against every earlier one. */
static uint64_t quadratic_comparisons;
static int parse_quadratic(const Layout *l,const unsigned char *bytes,size_t size,Index *index){
 unsigned slots;int rc=parse_common(l,bytes,size,index,&slots);if(rc)return rc;
 for(unsigned i=0;i<slots;++i){Entry *e=&index->entries[i];entry_read(bytes,i,e);if(entry_invalid(index,e))return -2;
  if(e->appid)for(unsigned j=0;j<i;++j){++quadratic_comparisons;if(index->entries[j].appid==e->appid)return -2;}}
 return 0;
}
/* 1.4.3: open addressing over 2*MAX_SLOTS cells, 0 = free (was a memory_calloc of its own). */
enum {HASH_CELLS=2*MAX_SLOTS};
static int parse_hash(const Layout *l,const unsigned char *bytes,size_t size,Index *index){
 unsigned slots;int rc=parse_common(l,bytes,size,index,&slots);if(rc)return rc;static uint32_t seen[HASH_CELLS];memset(seen,0,sizeof(seen));
 for(unsigned i=0;i<slots;++i){Entry *e=&index->entries[i];entry_read(bytes,i,e);if(entry_invalid(index,e))return -2;
  if(e->appid){size_t h=(size_t)((e->appid*2654435761u)%HASH_CELLS);while(seen[h]&&seen[h]!=e->appid)h=(h+1)%HASH_CELLS;if(seen[h])return -2;seen[h]=e->appid;}}
 return 0;
}

static uint64_t state;
static uint64_t next(void){state^=state<<13;state^=state>>7;state^=state<<17;return state;}
static unsigned below(unsigned n){return n?(unsigned)(next()%n):0;}
static int chance(unsigned percent){return below(100)<percent;}
static void put_le(unsigned char *p,uint64_t v,unsigned n){put(p,v,n);}
/* One generated (and maybe damaged) index file of layout l; *size is its length. */
static unsigned char *generate(const Layout *l,size_t *size){
 unsigned slots=l->slots;unsigned pick=below(100);
 if(pick<12&&l->legacy)slots=l->legacy;else if(pick<16){const unsigned odd[]={0,1,l->slots-1,l->slots+1,l->legacy+1,2*MAX_SLOTS,7};slots=odd[below(7)];}
 size_t n=INDEX_HEADER+(size_t)slots*ENTRY_SIZE;if(chance(3))n=below(2)?n+1+below(60):(n?n-1-below(n<60?(unsigned)n:60):0);
 if(n>INDEX_HEADER+(size_t)2*MAX_SLOTS*ENTRY_SIZE+64)n=INDEX_HEADER;
 unsigned char *b=malloc(n?n:1);assert(b);for(size_t i=0;i<n;++i)b[i]=(unsigned char)next();*size=n;if(n<INDEX_HEADER)return b;
 memcpy(b,l->index_magic,8);if(chance(2))b[below(8)]^=1;put_le(b+8,chance(2)?2:1,4);put_le(b+12,slots,4);
 uint64_t clock=chance(2)?UINT64_MAX:chance(3)?0:1+below(1u<<20);put_le(b+48,clock,8);memset(b+88,0,8);if(chance(2))b[88+below(8)]=1;
 unsigned entries=(unsigned)((n-INDEX_HEADER)/ENTRY_SIZE);if(entries>slots)entries=slots;
 /* appid sources: dense small range (natural duplicates), random 32-bit, ids colliding in the low 11 bits (one probe
  * chain of the 1.4.3 hash set), and the provider bits in the top 4 bits. */
 unsigned mode=below(4),fill=below(101);uint32_t base=(uint32_t)next()|1;
 for(unsigned i=0;i<entries;++i){unsigned char *p=b+INDEX_HEADER+(size_t)i*ENTRY_SIZE;uint32_t id=0;
  if(chance(fill))switch(mode){case 0:id=1+below(slots*2+1);break;case 1:id=(uint32_t)next();break;case 2:id=(base&2047u)+((uint32_t)below(1u<<21)<<11);break;default:id=((uint32_t)below(4)<<28)|(1+below(1u<<20));}
  put_le(p,id,4);uint64_t c=clock&&clock!=UINT64_MAX?clock:1;put_le(p+4,id?1+next()%c:0,8);put_le(p+12,id?1+next()%253402300799ULL:0,8);}
 if(entries>1&&chance(45)){unsigned copies=1+below(3);for(unsigned k=0;k<copies;++k){unsigned from=below(entries),to=below(entries);
   if(chance(30)){from=0;to=entries-1;}memcpy(b+INDEX_HEADER+(size_t)to*ENTRY_SIZE,b+INDEX_HEADER+(size_t)from*ENTRY_SIZE,20);}}
 if(entries&&chance(12)){unsigned char *p=b+INDEX_HEADER+(size_t)below(entries)*ENTRY_SIZE;switch(below(5)){
   case 0:put_le(p+4,0,8);break;case 1:put_le(p+4,clock+1,8);break;case 2:put_le(p+12,0,8);break;case 3:put_le(p+12,253402300800ULL,8);break;default:put_le(p,0,4);put_le(p+4,chance(50)?1:0,8);put_le(p+12,1,8);}}
 if(chance(5)&&n>INDEX_HEADER)b[INDEX_HEADER+below((unsigned)(n-INDEX_HEADER))]^=(unsigned char)(1u<<below(8));   /* before the hash: a valid file with a changed entry */
 mbedtls_sha256(b+INDEX_HEADER,n-INDEX_HEADER,b+56,0);if(chance(3))b[56+below(32)]^=1;
 if(chance(3)&&n>INDEX_HEADER)b[INDEX_HEADER+below((unsigned)(n-INDEX_HEADER))]^=0x80;   /* after the hash: checksum mismatch */
 return b;
}
static int same(const Index *a,const Index *b,unsigned slots){
 if(a->clock!=b->clock||memcmp(a->key,b->key,32))return 0;
 for(unsigned i=0;i<slots;++i){const Entry *x=&a->entries[i],*y=&b->entries[i];if(x->appid!=y->appid||x->used!=y->used||x->stored!=y->stored||memcmp(x->digest,y->digest,32))return 0;}
 return 1;
}
static int ref_order(const void *a,const void *b){uint32_t x=*(const uint32_t *)a,y=*(const uint32_t *)b;return x<y?-1:x>y;}
/* load_index on the file written to the store: a rejection leaves nothing of the file (entries, clock, the file's key)
 * and the public key; an accepted file loads what parse_index loads. */
static int check_load(PrivateStore *store,const Layout *l,unsigned provider,const unsigned char *bytes,size_t size,int parsed,const Index *expected,Index *index){
 if(private_store_write(store,l->index,bytes,size))return 1;memset(index,0xA5,sizeof(*index));int rc=load_index(l,store,provider,index);
 if(size>index_bytes(l)&&rc!=-1)return 1;
 if(size<=index_bytes(l)&&rc!=parsed){fprintf(stderr,"load rc %d, parse rc %d\n",rc,parsed);return 1;}
 /* a file larger than the current layout is not read at all: -1 (IO), Index zeroed, no key */
 if(rc==-1){static const unsigned char none[32];if(size<=index_bytes(l)||memcmp(index->key,none,32)||index->clock)return 1;}
 else if(rc){unsigned char key[32];if(public_hash(provider,key)||memcmp(index->key,key,32)||index->clock)return 1;}
 if(rc){
  for(unsigned i=0;i<MAX_SLOTS;++i){const Entry *e=&index->entries[i];static const unsigned char zero[32];if(e->appid||e->used||e->stored||memcmp(e->digest,zero,32))return 1;}return 0;}
 if(index->clock!=expected->clock||memcmp(index->key,expected->key,32))return 1;
 for(unsigned i=0;i<MAX_SLOTS;++i){const Entry *x=&index->entries[i],*y=&expected->entries[i];if(x->appid!=y->appid||x->used!=y->used||x->stored!=y->stored||memcmp(x->digest,y->digest,32))return 1;}
 return 0;
}
static int diff(uint64_t seed,unsigned iterations,const char *directory){
 PrivateStore store;if(private_store_open(&store,directory,"cover-cache.lock")){fprintf(stderr,"store\n");return 1;}unsigned loads=0,load_rejects=0;
 state=seed?seed:0x9e3779b97f4a7c15ull;Index *a=calloc(1,sizeof(Index)),*b=calloc(1,sizeof(Index)),*c=calloc(1,sizeof(Index));assert(a&&b&&c);
 unsigned accepted=0,duplicates=0,other=0,full=0;
 for(unsigned it=0;it<iterations;++it){Layout layout;unsigned kind=below(10)<7?COVER_KIND_THUMB:below(2)?COVER_KIND_DETAIL:COVER_KIND_HERO;
  unsigned provider=below(PROVIDER_COUNT);assert(!layout_of(provider,(int)kind,&layout));size_t size;unsigned char *bytes=generate(&layout,&size);
  memset(a,0,sizeof(*a));memset(b,0,sizeof(*b));memset(c,0,sizeof(*c));
  int ra=parse_index(&layout,bytes,size,a),rb=parse_quadratic(&layout,bytes,size,b),rc=parse_hash(&layout,bytes,size,c);
  if(ra!=rb||ra!=rc){fprintf(stderr,"mismatch it=%u new=%d quadratic=%d hash=%d\n",it,ra,rb,rc);return 1;}
  unsigned slots=size>=INDEX_HEADER?(unsigned)get(bytes+12,4):0;
  if(!ra){if(!same(a,b,slots)||!same(a,c,slots)){fprintf(stderr,"content mismatch it=%u\n",it);return 1;}++accepted;if(slots==MAX_SLOTS)++full;}
  else{/* a duplicate is what rejected it when the index without that check loads */
   Index *d=b;memset(d,0,sizeof(*d));unsigned s2;int base=parse_common(&layout,bytes,size,d,&s2);int clean=!base;
   for(unsigned i=0;clean&&i<s2;++i){entry_read(bytes,i,&d->entries[i]);if(entry_invalid(d,&d->entries[i]))clean=0;}
   if(clean)++duplicates;else ++other;}
  if(it%8==0){memset(b,0,sizeof(*b));int parsed=parse_index(&layout,bytes,size,b);if(parsed)memset(b,0,sizeof(*b));
   if(check_load(&store,&layout,provider,bytes,size,parsed,b,c)){fprintf(stderr,"load_index mismatch it=%u\n",it);return 1;}++loads;if(parsed)++load_rejects;}
  free(bytes);
 }
 free(a);free(b);free(c);private_store_close(&store);
 printf("{\"loads\":%u,\"load_rejects\":%u,\"iterations\":%u,\"accepted\":%u,\"accepted_full\":%u,\"rejected_duplicate\":%u,\"rejected_other\":%u}\n",loads,load_rejects,iterations,accepted,full,duplicates,other);return 0;
}

/* Duplicate checks alone on 1024 ids (the part O6 changes) and whole parses of a full valid index. */
static double now_us(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec*1e6+t.tv_nsec/1e3;}
static int dup_quadratic(const uint32_t *ids,unsigned n){for(unsigned i=0;i<n;++i)for(unsigned j=0;j<i;++j)if(ids[j]==ids[i])return 1;return 0;}
static int dup_hash(const uint32_t *ids,unsigned n){static uint32_t seen[HASH_CELLS];memset(seen,0,sizeof(seen));
 for(unsigned i=0;i<n;++i){size_t h=(size_t)((ids[i]*2654435761u)%HASH_CELLS);while(seen[h]&&seen[h]!=ids[i])h=(h+1)%HASH_CELLS;if(seen[h])return 1;seen[h]=ids[i];}return 0;}
static int dup_sort(const uint32_t *ids,unsigned n){static uint32_t scratch[MAX_SLOTS];memcpy(scratch,ids,n*sizeof(*ids));id_sort(scratch,n);
 for(unsigned i=1;i<n;++i)if(scratch[i]==scratch[i-1])return 1;return 0;}
static void shape_fill(uint32_t *a,unsigned n,unsigned shape);
static volatile int sink;
static double time_dup(int (*f)(const uint32_t *,unsigned),const uint32_t *ids,unsigned reps){double t=now_us();for(unsigned r=0;r<reps;++r)sink+=f(ids,MAX_SLOTS);return (now_us()-t)/reps;}
static double time_parse(Parse f,const Layout *l,const unsigned char *bytes,size_t size,Index *index,unsigned reps){double t=now_us();for(unsigned r=0;r<reps;++r){memset(index,0,sizeof(*index));sink+=f(l,bytes,size,index);}return (now_us()-t)/reps;}
static int bench(unsigned reps){
 Layout l;assert(!layout_of(PROVIDER_STEAM,COVER_KIND_THUMB,&l));uint32_t spread[MAX_SLOTS],chain[MAX_SLOTS];
 for(unsigned i=0;i<MAX_SLOTS;++i){spread[i]=1+i*7919u;chain[i]=5u+((uint32_t)(i+1)<<11);}   /* chain: every id in one 1.4.3 probe chain */
 size_t size=INDEX_HEADER+(size_t)MAX_SLOTS*ENTRY_SIZE;unsigned char *bytes=calloc(1,size);Index *index=calloc(1,sizeof(Index));assert(bytes&&index);
 memcpy(bytes,l.index_magic,8);put(bytes+8,1,4);put(bytes+12,MAX_SLOTS,4);put(bytes+48,MAX_SLOTS,8);
 for(unsigned i=0;i<MAX_SLOTS;++i){unsigned char *p=bytes+INDEX_HEADER+i*ENTRY_SIZE;put(p,spread[i],4);put(p+4,i+1,8);put(p+12,1700000000,8);}
 mbedtls_sha256(bytes+INDEX_HEADER,size-INDEX_HEADER,bytes+56,0);
 quadratic_comparisons=0;memset(index,0,sizeof(*index));assert(!parse_quadratic(&l,bytes,size,index));uint64_t comparisons=quadratic_comparisons;
 memset(index,0,sizeof(*index));assert(!parse_index(&l,bytes,size,index));memset(index,0,sizeof(*index));assert(!parse_hash(&l,bytes,size,index));
 assert(!dup_quadratic(spread,MAX_SLOTS)&&!dup_hash(spread,MAX_SLOTS)&&!dup_sort(spread,MAX_SLOTS)&&!dup_hash(chain,MAX_SLOTS)&&!dup_sort(chain,MAX_SLOTS));
 double q=time_dup(dup_quadratic,spread,reps),h=time_dup(dup_hash,spread,reps),s=time_dup(dup_sort,spread,reps),hc=time_dup(dup_hash,chain,reps),sc=time_dup(dup_sort,chain,reps);
 double pq=time_parse(parse_quadratic,&l,bytes,size,index,reps),ph=time_parse(parse_hash,&l,bytes,size,index,reps),pn=time_parse(parse_index,&l,bytes,size,index,reps);
 double worst=0;unsigned worst_shape=0;static uint32_t w[MAX_SLOTS];
 for(unsigned shape=0;shape<10;++shape){double t=now_us();for(unsigned r=0;r<reps;++r){shape_fill(w,MAX_SLOTS,shape);id_sort(w,MAX_SLOTS);sink+=(int)w[0];}t=(now_us()-t)/reps;if(t>worst){worst=t;worst_shape=shape;}}
 printf("{\"id_sort_worst_shape_us\":%.2f,\"id_sort_worst_shape\":%u,\"slots\":%u,\"reps\":%u,\"quadratic_comparisons\":%" PRIu64 ",\"dup_us\":{\"quadratic\":%.2f,\"hash_143\":%.2f,\"sort\":%.2f,\"hash_143_one_chain\":%.2f,\"sort_one_chain\":%.2f},"
        "\"parse_us\":{\"quadratic\":%.2f,\"hash_143\":%.2f,\"sort\":%.2f}}\n",worst,worst_shape,MAX_SLOTS,reps,comparisons,q,h,s,hc,sc,pq,ph,pn);
 free(bytes);free(index);return 0;
}
/* id_sort against qsort on random and adversarial inputs (sorted, reversed, equal, organ pipe, sawtooth, few values,
 * interleaved, multiplicative) of lengths 0..1024. */
static void shape_fill(uint32_t *a,unsigned n,unsigned shape){
 for(unsigned i=0;i<n;++i)switch(shape){case 0:a[i]=(uint32_t)next();break;case 1:a[i]=i;break;case 2:a[i]=n-i;break;case 3:a[i]=7;break;
  case 4:a[i]=i<n/2?i:n-i;break;case 5:a[i]=i%16;break;case 6:a[i]=(uint32_t)below(3);break;case 7:a[i]=UINT32_MAX-i%2;break;
  case 8:a[i]=i%2?n/2+i/2:i/2;break;default:a[i]=(i*2654435761u)>>20;}
}
static int sort_check(uint64_t seed){
 state=seed?seed:1;static uint32_t a[MAX_SLOTS],r[MAX_SLOTS];unsigned shapes=10,checked=0;
 for(unsigned shape=0;shape<shapes;++shape)for(unsigned n=0;n<=MAX_SLOTS;n+=(n<64?1:37)){shape_fill(a,n,shape);memcpy(r,a,n*sizeof(*a));
   id_sort(a,n);qsort(r,n,sizeof(*r),ref_order);if(memcmp(a,r,n*sizeof(*a))){fprintf(stderr,"sort mismatch shape=%u n=%u\n",shape,n);return 1;}++checked;}
 shape_fill(a,MAX_SLOTS,1);id_sort(a,MAX_SLOTS);for(unsigned i=1;i<MAX_SLOTS;++i)if(a[i-1]>a[i])return 1;
 printf("{\"sorted_inputs\":%u}\n",checked);return 0;
}
/* Overwrites a stored thumbnail with the Nth allocation failing, N = 1, 2, ...: every failed save must leave the old
 * image loadable (HEAD before O6 failed before writing; the index buffer is now reserved before the image is replaced),
 * a successful one the new image. */
static int savefail(const char *directory){
 static const char owner[]="76561198000000001";enum {N=COVER_PIXELS};static uint32_t old_pixels[N],new_pixels[N],out[N];
 for(unsigned i=0;i<N;++i){old_pixels[i]=0x111111;new_pixels[i]=0x222222;}
 for(uint32_t id=1;id<=3;++id)if(cover_cache_save(directory,owner,id,old_pixels))return 1;
 unsigned failed=0,n;
 for(n=1;n<64;++n){inject_countdown=n;inject_fired=0;int rc=cover_cache_save(directory,owner,2,new_pixels);inject_countdown=0;
  if(!inject_fired){if(rc)return 1;break;}   /* every allocation passed: the save went through */
  ++failed;if(rc!=-1){fprintf(stderr,"n=%u rc=%d\n",n,rc);return 1;}
  for(uint32_t id=1;id<=3;++id){memset(out,0,sizeof(out));if(cover_cache_load(directory,owner,id,out)){fprintf(stderr,"n=%u id=%u not loadable\n",n,id);return 1;}
   if(out[0]!=0x111111||out[N-1]!=0x111111)return 1;}}
 if(cover_cache_load(directory,owner,2,out)||out[0]!=0x222222||out[N-1]!=0x222222)return 1;
 printf("{\"failed_saves\":%u}\n",failed);return 0;
}
int main(int argc,char **argv){
 if(argc==3&&!strcmp(argv[1],"savefail"))return savefail(argv[2]);
 if(argc==3&&!strcmp(argv[1],"sort"))return sort_check(strtoull(argv[2],NULL,0));
 if(argc==5&&!strcmp(argv[1],"diff"))return diff(strtoull(argv[2],NULL,0),(unsigned)strtoul(argv[3],NULL,0),argv[4]);
 if(argc==3&&!strcmp(argv[1],"bench"))return bench((unsigned)strtoul(argv[2],NULL,0));
 fprintf(stderr,"usage: diff <seed> <iterations> <directory> | sort <seed> | bench <repetitions> | savefail <directory>\n");return 2;
}
