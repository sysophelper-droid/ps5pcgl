/* SPDX-License-Identifier: GPL-3.0-or-later
 * Module(platform): VideoOut set-up and the frame loop: input, navigation, shell, draw | Konfiguracja VideoOut i pętla klatek: wejście, nawigacja, powłoka, rysowanie
 * Exported VideoOut ABI / initialization adapted from the SDL PS5 backend.
 * See THIRD_PARTY.md and assets/SDL-LICENSE.txt for upstream attribution.
 *
 * Frame loop (docs/UI_2.md section 6): input -> navigation -> app_shell ->
 * services -> draw. UI 2.0 views are recorded into a draw list (ui_screens)
 * and shown by ui_render (CPU raster into the linear buffer + VideoOut, or
 * Vulkan in --gpu builds); legacy views are drawn by renderer.c into the same
 * linear buffer. When the UI 2.0 resources cannot be created the legacy
 * controller and screens run alone (ui.renderer 4).
 */
#include "memory_budget.h"
#include "video_ps5.h"
#include "performance.h"
#include "video_layout.h"
#include "renderer.h"
#include "diagnostics.h"
#include "input_ps5.h"
#include "pad_lightbar.h"
#include "build_info.h"
#if PS5PCGL_INTERACTIVE
#include "network_client.h"
#include "app_shell.h"
#include "input_keyboard.h"
#include "settings_store.h"
#include "ui_bridge.h"
#include "ui_sound.h"
#include "ui_render.h"
#include "ui_screens.h"
#include "ui_forest.h"
#include "ui_widgets.h"
#include "ui_poll.h"
#include "epic_account.h"
#include "gog_account.h"
#include "local_library.h"
#include "game_meta.h"
#include "app_paths.h"
#include "i18n_store.h"
#ifndef PS5PCGL_UI_DOWNLOADS
#define PS5PCGL_UI_DOWNLOADS 1
#endif
#if PS5PCGL_UI_DOWNLOADS
#include "download_manager.h"
#include "game_launch.h"
#include "system_update.h"
#endif
#endif
#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/event.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

/* Vulkan presentation only in the --gpu application build; the --gpu-probe
 * flavour owns the GPU in gpu_probe.c and falls back to this CPU screen. */
#if defined(PS5PCGL_GPU) && PS5PCGL_GPU && !(defined(PS5PCGL_GPU_PROBE) && PS5PCGL_GPU_PROBE)
#define UI_TRY_GPU 1
#else
#define UI_TRY_GPU 0
#endif

typedef struct { void *data; uint64_t reserved[3]; } VideoBuffer;
typedef struct { unsigned char reserved[80]; } VideoAttribute;

int sceSystemServiceHideSplashScreen(void);
int sceSystemServiceGetStatus(void *);   /* SceSystemServiceStatus: byte 5 isInBackgroundExecution (docs/LIGHT_BAR.md) */
int sceVideoOutOpen(int, int, int, const void *);
void sceVideoOutClose(int);
int sceKernelAllocateMainDirectMemory(size_t, size_t, int, intptr_t *);
int sceKernelMapDirectMemory(void **, size_t, int, int, intptr_t, size_t);
int sceKernelReleaseDirectMemory(intptr_t, size_t);
int sceKernelCreateEqueue(struct kevent **, const char *);
int sceKernelWaitEqueue(struct kevent *, struct kevent *, int, int *, unsigned *);
int sceKernelDeleteEqueue(struct kevent *);
int sceVideoOutAddFlipEvent(struct kevent *, int, void *);
int sceVideoOutDeleteFlipEvent(struct kevent *, int);
int sceVideoOutSetFlipRate(int, int);
void sceVideoOutSetBufferAttribute2(VideoAttribute *, uint64_t, uint32_t, uint32_t,
                                  uint32_t, uint64_t, uint32_t, uint64_t);
int sceVideoOutRegisterBuffers2(int, int, int, VideoBuffer *, int, VideoAttribute *, int, void *);
int sceVideoOutSubmitFlip(int, int, uint32_t, int64_t);

static int64_t milliseconds(void)
{
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value))
        return -1;
    return (int64_t)value.tv_sec * 1000 + value.tv_nsec / 1000000;
}

/* ---------- VideoOut (CPU backend) ---------- */
typedef struct {
    int handle, allocated, event_added;
    intptr_t physical;
    void *memory;
    struct kevent *queue;
    size_t one, total;
    VideoBuffer buffers[2];
} VideoOut;

static int videoout_open(VideoOut *v)
{
    v->one = (video_buffer_size(UI_WIDTH, UI_HEIGHT) + 0x1ffffu) & ~(size_t)0x1ffffu;
    v->total = v->one * 2;
    v->handle = sceVideoOutOpen(0xff, 0, 0, NULL);
    if (v->handle < 0) {
        diag_emit(DIAG_VIDEO_OPEN_FAILED, v->handle, errno);
        return -1;
    }
    int rc = sceKernelAllocateMainDirectMemory(v->total, 0x20000, 3, &v->physical);
    if (rc) {
        diag_emit(DIAG_VIDEO_MEMORY_FAILED, rc, errno);
        return -1;
    }
    v->allocated = 1;
    rc = sceKernelMapDirectMemory(&v->memory, v->total, 0x33, 0, v->physical, 0x20000);
    if (rc) {
        v->memory = NULL;
        diag_emit(DIAG_VIDEO_MEMORY_FAILED, rc, errno);
        return -1;
    }
    memset(v->memory, 0, v->total);
    v->buffers[0] = (VideoBuffer){v->memory, {0}};
    v->buffers[1] = (VideoBuffer){(unsigned char *)v->memory + v->one, {0}};
    rc = sceKernelCreateEqueue(&v->queue, "ps5pcgl screen");
    if (!rc) {
        rc = sceVideoOutAddFlipEvent(v->queue, v->handle, NULL);
        v->event_added = rc == 0;
    }
    if (rc) {
        diag_emit(DIAG_VIDEO_QUEUE_FAILED, rc, errno);
        return -1;
    }
    VideoAttribute attributes = {{0}};
    sceVideoOutSetBufferAttribute2(&attributes, 0x8000000022000000ULL, 0, UI_WIDTH, UI_HEIGHT, 0, 0, 0);
    rc = sceVideoOutRegisterBuffers2(v->handle, 0, 0, v->buffers, 2, &attributes, 0, NULL);
    if (rc) {
        diag_emit(DIAG_VIDEO_REGISTER_FAILED, rc, errno);
        return -1;
    }
    rc = sceVideoOutSetFlipRate(v->handle, 0);
    if (rc) {
        diag_emit(DIAG_VIDEO_FLIP_FAILED, rc, errno);
        return -1;
    }
    return 0;
}

static int videoout_flip(VideoOut *v, const uint32_t *linear, unsigned frames)
{
    unsigned index = frames % 2;
    video_swizzle(v->buffers[index].data, linear, UI_WIDTH, UI_HEIGHT);
    __asm__ volatile("sfence" ::: "memory");
    int rc = sceVideoOutSubmitFlip(v->handle, (int)index, 1, frames);
    if (rc) {
        diag_emit(DIAG_VIDEO_FLIP_FAILED, rc, errno);
        return -1;
    }
    struct kevent event;
    int count = 0;
    /* A suspended or overlaid app may briefly miss flip events: wait for
     * the pending flip up to 5 s before treating video output as lost. */
    for (unsigned waits = 0; waits < 5 && count < 1; ++waits) {
        unsigned timeout_us = 1000000;
        rc = sceKernelWaitEqueue(v->queue, &event, 1, &count, &timeout_us);
    }
    if (count < 1) {
        diag_emit(DIAG_VIDEO_FLIP_FAILED, rc ? rc : -1, errno);
        return -1;
    }
    return 0;
}

