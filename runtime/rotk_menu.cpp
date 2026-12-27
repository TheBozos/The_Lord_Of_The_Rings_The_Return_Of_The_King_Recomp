// The port's rows in the game's own Options screen (main menu > Options, or pause > Options): "Video" and "Cheats" under
// the game's last row; and "Quit Game" under the last row of the main menu and of the pause menu. Each opens a page drawn with the game's fonts and pointer (rotk_2d.cpp). The pages, their rows and
// the way the window's settings are edited and posted are after Shinobido_WOTN_Recomp's runtime/shino_menu.cpp (The
// Bozos). Nothing is written to the game but its pads' records, emptied while a page or a row of the port's has them.
#include "rotk_port.h"
#include "rotk_functions.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <vector>

namespace rotk
{
    MenuHooks menuHooks;

    namespace
    {
        namespace video = bozo::app::video;

        constexpr uint32_t kPads = kGp + 0x10a0;       // two records of 0x28 bytes (0x137320): four floats of stick, buttons +0x10, +0x12
        constexpr uint32_t kOptionsRow = 0x31a550 + 0x38; // the Options screen's chosen row (0x26e440): 0 music .. 5 difficulty, 6 respawn
        constexpr uint32_t kUp = 0x100, kDown = 0x200, kLeft = 0x40, kRight = 0x80, kTriangle = 0x1000, kCross = 0x2000, kStart = 1;
        constexpr uint32_t kWhite = 0x7f727272, kChosen = 0x7f4cd9f3, kGrey = 0x7f333333; // the game's own three

        enum class Page
        {
            None,
            Video,
            Cheats,
            Quit
        };
        enum VideoRow
        {
            Mode,
            Resolution,
            RenderScale,
            AntiAliasing,
            Smoothing,
            Widescreen,
            WideHud,
            FrameRate,
            Apply,
            VideoRows
        };
        constexpr float kRenderScales[] = {0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 4.0f};
        constexpr int kAntiAliasings[] = {0, 2, 4, 8}, kSmoothings[] = {0, 1, 2, 4, 8, 16}, kFrameRates[] = {0, -1, 120, 144, 240};

        struct State
        {
            Menu menu = Menu::None;
            int entry = 0; // the port's row chosen: 0 none; Options: 1 Video, 2 Cheats; main and pause menus: 1 Quit Game
            bool quit = false; // Quit Game confirmed
            Page page = Page::None;
            int row = 0;
            uint32_t held = 0;
            uint32_t frame = 0, repeatAt = 0;
            bool releasing = false; // buttons that closed a page, kept from the game until they are up
            video::Settings edited;
            std::string status;
        } g;

        // The main and pause menus' rows are records of 0x220 bytes one after the other: +0x74 bit 0 shown, +0xe4 the height (of
        // 448; of 1 in the pause menu), +0x12c the text's name ("mainMenuOnline", "inGameExit"). 0x2af700 points at the chosen one.
        constexpr uint32_t kFocus = 0x2af700, kRecord = 0x220;
        bool menuRow(const uint8_t *rdram, uint32_t record, Menu menu)
        {
            if (record < 0x100000u || record > 0x1fff000u || !(read32(rdram, record + 0x74) & 1u))
                return false;
            const uint32_t name = read32(rdram, record + 0x12c);
            const char *const wanted = menu == Menu::Main ? "mainMenu" : "inGame";
            return name >= 0x100000u && name < 0x1fff000u && std::strncmp(reinterpret_cast<const char *>(rdram + name), wanted, std::strlen(wanted)) == 0;
        }
        struct Rows
        {
            bool first = false, last = false; // the game's chosen row is its first, its last
            float chosen = 0, quit = 0;       // heights, of 448: the chosen row's and Quit Game's
        };
        Rows rowsOf(const uint8_t *rdram, Menu menu)
        {
            if (menu == Menu::Options)
            {
                const uint32_t row = read32(rdram, kOptionsRow);
                return {row == 0, row >= 5, 0, 0};
            }
            const float unit = menu == Menu::Main ? 1.0f : 448.0f, step = menu == Menu::Main ? 40.0f : 22.4f;
            const uint32_t focus = read32(rdram, kFocus);
            uint32_t last = focus;
            for (int i = 0; i < 12 && menuRow(rdram, last + kRecord, menu); ++i)
                last += kRecord;
            return {!menuRow(rdram, focus - kRecord, menu), last == focus, readFloat(rdram, focus + 0xe4) * unit,
                    readFloat(rdram, last + 0xe4) * unit + step};
        }
        video::Shared shared() { return menuHooks.shared ? menuHooks.shared() : video::Shared{}; }

