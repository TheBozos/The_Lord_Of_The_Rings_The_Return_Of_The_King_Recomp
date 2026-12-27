// Return of the King's port: guest functions answered natively by address.
#include "rotk_port.h"

#include "rotk_audio.h"
#include "rotk_functions.h"

#include <set>
#include <string>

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

        // 0x154b10(name): the developers' command line, a table of {name, value} at 0x2c0e88 (64 entries, count at
        // 0x2c1088; empty from the disc): the entry of an option, or 0. The options given with --game-option answer the
        // table's last entry, never filled (its value reads 0: they are switches).
        std::set<std::string> g_gameOptions;
        void findGameOption(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            const char *name = reinterpret_cast<const char *>(rdram + (ctx->r[4].uw[0] & 0x1ffffffu));
            const bool given = g_gameOptions.contains(*name == '-' ? name + 1 : name);
            func_0x154b10(rdram, ctx, rt);
            if (given && !ctx->r[2].uw[0])
                ctx->r[2].ud[0] = 0x2c1080;
            ctx->pc = ra;
        }
    }

    void setSkippableMovies(bool on) { g_skippableMovies = on; }
    void addGameOption(const std::string &name) { g_gameOptions.insert(name); }

    void install(Runtime &, bozo::port::Registry &registry)
    {
        installAudioOverrides(registry);
        installVu0(registry);
        installRender(registry);
        installTwoD(registry);
        installThreeD(registry);
        registry.registerFunction(0x208f20, movieSkipRule);
        registry.registerFunction(0x154b10, findGameOption);
        registry.registerFunction(0x1557f0, stopModule);
        registry.registerFunction(0x1189b0, ipuInit);
    }
}