static void videoout_close(VideoOut *v)
{
    if (v->event_added)
        (void)sceVideoOutDeleteFlipEvent(v->queue, v->handle);
    if (v->queue)
        (void)sceKernelDeleteEqueue(v->queue);
    if (v->handle >= 0)
        sceVideoOutClose(v->handle);
    if (v->memory)
        (void)munmap(v->memory, v->total);
    if (v->allocated)
        (void)sceKernelReleaseDirectMemory(v->physical, v->total);
    memset(v, 0, sizeof(*v));
    v->handle = -1;
}

#if PS5PCGL_INTERACTIVE && PS5PCGL_UI_DOWNLOADS
/* DownloadEpicOps over the Epic account worker (non-blocking copies under its lock). */
static int video_epic_ready(void *context){return epic_account_ready(context);}
static int video_epic_session(void *context,EpicSession *out){return epic_account_session(context,out);}
/* DownloadGogOps over the GOG account worker (docs/GOG_INSTALL.md): the same non-blocking copies. */
static int video_gog_ready(void *context){return gog_account_ready(context);}
static int video_gog_session(void *context,GogToken *out){return gog_account_session(context,out);}
#endif
#if PS5PCGL_INTERACTIVE
/* "Lokalne" worker's library part -> the account catalog (network_catalog_attach owns apps). */
static int local_attach(void *context,unsigned provider,ContractApp *apps,uint32_t count){return network_catalog_attach(context,provider,apps,count);}
/* "Dane gier" (game_meta.c): a local game's artwork source changed -> the images client drops its covers. */
static void meta_covers_changed(void *context,uint32_t id){(void)network_cover_invalidate(context,id);}
#endif
#if PS5PCGL_INTERACTIVE && PS5PCGL_UI_DOWNLOADS
/* DownloadLocalOps over the "Lokalne" worker (docs/LOCAL_GAMES.md section 11). */
static int video_local_source(void *c,uint32_t id,char *dir,size_t cap,uint32_t *target,int *kind){return local_library_source(c,id,dir,cap,target,kind);}
static int video_local_placed(void *c,uint32_t id,int moved,const char *dest){return local_library_placed(c,id,moved,dest);}
static void video_local_rescan(void *c){(void)local_library_command(c,LOCAL_CMD_RESCAN);}
#endif
#if PS5PCGL_INTERACTIVE
#ifndef PS5PCGL_PERF_PROBE
#define PS5PCGL_PERF_PROBE 0
#endif
static void performance_report(const PerfHistogram *poll,const PerfHistogram *frame,const PerfHistogram *input,NetworkClient *images,size_t direct)
{
    diag_emit(DIAG_PERF_POLL,(int)perf_p95(poll),(int)perf_max(poll));
    diag_emit(DIAG_PERF_FRAME,(int)perf_p95(frame),(int)perf_max(frame));
    diag_emit(DIAG_PERF_INPUT,(int)perf_p95(input),(int)perf_max(input));
    diag_emit(DIAG_PERF_SAMPLES,(int)frame->count,(int)input->count);
    diag_emit(DIAG_PERF_POLL_COUNT,(int)poll->count,0);
    MemoryStats heap;memory_stats(&heap);diag_emit(DIAG_PERF_MEMORY,(int)heap.current,(int)heap.peak);
    MemoryBackendStats backend;memory_backend_stats(&backend);
    diag_emit(DIAG_STEAM_RESULT,28,(int)(backend.heap_failures>8388608?8388608:backend.heap_failures));
    diag_emit(DIAG_STEAM_RESULT,29,(int)(backend.map_failures>8388608?8388608:backend.map_failures));
    diag_emit(DIAG_STEAM_RESULT,30,(int)(backend.mapped_current/1024));
    diag_emit(DIAG_STEAM_RESULT,31,(int)(backend.mapped_peak/1024));
    diag_emit(DIAG_PERF_GRAPHICS,(int)(direct+(size_t)UI_WIDTH*UI_HEIGHT*4),(int)direct);
    unsigned entries,bytes;network_cover_stats(images,&entries,&bytes);diag_emit(DIAG_PERF_COVERS,(int)bytes,(int)entries);
    uint32_t peak,us,decoded,failed;cover_image_stats(&peak,&us,&decoded,&failed);
    diag_emit(DIAG_PERF_DECODER,(int)peak,(int)us);diag_emit(DIAG_PERF_DECODE_COUNT,(int)decoded,(int)failed);
}
/* Saved start tile (legacy numbering 0 Biblioteka, 1 Pomoc, 2 Konto, 3 Połączenie,
 * 4 Ustawienia) on the UI 2.0 Start tiles. */
static unsigned start_tile_ui2(unsigned tile)
{
    return tile==2?NAV_TILE_ACCOUNT:tile==4?NAV_TILE_SETTINGS:NAV_TILE_LIBRARY;
}
static int ui_cover_lookup(const void *context,uint32_t appid,uint32_t *texture)
{
    return ui_bridge_cover((const UiBridge *)context,appid,texture);
}
static int ui_large_lookup(const void *context,uint32_t appid,int kind,uint32_t *texture)
{
    return ui_bridge_large_cover((const UiBridge *)context,appid,kind,texture);
}
static int64_t ui_thread_cpu_us(void)
{
    struct timespec value;
    if(clock_gettime(CLOCK_THREAD_CPUTIME_ID,&value))return -1;
    return (int64_t)value.tv_sec*1000000+value.tv_nsec/1000;
}
static void ui_refresh_controls(AppShell *shell,Navigation *nav,const UiModel *model)
{
    nav_grid(nav,model->total,UI_GRID_COLUMNS);
    nav_carousel(nav,model->carousel_count);
    app_shell_refresh_ui(shell,nav,model);
}
static unsigned ui_sync_controls(UiBridge *bridge,const NetworkStatus *network,UiViewState *view,
                                 AppShell *shell,Navigation *nav,UiViewRequest *request,uint64_t now)
{
    const UiModel *model=ui_bridge_model(bridge);
    ui_bridge_sync(bridge,network,request,now);
    ui_refresh_controls(shell,nav,model);
    /* A catalog shrink can clamp focus outside the requested window. Fetch its new window
     * in this poll, so Cross can still act on the focused game. */
    unsigned focus=nav->exit_choice;
    if(nav->view==NAV_LICENSES&&model->total&&(focus<model->window_first||focus-model->window_first>=model->window_count)){
        UiViewRequest clamped;
        ui_view_request(view,nav,shell,model,now,&clamped);
        if(clamped.window_first!=request->window_first||clamped.window_count!=request->window_count){
            *request=clamped;
            ui_bridge_sync(bridge,network,request,now);
            ui_refresh_controls(shell,nav,model);
            return 2;
        }
    }
    return 1;
}
/* One poll's state for ui_poll (src/ui_poll.h): the loop's order lives there and is host-tested. */
_Static_assert(UI_SYNC_IDLE==0&&UI_SYNC_ACT==1&&UI_SYNC_DRAW==2,"ui_poll.c mirrors UI_SYNC_*");
typedef struct UiPollContext {
    UiBridge *bridge;NetworkClient *network;NetworkStatus *status;UiViewState *view;AppShell *shell;Navigation *nav;
    UiViewRequest *request;PadContext *pad;InputSample *sample;KbdContext *keyboard;const UiModel *model;
    PerfHistogram *poll_perf;uint64_t *last_poll_us,poll_us,now;uint32_t *model_revision;
    int ui2,active;unsigned typed_count;KbdEvent typed[KBD_EVENTS];
} UiPollContext;
static void ui_poll_pad(void *c)
{
    UiPollContext *p=c;
    pad_poll(p->pad,p->sample,p->now);
    network_status(p->network,p->status);
    if(!p->ui2)nav_library_rows(p->nav,p->status->catalog&&p->status->licenses_state==2?p->status->licenses_count:0);
    p->active=p->status->auth_state==3&&(p->nav->view==NAV_LICENSES||p->nav->view==NAV_GAME||p->nav->view==NAV_SEARCH);
    if(p->active&&*p->last_poll_us)perf_observe(p->poll_perf,p->poll_us-*p->last_poll_us);
    *p->last_poll_us=p->active?p->poll_us:0;
}
static void ui_poll_request(void *c,int store)
{
    UiPollContext *p=c;
    ui_view_request(p->view,p->nav,p->shell,ui_bridge_model(p->bridge),p->now,store?p->request:NULL);
}
static int ui_poll_due(void *c,int act){UiPollContext *p=c;return ui_bridge_sync_due(p->bridge,p->status,p->request,p->now,act);}
static int ui_poll_active(void *c){UiPollContext *p=c;return nav_sample_active(p->nav,p->sample);}
static unsigned ui_poll_sync(void *c)
{
    UiPollContext *p=c;
    return ui_sync_controls(p->bridge,p->status,p->view,p->shell,p->nav,p->request,p->now);
}
static void ui_poll_refresh(void *c){UiPollContext *p=c;ui_refresh_controls(p->shell,p->nav,ui_bridge_model(p->bridge));}
static unsigned ui_poll_keys(void *c)
{   /* USB keyboard: closed while a game is being started (its title opens the keyboard itself, item 55a) */
    UiPollContext *p=c;
    int st=p->model->launch.state,starting=st==UI_LAUNCH_PREFLIGHT||st==UI_LAUNCH_CLOUD||st==UI_LAUNCH_STARTING||st==UI_LAUNCH_WAITING;
    p->typed_count=kbd_poll(p->keyboard,p->pad->user,!starting,p->now,p->typed,KBD_EVENTS);
    return p->typed_count;
}
static void ui_poll_type(void *c){UiPollContext *p=c;app_shell_keys(p->shell,p->typed,p->typed_count);kbd_wipe(p->typed,p->typed_count);p->typed_count=0;}
static int ui_poll_nav(void *c){UiPollContext *p=c;return nav_update(p->nav,p->sample,p->now);}
static void ui_poll_shown(void *c,int recorded)
{
    UiPollContext *p=c;
    if(recorded)*p->model_revision=ui_bridge_model(p->bridge)->revision;
    ui_bridge_frame_presented(p->bridge);
}
static const UiPollOps ui_poll_ops={.pad=ui_poll_pad,.request=ui_poll_request,.due=ui_poll_due,.active=ui_poll_active,
    .sync=ui_poll_sync,.refresh=ui_poll_refresh,.keys=ui_poll_keys,.type=ui_poll_type,.nav=ui_poll_nav,.shown=ui_poll_shown};
