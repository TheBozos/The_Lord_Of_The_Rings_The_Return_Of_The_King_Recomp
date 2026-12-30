// Return of the King on BozoEngine's free host (after TLOTR_TTA_Recomp's runtime/tta_main.cpp, The Bozos). rotk-headless
// runs the recompiled game without a window for --frames game frames (0: until it ends) and reports how it went. rotk
// (ROTK_WITH_WINDOW) runs it in a window, in real time, with the PC's pads and sound; --headless there behaves as
// rotk-headless.
#include "bozo/app/frame_pacer.h"
#include "bozo/ee/dispatcher.h"
#include "bozo/host/free_host.h"
#include "bozo/render/renderer.h"
#include "rotk_audio.h"
#include "rotk_functions.h"
#include "rotk_loader.h"
#include "rotk_port.h"
#include "rotk_remote.h"
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

#ifdef ROTK_WITH_WINDOW
#include "bozo/app/app.h"
#include "bozo/app/audio_device.h"
#include "bozo/app/device_pad.h"
#include "bozo/app/video_settings.h"
#include "bozo/app/window.h"
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_messagebox.h>
#endif

namespace
{
    // The folder of this executable ("" when unknown). This and useStagedFolder are TLOTR_TTA_Recomp's (The Bozos).
    std::filesystem::path executableFolder()
    {
#ifdef _WIN32
        std::wstring buffer(32768, L'\0');
        const DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (n == 0 || n >= buffer.size())
            return {};
        buffer.resize(n);
        return std::filesystem::path(buffer).parent_path();
#else
        std::error_code ec;
        const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", ec);
        return ec ? std::filesystem::path() : self.parent_path();
#endif
    }

    // A game folder staged by tools/rotk_build.py (the release's launcher builds it on the player's machine) holds what
    // the build's absolute paths name in a developer's tree: the ELF, disc.iso, rotk_symbols.txt, textures/ and
    // meshes/ beside the executable. Each is taken from there when present, so the folder can be moved; the command
    // line (--elf, --iso, --symbols) and ROTK_TEXTURE_DIR / ROTK_MESH_DIR still come first.
    void useStagedFolder(bozo::host::FreeOptions &options)
    {
        const std::filesystem::path here = executableFolder();
        if (here.empty())
            return;
        std::error_code ec;
        // Only a folder the stage step made (it writes rotk_build.json): a developer's build folder has files of the
        // same names that are not these (build/bozo/rotk_symbols.txt is bozo-recomp's own output).
        if (!std::filesystem::exists(here / "rotk_build.json", ec))
            return;
        const auto has = [&](const char *name) { return std::filesystem::exists(here / name, ec); };
        if (has("SLUS_207.70"))
            options.elf = (here / "SLUS_207.70").string();
        if (has("disc.iso"))
            options.iso = (here / "disc.iso").string();
        if (has("rotk_symbols.txt"))
            options.symbolMap = (here / "rotk_symbols.txt").string();
        const auto setFolder = [&](const char *variable, const char *name, const char *index)
        {
            const char *set = std::getenv(variable);
            if ((set && *set) || !std::filesystem::exists(here / name / index, ec))
                return;
            const std::string value = (here / name).string();
#ifdef _WIN32
            _putenv_s(variable, value.c_str());
#else
            setenv(variable, value.c_str(), 0);
#endif
        };
        setFolder("ROTK_TEXTURE_DIR", "textures", "index.txt");
        setFolder("ROTK_MESH_DIR", "meshes", "meshes.idx");
    }

