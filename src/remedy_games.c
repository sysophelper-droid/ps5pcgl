/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Module(launch): Per-game D3D12 cores and Northlight first settings | Osobne rdzenie D3D12 gier i pierwsze ustawienia Northlight */
#include "remedy_games.h"
#include "app_paths.h"
#include "game_profile.h"
#include "memory_budget.h"
#include "runtime_prospero.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define PATH 1024
#define CORE "d3d12core.dll"
#define REMEDY_APPDATA "drive_c/users/prospero/AppData/Local/Remedy/"
/* Both files are complete ones the games saved on the console (2026-12-24): FSR with frame generation, 1080p out. */
static const char control_renderer[]=
    "{\n"
    "\t\"objectType\": \"rend::UserRendererSettings\",\n"
    "\t\"objectVersion\": 58,\n"
    "\t\"m_iOutputResolutionX\": 1920,\n"
    "\t\"m_iOutputResolutionY\": 1080,\n"
    "\t\"m_iRenderResolutionX\": 1129,\n"
    "\t\"m_iRenderResolutionY\": 635,\n"
    "\t\"m_iLastWindowSizeX\": 0,\n"
    "\t\"m_iLastWindowSizeY\": 0,\n"
    "\t\"m_eWindowMode\": 1,\n"
    "\t\"m_eVSync\": 0,\n"
    "\t\"m_bFilmGrain\": true,\n"
    "\t\"m_bVignette\": true,\n"
    "\t\"m_bDepthOfField\": true,\n"
    "\t\"m_bLensDistortion\": true,\n"
    "\t\"m_bUnlockAspectRatio\": false,\n"
    "\t\"m_bPreferScRGBHdr\": false,\n"
    "\t\"m_eVolumeLightQuality\": 0,\n"
    "\t\"m_eVolumetricSpotLightQuality\": 0,\n"
    "\t\"m_eShadowResolutionQuality\": 0,\n"
    "\t\"m_eShadowFilteringQuality\": 0,\n"
    "\t\"m_eShadowDetailQuality\": 1,\n"
    "\t\"m_eTextureResolution\": 1,\n"
    "\t\"m_eTextureFilteringQuality\": 0,\n"
    "\t\"m_eSSAOQuality\": 1,\n"
    "\t\"m_eSSRQuality\": 1,\n"
    "\t\"m_eEffectQuality\": 0,\n"
    "\t\"m_eScatteredEntityQuantity\": 1,\n"
    "\t\"m_eHeightfieldQuality\": 0,\n"
    "\t\"m_eMotionBlur\": 1,\n"
    "\t\"m_eGIQuality\": 1,\n"
    "\t\"m_eRTReflectionQuality\": 0,\n"
    "\t\"m_eRTTransparentQuality\": 0,\n"
    "\t\"m_eRTIndirectDiffuseQuality\": 0,\n"
    "\t\"m_eRTReSTIRQuality\": 0,\n"
    "\t\"m_eRTDirectLightDenoisingQuality\": 0,\n"
    "\t\"m_eRTDebrisQuality\": 0,\n"
    "\t\"m_ePTQuality\": 0,\n"
    "\t\"m_ePTDenoisingQuality\": 0,\n"
    "\t\"m_eSDFQuality\": 1,\n"
    "\t\"m_eHdrQuality\": 0,\n"
    "\t\"m_fHDRGamePaperWhiteNits\": 203.0,\n"
    "\t\"m_fHDRUIPaperWhiteNits\": 203.0,\n"
    "\t\"m_fHDRMaxOutputNitsOverride\": -1.0,\n"
    "\t\"m_fBrightness\": 0.5,\n"
    "\t\"m_fSDRCustomGamma\": 2.200000047683716,\n"
    "\t\"m_eSSAAMethod\": 3,\n"
    "\t\"m_fSSAASharpening\": 0.5,\n"
    "\t\"m_eHighQualityPost\": 0,\n"
    "\t\"m_eFogQuality\": 0,\n"
    "\t\"m_DLSSRR\": false,\n"
    "\t\"m_eLODDetail\": 1,\n"
    "\t\"m_maxFrameRate\": -1.0,\n"
    "\t\"m_eFSRFGMode\": 1,\n"
    "\t\"m_eDLSSFGMode\": 0,\n"
    "\t\"m_eColorblindnessCompensation\": 0,\n"
    "\t\"m_fGameColorblindnessCompensationIntensity\": 0.0,\n"
    "\t\"m_fUIColorblindnessCompensationIntensity\": 0.0,\n"
    "\t\"m_bDLSSLegacy\": false,\n"
    "\t\"m_fDLSSFGTargetFrameRate\": 360.0\n"
    "}";