#endif

#if PS5PCGL_INTERACTIVE
/* docs/LIGHT_BAR.md: pad_lightbar.c decides, these write */
static int lightbar_set_op(void *pad,uint32_t rgb){return pad_light_set((PadContext *)pad,rgb);}
static int lightbar_reset_op(void *pad){return pad_light_reset((PadContext *)pad);}
static uint32_t *raster_for_frame(uint32_t **owned, UiRender *ui, UiBridge *bridge)
{
    if (!ui_raster_buffer_ensure(owned)) return *owned;
    if (ui_render_backend(ui) != UI_BACKEND_CPU) return ui_render_raster_scratch(ui);
    /* Only the cached copies are released. Draw commands use texture IDs,
     * so missing covers fall back to placeholders until fetched again. */
    ui_bridge_cover_limit(bridge, 0);
    int rc = ui_raster_buffer_ensure(owned);
    ui_bridge_cover_limit(bridge, ui_bridge_cover_slots());
    return rc ? NULL : *owned;
}

/* 1 the app is in the background, 0 not, -1 unknown (status call failed: its SCE result in *rc) */
static int app_background(int *rc){
    _Alignas(8) unsigned char status[256];memset(status,0,sizeof(status));   /* larger than SceSystemServiceStatus (eventNum + flags + reserved) */
    *rc=sceSystemServiceGetStatus(status);return *rc?-1:status[5]!=0;
}
/* The report URL/QR hold no secrets, only the consented public title: cleared anyway, without the Steam internals. */
static void report_wipe(void *data,size_t size){volatile uint8_t *p=data;while(size--)*p++=0;}
/* One owner on the main thread from the first loading frame through teardown.
 * Keep the same VideoOut handle or Vulkan display during the hand-off. */
static struct {
    UiRender *ui;
    VideoOut video;
    uint32_t *raster;
    int vk, shown;
    unsigned theme;
    UiForest forest;
} loading;

static UiRender *open_renderer(int *vk_display, unsigned *theme)
{
    /* Interface language before the first frame (docs/I18N.md): ui-lang.txt, or its one-time migration (an existing
     * installation keeps Polish, a new one follows the console). Synchronous: the start never flashes in another
     * language. */
    I18nStartup language;
    (void)i18n_store_startup(app_paths_private_root(), i18n_store_system_language(), &language);
    /* Vulkan must be brought up before anything opens VideoOut. The
     * "Renderer" setting (ui-prefs.bin) can keep the CPU backend. */
    UiPrefs prefs;
    (void)ui_bridge_net_prefs_load(&prefs);
    *theme = ui_prefs_theme(&prefs);
    UiRenderConfig config = {.gpu = UI_TRY_GPU && prefs.renderer != UI_RENDERER_CPU};
    UiRender *ui = ui_render_create(&config);
    if (!ui) diag_emit(DIAG_UI_RENDERER, UI_RENDER_LEGACY, errno);
    else if (ui_render_backend(ui) == UI_BACKEND_VULKAN && !ui_render_attach(ui)) *vk_display = 1;
    return ui;
}

