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
            callOriginal(func_0x208f20, rdram, ctx, rt);
            if (g_skippableMovies)
                ctx->r[2].ud[0] = 1;
            ctx->pc = ra;
        }

        // 0x154b10(name): the developers' command line, a table of {name, value} at 0x2c0e88 (64 entries, count at
        // 0x2c1088; empty from the disc): the entry of an option, or 0. The options given with --game-option answer the
        // table's last entry, never filled (its value reads 0: they are switches).
        // Options given as NAME=VALUE (level=Osg01, p1=Aragorn; 0x14ba30 reads them) go in the table itself, the first time it is
        // asked, with their strings in its last half.
        std::set<std::string> g_gameOptions;
        void findGameOption(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            constexpr uint32_t kTable = 0x2c0e88, kCount = 0x2c1088, kStrings = kTable + 0x100, kSwitch = kTable + 63 * 8;
            const uint32_t ra = ctx->r[31].uw[0];
            const char *name = reinterpret_cast<const char *>(rdram + (ctx->r[4].uw[0] & 0x1ffffffu));
            const bool given = g_gameOptions.contains(*name == '-' ? name + 1 : name);
            if (read32(rdram, kCount) == 0)
            {
                uint32_t n = 0, at = kStrings;
                const auto put = [&](const std::string &text)
                {
                    const uint32_t start = at;
                    if (at + text.size() + 1 <= kSwitch)
                        std::memcpy(rdram + at, text.c_str(), text.size() + 1), at += static_cast<uint32_t>(text.size()) + 1;
                    return start;
                };
                for (const std::string &option : g_gameOptions)
                    if (const size_t equals = option.find('='); equals != std::string::npos && n < 32)
                    {
                        write32(rdram, kTable + n * 8, put(option.substr(0, equals)));
                        write32(rdram, kTable + n * 8 + 4, put(option.substr(equals + 1)));
                        ++n;
                    }
                write32(rdram, kCount, n);
            }
            callOriginal(func_0x154b10, rdram, ctx, rt);
            if (given && !ctx->r[2].uw[0])
                ctx->r[2].ud[0] = kSwitch;
            ctx->pc = ra;
        }

        // --level and --player, for tests: 0x1f7400(name) names the scene to load next (its path at gp-0x3120, its number at
        // gp-0x30dc). A new game's first one, "Hel01" (0x1f8930, with character 3 at gp-0x30ac), is made another: one of the
        // eighteen names at 0x2a62a0, one of the nine characters.
        int g_level = -1, g_player = -1;
        void nameLevel(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            if ((g_level >= 0 || g_player >= 0) && ctx->r[4].uw[0] == read32(rdram, 0x2a62a0))
            {
                if (g_level >= 0 && g_level < 18)
                    ctx->r[4].ud[0] = read32(rdram, 0x2a62a0 + static_cast<uint32_t>(g_level) * 4u);
                if (g_player >= 0 && g_player < 9)
                    write32(rdram, kGp - 0x30ac, static_cast<uint32_t>(g_player));
                g_level = g_player = -1;
            }
            callOriginal(func_0x1f7400, rdram, ctx, rt);
            ctx->pc = ra;
        }
        uint32_t g_winFrame = 0;
        bool g_winNow = false;
    }

    void setWinFrame(uint32_t frame) { g_winFrame = frame; }
    void winNow() { g_winNow = true; }

    // --win-at, for tests: at that frame sends the event a level's script ends it with, 0x1f61c0({class 2000, -, kEndLevel,
    // -> the arguments, -> the result}): argument 1.0 is won, 2.0 lost. Called at the frame's end, between two updates.
    void testEvents(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
    {
        static uint32_t frames = 0;
        if ((!g_winFrame || ++frames != g_winFrame) && !g_winNow)
            return;
        g_winNow = false;
        constexpr uint32_t kMessage = 0x2c0e88 + 0x1a0, kArguments = kMessage + 0x20, kEndLevel = 1;
        write32(rdram, kMessage, 2000);
        write32(rdram, kMessage + 8, kEndLevel);
        write32(rdram, kMessage + 12, kArguments);
        write32(rdram, kMessage + 16, kArguments + 4);
        write32(rdram, kArguments, 0x3f800000u);
        const uint32_t ra = ctx->r[31].uw[0];
        ctx->r[4].ud[0] = kMessage;
        callOriginal(func_0x1f61c0, rdram, ctx, rt);
        ctx->r[31].sd[0] = static_cast<int32_t>(ra);
        ctx->pc = ra;
    }

    void setFirstLevel(int level, int player) { g_level = level, g_player = player; }
    void setSkippableMovies(bool on) { g_skippableMovies = on; }
    void addGameOption(const std::string &name) { g_gameOptions.insert(name); }

    void install(Runtime &, bozo::port::Registry &registry)
    {
        installAudioOverrides(registry);
        installVu0(registry);
        installRender(registry);
        installTwoD(registry);
        installThreeD(registry);
        installWide(registry);
        installCheats(registry);
        installMenu(registry);
        registry.registerFunction(0x208f20, movieSkipRule);
        registry.registerFunction(0x154b10, findGameOption);
        registry.registerFunction(0x1f7400, nameLevel);
        registry.registerFunction(0x1557f0, stopModule);
        registry.registerFunction(0x1189b0, ipuInit);
    }
}
