// Return of the King's frames on BozoEngine's renderer. The game builds one VIF1 chain a frame and sends it to VU1 and
// the GS; there is neither here. What it draws is taken natively at the game functions that build the chain, and the
// chain itself is never sent. The scheme is TLOTR_TTA_Recomp's (runtime/tta_render.cpp, The Bozos): the same engine
// family, one year older here (docs/RECOMP_NOTES.md "Rendering").
#include "rotk_port.h"

#include "bozo/libs/ipu_stream.h"
#include "bozo/render/movie.h"
#include "bozo/render/renderer.h"
#include "bozo/runtime_api.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace rotk
{
    namespace
    {
        // The graphics state's words, off the one gp.
        constexpr uint32_t kFrameCounter = kGp + 0x1f18;   // 0x144e00 counts the swaps here
        constexpr uint32_t kField = kGp + 0x1f16;          // u16: sceGsSyncV's field, inverted
        constexpr uint32_t kDisplayOff = kGp + 0x1bc0;     // u8: the swap does nothing while set
        constexpr uint32_t kVuStatistics = kGp - 0x7ab4;   // -> the VU1 programs' statistics (0x14b6e0, 0x147d80)
        constexpr uint32_t kChainStart = kGp + 0x16c0;     // the EE count when the chain was started (0x13f600)
        constexpr uint32_t kChainBusy = kGp + 0x16cc;      // 1 while the chain is being sent; its end handler clears it
        constexpr uint32_t kChainWrite = kGp + 0x16a4;     // -> where the chain's END tag goes
        constexpr uint32_t kPacketWrite = kGp + 0x16b0;    // -> where the frame's next packet data goes

        bool trace()
        {
            static const bool on = [] { const char *e = std::getenv("ROTK_RENDER_TRACE"); return e && *e == '1'; }();
            return on;
        }

        // The game's screen: 512 x 448 (0x144c90), drawn at the GS XYOFFSET origin (2048 - 256, 2048 - 224).
        bozo::render::Screen screen()
        {
            bozo::render::Screen s;
            s.width = 512.0f;
            s.height = 448.0f;
            s.originX = 2048.0f - 256.0f;
            s.originY = 2048.0f - 224.0f;
            return s;
        }

        std::mutex g_movieMutex;
        std::shared_ptr<const bozo::render::Texture> g_moviePicture;
        uint64_t g_movieVersion = 0;
        uint64_t g_movieShown = 0; // the picture version the last swap showed
        uint32_t g_movieIdle = 0;  // swaps since the last new picture

        // The latest picture sceMpegGetPicture handed the game (libmpeg's hook, on the game thread).
        void onMoviePicture(uint32_t, uint32_t width, uint32_t height, const uint8_t *rgba)
        {
            auto t = std::make_shared<bozo::render::Texture>();
            t->width = width;
            t->height = height;
            t->rgba.resize(static_cast<size_t>(width) * height);
            std::memcpy(t->rgba.data(), rgba, t->rgba.size() * 4);
            for (uint32_t &p : t->rgba)
                p |= 0xff000000u;
            t->key = 0x726f746b4d6f7669ull; // "rotkMovi"
            std::lock_guard<std::mutex> lock(g_movieMutex);
            t->version = ++g_movieVersion;
            g_moviePicture = std::move(t);
        }

        // ---- Still pictures ----------------------------------------------------------------------------------------
        // The front end's backgrounds: 512 x 448 ".ipu" pictures in memory. The one shown is *(*(gp+0xa54)) = {address,
        // bytes}; 0x2734f0, called by the frame end after each swap, decodes it on the IPU into the frame buffer about
        // to be drawn (0x143f50: one image transfer per macroblock). Natively it is that frame's first draw.
        std::shared_ptr<const bozo::render::Texture> g_still;
        uint32_t g_stillAddress = 0, g_stillBytes = 0;
        uint64_t g_stillHash = 0;

        uint64_t hashBytes(const uint8_t *p, size_t n)
        {
            uint64_t h = 0xcbf29ce484222325ull;
            for (; n >= 8; p += 8, n -= 8)
            {
                uint64_t v;
                std::memcpy(&v, p, 8);
                h = (h ^ v) * 0x100000001b3ull;
                h ^= h >> 29;
            }
            for (; n; ++p, --n)
                h = (h ^ *p) * 0x100000001b3ull;
            return h;
        }

        bool g_frameOpen = false;

        // A wider picture's sides beside a 4:3 still: the still mirrored at its edge, running into a blurred copy of it that
        // darkens outwards, so that the menus fill any shape.
        void drawStillSides()
        {
            const float squeeze = wideSqueeze();
            if (squeeze >= 1.0f)
                return;
            static std::shared_ptr<const bozo::render::Texture> soft;
            static uint64_t softOf = 0;
            if (!soft || softOf != g_still->key)
            {
                constexpr uint32_t kW = 24, kH = 21;
                auto t = std::make_shared<bozo::render::Texture>();
                t->width = kW;
                t->height = kH;
                t->rgba.resize(kW * kH);
                // Each texel the mean of an area three texels wide.
                const auto &in = *g_still;
                for (uint32_t y = 0; y < kH; ++y)
                    for (uint32_t x = 0; x < kW; ++x)
                    {
                        const auto span = [](uint32_t i, uint32_t n, uint32_t size)
                        { return std::pair{(i ? i - 1 : 0) * size / n, std::min(size, (i + 2) * size / n)}; };
                        const auto [x0, x1] = span(x, kW, in.width);
                        const auto [y0, y1] = span(y, kH, in.height);
                        uint64_t sum[3] = {}, n = 0;
                        for (uint32_t v = y0; v < y1; v += 2)
                            for (uint32_t u = x0; u < x1; u += 2, ++n)
                                for (int c = 0; c < 3; ++c)
                                    sum[c] += (in.rgba[v * in.width + u] >> (8 * c)) & 0xffu;
                        uint32_t p = 0xff000000u;
                        for (int c = 0; c < 3 && n; ++c)
                            p |= static_cast<uint32_t>(sum[c] / n) << (8 * c);
                        t->rgba[y * kW + x] = p;
                    }
                t->key = g_still->key ^ 0x726f746b536f6674ull; // "rotkSoft"
                soft = std::move(t);
                softOf = g_still->key;
            }
            bozo::render::Material material;
            material.depthTest = false;
            material.depthWrite = false;
            material.textureAlpha = false; // the vertices' alpha
            material.textureFunction = bozo::render::Material::TextureFunction::Modulate;
            material.clampU = material.clampV = true;
            static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            const float reach = 0.5f * (1.0f - squeeze) / squeeze; // a side's width, in pictures
            constexpr float kStep = 1.0f / 32.0f;
            const auto fold = [](float u) { u = std::fmod(u, 2.0f); return u > 1.0f ? 2.0f - u : u; };
            for (const bool sharp : {false, true})
            {
                std::vector<bozo::render::Vertex> quads;
                for (const float side : {-1.0f, 1.0f})
                    for (float at = 0.0f; at < reach; at += kStep)
                    {
                        bozo::render::Vertex corner[4];
                        for (int i = 0; i < 4; ++i)
                        {
                            const float d = (i & 1) ? std::min(at + kStep, reach) : at;
                            corner[i].x = 2048.0f + side * 512.0f * squeeze * (0.5f + d);
                            corner[i].y = 1824.0f + 448.0f * static_cast<float>(i >> 1);
                            corner[i].u = side < 0.0f ? fold(d) : 1.0f - fold(d);
                            corner[i].v = static_cast<float>(i >> 1);
                            const auto light = static_cast<uint32_t>(128.0f * std::max(0.35f, 1.0f - 1.1f * d));
                            const auto alpha = static_cast<uint32_t>(sharp ? 128.0f * std::max(0.0f, 1.0f - 14.0f * d) : 128.0f);
                            corner[i].rgba = light * 0x10101u | alpha << 24;
                        }
                        for (const int k : {0, 1, 2, 1, 3, 2})
                            quads.push_back(corner[k]);
                    }
                material.blend = sharp ? bozo::render::Material::Blend::Alpha : bozo::render::Material::Blend::Opaque;
                const auto &picture = sharp ? g_still : soft;
                material.tex0 = picture->key;
                bozo::render::Renderer::instance().draw(material, identity, quads.data(), static_cast<uint32_t>(quads.size()), picture);
            }
        }

        // The films are 1.85:1 between black bars in a 4:3 picture. A wider one shows them larger, the bars cut, while the
        // bars hold nothing. Looked at in every picture: one with something there keeps the whole picture until the film
        // is next all black. The boot's film starts with a logo over the whole height: whole until then too.
        float g_movieZoom = 1.0f;
        void frameMovie(const bozo::render::Texture &t, bool started)
        {
            static bool barred = false, first = true;
            if (started)
                barred = !std::exchange(first, false);
            const auto dark = [&](uint32_t y0, uint32_t y1)
            {
                for (uint32_t y = y0; y < y1; y += 3)
                    for (uint32_t x = 0; x < t.width; x += 5)
                        if (const uint32_t p = t.rgba[y * t.width + x]; (p & 0xffu) >= 40u || ((p >> 8) & 0xffu) >= 40u || ((p >> 16) & 0xffu) >= 40u)
                            return false;
                return true;
            };
            const uint32_t bar = t.height / 8;
            const bool bars = dark(0, bar) && dark(t.height - bar, t.height);
            barred = bars && (barred || dark(bar, t.height - bar));
            g_movieZoom = barred ? std::min(4.0f / 3.0f, 1.0f / wideSqueeze()) : 1.0f;
        }

        // The still as the frame's first draw, as the console decodes it into the frame buffer: as the renderer's backdrop,
        // behind the frame, the additive draws over it (the level-up flash) hid it in black squares.
        void drawStill()
        {
            if (!g_still || !g_frameOpen || g_movieIdle < 8) // a movie's picture is the backdrop
                return;
            bozo::render::Material material;
            material.blend = bozo::render::Material::Blend::Opaque;
            material.depthTest = false;
            material.depthWrite = false;
            material.tex0 = g_still->key;
            material.textureAlpha = false;
            material.textureFunction = bozo::render::Material::TextureFunction::Decal;
            material.clampU = material.clampV = true;
            drawStillSides();
            static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            bozo::render::Vertex corner[4];
            for (int i = 0; i < 4; ++i)
            {
                corner[i].x = wideX(1792.0f + 512.0f * static_cast<float>(i & 1));
                corner[i].y = 1824.0f + 448.0f * static_cast<float>(i >> 1);
                corner[i].u = static_cast<float>(i & 1);
                corner[i].v = static_cast<float>(i >> 1);
                corner[i].rgba = 0x80808080u;
            }
            const bozo::render::Vertex quad[6] = {corner[0], corner[1], corner[2], corner[1], corner[3], corner[2]};
            bozo::render::Renderer::instance().draw(material, identity, quad, 6u, g_still);
        }

        void updateStill(const uint8_t *rdram)
        {
            const uint32_t request = read32(rdram, kGp + 0xa54);
            const uint32_t at = read32(rdram, request) & kMask, bytes = read32(rdram, request + 4);
            if (!at)
            {
                g_still = nullptr;
                g_stillAddress = 0;
                return;
            }
            const uint32_t size = std::min(bytes, 0x2000000u - at);
            const uint64_t hash = hashBytes(rdram + at, size);
            if (g_still && at == g_stillAddress && bytes == g_stillBytes && hash == g_stillHash)
                return;
            const CostTimer timer(Cost::Still);
            g_stillAddress = at;
            g_stillBytes = bytes;
            g_stillHash = hash;
            g_still = nullptr;
            // This game's header counts the bytes after its first 8; BozoEngine (0.7.106) reads the count as the whole
            // file's and would cut the end code off, so it is given one that is.
            std::vector<uint8_t> file(rdram + at, rdram + at + size);
            if (size >= 16)
            {
                const uint32_t whole = read32(rdram, at + 4) + 8;
                std::memcpy(file.data() + 4, &whole, 4);
            }
            bozo::libs::IpuStream stream;
            if (!stream.open(file.data(), file.size()))
            {
                std::fprintf(stderr, "[rotk:render] the picture at 0x%x (%u bytes) is not an IPU stream%s\n", at, bytes,
                             bozo::libs::IpuStream::available() ? "" : ": this build's FFmpeg has no IPU decoder");
                return;
            }
            auto t = std::make_shared<bozo::render::Texture>();
            t->width = static_cast<uint32_t>(stream.width());
            t->height = static_cast<uint32_t>(stream.height());
            t->rgba.resize(static_cast<size_t>(t->width) * t->height);
            if (!stream.decodeRaster(0, reinterpret_cast<uint8_t *>(t->rgba.data()), 0xff))
            {
                std::fprintf(stderr, "[rotk:render] the picture at 0x%x did not decode\n", at);
                return;
            }
            t->key = hash;
            if (trace())
                std::printf("[rotk:render] still at 0x%x: %ux%u, %u bytes\n", at, t->width, t->height, bytes);
            g_still = std::move(t);
        }

        void showStill(uint8_t *rdram, R5900Context *ctx, Runtime *)
        {
            updateStill(rdram);
            drawStill();
            ret(ctx);
        }


        void beginFrame()
        {
            bozo::render::Renderer::instance().beginFrame(screen());
            g_frameOpen = true;
        }

        // 0x144e00 frame swap: counter += 1; unless the display is off: sceGsSyncV (its field, inverted, to gp+0x1f16),
        // FlushCache, sceGsSwapDBuffDc, sceGsSyncPath, the display registers (0x144a90). Natively the frame drawn is
        // published and the next begins. It is the frame boundary (sceGsSyncV was): port::frameEnd defers a stop, so it
        // comes last. Callers: the frame end 0x14b6e0 and 0x2750b8.
        void frameSwap(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            write32(rdram, kFrameCounter, read32(rdram, kFrameCounter) + 1);
            const bool shown = rdram[kDisplayOff] == 0;
            if (shown)
            {
                drawMenu(rdram);
                layoutTwoD();
                flushDraws(); // the frame's 3D (rotk_3d.cpp) before it is published
                flushTwoD();
                auto &r = bozo::render::Renderer::instance();
                if (!g_frameOpen)
                    beginFrame();
                std::shared_ptr<const bozo::render::Texture> picture;
                uint64_t version = 0;
                {
                    std::lock_guard<std::mutex> lock(g_movieMutex);
                    picture = g_moviePicture;
                    version = g_movieVersion;
                }
                const uint32_t idle = g_movieIdle;
                g_movieIdle = version != g_movieShown ? 0 : g_movieIdle + 1;
                g_movieShown = version;
                if (picture && g_movieIdle < 8)
                {
                    if (g_movieIdle == 0)
                        frameMovie(*picture, idle >= 8);
                    const float w = 512.0f * wideSqueeze() * g_movieZoom, h = 448.0f * g_movieZoom;
                    r.setBackdrop(picture, screen(), 2048.0f - 0.5f * w, 2048.0f - 0.5f * h, w, h);
                }
                else
                    r.clearBackdrop();
                if (trace())
                    std::printf("[rotk:render] swap frame=%u pictures=%llu from %x\n", read32(rdram, kFrameCounter),
                                (unsigned long long)version, ctx->r[31].uw[0]);
                r.publishOverlay(screen());
                r.endFrame();
                g_frameOpen = false;
                beginWideFrame(rdram);
                applyCheats(rdram);
                const uint16_t v = (bozo::port::vblankCount(rt) & 1u) == 0 ? 1 : 0;
                std::memcpy(rdram + kField, &v, 2);
                beginFrame();
                testEvents(rdram, ctx, rt);
            }
            ret(ctx);
            if (shown)
                bozo::port::frameEnd(rt, ctx);
        }

        // 0x13f600: ends the frame's VIF1 chain (an END tag at *(gp+0x16a4)), FlushCache, busy = 1, start = Count, then
        // starts DMA channel 1 on it. Nothing is sent natively: the tag is written as the game reads its own chain, and
        // the transfer is done as soon as it starts.
        void kickChain(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t at = read32(rdram, kChainWrite);
            write32(rdram, at, 0x70000000u);
            write32(rdram, at + 4, 0);
            write32(rdram, at + 8, 0);
            write32(rdram, at + 12, 0);
            write32(rdram, kChainStart, bozo_cop0_read(ctx, rt, 9));
            write32(rdram, kChainBusy, 0);
            ret(ctx);
        }

        // 0x13dd80(dst, src, bytes): the game's memcpy (by quadwords when aligned). Its one source outside RAM is the
        // frame end's copy of VU1 data memory 0x1100c840 (0x14b7bc: the VU1 programs' statistics): there is no VU1, the
        // statistics are zeros. The frame end then clears those four VU1 quadwords (sq at 0x14b7f0) and its own six
        // words: the copy before it, which returns to 0x14b7d8, goes on at 0x14b810 past the VU1 stores (a0 = 0).
        void copyBytes(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t dst = ctx->r[4].uw[0], src = ctx->r[5].uw[0], bytes = ctx->r[6].uw[0];
            const auto at = [&](uint32_t a)
            { return (a & 0xf0000000u) == 0x70000000u ? bozo::port::scratchpad(rt) + (a & 0x3fffu) : rdram + (a & kMask); };
            if ((src & 0xffff0000u) == 0x11000000u)
                std::memset(at(dst), 0, bytes);
            else
                std::memmove(at(dst), at(src), bytes);
            ctx->r[2].sd[0] = static_cast<int32_t>(dst);
            if (ctx->r[31].uw[0] == 0x14b7d8u)
            {
                ctx->r[4].ud[0] = 0;
                ctx->r[31].ud[0] = 0x14b810u;
            }
            ret(ctx);
        }

        // 0x13f420(source, quadwords): appends data to the frame's packet memory (*(gp+0x16b0)) and returns where it went:
        // from the scratchpad and above 64 quadwords by DMA channel 8 (it sets D_CTRL's MFD bits by bytes, which the engine
        // does not model), else with 0x13dd80. Natively one copy.
        void appendPacket(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t src = ctx->r[4].uw[0], bytes = ctx->r[5].uw[0] << 4, dst = read32(rdram, kPacketWrite);
            const uint8_t *in = src >= 0x70000000u && src < 0x80000000u ? bozo::port::scratchpad(rt) + (src & 0x3fffu)
                                                                        : rdram + (src & kMask);
            std::memmove(rdram + (dst & kMask), in, bytes);
            write32(rdram, kPacketWrite, dst + bytes);
            ctx->r[2].sd[0] = static_cast<int32_t>(dst);
            ret(ctx);
        }

        // 0x147d80: zeroes the same four quadwords of VU1 data memory, then the six words +0x40..+0x54 of the statistics.
        void resetVuStatistics(uint8_t *rdram, R5900Context *ctx, Runtime *)
        {
            const uint32_t base = read32(rdram, kVuStatistics);
            std::memset(rdram + ((base + 0x40) & kMask), 0, 6 * 4);
            ret(ctx);
        }
    }

    void installRender(bozo::port::Registry &registry)
    {
        bozo::render::Renderer &renderer = bozo::render::Renderer::instance();
        renderer.setEnabled(true);
        renderer.setPresentsAlone(true);
        bozo::render::setMoviePictureHook(onMoviePicture);
        // The frame end 0x14b6e0 waits (0x14b778) until the sync-V callback 0x144f70 has counted a vblank at gp+0x1f1c.
        registry.syncVCallbackAtVblank();
        registry.registerFunction(0x144e00, frameSwap);
        registry.registerFunction(0x2734f0, showStill);
        registry.registerFunction(0x13f600, kickChain);
        registry.registerFunction(0x13f420, appendPacket);
        registry.registerFunction(0x13dd80, copyBytes);
        registry.registerFunction(0x147d80, resetVuStatistics);
    }
}