void video_loading_start(void)
{
    if (loading.ui) return;
    loading.ui = open_renderer(&loading.vk, &loading.theme);
    if (!loading.ui) return;
    UiRender *ui = loading.ui;
    UiCanvas canvas = {.dl=ui_render_begin(ui), .atlas=ui_render_atlas(ui), .colors=ui_palette(loading.theme)};
    ui_background(&canvas, loading.theme, ui_forest_prepare(&loading.forest, loading.theme));
    ui_message(&canvas, dl_make_rect(0, 0, UI_WIDTH, UI_HEIGHT), i18n_text(I18N_UI_LOADING), NULL, 0);
    i18n_frame_end();
    DrawCpuSources sources = {.atlas=canvas.atlas};
    ui_forest_sources(&loading.forest, &sources);
    if (loading.vk) {
        if (ui_render_backend(ui) == UI_BACKEND_VULKAN && !canvas.errors)
            loading.shown = ui_render_present(ui, NULL, &sources) == 0;
    } else {
        loading.video.handle = -1;
        if (videoout_open(&loading.video)) {
            videoout_close(&loading.video);
            ui_render_destroy(ui);
            ui_forest_prepare(&loading.forest, UI_THEME_STEAM);
            memset(&loading, 0, sizeof(loading));
            return;
        }
        /* The normal CPU loop's first flip uses slot 0. */
        if (!canvas.errors && !ui_raster_buffer_ensure(&loading.raster) &&
            !ui_render_cpu(ui, loading.raster, UI_WIDTH, UI_HEIGHT, &sources))
            loading.shown = videoout_flip(&loading.video, loading.raster, 1) == 0;
    }
    if (loading.shown) {
        (void)sceSystemServiceHideSplashScreen();
        diag_emit(DIAG_RUNTIME_STAGE, 204, loading.vk);
    }
}
#endif
int video_show_screen(unsigned seconds, const char *build, int interactive)
{
    int result = -1;
    VideoOut video;
    memset(&video, 0, sizeof(video));
    video.handle = -1;
    int videoout = 0;            /* VideoOut opened by us (CPU presentation) */
    uint32_t *owned_raster = NULL;
    PadContext pad = {.handle=-1,.user=-1};
    Navigation navigation;
    nav_init(&navigation);
    int pad_attempted = 0;
#if PS5PCGL_INTERACTIVE
    NetworkClient *network=NULL,*images=NULL;
    CoverView *cover=NULL;
    NetworkStatus network_state={0};
    SettingsClient *settings=NULL;
    SettingsStatus settings_state={.state=SETTINGS_LOADING,.busy=1};
    unsigned settings_draft=0;
    int startup_applied=0;
    time_t last_login_second=(time_t)-1;
    AppShell shell;app_shell_init(&shell);
    KbdContext keyboard;kbd_init(&keyboard);   /* USB keyboard in text fields (docs/TEXT_INPUT.md) */
    PerfHistogram poll_perf={0},frame_perf={0},input_perf={0};
    uint64_t last_poll_us=0,pending_input_us=0,last_report_us=0;
    uint64_t ui_report_at=0;int64_t ui_cpu_at=-1;unsigned ui_syncs=0;
    PerformanceProbe *probe=NULL;int probe_started=0;
    UiRender *ui=NULL;UiBridge *bridge=NULL;UiSound *sound=NULL;
    EpicAccount *epic=NULL;GogAccount *gog=NULL;LocalLibrary *local=NULL;GameMeta *meta=NULL;
#if PS5PCGL_UI_DOWNLOADS
    DownloadManager *downloads=NULL;
#endif
    UiForest forest = {0}; unsigned startup_theme = UI_THEME_STEAM;
    UiViewState uiview;ui_view_init(&uiview);
    /* docs/LIGHT_BAR.md: the focused game's cover colour on the DualSense light bar while the menu shows */
    LightBar lightbar;lightbar_init(&lightbar);const LightBarOps lightbar_ops={lightbar_set_op,lightbar_reset_op,&pad};
    uint64_t lightbar_status_at=0;int lightbar_background=0,lightbar_status_failed=0,lightbar_error=0,lightbar_front_seen=0,lightbar_status_seen=0;
    IssueReportView *report=NULL;char report_url[QR_ISSUE_MAX+1u]="";
    int ui2=0,vk_display=0,ui_animating=0,splash_hidden=0;
    uint32_t model_revision=0;UiCoverStats cover_seen;memset(&cover_seen,0,sizeof(cover_seen));
    static const UiModel empty_model;
    NetworkStatus frame_network={0},current={0};UiViewRequest request={0};
#endif

#if PS5PCGL_INTERACTIVE
    if (interactive) {
        if (loading.ui) {
            ui = loading.ui;
            startup_theme = loading.theme; forest = loading.forest;
            vk_display = loading.vk;
            splash_hidden = loading.shown;
            if (!vk_display) {
                video = loading.video;
                videoout = 1;
                owned_raster = loading.raster;
            }
            memset(&loading, 0, sizeof(loading));
        } else ui = open_renderer(&vk_display, &startup_theme);
    }
    if (!vk_display && !videoout)
#endif
    {
#if !PS5PCGL_INTERACTIVE
        (void)sceSystemServiceHideSplashScreen();
#else
        if (!interactive) (void)sceSystemServiceHideSplashScreen();
#endif
        if (videoout_open(&video)) goto cleanup;
        videoout = 1;
        /* CPU presentation needs a raster every frame. Reserve it before
         * workers and caches. A failed allocation gets another try at draw. */
        (void)ui_raster_buffer_ensure(&owned_raster);
    }
    int64_t start = milliseconds();
    if (start < 0) {
        diag_emit(DIAG_VIDEO_CLOCK_FAILED, -1, errno);
        goto cleanup;
    }
    unsigned frames = 0, duration = seconds * 1000;
    int reported_missing = 0;
    int dirty = 1;
#if PS5PCGL_INTERACTIVE
    int64_t pace_us = (int64_t)perf_clock_us();          /* start of the frame being drawn (microseconds) */
    UiRenderLoop pace = {.last_draw_us = pace_us - 100000}; /* frame pacing state (ui_render_frame_due) */
#else
    int64_t last_draw = start - 100;
#endif
    if (interactive) {
        pad_attempted = 1;
        if (pad_init(&pad)) goto cleanup;
#if PS5PCGL_INTERACTIVE
        network=network_create();
        images=network_create();cover=memory_calloc(1,sizeof(*cover));
        if(!cover){diag_emit(DIAG_VIDEO_MEMORY_FAILED,-1,errno);goto cleanup;}
        network_catalog_default_filter(network,0);network_catalog_default_sort(network,SORT_NAME_ASC);
        settings=settings_create();
        /* Epic Games account (docs/EPIC_ACCOUNT.md): its own worker; its library joins the account catalog of network. */
        if(ui&&network){epic=epic_account_create(app_paths_private_root(),network);ui_bridge_net_set_epic(epic);}
        /* GOG account (docs/GOG.md): its own worker like Epic; its library joins the account catalog of network. The facts of
         * GOG installs (part B: gog_account_ready / gog_account_session / gog_account_facts_dir) come from this instance. */
        if(ui&&network){gog=gog_account_create(app_paths_private_root(),network);ui_bridge_net_set_gog(gog);}
        /* Local games (docs/LOCAL_GAMES.md): <USB>/Games and <private>/local, no account; their part joins the catalog of network.
         * <private>/local only in /data: the legacy root (no grant) is migrated and removed later, and nothing launches there. */
        if(ui&&network){char dir[APP_PATHS_MAX];local=local_library_create(app_paths_private_root(),
                                                                             app_paths_root_kind()!=APP_ROOT_DATA||app_paths_build(APP_PATH_LOCAL,0,NULL,dir,sizeof(dir))?NULL:dir,
                                                                             local_attach,network,0);ui_bridge_net_set_local(local);}
        /* Descriptions, "Wyszukaj dane gry…" and the automatic metadata of local games: one public store request at a time. */
        if(ui&&network){GameMetaConfig gc={.local=local,.cache_dir=app_paths_private_root(),.covers_changed=meta_covers_changed,.ctx=images,.automatic=local!=NULL};
            meta=game_meta_create(&gc);ui_bridge_net_set_meta(meta);}
        if(ui&&network){
#if PS5PCGL_UI_DOWNLOADS
            /* Before verify/update/move/uninstall touch a game folder: original
             * steam_api DLLs back, SteamStub-free copy removed; uninstall also
             * drops the Home tile and the prospero-win profile; after a logout or
             * an account change the per-account Steamworks files go (game_launch.c). */
            /* Epic games: the account worker's session for the assets API, update checks and Epic Cloud (docs/EPIC_INSTALL.md). */
            DownloadEpicOps de={.context=epic,.ready=video_epic_ready,.session=video_epic_session,.facts_dir=NULL};
            /* GOG games: content-system and GOG Cloud with the account worker's session; gog-ids.bin in its facts dir. */
            DownloadGogOps dg={.context=gog,.ready=video_gog_ready,.session=video_gog_session,.facts_dir=gog?gog_account_facts_dir(gog):NULL};
            DownloadLocalOps dl={.context=local,.source=video_local_source,.placed=video_local_placed,.rescan=video_local_rescan,
                                 .local_dir=local?local_library_local_dir(local):NULL};
            DownloadConfig dc={.network=network,.images=images,.prepare_game=game_launch_release,.prepare_ctx=NULL,.purge_game=game_launch_purge,
                               .forget_account=game_launch_forget,.epic=epic?&de:NULL,.game_language=game_launch_language_choice,
                               .local=local?&dl:NULL,.gog=gog?&dg:NULL};
            downloads=download_manager_create(&dc);
            /* Ustawienia "Runtime" / "Aktualizacja aplikacji" (docs/NIGHT_PLAN_2026-12-13.md row 2): one worker of system_update.c. */
            static const UiSystemService system_service={.status=system_update_status,.command=system_update_command,
                                                         .install=system_update_install,.stop=system_update_stop};
            ui_bridge_net_set_system(&system_service);
            bridge=ui_bridge_net_create(network,images,downloads);
#else
            bridge=ui_bridge_net_create(network,images,NULL);
#endif
            if(!bridge){
                diag_emit(DIAG_UI_RENDERER,UI_RENDER_LEGACY,errno);
#if PS5PCGL_UI_DOWNLOADS
                /* Legacy screens cannot show or control the queue: no background downloads. */
                download_manager_destroy(downloads);downloads=NULL;
#endif
            }else ui_bridge_set_renderer(bridge,ui_render_backend(ui),UI_TRY_GPU);
        }
        ui2=ui&&bridge;
        if(ui2)sound=ui_sound_create();   /* interface sounds (docs/UI_SOUNDS.md): UI 2.0 only, the port opens at the first one */
        /* Legacy fallback on VideoOut: the atlas and draw lists (~3.7 MB) are not needed. */
        if(ui&&!ui2&&!vk_display){ui_render_destroy(ui);ui=NULL;}
        nav_set_ui2(&navigation,ui2);
        /* UI 2.0 shows every game of the library, not one type. */
        if(ui2)network_catalog_default_filter(network,0);
#endif
    }
#if PS5PCGL_INTERACTIVE
    UiPollContext poll_ctx={.bridge=bridge,.network=network,.status=&frame_network,.view=&uiview,.shell=&shell,.nav=&navigation,
        .request=&request,.pad=&pad,.keyboard=&keyboard,.model=&empty_model,.poll_perf=&poll_perf,.last_poll_us=&last_poll_us,
        .model_revision=&model_revision};
    UiPollOps ui_poll_ops_bound=ui_poll_ops;ui_poll_ops_bound.context=&poll_ctx;
#endif
    for (;;) {
        int64_t now = milliseconds();
        if (now < start) {
            diag_emit(DIAG_VIDEO_CLOCK_FAILED, -1, errno);
            goto cleanup;
        }
        unsigned elapsed = (unsigned)(now - start);
        if (!interactive && elapsed >= duration) break;
        if (interactive) {
            InputSample sample;
#if PS5PCGL_INTERACTIVE
            uint64_t poll_us=perf_clock_us();
            /* pad -> sync gate (idle or active input) -> keyboard -> navigation; order host-tested in ui_poll.c */
            poll_ctx.network=network;poll_ctx.status=&frame_network;poll_ctx.sample=&sample;poll_ctx.ui2=ui2;
            poll_ctx.model=ui2?ui_bridge_model(bridge):&empty_model;poll_ctx.poll_us=poll_us;poll_ctx.now=(uint64_t)now;
            Navigation previous = navigation;
            /* previous is taken before the poll's sync: a focus clamped by a shrunk catalog also redraws. */
            UiPollResult polled=ui_poll_input(&ui_poll_ops_bound,ui2);
            ui_syncs+=polled.syncs;dirty|=polled.dirty;
            const UiModel *model=poll_ctx.model;int active=poll_ctx.active;
#else
            pad_poll(&pad,&sample,(uint64_t)now);
            Navigation previous = navigation;
            dirty |= nav_update(&navigation,&sample,(uint64_t)now);
#endif
#if PS5PCGL_INTERACTIVE
            SettingsStatus stored;
            settings_status(settings,&stored);
            if(stored.revision!=settings_state.revision) {
                settings_state=stored;dirty=1;
                if(!stored.busy && stored.state!=SETTINGS_ERROR) settings_draft=stored.startup_tile;
            }
            if(!startup_applied && !stored.busy) {
                if(stored.state!=SETTINGS_ERROR && !navigation.moves && !navigation.accepts && !navigation.backs)
                    navigation.selected=ui2?start_tile_ui2(stored.startup_tile):stored.startup_tile;
                startup_applied=1;dirty=1;
            }
            /* Legacy settings screen and the storage diagnostics (both models);
             * the UI 2.0 settings list is driven by AppActions.settings_tile. */
            if(previous.accepts!=navigation.accepts && ((previous.view==NAV_SETTINGS&&!ui2)||previous.view==NAV_STORAGE) && !stored.busy) {
                unsigned action=previous.exit_choice;
                if(previous.view==NAV_SETTINGS){
                    if(action==0){settings_draft=(settings_draft+1)%5;dirty=1;}
                    else if(action==1)(void)settings_request(settings,SETTINGS_SAVE,settings_draft);
                    else if(action==2)(void)settings_request(settings,SETTINGS_RELOAD,0);
                }else{
                    if(action==0){settings_draft=(settings_draft+1)%5;dirty=1;}
                    else (void)settings_request(settings,action==1?SETTINGS_SAVE:action==2?SETTINGS_INTERRUPT:SETTINGS_RELOAD,action==3?0:settings_draft);
                }
            }
            AppActions actions=ui2?app_shell_update_ui(&shell,&navigation,&previous,&frame_network,model):
                                   app_shell_update(&shell,&navigation,&previous,&frame_network);
            /* "Dźwięki interfejsu" (ui-prefs v6): not before the preferences are known, so "off" is never overridden. */
            if(ui2&&actions.sound&&model->prefs.state!=UI_PREFS_LOADING&&!model->prefs.sounds_off)
                ui_sound_play(sound,actions.sound==APP_SOUND_TAB?UI_SOUND_TAB:UI_SOUND_MOVE);
            if(actions.hide_login)network_login_hide(network);
            if(actions.hide_library)network_licenses_hide(network);
            if(actions.cancel_network)network_cancel(network);
            if(actions.page_delta)network_licenses_page(network,actions.page_delta);
            if(actions.filter)network_catalog_filter(network);
            if(actions.query_set&&network_catalog_query(network,actions.query)==0){
                if(ui2)nav_focus_view(&navigation,NAV_LICENSES,0);
                else{NetworkStatus results;network_status(network,&results);nav_library_rows(&navigation,results.licenses_count);navigation.exit_choice=results.licenses_count?4:13;}
            }
            if(actions.sort_mode){int row=network_catalog_sort(network,actions.sort_mode,actions.sort_appid);
                if(ui2)ui_bridge_view_changed(bridge);   /* local tabs re-sort at the next sync: no focus restore before it */
                if(row>=0){NetworkStatus results;network_status(network,&results);
                    if(!ui2){nav_library_rows(&navigation,results.licenses_count);navigation.exit_choice=results.licenses_count?4+(unsigned)row:14;}
                    else if(model->tab==UI_TAB_ALL||model->tab==UI_TAB_OTHER||UI_TAB_PLATFORM(model->tab)){
                        /* Catalog tabs: the preserved game's position is page*8+row. */
                        nav_focus_view(&navigation,NAV_LICENSES,results.licenses_page*8u+(unsigned)row);shell.restore_frames=0;
                    }
                }}
            if(actions.settings_tile){
                /* UI 2.0: the start tile changes and is saved at once. */
                if(stored.busy)ui_bridge_notice(bridge,UI_NOTICE_BUSY,(uint64_t)now);
                else{settings_draft=ui_start_tile_step(settings_draft,actions.settings_tile);dirty=1;
                    (void)settings_request(settings,SETTINGS_SAVE,settings_draft);}
            }
            if(actions.logout)(void)network_logout(network);
            if(actions.network_mode>=0)app_shell_network_result(&shell,&actions,network_start(network,actions.network_mode));
            if(ui2){
                if(navigation.view==NAV_REPORT){
                    if(!report&&previous.view!=NAV_REPORT)report=memory_calloc(1,sizeof(*report));   /* one retry per entry */
                    if(report){
                        const UiGameDetail *d=&model->detail;uint32_t id=app_shell_game(&shell,&navigation);
                        IssueReport data={.mode=shell.report_mode,.private_runtime=app_paths_private_runtime()!=NULL,
                            .runtime_version=model->report_runtime_version,.console_model=model->report_console_model,
                            .firmware=issue_report_system_firmware(),.lapy_stage=model->system.data_access.stage,
                            .lapy_errno=model->system.data_access.error};
                        if(id){
                            data.provider=GAME_ID_PROVIDER(id);
                            if(model->last_launch_appid==id)data.codes=model->last_launch_codes;
                            if(d->game.appid==id){
                                data.target=d->target_id;data.profile=d->report_profile;data.codes.session_reason=d->last_code;
                                if(data.provider!=PROVIDER_LOCAL||d->public_local_title)data.name=d->game.name;
                            }
                        }else data.codes=model->last_launch_codes;
                        shell.report_name_available=(uint8_t)issue_report_name_valid(data.name);
                        dirty|=report->name_available!=shell.report_name_available;report->name_available=shell.report_name_available;
                        if(!report->name_available)shell.report_include_name=0;
                        data.include_name=shell.report_include_name;
                        char url[QR_ISSUE_MAX+1u];int flags=issue_report_url(&data,url,sizeof(url));
                        if(strcmp(url,report_url)){
                            report_wipe(report_url,sizeof(report_url));memcpy(report_url,url,strlen(url)+1u);
                            report_wipe(&report->qr,sizeof(report->qr));
                            report->failure=flags<0?ISSUE_REPORT_STAGE_URL:
                                qr_generate_issue(url,&report->qr)?ISSUE_REPORT_STAGE_QR:0;
                            dirty=1;
                        }
                        if(flags<0)report->failure=ISSUE_REPORT_STAGE_URL;
                        report->name_included=flags>=0&&(flags&ISSUE_REPORT_NAME_INCLUDED)!=0;
                        report->profile_omitted=flags>=0&&(flags&ISSUE_REPORT_PROFILE_OMITTED)!=0;
                        report_wipe(url,sizeof(url));
                    }
                }else if(report){
                    report_wipe(report_url,sizeof(report_url));report_wipe(report,sizeof(*report));
                    memory_free(report);report=NULL;
                }
                for(unsigned i=0;i<actions.intent_count&&i<APP_INTENT_MAX;++i)(void)ui_bridge_intent(bridge,&actions.intents[i],(uint64_t)now);
                if(actions.text_field){(void)ui_bridge_profile_text(bridge,actions.text_appid,actions.text_field,actions.text,(uint64_t)now);
                    volatile char *t=actions.text;for(size_t i=0;i<sizeof(actions.text);++i)t[i]=0;}   /* may hold the SteamGridDB key */
                if(actions.notice)ui_bridge_notice(bridge,actions.notice,(uint64_t)now);
                if(actions.jump&&navigation.view==NAV_LICENSES){
                    uint32_t to=ui_bridge_jump(bridge,navigation.exit_choice,actions.jump,UI_GRID_COLUMNS*2u);
                    nav_focus(&navigation,to);ui_view_letter(&uiview,(uint64_t)now);dirty=1;
                }
                if(shell.restore_frames&&shell.restore_appid){
                    int at=ui_bridge_find(bridge,shell.restore_appid);
                    if(at>=0){nav_focus_view(&navigation,NAV_LICENSES,(unsigned)at);shell.restore_frames=0;}
                }
            }
            dirty|=navigation.view!=previous.view||navigation.exit_choice!=previous.exit_choice||navigation.selected!=previous.selected;
            network_status(network,&current);
            network_login_tick(network);
            if(ui2){
                uint32_t wanted[UI_COVER_WANT_MAX];
                unsigned count=ui_view_covers(&uiview,&navigation,&shell,ui_bridge_model(bridge),wanted,UI_COVER_WANT_MAX);
                ui_bridge_covers(bridge,&current,wanted,count,(uint64_t)now);
                UiLargeWant large[UI_LARGE_WANT_MAX];
                unsigned large_count=ui_view_large_covers(&uiview,&navigation,&shell,ui_bridge_model(bridge),large,UI_LARGE_WANT_MAX);
                ui_bridge_large_covers(bridge,&current,large,large_count,(uint64_t)now);
                UiCoverStats cs;ui_bridge_cover_stats(bridge,&cs);
                if(cs.fetched!=cover_seen.fetched||cs.unavailable!=cover_seen.unavailable||cs.evictions!=cover_seen.evictions||cs.slots_used!=cover_seen.slots_used||
                   cs.large_fetched!=cover_seen.large_fetched||cs.large_unavailable!=cover_seen.large_unavailable||cs.large_used!=cover_seen.large_used){cover_seen=cs;dirty=1;}
                if(ui_bridge_model(bridge)->revision!=model_revision){model_revision=ui_bridge_model(bridge)->revision;dirty=1;}
                {   /* docs/LIGHT_BAR.md: the light bar follows the focused game's cover; the system colour before a game, in the background */
                    const UiModel *lm=ui_bridge_model(bridge);
                    if((uint64_t)now>=lightbar_status_at&&!lightbar_status_failed){
                        int rc=0,bg=app_background(&rc);lightbar_status_at=(uint64_t)now+500u;
                        if(bg<0){lightbar_status_failed=1;diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_STATUS,rc<0?rc:-1);}
                        else{if(!bg)lightbar_front_seen=1;
                            if(!lightbar_status_seen){lightbar_status_seen=1;diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_BACKGROUND,bg);}   /* the first reading, always */
                            /* the flag counts only after a foreground reading (unproven field: a flag stuck at 1 never turns the feature off) */
                            if(lightbar_front_seen&&bg!=lightbar_background){lightbar_background=bg;diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_BACKGROUND,bg);}}
                    }
                    LightBarState lstate=lightbar_state(lm,nav_view_is_v2(navigation.view),lightbar_background);
                    uint32_t want=LIGHTBAR_NONE;
                    if(lightbar_active(&lstate)){
                        uint32_t id=ui_view_focus_game(&navigation,&shell,lm),tex=0;int cs=id?ui_bridge_cover(bridge,id,&tex):COVER_NONE;
                        if(cs==COVER_READY){DlTexture t;
                            if(!ui_bridge_texture(bridge,tex,&t)&&t.format==DL_TEXTURE_XRGB32)(void)lightbar_lookup(&lightbar,id,tex,t.pixels,t.width,t.height,t.stride,&want);}
                        else if(cs==COVER_LOADING&&lightbar.custom)want=lightbar.shown;   /* scrolling: the last colour until the cover is decoded */
                        /* 1.4.5 (docs/GAME_PAD.md "Light bar w kolorze okładki"): this game's own colour (or none) for its launch on
                         * "Light bar: Jak konsola"; a cover still loading publishes nothing (the last colour is another game's) */
                        if(cs!=COVER_LOADING)ui_bridge_cover_light(bridge,id,cs==COVER_READY?want:LIGHTBAR_NONE);
                    }
                    else if(!lstate.enabled&&lstate.prefs_known)ui_bridge_cover_light(bridge,0,LIGHTBAR_NONE);   /* off: no colour in games either */
                    int had=lightbar.custom;
                    if(lightbar_step(&lightbar,want,pad.handle,(uint64_t)now,&lightbar_ops,lstate.launching)&&had&&!lightbar.custom&&(lstate.launching||lstate.background))
                        diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_RESTORED,lstate.launching?1:2);
                    if(lightbar.last_error&&lightbar.last_error!=lightbar_error)diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_FAILED,lightbar.last_error<0?lightbar.last_error:-1);
                    lightbar_error=lightbar.last_error;
                }
                /* animation: pace.animating (ui_render_frame_due) */
            }else{
                uint32_t selected_cover=app_shell_cover_appid(&shell,&navigation,&current);
                network_cover_update(images,&current,selected_cover);
                uint32_t cover_revision=cover->revision;network_cover_view(images,cover);
                if(!images&&cover->appid!=selected_cover){cover->appid=selected_cover;cover->state=COVER_UNAVAILABLE;++cover->revision;}
                if(cover_revision!=cover->revision)dirty=1;
            }
            if(ui2?ui_view_login_clock(&navigation,model):navigation.view==NAV_LOGIN){
                time_t wall=time(NULL);
                if(wall!=(time_t)-1&&wall!=last_login_second){last_login_second=wall;dirty=1;}
            }else last_login_second=(time_t)-1;
            if(current.revision!=network_state.revision||current.licenses_retry_seconds!=network_state.licenses_retry_seconds) {
                dirty=1;
                if(current.phase!=network_state.phase && (current.mode!=11 || current.phase==NET_CERT_REJECTED || current.phase==NET_TIMEOUT || current.phase==NET_ERROR || current.phase==NET_BAD_RESPONSE)) {
                    diag_event event=current.phase==NET_READY ? DIAG_NET_READY :
                        current.phase==NET_CERT_REJECTED ? DIAG_NET_CERT_REJECTED :
                        current.phase==NET_TIMEOUT ? DIAG_NET_TIMEOUT :
                        current.phase==NET_ERROR || current.phase==NET_BAD_RESPONSE ? DIAG_NET_FAILED :
                        current.phase==NET_CANCELLED ? DIAG_NET_CANCELLED : DIAG_NET_PHASE;
                    diag_emit(event,current.phase==NET_READY ? current.dns_ok : current.result,(int)current.verify_flags);
                }
                network_state=current;
            }
            if((active||navigation.view==NAV_LICENSES||navigation.view==NAV_GAME||navigation.view==NAV_SEARCH)&&
               (previous.moves!=navigation.moves||previous.accepts!=navigation.accepts||previous.backs!=navigation.backs||previous.actions!=navigation.actions)&&!pending_input_us)pending_input_us=poll_us;
            if(PS5PCGL_PERF_PROBE&&!probe_started&&navigation.view==NAV_LICENSES&&network_state.licenses_state==2){
                probe_started=1;probe=performance_probe_start();if(!probe)diag_emit(DIAG_PERF_PROBE_FAILED,1,0);
            }
            if(poll_us-last_report_us>=5000000){performance_report(&poll_perf,&frame_perf,&input_perf,images,video.total);last_report_us=poll_us;}
            if(ui2&&(!ui_report_at||poll_us-ui_report_at>=UI_RENDER_REPORT_US)){
                int64_t cpu=ui_thread_cpu_us();
                if(ui_report_at){
                    diag_emit(DIAG_UI_RENDERER,UI_RENDER_MODEL_SYNCS,(int)ui_syncs);
                    if(ui_cpu_at>=0&&cpu>=ui_cpu_at&&cpu-ui_cpu_at<=INT32_MAX)
                        diag_emit(DIAG_UI_RENDERER,UI_RENDER_THREAD_CPU,(int)(cpu-ui_cpu_at));
                }
                ui_syncs=0;ui_cpu_at=cpu;ui_report_at=poll_us;
            }
