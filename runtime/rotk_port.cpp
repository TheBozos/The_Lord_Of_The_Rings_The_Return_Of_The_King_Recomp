// Return of the King's port: guest functions answered natively by address.
#include "rotk_port.h"

#include "rotk_audio.h"
#include "rotk_functions.h"

namespace rotk
{
    namespace
    {
        // 0x1557f0(module id, arg bytes, args): stops a module and unloads it through two loadfile calls (0x120898,
        // 0x120aa0). The modules are native or were never needed: done at once, returns 1.
        void stopModule(uint8_t *, R5900Context *ctx, Runtime *)
        {
            ctx->r[2].ud[0] = 1;
            ret(ctx);
        }

        // sceIpuInit (0x1189b0): resets the IPU and loads its default matrices through its FIFO. There is no IPU (libmpeg
        // decodes natively); the game calls it at boot besides sceMpegInit.
        void ipuInit(uint8_t *, R5900Context *ctx, Runtime *) { ret(ctx); }

        // 0x208f20(movie name): may START end this movie? 0 never, 1 yes, 2 once seen (0x1f7930); from the table at 0x2a67c0:
        // "LOGOS" (the boot's reel) 0, "HELMFMV1" (the opening film) 2. The developers' option "skipallmovies" answers 1
        // for all; the player's setting does the same.
        bool g_skippableMovies = false;
        void movieSkipRule(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            func_0x208f20(rdram, ctx, rt);
            if (g_skippableMovies)
                ctx->r[2].ud[0] = 1;
            ctx->pc = ra;
        }
    }

    void setSkippableMovies(bool on) { g_skippableMovies = on; }

    void install(Runtime &, bozo::port::Registry &registry)
    {
        installAudioOverrides(registry);
        installVu0(registry);
        installRender(registry);
        installTwoD(registry);
        registry.registerFunction(0x208f20, movieSkipRule);
        registry.registerFunction(0x1557f0, stopModule);
        registry.registerFunction(0x1189b0, ipuInit);
    }
}
