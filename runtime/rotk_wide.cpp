// Pictures wider than the console's 4:3 (rotk_port.h): the shape shown and the camera widened to it. The scheme is
// TLOTR_TTA_Recomp's widescreen (runtime/tta_3d.cpp cameraSetup, The Bozos) for any shape; the HUD's place is as in
// Shinobido_WOTN_Recomp (its edges, or a 16:9 area in an ultrawide picture).
#include "rotk_port.h"
#include "rotk_functions.h"

#include <algorithm>
#include <string_view>

namespace rotk
{
    WideHooks wideHooks;

    namespace
    {
        constexpr uint32_t kState = kGp - 0x3074; // the game's state (0x1f9450 enters one): 0 in play, 0xd05 paused, 0x12 the front end
        float g_squeeze = 1.0f, g_hudSpan = 1.0f;
        bool g_inPlay = false;

        // ROTK_WIDESCREEN: 16:9 (or 1), 16:10, 21:9, 32:9 or 48:9 for a test's run.
        float fromEnvironment()
        {
            static const float aspect = []
            {
                const std::string_view v = env("ROTK_WIDESCREEN") ? env("ROTK_WIDESCREEN") : "";
                return v == "1" || v == "16:9" ? 16.0f / 9.0f : v == "16:10" ? 1.6f : v == "21:9" ? 64.0f / 27.0f
                       : v == "32:9" ? 32.0f / 9.0f : v == "48:9" ? 48.0f / 9.0f : 0.0f;
            }();
            return aspect;
        }

        // 0x146d40(RC): the camera's set-up. The view's half slope RC+0x540 = *(RC+0x578) x *(*(RC+0x14)+0x28) x
        // *(*(RC+0x18)+0x28), and the culling planes RC+0x548.. come from it: the last factor is widened for the call, so
        // the game culls (0x173fe0, 0x1741b0) for the picture shown. The slope and RC+0x56c (view units per screen unit)
        // go back to the 4:3 ones after: what is placed on the screen (0x221550, 0x221c10, the particles' shape) uses them.
        void cameraSetup(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], rc = ctx->r[4].uw[0], screen = read32(rdram, rc + 0x18);
            const float squeeze = g_squeeze, kept = readFloat(rdram, screen + 0x28);
            const auto write = [&](uint32_t at, float v) { std::memcpy(rdram + (at & kMask), &v, 4); };
            if (squeeze < 1.0f)
                write(screen + 0x28, kept / squeeze);
            callOriginal(func_0x146d40, rdram, ctx, rt);
            if (squeeze < 1.0f)
            {
                write(screen + 0x28, kept);
                write(rc + 0x540, readFloat(rdram, rc + 0x540) * squeeze);
                write(rc + 0x56c, readFloat(rdram, rc + 0x56c) / squeeze);
            }
            ctx->pc = ra;
        }
    }

    float wideSqueeze() { return g_squeeze; }
    float wideHudSpan() { return g_hudSpan; }
    bool inPlay() { return g_inPlay; }

    void beginWideFrame(const uint8_t *rdram)
    {
        float aspect = fromEnvironment();
        if (aspect <= 0.0f && wideHooks.aspect)
            aspect = wideHooks.aspect();
        if (aspect < 4.0f / 3.0f + 0.001f)
            aspect = 0.0f;
        static float shown = 0.0f;
        if (aspect != shown && wideHooks.shown)
            wideHooks.shown(aspect);
        shown = aspect;
        g_squeeze = aspect > 0.0f ? (4.0f / 3.0f) / aspect : 1.0f;
        g_hudSpan = aspect > 16.0f / 9.0f && wideHooks.hud16x9 && wideHooks.hud16x9() ? (16.0f / 9.0f) / aspect : 1.0f;
        if (static const bool trace = env("ROTK_STATE_TRACE") != nullptr; trace)
            for (static uint32_t last[4] = {}; const uint32_t at : {0u, 1u, 2u, 3u})
                if (const uint32_t v = read32(rdram, kState - 4 + at * 4); v != last[at])
                    std::printf("[rotk:wide] frame %u: gp-0x%x = 0x%x\n", read32(rdram, kGp + 0x1f18), 0x3078 - at * 4, last[at] = v);
        g_inPlay = read32(rdram, kState) == 0;
    }

    void installWide(bozo::port::Registry &registry) { registry.registerFunction(0x146d40, cameraSetup); }
}