#endif
            if (previous.connected != navigation.connected)
                diag_emit(navigation.connected ? DIAG_INPUT_CONNECTED : DIAG_INPUT_DISCONNECTED,
                          (int)(navigation.connected ? navigation.reconnections : navigation.disconnections),0);
            if (!previous.armed && navigation.armed) diag_emit(DIAG_INPUT_READY,0,0);
            if (previous.moves != navigation.moves)
                diag_emit(previous.repeats != navigation.repeats ? DIAG_INPUT_REPEAT : DIAG_INPUT_MOVE,(int)navigation.selected,0);
            if (previous.accepts != navigation.accepts) diag_emit(DIAG_INPUT_ACCEPT,(int)navigation.view,0);
            if (previous.backs != navigation.backs) diag_emit(DIAG_INPUT_BACK,(int)navigation.view,0);
            unsigned focus=nav_diagnostic_focus(&navigation);
            unsigned previous_focus=nav_diagnostic_focus(&previous);
            if(navigation.view!=previous.view||focus!=previous_focus||(!previous.armed&&navigation.armed))
                diag_emit(DIAG_NAV_FOCUS,(int)navigation.view,(int)focus);
            if (navigation.exit_requested) {
                diag_emit(DIAG_INPUT_EXIT,0,0);
#if PS5PCGL_INTERACTIVE && PS5PCGL_UI_DOWNLOADS
                /* 1.4.3 review: a runtime download stops now, not after the teardown of the bridge (it could reach its install meanwhile) */
                (void)system_update_exit();
#endif
                break;
            }