    void writeFile(const std::string &path, const void *data, size_t size)
    {
        if (FILE *out = std::fopen(path.c_str(), "wb"))
        {
            std::fwrite(data, 1, size, out);
            std::fclose(out);
        }
    }
}

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IOLBF, 1 << 16);
    bozo::host::FreeOptions options;
    options.framePeriodCycles = 294912000 / 60;
    options.elf = ROTK_DEFAULT_ELF;
    options.symbolMap = ROTK_SYMBOL_MAP;
    options.iso = ROTK_DEFAULT_ISO;
    options.printGameOutput = true;
    useStagedFolder(options);
    // The game waits for EA's sound driver (compiled, rotk_audio.cpp) to answer commands before its first frame.
    options.advanceLibrariesWhileStalled = true;
    bool window = false;
    bool remote = false; // --remote: another program plays (rotk_remote.h)
    bool hidden = false; // --hidden: a test in real time, nothing shown and nothing of the player's settings used
#ifdef ROTK_WITH_WINDOW
    window = true;
    bozo::app::setIdentity({"The Return of the King", "The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp",
                            "tlotr-rotk-recomp", "SLUS_207.70"});
    bozo::app::WindowOptions windowOptions;
    windowOptions.title = "The Return of the King - BozoEngine";
    windowOptions.width = 960;
    windowOptions.height = 720;
#endif
    options.frames = window ? 0 : 600;
    std::string dumpRam, recordAudio; // --record-audio FILE: the mixed sound, raw 16-bit stereo at 48 kHz, for tests
    int level = -1, player = -1; // --level 0..17, --player 0..8: a test's first level (rotk_port.cpp)
    for (int i = 1; i < argc; ++i)
    {
        const std::string a = argv[i];
        const bool more = i + 1 < argc;
        if (a == "--frames" && more)
            options.frames = std::stoul(argv[++i]);
        else if (a == "--pad-script" && more)
            options.padScript = argv[++i];
        else if (a == "--pad-script2" && more)
            options.playerScripts[0] = argv[++i];
        else if (a == "--card-dir" && more)
            options.cardDir = argv[++i];
        else if (a == "--elf" && more)
            options.elf = argv[++i];
        else if (a == "--iso" && more)
            options.iso = argv[++i];
        else if (a == "--symbols" && more)
            options.symbolMap = argv[++i];
        else if (a == "--load-state" && more)
            options.loadState = argv[++i];
        else if (a == "--save-state" && more)
            options.saveState = argv[++i];
        else if (a == "--save-state-at" && more)
            options.saveStateFrame = std::stoul(argv[++i]);
        else if (a == "--dump-ram" && more)
            dumpRam = argv[++i];
        else if (a == "--record-audio" && more)
            recordAudio = argv[++i];
        else if (a == "--profile-io")
            options.profileIo = true;
        else if (a == "--skip-movies")
            rotk::setSkippableMovies(true);
        else if (a == "--game-option" && more)
            rotk::addGameOption(argv[++i]);
        else if (a == "--level" && more)
            level = std::stoi(argv[++i]);
        else if (a == "--win-at" && more)
            rotk::setWinFrame(std::stoul(argv[++i]));
        else if (a == "--player" && more)
            player = std::stoi(argv[++i]);
        else if (a == "--hidden")
            hidden = true;
        else if (a == "--remote")
            remote = true;
        else if (a == "--headless")
            window = false;
#ifdef ROTK_WITH_WINDOW
        else if (a == "--capture-dir" && more)
            windowOptions.captureDir = argv[++i];
        else if (a == "--capture-frame" && more)
            windowOptions.captureFrames.push_back(std::stoull(argv[++i]));
        else if (a == "--window-size" && more) // WxH
            std::sscanf(argv[++i], "%dx%d", &windowOptions.width, &windowOptions.height);
        else if (a == "--fullscreen")
            windowOptions.fullscreen = true;
#endif
        else
        {
            std::fprintf(stderr, "Usage: rotk [--frames N] [--headless] [--hidden] [--elf FILE] [--iso FILE] [--symbols FILE]\n"
                                 "            [--card-dir DIR] [--pad-script FILE] [--pad-script2 FILE] [--dump-ram FILE] [--record-audio FILE]\n"
                                 "            [--capture-dir DIR] [--capture-frame N] [--window-size WxH] [--fullscreen] [--skip-movies] [--game-option NAME]\n"
                                 "            [--level N] [--player N] [--win-at FRAME] [--remote]\n"
                                 "            [--profile-io] [--load-state FILE] [--save-state FILE --save-state-at FRAME]\n");
            return a == "--help" ? 0 : 2;
        }
    }

    rotk::setFirstLevel(level, player);
    const bool scripted = !options.padScript.empty() || remote;
    const auto fail = [&](const std::string &message)
    {
        std::fprintf(stderr, "%s\n", message.c_str());
#ifdef ROTK_WITH_WINDOW
        if (window && !scripted && !hidden)
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "The Return of the King", message.c_str(), nullptr);
#endif
        return 2;
    };
    std::error_code ec;
    if (!std::filesystem::is_regular_file(options.iso, ec))
        return fail("The disc image was not found:\n  " + options.iso +
                    "\n\nGive the path of your own copy of the game (SLUS-20770) with --iso FILE.");
    if (!std::filesystem::is_regular_file(options.elf, ec))
        return fail("The game's executable was not found:\n  " + options.elf +
                    "\n\nExtract the disc first (scripts/extract_iso.sh <iso>), or give it with --elf FILE.");

    // ROTK_DETERMINISTIC=1: the window build on the game's clock, as rotk-headless (reproducible captures).
    const bool deterministic = std::getenv("ROTK_DETERMINISTIC") != nullptr;
    options.realTime = window && !deterministic;