        // ---- The Video page ------------------------------------------------------------------------------------------
        template <class T, size_t N> T stepped(const T (&list)[N], T value, int way)
        {
            int at = 0;
            for (int i = 0; i < static_cast<int>(N); ++i)
                if (std::fabs(static_cast<double>(list[i]) - static_cast<double>(value)) < std::fabs(static_cast<double>(list[at]) - static_cast<double>(value)))
                    at = i;
            return list[std::clamp(at + way, 0, static_cast<int>(N) - 1)];
        }
        int shapeOf(const video::Settings &s) // 0 off, 1 16:10, 2 16:9, 3-5 21:9, 32:9, 48:9
        {
            if (!s.widescreen)
                return 0;
            return s.widescreenUltrawide >= 1 && s.widescreenUltrawide <= 3 ? 2 + s.widescreenUltrawide : s.widescreen16x10 ? 1 : 2;
        }
        void stepVideo(int way)
        {
            video::Settings &s = g.edited;
            switch (g.row)
            {
            case Mode: s.mode = static_cast<video::WindowMode>((static_cast<int>(s.mode) + 3 + way) % 3); break;
            case Resolution:
                if (const auto sizes = shared().resolutions; s.mode != video::WindowMode::Borderless && !sizes.empty())
                {
                    const int n = static_cast<int>(sizes.size());
                    const int at = static_cast<int>(std::find(sizes.begin(), sizes.end(), std::pair{s.width, s.height}) - sizes.begin());
                    const auto &size = sizes[static_cast<size_t>(at == n ? (way > 0 ? 0 : n - 1) : std::clamp(at + way, 0, n - 1))];
                    s.width = size.first;
                    s.height = size.second;
                }
                break;
            case RenderScale: s.renderScale = stepped(kRenderScales, s.renderScale, way); break;
            case AntiAliasing: s.antiAliasing = stepped(kAntiAliasings, s.antiAliasing, way); break;
            case Smoothing: s.textureSmoothing = stepped(kSmoothings, s.textureSmoothing, way); break;
            case Widescreen:
            {
                const int to = std::clamp(shapeOf(s) + way, 0, 5);
                s.widescreen = to != 0;
                s.widescreen16x10 = to == 1;
                s.widescreenUltrawide = to >= 3 ? to - 2 : 0;
                break;
            }
            case WideHud:
                if (shapeOf(s) >= 3)
                    s.widescreenHud16x9 = !s.widescreenHud16x9;
                break;
            case FrameRate:
            {
                const int *at = std::find(std::begin(kFrameRates), std::end(kFrameRates), s.frameRate);
                const int i = at == std::end(kFrameRates) ? 0 : static_cast<int>(at - kFrameRates);
                s.frameRate = kFrameRates[std::clamp(i + way, 0, static_cast<int>(std::size(kFrameRates)) - 1)];
                break;
            }
            default: return;
            }
            g.status.clear();
        }
        std::string videoValue(int row, const video::Settings &s)
        {
            char text[48];
            switch (row)
            {
            case Mode: return s.mode == video::WindowMode::Fullscreen ? "Fullscreen" : s.mode == video::WindowMode::Borderless ? "Borderless" : "Windowed";
            case Resolution:
            {
                const bool monitor = s.mode == video::WindowMode::Borderless;
                const auto size = monitor ? shared().monitor : std::pair{s.width, s.height};
                std::snprintf(text, sizeof(text), "%d x %d", size.first, size.second);
                return text;
            }
            case RenderScale: std::snprintf(text, sizeof(text), "%d%%", static_cast<int>(std::lround(s.renderScale * 100.0f))); return text;
            case AntiAliasing: return s.antiAliasing ? std::to_string(s.antiAliasing) + "x" : "Off";
            case Smoothing: return s.textureSmoothing == 0 ? "Off" : s.textureSmoothing == 1 ? "Trilinear" : std::to_string(s.textureSmoothing) + "x";
            case Widescreen:
            {
                static const char *const shapes[] = {"Off", "16:10", "16:9", "21:9", "32:9", "48:9"};
                return shapes[shapeOf(s)];
            }
            case WideHud: return shapeOf(s) >= 3 && s.widescreenHud16x9 ? "16:9 area" : "Edges";
            case FrameRate: return s.frameRate == 0 ? "60" : s.frameRate == -1 ? "Monitor" : s.frameRate < 0 ? "Unlimited" : std::to_string(s.frameRate);
            default: return "";
            }
        }

