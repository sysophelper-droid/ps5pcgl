/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(ui): Host fixtures for bounded issue reports | Próbki hosta dla ograniczonych zgłoszeń */
#include "game_id.h"
#include "game_profile.h"
#include "issue_report.h"
#include "session_reason.h"
#include "session_state.h"
#include "storage_targets.h"
#include "ui_model.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void fuzz_private_fields(GameProfile *profile,char *out,size_t cap,IssueReport *r)
{
    char expected[QR_ISSUE_MAX+1u];IssueReport projected=*r;
    projected.profile=issue_report_profile(profile);
    int flags=issue_report_url(&projected,expected,sizeof(expected));assert(flags>=0);
    uint32_t seed=0x5a5a1234u;
    for(unsigned i=0;i<256;++i){
        /* Strings can contain arbitrary bytes, including values legal in a profile's debug environment. */
        const char *secrets[]={"DXVK_SECRET=ghp_SyntheticCredential","VK_LAYER_PATH=/private/SecretFolder",
            "RADV_TEST=192.0.2.123","account_name=private-user","76561198012345678","game-name-from-a-path.exe",
            "refresh_token=synthetic-secret","connect_lobby=1234567890","invite=76561198012345678"};
        char *fields[]={profile->executable,profile->arguments,profile->working_dir,profile->unwrapped,
            profile->detected.note,profile->compat_note,profile->runtime.env[0],profile->runtime.env[1],profile->wine_channels};
        size_t sizes[]={sizeof(profile->executable),sizeof(profile->arguments),sizeof(profile->working_dir),sizeof(profile->unwrapped),
            sizeof(profile->detected.note),sizeof(profile->compat_note),sizeof(profile->runtime.env[0]),sizeof(profile->runtime.env[1]),
            sizeof(profile->wine_channels)};
        for(unsigned j=0;j<sizeof(fields)/sizeof(fields[0]);++j){
            for(size_t k=0;k<sizes[j];++k){seed=seed*1664525u+1013904223u;fields[j][k]=(char)(seed>>24);}
            if(i%2==0) snprintf(fields[j],sizes[j],"%s",secrets[(i+j)%(sizeof(secrets)/sizeof(*secrets))]);
        }
        profile->wine_channels[0]='+';
        profile->appid=seed;profile->last_played=seed;
        projected.profile=issue_report_profile(profile);
        assert(issue_report_url(&projected,out,cap)==flags);assert(!strcmp(out,expected));
    }
}
int main(int argc,char **argv)
{
    assert(argc==7);
    char url[QR_ISSUE_MAX+1u];
    GameProfile p={.overrides=GAME_OVERRIDE_INPUT,.graphics=GAME_GRAPHICS_WINED3D,.input_mode=GAME_INPUT_DUALSENSE,
        .fps_limit=GAME_FPS_LIMIT_40,.overlay=GAME_OVERLAY_ON,.refresh=GAME_REFRESH_120,.dxvk=GAME_DXVK_3,.d3dx=GAME_D3DX_ON,
        .runtime={.desktop_width=3840,.desktop_height=2160,.view=GAME_VIEW_DESKTOP,.env_count=3,
                  .env={"","","PW_GAME_FIXES=0"}},.wine_channels="+reg"};
    size_t cap=(size_t)strtoul(argv[3],NULL,10);assert(cap&&cap<=sizeof(url));
    IssueReport r={.mode=(unsigned)strtoul(argv[1],NULL,10),.include_name=(unsigned)strtoul(argv[2],NULL,10),.name=argv[6],
        .provider=(unsigned)strtoul(argv[4],NULL,10),.target=(uint32_t)strtoul(argv[5],NULL,10),
        .runtime_version="0.2.0-ps5pcgl.38",.console_model=SESSION_STATE_MODEL_PRO,
        .profile=issue_report_profile(&p),.codes={UI_LAUNCH_STAGE_PROFILE,UI_LAUNCH_E_PREFIX,UI_OUTCOME_NO_FRAME,SESSION_REASON_NO_FRAME,0}};
    const char *online=getenv("ISSUE_ONLINE");if(online)r.codes.online_stage=(uint8_t)atoi(online);
    const char *fw=getenv("ISSUE_FW");if(fw)r.firmware=(uint32_t)strtoul(fw,NULL,16);
    const char *access=getenv("ISSUE_ACCESS");
    if(access)assert(sscanf(access,"%u,%d",&r.lapy_stage,&r.lapy_errno)==2);
    const char *model=getenv("ISSUE_MODEL");if(model)r.console_model=(unsigned)strtoul(model,NULL,10);
    if(r.mode==10){   /* firmware words: the text or "-" for unknown */
        static const uint32_t words[]={0x13600000u,0x13600001u,0x01000000u,0x09050000u,0x10010000u,0,0x00600000u,0x1a000000u,0x13a00000u,0xffffffffu};
        for(unsigned i=0;i<sizeof(words)/sizeof(words[0]);++i){char text[8]="x";int rc=issue_report_firmware_text(words[i],text);
            assert(rc==0||!text[0]);printf("%s\n",rc?"-":text);}
        assert(issue_report_firmware_text(0x13600000u,NULL)==-1);
        assert(issue_report_system_firmware()==0);   /* off the console */
        return 0;
    }
    if(r.mode==9) {
        r.mode=ISSUE_REPORT_PROBLEM;p.sud=GAME_SUD_ON;p.cpu_cores=GAME_CPU_CORES_6;r.profile=issue_report_profile(&p);fuzz_private_fields(&p,url,cap,&r);   /* + 1.4.5's lines */
    }else if(r.mode==8){
        r.mode=ISSUE_REPORT_PROBLEM;r.runtime_version="0.2.0-ps5steam.1234";r.console_model=255;
        r.codes=(IssueReportCodes){255,254,253,252,251};
    }else if(r.mode==7){
        r.mode=ISSUE_REPORT_PROBLEM;p.runtime.env_count=GAME_PROFILE_ENV;
        memcpy(p.runtime.env[3],"PW_PS5_VIRTUAL_LIMIT=1",sizeof("PW_PS5_VIRTUAL_LIMIT=1"));
        memcpy(p.runtime.env[4],"WINE_D3D_CONFIG=renderer=vulkan",sizeof("WINE_D3D_CONFIG=renderer=vulkan"));
        r.profile=issue_report_profile(&p);
    }
    int flags=issue_report_url(&r,url,cap);
    printf("%d\n%s\n",flags,url);return 0;
}
