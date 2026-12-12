#include "network_client.h"
#include "net_platform.h"
#include "navigation.h"
#include "diagnostics.h"
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
void diag_emit(diag_event event,int result,int error) {(void)event;(void)result;(void)error;}
int main(int argc,char **argv)
{
    if(argc<2 || argc>3) return 2;
    if(np_init()) return 3;
    NetworkClient *client=getenv("PS5PCGL_TEST_STORE") ? network_create_with_store(getenv("PS5PCGL_TEST_STORE")) : network_create();if(!client) return 4;
    Navigation navigation;nav_init(&navigation);
    InputSample sample={0,128,128,1};nav_update(&navigation,&sample,0);
    int mode=atoi(argv[1]),cancel_after=argc==3 ? atoi(argv[2]) : -1;
    if(network_start(client,mode)) return 5;
    NetworkStatus status={0};uint64_t start=np_milliseconds();unsigned ticks=0;
    do {
        uint64_t elapsed=np_milliseconds()-start;
        sample.buttons=(elapsed/30)%2 ? NAV_RIGHT : 0;
        nav_update(&navigation,&sample,elapsed);++ticks;
        if(cancel_after>=0 && elapsed>=(unsigned)cancel_after) network_cancel(client);
        network_status(client,&status);
        usleep(1000);
    } while(status.busy && np_milliseconds()-start<12000);
    network_destroy(client);
    printf("{\"phase\":%d,\"busy\":%d,\"dns_ok\":%d,\"result\":%d,\"verify_flags\":%u,\"elapsed_ms\":%u,\"ticks\":%u,\"moves\":%u,\"contract_ok\":%u,\"contract_items\":%u,\"zero\":%u,\"unknown\":%u,\"pairing\":%d,\"pairing_code\":\"%s\"}\n",
           status.phase,status.busy,status.dns_ok,status.result,status.verify_flags,status.elapsed_ms,ticks,navigation.moves,
           status.contract_ok,status.contract_items,status.contract_zero_minutes,status.contract_unknown_minutes,status.pairing,status.pairing_code);
    return status.busy ? 1 : 0;
}
