/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(library): Bounded UTF-8 folding search and caret editing of the query | Ograniczone wyszukiwanie ze składaniem UTF-8 i edycja kursora zapytania */
#include "library_search.h"
#include "i18n.h"
#include <stdint.h>
#include <string.h>
static uint32_t next(const char **text)
{
 const unsigned char *p=(const unsigned char *)*text;unsigned n;
 if(!*p)return 0;
 uint32_t cp;if(*p<128){*text+=1;return *p;}
 if(*p>=0xc2&&*p<=0xdf){n=2;cp=*p&31;}else if(*p>=0xe0&&*p<=0xef){n=3;cp=*p&15;}else if(*p>=0xf0&&*p<=0xf4){n=4;cp=*p&7;}else return UINT32_MAX;
 for(unsigned i=1;i<n;++i){if(!p[i]||(p[i]&0xc0)!=0x80)return UINT32_MAX;cp=(cp<<6)|(p[i]&63);}
 if((n==3&&cp<0x800)||(n==4&&cp<0x10000)||cp>0x10ffff||(cp>=0xd800&&cp<=0xdfff))return UINT32_MAX;
 *text+=n;return cp;
}
unsigned search_characters(const char *q){unsigned count=0;while(*q){if(next(&q)==UINT32_MAX)return SEARCH_MAX_CHARACTERS+1;++count;}return count;}
int search_query_valid(const char *q)
{
 if(!q)return 0;size_t bytes=0;while(bytes<=SEARCH_MAX_BYTES&&q[bytes])++bytes;if(bytes>SEARCH_MAX_BYTES)return 0;
 unsigned count=0;while(*q){uint32_t cp=next(&q);if(cp==UINT32_MAX||cp<32||cp==127||++count>SEARCH_MAX_CHARACTERS)return 0;}return 1;
}
static uint32_t fold(uint32_t cp)
{
 if(cp<128)return cp>='A'&&cp<='Z'?cp+32:cp;
 const uint32_t from[]={0x104,0x105,0x106,0x107,0x118,0x119,0x141,0x142,0x143,0x144,0xd3,0xf3,0x15a,0x15b,0x179,0x17a,0x17b,0x17c};
 const char to[]="aacceellnnoosszzzz";
 for(unsigned i=0;i<sizeof(from)/sizeof(from[0]);++i)if(cp==from[i])return (unsigned char)to[i];
 return cp;
}
/* Same bounded UTF-8 folding as search, independent of system locale. */
int search_name_compare(const char *left,const char *right)
{
 while(*left&&*right){uint32_t a=fold(next(&left)),b=fold(next(&right));
  if(a==UINT32_MAX||b==UINT32_MAX)return a==b?0:a==UINT32_MAX?1:-1;
  if(a!=b)return a<b?-1:1;}
 return *left?1:*right?-1:0;
}
/* Compile once per submitted query; streaming KMP is linear even for long
 * repeated prefixes. No per-record query validation or temporary haystack. */
