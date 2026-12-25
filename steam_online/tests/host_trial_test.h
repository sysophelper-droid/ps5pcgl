/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Exercise the actual Windows helper's file and failure paths with memory
 * files and the artificial PE from client_pe_test.c. No Windows code runs. */
#include <setjmp.h>
#include "shc.h"
typedef void *HANDLE;
typedef wchar_t WCHAR;
typedef unsigned DWORD;
typedef int BOOL;
#define WINAPI
#define IMPORT
#define HOST_CEG (w==4)
#define GENERIC_READ 1
#define GENERIC_WRITE 2
#define FILE_SHARE_READ 1
#define OPEN_EXISTING 1
#define CREATE_ALWAYS 2
#define MOVEFILE_REPLACE_EXISTING 1
#define INVALID_HANDLE ((HANDLE)(intptr_t)-1)
static WCHAR g_dir[2];
static ShcSession g_session;
static ShcSlots file_slots;
static unsigned char buffer[sizeof(pe)],temp[65],saved[65];
static int fault,flushed;
static jmp_buf escaped;
static void Fail(const char *reason);
static int Join(WCHAR *out,size_t cap,const WCHAR *a,const WCHAR *b)
{(void)cap;(void)a;(void)b;out[0]=0;return 1;}
static HANDLE CreateFileW(const WCHAR *p,DWORD access,DWORD share,int a,DWORD mode,int b,int c)
{
    (void)p;(void)access;(void)share;(void)a;(void)b;(void)c;
    if(mode==CREATE_ALWAYS)flushed=0;
    return fault==1?INVALID_HANDLE:buffer;
}
static BOOL CloseHandle(HANDLE f){(void)f;return fault!=5;}
static BOOL ReadFile(HANDLE f,void *out,DWORD n,DWORD *got,int x)
{
    (void)f;(void)x;
    if(fault==2)return 0;
    if(n==1){*got=0;return 1;}
    assert(n==sizeof(pe)||n==sizeof(file_slots));
    memcpy(out,n==sizeof(pe)?(void *)pe:(void *)&file_slots,n);*got=n;return 1;
}
static BOOL WriteFile(HANDLE f,const void *data,DWORD n,DWORD *got,int x)
{
    (void)f;(void)x;assert(n==sizeof(temp));
    *got=n-(fault==3);memcpy(temp,data,*got);return 1;
}
static BOOL MoveFileExW(const WCHAR *src,const WCHAR *dst,DWORD mode)
{
    (void)src;(void)dst;assert(flushed&&mode==9);
    if(fault==6)return 0;
    memcpy(saved,temp,sizeof(saved));return 1;
}
static BOOL DeleteFileW(const WCHAR *p){(void)p;return 1;}
static BOOL FlushFileBuffers(HANDLE f){(void)f;flushed=1;return fault!=4;}
#include "../host/win/slots.h"
DWORD GetFileSize(HANDLE f,DWORD *h){(void)f;*h=0;return sizeof(pe);}
void *VirtualAlloc(void *a,size_t n,DWORD mode,DWORD prot)
{
    (void)a;(void)mode;assert(n==sizeof(pe)&&prot==4);
    return fault==7?NULL:buffer;
}
BOOL VirtualFree(void *a,size_t n,DWORD mode){(void)a;(void)n;(void)mode;return 1;}
BOOL ReadProcessMemory(HANDLE f,const void *obj,void *out,size_t n,size_t *got)
{(void)f;(void)obj;(void)out;(void)n;(void)got;return 0;}
size_t VirtualQuery(const void *p,Page *out,size_t n){(void)p;(void)out;(void)n;return 0;}
static void Fail(const char *reason)
{
    EndFailure(reason);longjmp(escaped,atoi(reason));
}
static void host_trial(unsigned width)
{
    fixture(width);g_bound=g_trial=fault=0;Image im;
    assert(ShcResolve(&im,pe,sizeof(pe),HOST_CEG,&file_slots));
    ShcSha256 h;uint8_t raw[32];
    ShcSha256Init(&h);ShcSha256Update(&h,pe,sizeof(pe));ShcSha256Final(&h,raw);
    ShcHex(raw,file_slots.client);
    memset(file_slots.service,HOST_CEG?'c':0,64);
    strcpy(g_session.client_sha256,file_slots.client);strcpy(g_session.service_sha256,file_slots.service);
    for(unsigned i=0;i<kSlotCount;i++){
        assert(ReadSlots());
        g_expected.index[i]++;
        assert(!ResolveFile(L"test",HOST_CEG)&&!g_bound);
    }
    assert(ReadSlots());
    for(fault=1;fault<=7;fault++)if(fault==1||fault==2||fault==7)
        assert(!ResolveFile(L"test",HOST_CEG)&&!g_bound&&!g_trial);
    fault=0;assert(ResolveFile(L"test",HOST_CEG)&&g_bound);
    g_expected.index[kUserSetLoginToken]++;file_slots.index[kUserSetLoginToken]++;
    assert(!ReadSlots()&&g_slots.index[kUserSetLoginToken]==260);
    memset(saved,0,sizeof(saved));
    for(fault=1;fault<=6;fault++)if(fault!=2)
        assert(!ClientResult(SHC_BEGIN)&&!saved[0]&&!g_trial);
    fault=0;
    const char *reasons[]={"04","05","13","06","02","03","07","08","09","10","11","12"};
    for(unsigned i=0;i<sizeof(reasons)/sizeof(reasons[0]);i++){
        assert(ClientResult(SHC_BEGIN)&&saved[0]==SHC_BEGIN+HOST_CEG);
        if(i>=7)assert(ClientResult(SHC_PASSED));
        EndFailure(reasons[i]);
        int code=i<3?SHC_LOAD_FAILED:i<6?SHC_RETRY:i==6?SHC_MISMATCH:SHC_PASSED;
        assert(saved[0]==code+HOST_CEG&&!memcmp(saved+1,g_slots.client,64));
    }
    assert(ClientResult(SHC_BEGIN));
    switch(setjmp(escaped)){
    case 0:(void)InterfacesOK(1,1);assert(0);break;
    case 6:break;
    default:assert(0);
    }
    assert(saved[0]==SHC_RETRY+HOST_CEG);
    assert(ClientResult(SHC_BEGIN));
    switch(setjmp(escaped)){
    case 0:(void)Slot(&g_image,0);assert(0);break;
    case 2:break;
    default:assert(0);
    }
    assert(saved[0]==SHC_RETRY+HOST_CEG);
    if(w==sizeof(void *)){
        assert(ClientResult(SHC_BEGIN));
        switch(setjmp(escaped)){
        case 0:(void)EngineOK(buffer,&g_image);assert(0);break;
        case 2:break;
        default:assert(0);
        }
        assert(saved[0]==SHC_RETRY+HOST_CEG);
    }
}
