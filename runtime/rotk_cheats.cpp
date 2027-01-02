// The cheats (rotk_port.h): switches read on the game's thread and set from the settings window (F2, Cheats) or the game's
// own Options screen (rotk_menu.cpp), kept in cheats.ini in the player's folder. The tab is after TLOTR_TTA_Recomp's
// runtime/tta_debug.cpp (The Bozos); what each cheat changes is this game's.
#include "rotk_port.h"
#include "rotk_functions.h"

#ifdef BOZO_SETTINGS_UI
#include "bozo/app/settings_tabs.h"
#endif

#include <algorithm>
#include <atomic>
#include <cstdio>

namespace rotk
{
    namespace
    {
        constexpr uint32_t kPlayers = kGp + 0x4638;     // -> each player's character (0x1bace0)
        constexpr uint32_t kMeters = kGp + 0x4180;      // each player's attack meter (0x198c60), 0x54 bytes: +4 its value, 0 to 100
        constexpr uint32_t kRecords = 0x30e650;         // the campaign's three copies, 0x988 bytes each; copy 2 is the one being played
        constexpr uint32_t kPlayed = kRecords + 2 * 0x988;

        constexpr const char *kKeys[kCheats] = {"infinite_health", "infinite_missiles", "perfect_attacks", "experience", "unlock_all", "light_mist"};
        std::atomic<int> g_values[kCheats]{};
        std::string g_file;
        bool g_awarding = false; // inside 0x199b30

        bool on(Cheat c) { return g_values[c].load(std::memory_order_relaxed) != 0; }

        void save()
        {
            if (g_file.empty())
                return;
            if (FILE *f = std::fopen(g_file.c_str(), "w"))
            {
                for (int c = 0; c < kCheats; ++c)
                    std::fprintf(f, "%s = %d\n", kKeys[c], g_values[c].load());
                std::fclose(f);
            }
        }

        // 0x198c90(character, damage, attacker): takes damage from +0x90, through the stats' pending damage (+0xd0 -> +0x4c).
        // A player is +0x7a = 0x63. The hit itself (the animation, the meter's loss) stays.
        void damage(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], character = ctx->r[4].uw[0];
            if (on(InfiniteHealth) && character && read16(rdram, character + 0x7a) == 0x63)
            {
                ctx->r[5].sd[0] = 0;
                write32(rdram, read32(rdram, character + 0xd0) + 0x4c, 0);
            }
            callOriginal(func_0x198c90, rdram, ctx, rt);
            ctx->pc = ra;
        }

        // 0x199b30(player, victim, amount): a kill's experience, added to the character's total (field 7), to what he can
        // spend (8) and to the shared total (20), then his level from the total.
        void award(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            g_awarding = true;
            callOriginal(func_0x199b30, rdram, ctx, rt);
            g_awarding = false;
            ctx->pc = ra;
        }

        // 0x1f5c10(field, copy, level, character, value): writes a number of the campaign. While experience is awarded, the
        // difference to the number there is multiplied, so the level is worked out from the multiplied total.
        void setNumber(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], field = ctx->r[4].uw[0], character = ctx->r[7].uw[0];
            const int times = g_values[Experience].load(std::memory_order_relaxed);
            if (g_awarding && times > 1 && (field == 20 || ((field == 7 || field == 8) && character < 9)))
            {
                const uint32_t at = field == 20 ? kPlayed + 0x1c : kPlayed + 0x244 + character * 0x3c + (field == 7 ? 0x1c : 0x20);
                float value;
                std::memcpy(&value, &ctx->f[12], 4);
                const float before = readFloat(rdram, at);
                if (value > before)
                {
                    value = before + (value - before) * static_cast<float>(times);
                    std::memcpy(&ctx->f[12], &value, 4);
                }
            }
            callOriginal(func_0x1f5c10, rdram, ctx, rt);
            ctx->pc = ra;
        }

        // 0x25a7e0(): the game's own "everything is unlocked" flag, asked by 0x235d70 (may this character play this level)
        // and 0x236240. Answered, not written: the save keeps what the player really has.
        void unlocked(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            if (!on(UnlockAll))
                return func_0x25a7e0(rdram, ctx, rt);
            ctx->r[2].sd[0] = 1;
            ret(ctx);
        }

