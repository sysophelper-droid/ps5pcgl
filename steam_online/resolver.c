/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(steam): Read Valve interface tables from PE data | Odczyt tablic interfejsów Valve z danych PE */
#include "internal.h"
#include "host/core/client_build.h"

#include "host/core/client_pe.h"

int so_pe_read(const unsigned char *p,size_t n,unsigned kind,ShcSlots *t)
{
    Image im={0};
    return ShcResolve(&im,p,n,kind,t)?0:SO_UNSUPPORTED;
}
static int inspect(int d,const char *name,unsigned kind,ShcSlots *t,atomic_int *flag)
{
    int fd=so_file(d,name);if(fd<0)return errno==ENOENT?SO_UNSUPPORTED:SO_IO;
    struct stat st;unsigned char *buf=NULL;int rc=SO_IO;
    if(fstat(fd,&st))goto done;
    if(st.st_size<=0||st.st_size>(64<<20)){rc=SO_UNSUPPORTED;goto done;}
    size_t n=(size_t)st.st_size;
    buf=memory_alloc(n);if(!buf){rc=SO_LIMIT;goto done;}
    for(size_t off=0;off<n;){
        if(so_stop(flag)){rc=SO_CANCEL;goto done;}
        ssize_t got=read(fd,buf+off,n-off>262144?262144:n-off);
        if(got<=0)goto done;
        off+=(size_t)got;
    }
    rc=so_pe_read(buf,n,kind,t);
    if(!rc){
        unsigned char hash[32];runtime_sha256(buf,n,hash);
        runtime_sha256_hex(hash,kind==2?t->service:t->client);
    }
done:
    memory_free(buf);close(fd);return rc;
}
int so_resolve(int dir,int ceg,ShcSlots *t,atomic_int *flag)
{
    *t=(ShcSlots){0};
    int rc=inspect(dir,ceg?"steamclient.dll":"steamclient64.dll",ceg,t,flag);
    if(!rc&&ceg){
        int bin=so_dir(dir,"bin",0);if(bin<0)return SO_IO;
        rc=inspect(bin,"SteamService.dll",2,t,flag);close(bin);
    }
    if(rc)return rc;
    return ShcTableValid(t,t->client,t->service,ceg)?0:SO_UNSUPPORTED;
}
