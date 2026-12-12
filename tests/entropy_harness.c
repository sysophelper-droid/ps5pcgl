/* Test the native entropy path with controlled kernel read results. */
#include <assert.h>
#include <stddef.h>
#include <string.h>
#include "net_platform.h"

static int mode,calls;
int test_sysctl(int *mib,unsigned count,void *buffer,size_t *got,const void *input,size_t input_size)
{
    assert(count==2 && mib[0]==1 && mib[1]==37);
    assert(!input && !input_size && *got<=256);
    ++calls;
    if(mode==1) return -1;
    if(mode==2) {*got=0;return 0;}
    if(mode==3) {++*got;return 0;}
    if(mode==4 && *got>7) *got=7;
    memset(buffer,0xa5,*got);return 0;
}
int main(void)
{
    unsigned char buffer[601];
    for(mode=0;mode<=4;++mode) {
        memset(buffer,0,sizeof(buffer));calls=0;
        int result=np_random(buffer+1,599);
        assert(!buffer[0] && !buffer[600]);
        if(mode>=1 && mode<=3) {assert(result==-1 && calls==1);continue;}
        assert(result==0 && calls==(mode==4 ? 86 : 3));
        for(unsigned i=1;i<600;++i) assert(buffer[i]==0xa5);
    }
    calls=0;assert(np_random(buffer,0)==0 && !calls);
    return 0;
}