#ifdef BOZO_SETTINGS_UI
        void drawTab()
        {
            namespace ui = bozo::app::ui;
            const auto toggle = [](Cheat c, const char *description)
            {
                bool value = cheat(c) != 0;
                if (ui::toggleRow(cheatName(c), description, &value))
                    setCheat(c, value);
            };
            ui::heading("In play");
            toggle(InfiniteHealth, "Hits no longer take health from the players.");
            toggle(InfiniteMissiles, "Arrows, axes and daggers never run out.");
            toggle(PerfectAttacks, "The attack meter stays full: every combo is a perfect one.");
            toggle(LightMist, "Thinner mist, smoke and dust, to see the ground on the Paths of the Dead.");
            ui::heading("Progress");
            int index = 0;
            for (int i = 0; i < 4; ++i)
                if (kExperience[i] == cheat(Experience))
                    index = i;
            static const char *const names[] = {"x1", "x2", "x5", "x10"};
            if (ui::choiceRow(cheatName(Experience), "What each kill gives, to spend on upgrades at the end of the level.", &index, names, 4))
                setCheat(Experience, kExperience[index]);
            toggle(UnlockAll, "Every level can be played with every character it has. Your save is not changed.");
        }
#endif
    }

    const char *cheatName(Cheat c)
    {
        static const char *const names[kCheats] = {"Infinite health", "Infinite missiles", "Perfect attacks", "Experience", "Unlock levels and characters", "Light mist"};
        return names[c];
    }
    int cheat(Cheat c) { return g_values[c].load(std::memory_order_relaxed); }
    void setCheat(Cheat c, int value)
    {
        g_values[c].store(value, std::memory_order_relaxed);
        save();
    }

    void loadCheats(const std::string &file)
    {
        g_file = file;
        if (FILE *f = std::fopen(file.c_str(), "r"))
        {
            char key[64];
            int value = 0;
            while (std::fscanf(f, "%63s = %d", key, &value) == 2)
                for (int c = 0; c < kCheats; ++c)
                    if (std::strcmp(key, kKeys[c]) == 0)
                        g_values[c] = std::clamp(value, c == Experience ? 1 : 0, c == Experience ? 10 : 1);
            std::fclose(f);
        }
    }

    void applyCheats(uint8_t *rdram)
    {
        if (!inPlay())
            return;
        for (uint32_t p = 0; p < 2; ++p)
        {
            const uint32_t character = read32(rdram, kPlayers + p * 4), stats = character ? read32(rdram, character + 0xd0) : 0;
            if (!stats)
                continue;
            const int32_t health = static_cast<int32_t>(read32(rdram, character + 0x90));
            if (on(InfiniteHealth) && health > 0)
                write32(rdram, character + 0x90, read16(rdram, stats + 0x48));
            if (on(InfiniteMissiles)) // +0x68 missiles left, +0x6a the most
                std::memcpy(rdram + ((stats + 0x68) & kMask), rdram + ((stats + 0x6a) & kMask), 2);
            if (on(PerfectAttacks))
                write32(rdram, kMeters + p * 0x54 + 4, 0x42c80000u); // 100.0
        }
    }

    void installCheats(bozo::port::Registry &registry)
    {
        if (g_values[Experience] == 0) // no cheats.ini
            g_values[Experience] = 1;
        // ROTK_CHEATS for a test's run: "infinite_health,experience=5".
        if (std::string list = env("ROTK_CHEATS") ? env("ROTK_CHEATS") : ""; !list.empty())
            for (int c = 0; c < kCheats; ++c)
                if (const size_t at = list.find(kKeys[c]); at != std::string::npos)
                {
                    const size_t end = at + std::strlen(kKeys[c]);
                    g_values[c] = end < list.size() && list[end] == '=' ? std::atoi(list.c_str() + end + 1) : 1;
                }
        registry.registerFunction(0x198c90, damage);
        registry.registerFunction(0x199b30, award);
        registry.registerFunction(0x1f5c10, setNumber);
        registry.registerFunction(0x25a7e0, unlocked);
#ifdef BOZO_SETTINGS_UI
        bozo::app::ui::registerTab("Cheats", drawTab);
#endif
    }
}