#if PS5PCGL_INTERACTIVE && PS5PCGL_UI_DOWNLOADS
            /* "Uruchom ponownie" (system_update.c): leave like Exit, so the teardown below stops every worker; main.c restarts after. */
            if (system_update_restart_requested()) { diag_emit(DIAG_INPUT_EXIT,1,0); break; }
#endif
            /* Poll often even when no redraw is necessary; a static menu must
             * not sample buttons at the old 8 Hz demonstration frame rate. */
#if PS5PCGL_INTERACTIVE
            /* GPU_RENDERER_60_PLAN step 2 / item 60 (ui_render.h): UI 2.0 views on VULKAN draw
             * motion on the schedule of the display mode (59.94 Hz; microsecond clock), ambient
             * animation, CPU raster, VULKAN_CPU and legacy screens every 32 ms, a retried
             * present after a growing back-off; the pad is polled before every frame. */
            {
                UiRender *paced = ui2 && nav_view_is_v2(navigation.view) ? ui : NULL;
                pace_us = (int64_t)perf_clock_us();
                if (!ui_render_frame_due(paced, &pace, dirty, pace_us)) { usleep(ui_render_frame_wait_us(paced, &pace, dirty, pace_us)); continue; }
            }
#else
            if (!dirty || now - last_draw < 32) { usleep(4000); continue; }