int search_pattern_init(SearchPattern *pattern,const char *query)
{
 if(!pattern||!search_query_valid(query))return -1;memset(pattern,0,sizeof(*pattern));
 while(*query)pattern->needle[pattern->length++]=fold(next(&query));
 for(unsigned i=1,j=0;i<pattern->length;++i){while(j&&pattern->needle[i]!=pattern->needle[j])j=pattern->prefix[j-1];if(pattern->needle[i]==pattern->needle[j])++j;pattern->prefix[i]=j;}
 return 0;
}
int search_pattern_matches(const char *name,const SearchPattern *pattern)
{
 if(!name||!pattern||pattern->length>SEARCH_MAX_CHARACTERS)return 0;if(!pattern->length)return 1;
 for(unsigned i=0,j=0;*name&&i<256;++i){uint32_t cp=next(&name);if(cp==UINT32_MAX)return 0;cp=fold(cp);
  while(j&&cp!=pattern->needle[j])j=pattern->prefix[j-1];if(cp==pattern->needle[j])++j;if(j==pattern->length)return 1;
 }return 0;
}
int search_name_matches(const char *name,const char *query)
{
 SearchPattern pattern;return !search_pattern_init(&pattern,query)&&search_pattern_matches(name,&pattern);
}
const char *search_key_label(unsigned key)
{
 static const char *keys[]={"q","w","e","r","t","y","u","i","o","p","a","s","d","f","g","h","j","k","l","ł",
  "z","x","c","v","b","n","m","ą","ę","ó","ć","ń","ś","ź","ż","-","'",".",":","&",
  "1","2","3","4","5","6","7","8","9","0"};
 static const unsigned actions[]={I18N_KEYBOARD_SPACE,I18N_KEYBOARD_DELETE,I18N_KEYBOARD_CLEAR,I18N_KEYBOARD_SEARCH,I18N_KEYBOARD_CANCEL};
 _Static_assert(sizeof(keys)/sizeof(keys[0])==SEARCH_SPACE&&SEARCH_SPACE+sizeof(actions)/sizeof(actions[0])==SEARCH_KEY_COUNT,"one label per key");
 return key<SEARCH_SPACE?keys[key]:key<SEARCH_KEY_COUNT?i18n_text(actions[key-SEARCH_SPACE]):"";   /* actions: active language */
}
/* ---------- caret editing shared by both keyboards (docs/TEXT_INPUT.md) ---------- */
static int tail(unsigned char c){return (c&0xc0)==0x80;}
unsigned text_caret(const char *s,unsigned c){size_t n=strlen(s);if(c>n)c=(unsigned)n;while(c&&tail((unsigned char)s[c]))--c;return c;}
static unsigned caret_prev(const char *s,unsigned c){if(!c)return 0;--c;while(c&&tail((unsigned char)s[c]))--c;return c;}
static unsigned caret_next(const char *s,unsigned c){size_t n=strlen(s);if(c>=n)return (unsigned)n;++c;while(c<n&&tail((unsigned char)s[c]))++c;return c;}
/* size: bytes of the draft array (the tail is zeroed: the text may be a secret). */
static int caret_edit(char *s,size_t size,unsigned *cursor,unsigned op)
{
 size_t n=strlen(s);unsigned c=text_caret(s,*cursor),from,to;
 if(op==TEXT_MOVE_LEFT)c=caret_prev(s,c);else if(op==TEXT_MOVE_RIGHT)c=caret_next(s,c);else if(op==TEXT_MOVE_HOME)c=0;else if(op==TEXT_MOVE_END)c=(unsigned)n;
 else if(op==TEXT_ERASE_ALL){memset(s,0,size);c=0;}
 else if(op==TEXT_ERASE_BACK||op==TEXT_ERASE_FORWARD){
  from=op==TEXT_ERASE_BACK?caret_prev(s,c):c;to=op==TEXT_ERASE_BACK?c:caret_next(s,c);
  if(to>from){memmove(s+from,s+to,n-to+1);memset(s+n-(to-from),0,size-(n-(to-from)));}c=from;
 }else return -1;
 *cursor=c;return 0;
}
/* Inserts value at the caret when the draft stays within limit bytes; 1 when it would not. */
static int caret_insert(char *s,size_t limit,unsigned *cursor,const char *v)
{
 size_t n=strlen(s),b=strlen(v);unsigned c=text_caret(s,*cursor);
 if(n+b>limit)return 1;
 memmove(s+c+b,s+c,n-c+1);memcpy(s+c,v,b);*cursor=c+(unsigned)b;return 0;
}
/* One printable character in valid UTF-8. */
static int one_character(const char *v){if(!v||!*v)return 0;const char *p=v;uint32_t cp=next(&p);return cp!=UINT32_MAX&&cp>=32&&cp!=127&&!(cp>=0x80&&cp<0xa0)&&!*p;}
const char *text_case_swap(const char *label)
{
 static const char *const pairs[][2]={{"ą","Ą"},{"ć","Ć"},{"ę","Ę"},{"ł","Ł"},{"ń","Ń"},{"ó","Ó"},{"ś","Ś"},{"ź","Ź"},{"ż","Ż"}};
 static const char lower[]="a\0b\0c\0d\0e\0f\0g\0h\0i\0j\0k\0l\0m\0n\0o\0p\0q\0r\0s\0t\0u\0v\0w\0x\0y\0z",upper[]="A\0B\0C\0D\0E\0F\0G\0H\0I\0J\0K\0L\0M\0N\0O\0P\0Q\0R\0S\0T\0U\0V\0W\0X\0Y\0Z";   /* one-letter strings, 2 bytes apart */
 if(!label)return "";
 if(label[0]>='a'&&label[0]<='z'&&!label[1])return upper+2*(label[0]-'a');
 if(label[0]>='A'&&label[0]<='Z'&&!label[1])return lower+2*(label[0]-'A');
 for(unsigned i=0;i<sizeof(pairs)/sizeof(pairs[0]);++i){if(!strcmp(label,pairs[i][0]))return pairs[i][1];if(!strcmp(label,pairs[i][1]))return pairs[i][0];}
 return label;
}
void search_editor_begin(SearchEditor *e,const char *query){memset(e,0,sizeof(*e));if(search_query_valid(query))memcpy(e->draft,query,strlen(query)+1);e->cursor=(unsigned)strlen(e->draft);}
int search_editor_key(SearchEditor *e,unsigned key)
{
 if(key>=SEARCH_KEY_COUNT)return -1;e->limited=0;
 if(key==SEARCH_DELETE)return search_editor_edit(e,TEXT_ERASE_BACK);
 if(key==SEARCH_CLEAR)return search_editor_edit(e,TEXT_ERASE_ALL);
 if(key==SEARCH_APPLY||key==SEARCH_CANCEL)return 0;
 const char *value=key==SEARCH_SPACE?" ":e->shift?text_case_swap(search_key_label(key)):search_key_label(key);
 if(search_characters(e->draft)>=SEARCH_MAX_CHARACTERS||caret_insert(e->draft,SEARCH_MAX_BYTES,&e->cursor,value)){e->limited=1;return 1;}
 if(key<SEARCH_SPACE)e->shift=0;   /* one-shot */
 return 0;
}
int search_editor_edit(SearchEditor *e,unsigned op){e->limited=0;return caret_edit(e->draft,sizeof(e->draft),&e->cursor,op);}
int search_editor_insert(SearchEditor *e,const char *v)
{
 if(!one_character(v))return -1;e->limited=0;
 if(search_characters(e->draft)>=SEARCH_MAX_CHARACTERS||caret_insert(e->draft,SEARCH_MAX_BYTES,&e->cursor,v)){e->limited=1;return 1;}
 return 0;
}
void search_editor_shift(SearchEditor *e){e->shift=!e->shift;}
void search_query_trim(char *query)
{
 size_t size=strlen(query),first=0;while(first<size&&query[first]==' ')++first;while(size>first&&query[size-1]==' ')--size;
 volatile char *target=query;for(size_t i=0;i<size-first;++i)target[i]=query[first+i];memset(query+size-first,0,SEARCH_MAX_BYTES+1-(size-first));
}
/* ---------- text keyboard of the game profile ---------- */
const char *text_key_label(unsigned page,unsigned key)
{
 static const char *const pages[TEXT_PAGES][50]={
  {"1","2","3","4","5","6","7","8","9","0","q","w","e","r","t","y","u","i","o","p","a","s","d","f","g","h","j","k","l","-",
   "z","x","c","v","b","n","m","_",".","/","=",":",",","+","\"","'","\\","(",")",";"},
  {"1","2","3","4","5","6","7","8","9","0","Q","W","E","R","T","Y","U","I","O","P","A","S","D","F","G","H","J","K","L","-",
   "Z","X","C","V","B","N","M","_",".","/","=",":",",","+","\"","'","\\","(",")",";"},
  {"!","@","#","$","%","&","*","(",")","?","[","]","{","}","<",">","~","`","|","^","ą","ć","ę","ł","ń","ó","ś","ź","ż",";",
   "Ą","Ć","Ę","Ł","Ń","Ó","Ś","Ź","Ż","'","=",":",",","+","\"","\\","-","_",".","/"}};
 if(key>=SEARCH_KEY_COUNT)return "";
 if(key>=SEARCH_SPACE)return key==SEARCH_APPLY?i18n_text(I18N_KEYBOARD_SAVE):search_key_label(key);
 return pages[page<TEXT_PAGES?page:0][key];
}
static void text_cut(char *s,size_t limit){size_t n=strlen(s);if(n<=limit)return;n=limit;while(n&&((unsigned char)s[n]&0xc0)==0x80)--n;s[n]=0;}
void text_editor_begin(TextEditor *e,const char *text,unsigned limit)
{
 memset(e,0,sizeof(*e));e->limit=limit&&limit<=TEXT_EDITOR_BYTES?limit:TEXT_EDITOR_BYTES;text_editor_set(e,text);
}
void text_editor_set(TextEditor *e,const char *text)
{
 memset(e->draft,0,sizeof(e->draft));e->limited=0;e->error=0;e->cursor=0;
 if(!text)return;size_t n=strnlen(text,TEXT_EDITOR_BYTES);memcpy(e->draft,text,n);text_cut(e->draft,e->limit);e->cursor=(unsigned)strlen(e->draft);
}
void text_editor_page(TextEditor *e){e->page=(uint8_t)((e->page+1u)%TEXT_PAGES);}
int text_editor_key(TextEditor *e,unsigned key)
{
 if(key>=SEARCH_KEY_COUNT)return -1;e->limited=0;e->error=0;
 if(key==SEARCH_DELETE)return text_editor_edit(e,TEXT_ERASE_BACK);
 if(key==SEARCH_CLEAR)return text_editor_edit(e,TEXT_ERASE_ALL);
 if(key==SEARCH_APPLY||key==SEARCH_CANCEL)return 0;
 const char *value=key==SEARCH_SPACE?" ":e->shift?text_case_swap(text_key_label(e->page,key)):text_key_label(e->page,key);
 if(caret_insert(e->draft,e->limit,&e->cursor,value)){e->limited=1;return 1;}
 if(key<SEARCH_SPACE)e->shift=0;   /* one-shot */
 return 0;
}
int text_editor_edit(TextEditor *e,unsigned op){e->limited=0;e->error=0;return caret_edit(e->draft,sizeof(e->draft),&e->cursor,op);}
int text_editor_insert(TextEditor *e,const char *v)
{
 if(!one_character(v))return -1;e->limited=0;e->error=0;
 if(caret_insert(e->draft,e->limit,&e->cursor,v)){e->limited=1;return 1;}
 return 0;
}
void text_editor_shift(TextEditor *e){e->shift=!e->shift;}