        // ---- Input ---------------------------------------------------------------------------------------------------
        void open(Page page)
        {
            g.page = page;
            g.row = 0;
            g.status.clear();
            if (page == Page::Video)
                g.edited = shared().applied;
        }
        void pageInput(uint32_t pressed)
        {
            const int rows = g.page == Page::Video ? static_cast<int>(VideoRows) : g.page == Page::Quit ? 2 : static_cast<int>(kCheats);
            if (pressed & kTriangle)
            {
                g.page = Page::None;
                return;
            }
            if (pressed & kUp)
                g.row = (g.row + rows - 1) % rows;
            if (pressed & kDown)
                g.row = (g.row + 1) % rows;
            const bool cross = (pressed & kCross) != 0;
            if (g.page == Page::Quit)
            {
                if (cross && g.row == 1)
                    g.quit = true;
                else if (cross)
                    g.page = Page::None;
                return;
            }
            const int way = pressed & kRight ? 1 : pressed & kLeft ? -1 : 0;
            if (!way && !cross)
                return;
            if (g.page == Page::Video)
            {
                if (g.row != Apply)
                    stepVideo(way ? way : 1);
                else if (cross && menuHooks.post && shared().open)
                {
                    menuHooks.post(g.edited, true);
                    g.status = "Applied and saved";
                }
            }
            else if (const Cheat c = static_cast<Cheat>(g.row); c == Experience)
                setCheat(c, cross && cheat(c) == kExperience[3] ? kExperience[0] : stepped(kExperience, cheat(c), way ? way : 1));
            else
                setCheat(c, way ? way > 0 : !cheat(c));
        }