static const char alan_renderer[]=
    "{\n"
    "\t\"objectType\": \"rend::UserRendererSettings\",\n"
    "\t\"objectVersion\": 45,\n"
    "\t\"m_iOutputResolutionX\": 1920,\n"
    "\t\"m_iOutputResolutionY\": 1080,\n"
    "\t\"m_iRenderResolutionX\": 1280,\n"
    "\t\"m_iRenderResolutionY\": 720,\n"
    "\t\"m_iLastWindowSizeX\": 0,\n"
    "\t\"m_iLastWindowSizeY\": 0,\n"
    "\t\"m_eWindowMode\": 1,\n"
    "\t\"m_eVSync\": 0,\n"
    "\t\"m_bFilmGrain\": true,\n"
    "\t\"m_bVignette\": true,\n"
    "\t\"m_bDepthOfField\": true,\n"
    "\t\"m_bLensDistortion\": true,\n"
    "\t\"m_bUnlockAspectRatio\": false,\n"
    "\t\"m_bPreferScRGBHdr\": false,\n"
    "\t\"m_eVolumeLightQuality\": 1,\n"
    "\t\"m_eVolumetricSpotLightQuality\": 1,\n"
    "\t\"m_eShadowResolutionQuality\": 1,\n"
    "\t\"m_eShadowFilteringQuality\": 1,\n"
    "\t\"m_eShadowDetailQuality\": 1,\n"
    "\t\"m_eTextureResolution\": 2,\n"
    "\t\"m_eTextureFilteringQuality\": 1,\n"
    "\t\"m_eLodDetail\": 0,\n"
    "\t\"m_eSSAOQuality\": 1,\n"
    "\t\"m_eSSRQuality\": 1,\n"
    "\t\"m_eEffectQuality\": 1,\n"
    "\t\"m_eScatteredEntityQuantity\": 3,\n"
    "\t\"m_eHeightfieldQuality\": 1,\n"
    "\t\"m_eMotionBlur\": 1,\n"
    "\t\"m_eGIQuality\": 2,\n"
    "\t\"m_eRTReflectionQuality\": 0,\n"
    "\t\"m_eRTTransparentQuality\": 0,\n"
    "\t\"m_eRTIndirectDiffuseQuality\": 0,\n"
    "\t\"m_eRTReSTIRQuality\": 0,\n"
    "\t\"m_eRTDirectLightDenoisingQuality\": 0,\n"
    "\t\"m_eRTDebrisQuality\": 0,\n"
    "\t\"m_ePTQuality\": 0,\n"
    "\t\"m_ePTDenoisingQuality\": 0,\n"
    "\t\"m_eSDFQuality\": 1,\n"
    "\t\"m_eHdrQuality\": 0,\n"
    "\t\"m_fHDRPaperWhite\": 2.5,\n"
    "\t\"m_fHDRUIBrightness\": 2.5,\n"
    "\t\"m_fHDRMaxOutputNitsOverride\": -1.0,\n"
    "\t\"m_fSDRCustomGamma\": 2.200000047683716,\n"
    "\t\"m_eSSAAMethod\": 3,\n"
    "\t\"m_fSSAASharpening\": 0.0,\n"
    "\t\"m_eHighQualityPost\": 0,\n"
    "\t\"m_eFogQuality\": 1,\n"
    "\t\"m_DLSSRR\": false,\n"
    "\t\"m_eFSRFGMode\": 1,\n"
    "\t\"m_DLSSLegacyMode\": false,\n"
    "\t\"m_eDLSSFGMode\": 0,\n"
    "\t\"m_eLODDetail\": 1,\n"
    "\t\"m_eTargetFrameRate\": 60\n"
    "}";