#ifdef ROTK_WITH_WINDOW
    rotk::wideHooks.shown = [](float aspect) { bozo::app::setPictureAspect(aspect); };
    if (window && !scripted && !deterministic && !hidden)
    {
        bozo::app::video::offerWidescreen(true);
        bozo::app::video::offerWidescreen16x10(true);
        bozo::app::video::offerWidescreenUltrawide(true);
        bozo::app::video::loadAtStartup(windowOptions.width, windowOptions.height);
        windowOptions.videoSettings = true;
        // The Video tab's shapes (rotk_wide.cpp).
        rotk::wideHooks.aspect = [] { return bozo::app::video::widescreenAspect(bozo::app::video::shared().applied); };
        rotk::wideHooks.hud16x9 = [] { return bozo::app::video::shared().applied.widescreenHud16x9; };
        // The same settings in the game's own Options screen (rotk_menu.cpp), and the cheats kept between runs.
        rotk::menuHooks = {bozo::app::video::shared, bozo::app::video::post};
        rotk::loadCheats((bozo::app::userDirectory() / "cheats.ini").string());
        // A played game keeps its memory cards on disk; tests use fresh cards in memory unless given --card-dir.
        if (options.cardDir.empty())
            if (char *pref = SDL_GetPrefPath("TheBozos", "The Return of the King"))
            {
                options.cardDir = std::string(pref) + "cards";
                SDL_free(pref);
            }
    }
    // A test never shows anything on the player's screen, takes the focus or makes a sound.
    if (scripted || deterministic || hidden)
    {
        SDL_SetHint(SDL_HINT_WINDOW_ACTIVATE_WHEN_SHOWN, "0");
        windowOptions.hidden = true;
        windowOptions.captureScene = true;
        // The Options screen's Video page in a test: settings of the test's own, applied to nothing but the picture's shape.
        static bozo::app::video::Shared tested{{.width = 1280, .height = 720}, {{960, 720}, {1280, 720}, {1920, 1080}}, {1920, 1080}, 60, true};
        rotk::menuHooks = {[] { return tested; }, [](const bozo::app::video::Settings &s, bool) { tested.applied = s; }};
        rotk::wideHooks.aspect = [] { return bozo::app::video::widescreenAspect(tested.applied); };
        rotk::wideHooks.hud16x9 = [] { return tested.applied.widescreenHud16x9; };
        if (const char *rate = std::getenv("PS2X_FRAME_RATE"); rate && *rate)
            bozo::render::Renderer::instance().setFrameRate(std::atoi(rate));
    }