#endif
        }
#if PS5PCGL_INTERACTIVE
        uint64_t draw_us=perf_clock_us();
#endif
        int missing = 0, shown = 0;
        uint32_t *linear = owned_raster;
#if PS5PCGL_INTERACTIVE
        int ui2_frame = 0, retry = 0, recorded = 0, drawn = 0;
        uint64_t record_us = 0;
        if (interactive && ui2 && nav_view_is_v2(navigation.view)) {
            ui2_frame = 1;
            /* An action may have changed the view/request or the model after input's sync. Derive rows
             * and clamp focus from the same model the draw uses, without dispatching the input again. */
            const UiModel *model=ui_bridge_model(bridge);
            poll_ctx.status=&current;poll_ctx.now=(uint64_t)now;
            ui_syncs+=ui_poll_draw(&ui_poll_ops_bound);
            unsigned theme = model->prefs.state == UI_PREFS_LOADING ? startup_theme : ui_prefs_theme(&model->prefs);
            uint32_t forest_texture = ui_forest_prepare(&forest, theme);
            DrawList *dl = ui_render_begin(ui);
            UiFrameInput in = {.dl = dl, .atlas = ui_render_atlas(ui), .nav = &navigation, .shell = &shell,
                               .model = model, .cover = ui_cover_lookup, .cover_context = bridge, .cover_large = ui_large_lookup,
                               .startup_theme = startup_theme, .forest_texture = forest_texture,
                               .build = build, .now = (uint64_t)now, .controller = (int)navigation.connected,
                               .network = &current, .settings = &settings_state, .settings_draft = settings_draft,
                               .wall_seconds = (uint64_t)time(NULL), .report = report,
                               .transitions = vk_display && ui_render_backend(ui) == UI_BACKEND_VULKAN}; /* item 60: GPU only */
            UiFrameResult res;
            record_us = perf_clock_us();
            drawn = ui_screen_draw(&uiview, &in, &res) == 0;
            recorded = drawn && !res.errors;   /* draw-list errors still show a frame (and its notice) */
            record_us = perf_clock_us() - record_us;
            ui_animating = res.animating;
            DrawCpuSources sources = {ui_render_atlas(ui), ui_bridge_texture, bridge};
            ui_forest_sources(&forest, &sources);
            if (vk_display && ui_render_backend(ui) == UI_BACKEND_VULKAN) {
                int rc = ui_render_present(ui, NULL, &sources);
                if (rc < 0) goto cleanup;
                if (rc == 0) shown = 1;
                else if (ui_render_backend(ui) == UI_BACKEND_VULKAN) { shown = 1; retry = 1; } /* swapchain out of date: retried with back-off */
                /* else: the GPU frame failed, VULKAN_CPU from now on (below). */
            }
            if (!shown) {
                linear = raster_for_frame(&owned_raster, ui, bridge);
                if (!linear) {
                    diag_emit(DIAG_VIDEO_MEMORY_FAILED, -1, errno);
                    i18n_frame_end();
                    goto cleanup;
                }
                int rc = ui_render_cpu(ui, linear, UI_WIDTH, UI_HEIGHT, &sources);
                if (rc < 0) { drawn=recorded=0;diag_emit(DIAG_UI_RENDERER, UI_RENDER_INVALID, -errno); }
                if (vk_display) {
                    int presented = ui_render_present(ui, linear, NULL);
                    if (presented < 0) goto cleanup;
                    shown = 1;
                    retry = presented == 1;
                } else if (rc == 1 && frames) shown = 1; /* identical frame: VideoOut already shows it */
            }
            i18n_frame_end();   /* a catalogue replaced during this frame is released now (docs/I18N.md) */
            ui_render_report(ui, res.missing, perf_clock_us());
            if (res.missing && res.missing != reported_missing) diag_emit(DIAG_VIDEO_FONT_FAILED, res.missing, 0);
            reported_missing = res.missing;
        } else