static const D3d12Game games[]={
    {"CONTROLResonant.exe",REMEDY_CORE,REMEDY_DRIVER,REMEDY_APPDATA "CONTROLResonant",control_renderer},
    {"AlanWake2.exe",REMEDY_CORE,REMEDY_DRIVER,REMEDY_APPDATA "AlanWake2",alan_renderer},
    {"Deathloop.exe",DEATHLOOP_CORE,DEATHLOOP_DRIVER,NULL,NULL},
};
const D3d12Game *d3d12_game(const char *exe)
{
    if(!exe) return NULL;
    for(const char *c=exe;*c;++c) if(*c=='/'||*c=='\\') exe=c+1;
    for(size_t i=0;i<sizeof(games)/sizeof(games[0]);++i) if(!strcasecmp(exe,games[i].program)) return &games[i];
    return NULL;
}
static int path_of(char out[PATH],const char *dir,const char *name)
{int n=snprintf(out,PATH,"%s/%s",dir,name);return n<0||n>=PATH?(errno=ENAMETOOLONG,-1):0;}
int d3d12_ready(const D3d12Game *g,const char *rt)
{
    const char *files[]={g->core,g->driver};char path[PATH];struct stat st;
    if(!rt||rt[0]!='/') return 0;
    for(unsigned i=0;i<2;++i) if(path_of(path,rt,files[i])||lstat(path,&st)||!S_ISREG(st.st_mode)||st.st_size<=0) return 0;
    /* A standalone downgrade can leave both private files behind. Check the
     * selected version without statting the whole runtime again in the usual case. */
    if(!strcmp(g->core,DEATHLOOP_CORE)) {
        char version[32],*doc=NULL;size_t n,at;
        if(!path_of(path,rt,RUNTIME_MANIFEST_OLD_NAME)&&!lstat(path,&st)) {
            RuntimeInfo info;
            return runtime_check(rt,RUNTIME_CHECK_QUICK,&info)==RUNTIME_STATUS_OK&&game_runtime_at_least(info.version,46);
        }
        if(path_of(path,rt,RUNTIME_MANIFEST_NAME)||runtime_read_file(path,RUNTIME_MANIFEST_LIMIT,&doc,&n)) return 0;
        int ready=!runtime_json_find(doc,n,0,"version",&at)&&!runtime_json_string(doc,n,at,version,sizeof(version))&&game_runtime_at_least(version,46);
        memory_free(doc);return ready;
    }
    return 1;
}
/* 1: dir has an entry of this name in any letter case (Wine finds that one), 0: none or no dir, -1 errno */
static int entry_ci(const char *dir,const char *name)
{
    DIR *d=opendir(dir);if(!d) return errno==ENOENT?0:-1;
    struct dirent *e;int found=0;
    while(!found&&(e=readdir(d))) found=!strcasecmp(e->d_name,name);
    closedir(d);return found;
}
int remedy_settings(const D3d12Game *g,const char *prefix)
{
    char dir[PATH],path[PATH];
    if(path_of(dir,prefix,g->settings)||path_of(path,dir,"renderer.ini")) return -1;
    int there=entry_ci(dir,"renderer.ini");if(there) return there<0?-1:0;
    return app_paths_mkdirs(dir,0777)||runtime_write_atomic(path,g->renderer,strlen(g->renderer),0666)<0?-1:1;
}
/* SHA-256 of a file as hex: 0, 1 missing, -1 errno. data: the bytes as well (memory_free), NULL: not wanted. */
static int file_hash(const char *path,char hex[65],char **data,size_t *size)
{
    char *b=NULL;size_t n=0;unsigned char digest[32];int rc=runtime_read_file(path,REMEDY_CORE_MAX,&b,&n);
    if(rc) return rc;
    runtime_sha256(b,n,digest);runtime_sha256_hex(digest,hex);
    if(data){*data=b;*size=n;}else memory_free(b);
    return 0;
}
int d3d12_core(const char *rt,const char *tmpl,const char *prefix,int thin,const D3d12Game *game)
{
    char dir[PATH],path[PATH],from[PATH],mark[PATH],ours[65]="",have[65]="",base[65]="",next[65],*data=NULL;size_t size=0;
    if(path_of(dir,prefix,"drive_c/windows/system32")||path_of(path,dir,CORE)||path_of(mark,prefix,"drive_c/windows/" REMEDY_MARKER)) return -1;
    {char *m=NULL;size_t n=0;int rc=runtime_read_file(mark,256,&m,&n);if(rc<0) return -1;
     if(!rc&&n>=64){memcpy(ours,m,64);ours[64]=0;}
     memory_free(m);if(!game&&rc) return 0;}   /* no marker: nothing of ours to take back */
    int there=file_hash(path,have,NULL,NULL);
    if(there<0) return errno==EFBIG||errno==EINVAL||errno==ELOOP?2:-1;
    if(there&&entry_ci(dir,CORE)) return 2;
    if(path_of(from,tmpl,"drive_c/windows/system32/" CORE)) return -1;
    int mine=!there&&ours[0]&&!strcmp(have,ours);
    if(!game) {
        if(mine&&thin){if(unlink(path)) return -1;}
        else if(mine) {
            if(file_hash(from,next,&data,&size)){if(!errno)errno=ENOENT;return -1;}
            int rc=runtime_write_atomic(path,data,size,0666),e=errno;memory_free(data);errno=e;if(rc<0) return -1;
        }
        return unlink(mark)&&errno!=ENOENT?-1:mine;
    }
    if(!there&&!mine&&(file_hash(from,base,NULL,NULL)||strcmp(have,base))) {
        /* A copy put there by hand is the runtime's file all the same. */
        if(path_of(from,rt,game->core)||file_hash(from,next,NULL,NULL)||strcmp(have,next)) return 2;
    }
    if(path_of(from,rt,game->core)) return -1;
    if(file_hash(from,next,&data,&size)){if(!errno)errno=ENOENT;return -1;}
    int same=!there&&!strcmp(have,next),rc=0;
    /* The file first: a start that stops before the marker leaves the runtime's own file, known by its contents. */
    if(!same&&(app_paths_mkdirs(dir,0777)||runtime_write_atomic(path,data,size,0666)<0)) rc=-1;
    if(!rc&&strcmp(ours,next)&&runtime_write_atomic(mark,next,64,0666)<0) rc=-1;
    int e=errno;memory_free(data);errno=e;
    return rc?-1:!same;
}