        // Both players' buttons and left sticks, once per update of the records.
        void input(uint8_t *rdram)
        {
            uint32_t now = 0;
            for (uint32_t p = 0; p < 2; ++p)
            {
                const uint32_t record = kPads + p * 0x28;
                now |= read16(rdram, record + 0x10);
                const float x = readFloat(rdram, record + 8), y = readFloat(rdram, record + 0xc); // the left stick
                if (std::fabs(x) > 0.6f && std::fabs(x) > std::fabs(y))
                    now |= x > 0 ? kRight : kLeft;
                else if (std::fabs(y) > 0.6f)
                    now |= y > 0 ? kDown : kUp;
            }
            uint32_t pressed = now & ~g.held;
            const uint32_t frame = read32(rdram, kGp + 0x1f18), ways = kUp | kDown | kLeft | kRight;
            if (static const bool trace = env("ROTK_PAD_TRACE") != nullptr; trace && now != g.held)
                std::printf("[rotk:pad] frame %u: %04x sticks %.2f %.2f, options row %u, the port's %d\n", frame, now, readFloat(rdram, kPads + 8),
                            readFloat(rdram, kPads + 0xc), read32(rdram, kOptionsRow), g.entry);
            if (pressed & ways)
                g.repeatAt = frame + 24;
            else if ((now & ways) && static_cast<int32_t>(frame - g.repeatAt) >= 0) // held: again, six times a second
            {
                pressed |= now & ways;
                g.repeatAt = frame + 10;
            }
            g.held = now;

            bool take = false; // the records emptied: the game sees no pad
            if (const Menu menu = menuOf(rdram); menu != g.menu)
            {
                g.menu = menu;
                g.entry = 0;
                g.page = Page::None;
            }
            if (g.menu == Menu::None)
            {
                g.releasing = g.releasing && now;
                take = g.releasing;
            }
            else if (g.page != Page::None)
            {
                pageInput(pressed);
                g.releasing = true;
                take = true;
            }
            else if (g.entry == 0 && g.releasing && now)
                take = true;
            else
            {
                g.releasing = false;
                const Rows rows = rowsOf(rdram, g.menu);
                const int entries = g.menu == Menu::Options ? 2 : 1;
                if (g.entry == 0)
                {
                    // Past the game's last row (the next is its first), and before its first.
                    if ((pressed & kDown) && rows.last)
                        g.entry = 1;
                    else if ((pressed & kUp) && rows.first)
                    {
                        g.entry = entries;
                        return; // the game goes to its last row by itself
                    }
                    take = g.entry != 0;
                }
                else
                {
                    take = true;
                    if (pressed & kUp)
                        --g.entry;
                    else if ((pressed & kDown) && ++g.entry > entries)
                    {
                        g.entry = 0;
                        return; // the game goes to its first row by itself
                    }
                    else if (pressed & kCross)
                        open(g.menu != Menu::Options ? Page::Quit : g.entry == 1 ? Page::Video : Page::Cheats);
                    else if (pressed & (kTriangle | kStart))
                        return; // the game leaves the screen
                }
                g.releasing = take;
            }
            if (take)
                for (uint32_t p = 0; p < 2; ++p)
                    std::memset(rdram + ((kPads + p * 0x28) & kMask), 0, 0x14);
        }

        // 0x137320(): reads both pads into their records.
        void updatePads(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            callOriginal(func_0x137320, rdram, ctx, rt);
            ctx->pc = ra;
            input(rdram);
        }

        // ---- Drawing -------------------------------------------------------------------------------------------------
        constexpr float kLabelX = 52.0f, kValueX = 260.0f;
        constexpr float kEntryY[] = {352.0f, 387.0f}, kDifficultyY = 317.0f; // the game's rows are 35 apart, 70 between groups

