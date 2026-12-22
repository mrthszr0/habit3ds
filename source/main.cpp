#include <3ds.h>
#include <citro2d.h>
#include <cmath>
#include <memory>

#include "ui/app_ui.hpp"

// Generous 128 KB main stack on Old 3DS (default libctru is 32 KB)
extern "C" { u32 __stacksize__ = 0x20000; }

namespace {
habit3ds::UiContext* g_ctx = nullptr;
aptHookCookie        g_apt_cookie{};

void apt_hook_cb(APT_HookType hook, void* param) {
    auto* ctx = static_cast<habit3ds::UiContext*>(param);
    if (!ctx) return;
    if (hook == APTHOOK_ONSUSPEND || hook == APTHOOK_ONSLEEP || hook == APTHOOK_ONEXIT) {
        habit3ds::app_ui::on_suspend(*ctx);
    }
}
} // namespace

int main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;

    gfxInitDefault();
    gfxSet3D(true);
    bool romfs_ok = R_SUCCEEDED(romfsInit());
    bool ptmu_ok = R_SUCCEEDED(ptmuInit());

    if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE)) {
        if (ptmu_ok) ptmuExit();
        if (romfs_ok) romfsExit();
        gfxExit();
        return 0;
    }
    if (!C2D_Init(C2D_DEFAULT_MAX_OBJECTS)) {
        C3D_Fini();
        if (ptmu_ok) ptmuExit();
        if (romfs_ok) romfsExit();
        gfxExit();
        return 0;
    }
    C2D_Prepare();

    C3D_RenderTarget* top_left  = C2D_CreateScreenTarget(GFX_TOP, GFX_LEFT);
    C3D_RenderTarget* top_right = C2D_CreateScreenTarget(GFX_TOP, GFX_RIGHT);
    C3D_RenderTarget* bottom    = C2D_CreateScreenTarget(GFX_BOTTOM, GFX_LEFT);
    if (!top_left || !bottom) {
        C2D_Fini();
        C3D_Fini();
        if (ptmu_ok) ptmuExit();
        if (romfs_ok) romfsExit();
        gfxExit();
        return 0;
    }

    habit3ds::font::init();
    habit3ds::audio::init();

    auto ctx = std::make_unique<habit3ds::UiContext>();
    ctx->ptmu_ready = ptmu_ok;
    g_ctx = ctx.get();

    habit3ds::app_ui::init(*ctx, habit3ds::storage::kDefaultRoot);
    aptHook(&g_apt_cookie, apt_hook_cb, g_ctx);

    while (aptMainLoop() && !ctx->should_exit) {
        habit3ds::app_ui::update(*ctx);
        auto t = habit3ds::theme::make_tokens(ctx->state.config.theme, ctx->state.config.primary_accent);

        float slider = ctx->state.config.depth_3d ? osGet3DSliderState() : 0.0f;
        int stereo_px = (slider > 0.02f) ? static_cast<int>(std::lround(slider * 3.0f)) : 0;

        C3D_FrameBegin(C3D_FRAME_SYNCDRAW);

        C2D_TargetClear(top_left, t.bg.abgr);
        C2D_SceneBegin(top_left);
        habit3ds::app_ui::render_top(*ctx, stereo_px);

        if (top_right && stereo_px > 0) {
            C2D_TargetClear(top_right, t.bg.abgr);
            C2D_SceneBegin(top_right);
            habit3ds::app_ui::render_top(*ctx, -stereo_px);
        }

        C2D_TargetClear(bottom, t.bg.abgr);
        C2D_SceneBegin(bottom);
        habit3ds::app_ui::render_bottom(*ctx);

        C3D_FrameEnd(0);
    }

    aptUnhook(&g_apt_cookie);
    habit3ds::app_ui::shutdown(*ctx);
    g_ctx = nullptr;
    ctx.reset();

    habit3ds::audio::exit();
    habit3ds::font::exit();
    C2D_Fini();
    C3D_Fini();
    if (ptmu_ok) ptmuExit();
    if (romfs_ok) romfsExit();
    gfxExit();
    return 0;
}