#endif
        {
#if PS5PCGL_INTERACTIVE
            linear = raster_for_frame(&owned_raster, ui, bridge);
#else
            (void)ui_raster_buffer_ensure(&owned_raster);
            linear = owned_raster;
#endif
            if (!linear) {
                diag_emit(DIAG_VIDEO_MEMORY_FAILED, -1, errno);
                goto cleanup;
            }
#if PS5PCGL_INTERACTIVE
            if(interactive && navigation.view==NAV_LICENSES) missing=ui_draw_library_cover(linear,&navigation,&network_state,cover,build);
            else if(interactive && navigation.view==NAV_SEARCH) missing=ui_draw_search(linear,&navigation,&shell.search,build);
            else if(interactive && navigation.view==NAV_GAME) missing=ui_draw_game(linear,&navigation,&shell.detail,shell.detail_valid,cover,build);
            else if(interactive && navigation.view==NAV_CONNECTION) missing=ui_draw_connection(linear,&navigation,&network_state,build);
            else if(interactive && navigation.view==NAV_STORAGE) missing=ui_draw_storage(linear,&navigation,&settings_state,settings_draft,build);
            else if(interactive && navigation.view==NAV_LOGOUT) missing=ui_draw_logout(linear,&navigation,build);
            else if(interactive && navigation.view==NAV_LOGIN) missing=ui_draw_login(linear,&navigation,&network_state,(uint64_t)time(NULL),build);
            else if(interactive && navigation.view==NAV_SETTINGS) missing=ui_draw_settings(linear,&navigation,&settings_state,settings_draft,build);
            else if(interactive && navigation.view==NAV_NETWORK) missing=ui_draw_network(linear,&navigation,&network_state,build);
            else
#endif
            missing = interactive ? ui_draw_navigation(linear,&navigation,build) : ui_draw_screen(linear,elapsed,duration,build);
#if PS5PCGL_INTERACTIVE
            if(interactive)missing+=ui_draw_location(linear,&navigation,&network_state);
            if(ui){
                ui_render_invalidate(ui);ui_animating=0;
                if(vk_display){
                    int rc=ui_render_present(ui,linear,NULL);
                    if(rc<0)goto cleanup;
                    shown=1;retry=rc==1;
                }
            }
#endif
            /* The interactive app keeps running on an unexpected draw error (e.g.
             * an unknown future data value): log each new failure, keep the pad
             * and exit path alive. The fixed test screen still stops. */
            if (missing && missing != reported_missing) diag_emit(DIAG_VIDEO_FONT_FAILED, missing, 0);
            reported_missing = missing;
            if (missing && !interactive) goto cleanup;
        }
        if (!shown) {
            if (!videoout || videoout_flip(&video, linear, frames)) goto cleanup;
        }
#if PS5PCGL_INTERACTIVE
        if(ui2_frame)ui_poll_frame_done(&ui_poll_ops_bound,drawn,recorded,retry);
        if (interactive && !splash_hidden && !retry) { (void)sceSystemServiceHideSplashScreen(); splash_hidden = 1; }
        uint64_t presented_us=perf_clock_us();
        if(interactive&&(navigation.view==NAV_LICENSES||navigation.view==NAV_GAME||navigation.view==NAV_SEARCH||navigation.view==NAV_MENU))perf_observe(&frame_perf,presented_us-draw_us);
        if(pending_input_us){perf_observe(&input_perf,presented_us-pending_input_us);pending_input_us=0;}
        /* ui.renderer 18/19 (not for a retried present) and the pacing state: a skipped
         * present is drawn again after the retry back-off (pace.retries). */
        ui_render_frame_done(ui2_frame?ui:NULL,&pace,pace_us,ui_animating,retry,presented_us,record_us);
#endif
        ++frames;
#if !PS5PCGL_INTERACTIVE
        last_draw = now;
#endif
        dirty = 0;
        if (frames == 1)
            diag_emit(DIAG_VIDEO_READY, UI_WIDTH, 0);
        if (frames == 1 || frames % 40 == 0)
            diag_emit(DIAG_VIDEO_FRAME, (int)frames, 0);
        if (!interactive) usleep(125000);
    }
    diag_emit(DIAG_VIDEO_COMPLETE, (int)frames, 0);
    result = 0;

cleanup:
#if PS5PCGL_INTERACTIVE
    /* docs/LIGHT_BAR.md: the system colour back first (exit, restart, a failure), while the pad handle is still open */
    if(lightbar.custom){lightbar_restore(&lightbar,&lightbar_ops);
        if(!lightbar.custom)diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_RESTORED,3);else diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_FAILED,lightbar.last_error<0?lightbar.last_error:-1);}
    if(lightbar.writes)diag_emit(DIAG_UI_LIGHTBAR,LIGHTBAR_D_WRITES,(int)(lightbar.writes>1000000u?1000000u:lightbar.writes));
    report_wipe(report_url,sizeof(report_url));if(report){report_wipe(report,sizeof(*report));memory_free(report);}
    performance_probe_finish(probe);
    if(interactive)performance_report(&poll_perf,&frame_perf,&input_perf,images,video.total);
    /* Bridge worker first (it reads covers and files), then the download
     * manager (it uses both network clients), then the clients. */
    ui_sound_destroy(sound);
    ui_bridge_destroy(bridge);
#if PS5PCGL_UI_DOWNLOADS
    download_manager_destroy(downloads);
#endif
    game_meta_destroy(meta);      /* before images (it invalidates covers there) and local (it writes local-meta.bin through it) */
    epic_account_destroy(epic);   /* before the clients: it attaches to network, its artwork feeds images */
    gog_account_destroy(gog);     /* the same for GOG (its LAN page closes here too) */
    network_destroy(images);memory_free(cover);
    local_library_destroy(local);   /* after images (provider_local's covers read it), before network (its part attaches there) */
    settings_destroy(settings);
    network_destroy(network);
#endif
#if PS5PCGL_INTERACTIVE
    kbd_close(&keyboard);
#endif
    if (pad_attempted) pad_close(&pad);
    videoout_close(&video); /* also after a partial videoout_open */
#if PS5PCGL_INTERACTIVE
    ui_render_destroy(ui);
    ui_forest_prepare(&forest, UI_THEME_STEAM);
#endif
    memory_free(owned_raster);
#if PS5PCGL_INTERACTIVE
    MemoryStats released;memory_stats(&released);diag_emit(DIAG_PERF_RELEASED,(int)released.current,(int)released.peak);
#endif
    diag_emit(DIAG_VIDEO_CLOSED, result, 0);
    return result;
}