        void drawPage(const uint8_t *rdram)
        {
            drawRectangle(0, 0, 512, 448, 0x80000000u);
            if (g.page == Page::Quit)
            {
                drawText(rdram, Font::Title, "quit game", 256, 110, 2.3f, kChosen, 0);
                drawText(rdram, Font::Text, g.menu == Menu::Pause ? "Close the game? This level's progress will be lost." : "Close the game?", 256, 180, 0.7f, kWhite, 0);
                drawText(rdram, Font::Text, "No", 256, 232, 0.8f, g.row == 0 ? kChosen : kWhite, 0);
                drawText(rdram, Font::Text, "Yes", 256, 264, 0.8f, g.row == 1 ? kChosen : kWhite, 0);
                drawText(rdram, Font::Text, "Cross: choose    Triangle: back", 256, 404, 0.5f, kGrey, 0);
                return;
            }
            const bool videoPage = g.page == Page::Video;
            drawText(rdram, Font::Title, videoPage ? "video" : "cheats", 256, 27, 2.3f, kChosen, 0);
            const float top = 88.0f, step = videoPage ? 32.0f : 40.0f;
            const auto row = [&](int i, const char *label, const std::string &value, bool available = true)
            {
                const float y = top + static_cast<float>(i) * step;
                const uint32_t colour = !available ? kGrey : i == g.row ? kChosen : kWhite;
                drawText(rdram, Font::Text, label, kLabelX, y, 0.62f, colour);
                drawText(rdram, Font::Text, value, kValueX + 40, y, 0.62f, colour);
                if (i == g.row)
                    drawOptionsPointer(y - 10);
            };
            if (videoPage)
            {
                if (!shared().open)
                {
                    drawText(rdram, Font::Text, "Not available in this run.", 256, top, 0.62f, kWhite, 0);
                    return;
                }
                static const char *const labels[VideoRows] = {"Window", "Resolution", "Render scale", "Anti-aliasing", "Texture smoothing",
                                                              "Widescreen", "HUD position", "Frame rate", "Apply and save"};
                for (int i = 0; i < VideoRows; ++i)
                    row(i, labels[i], videoValue(i, g.edited), i != WideHud || shapeOf(g.edited) >= 3);
            }
            else
                for (int i = 0; i < kCheats; ++i)
                {
                    const Cheat c = static_cast<Cheat>(i);
                    row(i, cheatName(c), c == Experience ? "x" + std::to_string(cheat(c)) : cheat(c) ? "On" : "Off");
                }
            if (!g.status.empty())
                drawText(rdram, Font::Text, g.status, 456, top + Apply * step, 0.55f, kWhite, 1);
            drawText(rdram, Font::Text, "Left and Right: change    Cross: choose    Triangle: back", 256, 404, 0.5f, kGrey, 0);
        }
    }

    void drawMenu(uint8_t *rdram)
    {
        const Menu menu = menuOf(rdram);
        if (menu == Menu::None || menu != g.menu)
            return moveMenuPointer(Menu::None, 0, 0);
        const Rows rows = rowsOf(rdram, menu);
        if (menu == Menu::Options)
            moveMenuPointer(menu, kDifficultyY, g.entry ? kEntryY[g.entry - 1] - kDifficultyY : 0.0f);
        else
            moveMenuPointer(menu, rows.chosen, g.entry ? rows.quit - rows.chosen : 0.0f);
        if (g.page != Page::None)
            return drawPage(rdram);
        if (menu == Menu::Main)
        {
            drawText(rdram, Font::Title, "quit game", 104.4f, rows.quit + 2, 1.5f, 0x7f000000u);
            drawText(rdram, Font::Title, "quit game", 102.4f, rows.quit, 1.5f, g.entry ? kChosen : kWhite);
            return;
        }
        if (menu == Menu::Pause)
        {
            drawText(rdram, Font::Text, "Quit Game", 192.0f, rows.quit, 0.7f, g.entry ? kChosen : kWhite);
            return;
        }
        static const char *const names[] = {"video", "cheats"};
        for (int i = 0; i < 2; ++i)
            drawText(rdram, Font::Title, names[i], kLabelX, kEntryY[i], 1.5f, g.entry == i + 1 ? kChosen : kWhite);
    }

    Menu menuOf(const uint8_t *rdram)
    {
        const uint32_t state = read32(rdram, kGp - 0x3074);
        if (state == 5 || state == 0x1770) // from the main menu, from the pause menu
            return Menu::Options;
        const Menu menu = state == 0x11 ? Menu::Main : state == 0xd05 ? Menu::Pause : Menu::None;
        return menu != Menu::None && menuRow(rdram, read32(rdram, kFocus), menu) ? menu : Menu::None;
    }

    bool takeQuitRequest() { return std::exchange(g.quit, false); }

    void installMenu(bozo::port::Registry &registry) { registry.registerFunction(0x137320, updatePads); }
}