#endif
    options.gameTag = "SLUS-20770";
    bozo::host::FreeHost host(options);
    bozo::ee::Dispatcher d(host);
    rotk::installAudio(host.libraries(), d.runtime().memory.ram());
    host.libraries().cd.hostClock = options.realTime;
    host.libraries().mpegOptions = {.referenceLayout = false, .paced = false, .sdkNodata = true};
    d.setFunctions(rotk_function_table, rotk_function_count, rotk_resume_table, rotk_resume_count);
    bozo::port::Registry registry;
    rotk::install(d.runtime(), registry);
    host.stateSections()->add({"rotk", [](bozo::state::Archive &a) { rotk::audioState(a); rotk::twoDState(a); rotk::threeDState(a); },
                               [] { return rotk::audioUnsaveable(); }});
    std::string error;
    if (!host.setUp(d, rotk_external_table, rotk_external_count, &registry, error))
        return fail(error);

    bozo::app::FramePacer pacer;
    pacer.setPaced(options.realTime);
    std::atomic<uint64_t> captured{0}, presented{0};
    std::vector<uint64_t> holdAt;
    bool lockstep = false;
#ifdef ROTK_WITH_WINDOW
    if (window && deterministic)
    {
        holdAt = windowOptions.captureFrames;
        std::sort(holdAt.begin(), holdAt.end());
        windowOptions.onCaptured = [&](uint64_t frames) { captured.store(frames, std::memory_order_release); };
        lockstep = true;
        windowOptions.lockstep = true;
        windowOptions.vsync = false;
        windowOptions.onPresented = [&](uint64_t publishes) { presented.store(publishes, std::memory_order_release); };
    }
#endif
    rotk::RemotePad remotePad(host);
    if (remote)
        host.libraries().pad.input = &remotePad;
    rotk::DiscAhead discAhead(options.iso);
    host.onFrame = [&](uint64_t f, const R5900Context *ctx)
    {
        if (const auto &cd = host.libraries().cd; cd.streaming)
            discAhead.follow((static_cast<uint64_t>(cd.streamLbn) + cd.delivered) * bozo::libs::kSectorBytes);
        if (remote)
            remotePad.frame(f);
        if (rotk::takeQuitRequest()) // Quit Game, confirmed in the game's menus
            host.requestStop();
        if (static const double slow = rotk::env("ROTK_SLOW_TRACE") ? std::atof(rotk::env("ROTK_SLOW_TRACE")) : 0.0; slow > 0.0)
        {
            static auto from = std::chrono::steady_clock::now();
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - from).count();
            const auto &c = rotk::g_costs;
            if (ms >= slow)
                std::printf("[rotk:slow] frame %llu: %.1f ms (textures read %.1f, meshes read %.1f, meshes matched %.1f, groups %.1f, stills %.1f, "
                            "the 3D's draws %.1f)\n", (unsigned long long)f, ms, c[0], c[1], c[2], c[3], c[4], c[5]);
            std::fill(std::begin(rotk::g_costs), std::end(rotk::g_costs), 0.0);
            pacer.frameEnd();
            from = std::chrono::steady_clock::now();
        }
        else
            pacer.frameEnd();
        const auto hold = [](const std::atomic<uint64_t> &counter, uint64_t until)
        {
            const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (counter.load(std::memory_order_acquire) < until && std::chrono::steady_clock::now() < limit)
                std::this_thread::yield();
        };
        if (lockstep)
            hold(presented, bozo::render::Renderer::instance().publishes());
        if (std::binary_search(holdAt.begin(), holdAt.end(), f + 1))
            hold(captured, f + 1);
        if (f % 60 == 0 && !remote)
            std::printf("[rotk] frame=%llu pc=%x cycles=%llu\n", (unsigned long long)f, ctx->pc, (unsigned long long)d.now());
    };
#ifdef ROTK_WITH_WINDOW
    bozo::app::DevicePad devices;
    bozo::app::AudioOptions audioOptions;
    audioOptions.latencyMs = 64.0;
    audioOptions.maxQueueMs = 160.0;
    audioOptions.stats = rotk::env("ROTK_SLOW_TRACE") != nullptr;
    bozo::app::AudioDevice audio(audioOptions);
    if (window && !scripted && !hidden)
        host.libraries().pad.input = &devices;
    // A hidden window is silent; with SDL's own silent device (SDL_AUDIO_DRIVER=dummy) the queue still runs, and the
    // engine's statistics tell whether it ran dry.
    const char *driver = rotk::env("SDL_AUDIO_DRIVER");
    const bool sound = window && !scripted && !deterministic && (!hidden || (driver && std::strcmp(driver, "dummy") == 0));
#endif
    FILE *recording = recordAudio.empty() ? nullptr : std::fopen(recordAudio.c_str(), "wb");
    host.onAudio = [&](uint64_t, const int16_t *pcm, size_t count)
    {
        if (recording)
            std::fwrite(pcm, sizeof(int16_t) * 2, count, recording);
#ifdef ROTK_WITH_WINDOW
        if (sound)
            audio.push(pcm, count);
#endif
    };

    const auto run = [&]() -> int
    {
#ifdef ROTK_WITH_WINDOW
        if (sound)
            audio.open();
#endif
        uint64_t frames = 0;
        try
        {
            frames = host.run();
        }
        catch (const std::exception &e)
        {
            std::fprintf(stderr, "[rotk] native failure: %s\n", e.what());
            if (!dumpRam.empty())
                writeFile(dumpRam, d.runtime().memory.ram(), 32u << 20);
            return 1;
        }
        std::printf("[rotk] frames=%llu end=%s\n", (unsigned long long)frames, host.endReason().c_str());
        if (!dumpRam.empty())
            writeFile(dumpRam, d.runtime().memory.ram(), 32u << 20);
        const auto &stats = host.stats();
        std::printf("[rotk] compatibility: %llu register accesses, %llu unknown; %llu native VU0 calls\n",
                    (unsigned long long)stats.ioAccesses, (unsigned long long)stats.ioUnknown, (unsigned long long)stats.vu0Calls);
        std::printf("[rotk] calls: %llu kernel, %llu library, %llu port overrides\n", (unsigned long long)stats.kernelCalls,
                    (unsigned long long)stats.libraryCalls, (unsigned long long)stats.overrideCalls);
        std::vector<std::pair<uint64_t, std::string>> byName;
        for (const auto &[name, count] : stats.libraryByName)
            byName.emplace_back(count, name);
        std::sort(byName.rbegin(), byName.rend());
        for (const auto &[count, name] : byName)
            std::printf("[rotk:lib] %10llu %s\n", (unsigned long long)count, name.c_str());
        for (const auto &[site, counts] : stats.ioSites)
            std::printf("[rotk:io] pc=%08x address=%08x reads=%llu writes=%llu %s\n", site.first, site.second,
                        (unsigned long long)counts[0], (unsigned long long)counts[1], host.functionAt(site.first).c_str());
        return host.endReason().rfind("FAULT:", 0) == 0 ? 1 : 0;
    };
#ifdef ROTK_WITH_WINDOW
    if (window)
    {
        bozo::app::Game game;
        game.run = run;
        game.stop = [&] { host.requestStop(); };
        game.framesEnded = [&] { return host.framesEnded(); };
        game.saveState = [&](int slot) { host.requestSave(bozo::app::stateSlotPath(slot)); };
        game.loadState = [&](int slot) { host.requestLoad(bozo::app::stateSlotPath(slot)); };
        host.onStateMessage = [](bool, const std::string &message)
        {
            std::fprintf(stderr, "[state] %s\n", message.c_str());
            bozo::app::notify(message);
        };
        return bozo::app::runWindow(windowOptions, game, &devices);
    }
#endif
    return run();
}
