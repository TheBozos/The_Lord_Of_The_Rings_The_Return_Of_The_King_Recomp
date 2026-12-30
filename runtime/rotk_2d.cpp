// Return of the King's 2D on BozoEngine's renderer: the immediate primitives of 0x13f7e0 (menus, icons, bars, fades) and
// the font's text (UFont.c), drawn natively from the game's own data into the window's overlay. From TLOTR_TTA_Recomp's
// runtime/tta_2d.cpp (The Bozos), whose engine family this is: the primitive, its matrix and colours, the material read
// from the draw state and the clipping are that file's; the addresses, the texture lookup by content and the font are this
// game's.
//
// Nothing is read from the chain the game builds (it is built and never sent, rotk_render.cpp):
// - a primitive's vertices are 0x13f7e0's arguments, taken to the screen with the matrix the game chose;
// - the material (ALPHA, TEST, PRMODE, TEX0) is the game's draw state object DS = *(gp-0x7af0), read only;
// - a texture is found by where the game last placed its group (0x1d0930, 0x1d0790), its pixels in the offline conversion
//   of the player's disc (tools/rotk_textures.py) by the hash of the group's pixel block;
// - text is the glyph vertices the font code writes for a packet of strings (0x134e90 .. 0x135b50), over the glyph sheet the font was made from (0x1343e0).
#include "rotk_loader.h"
#include "rotk_port.h"

#include "rotk_functions.h"

#include "bozo/render/renderer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace rotk
{
    namespace
    {
        using bozo::render::Material;
        using bozo::render::Renderer;
        using bozo::render::Texture;
        using bozo::render::Vertex;

        constexpr uint32_t kDrawState = kGp - 0x7af0;  // -> DS: one {value, register} quadword per GS register
        constexpr uint32_t kDsAlpha = 0x6e0, kDsScissor = 0x6f0, kDsTest = 0x720, kDsFrame = 0x730, kDsTex0 = 0x780,
                           kDsPrmode = 0xc80;
        constexpr uint32_t kPrims = kGp - 0x7ba8;      // -> P: +0x40 its own matrix, +0x90 the matrix mode, +0xc0 the colour
        constexpr uint32_t kContext = kGp - 0x7abc;    // -> -> the render context: +0x60 projection, +0x2e0 local to screen
        constexpr uint32_t kFontPalettes = kGp - 0x7fe0; // three 16-colour palettes, 0x40 bytes each (0x134bc0 sends them)

        uint64_t read64(const uint8_t *rdram, uint32_t address)
        {
            uint64_t v;
            std::memcpy(&v, rdram + (address & kMask), 8);
            return v;
        }

        // ROTK_2D_TRACE=1: what is not drawn and why; 2: each draw; 3: each texture group's records too.
        int traceLevel()
        {
            static const int level = [] { const char *e = std::getenv("ROTK_2D_TRACE"); return e ? std::atoi(e) : 0; }();
            return level;
        }
        uint32_t frame(const uint8_t *rdram) { return read32(rdram, kGp + 0x1f18); }

        // ---- Textures ------------------------------------------------------------------------------------------------
        const std::string &textureDir()
        {
            static const std::string dir = [] { const char *e = std::getenv("ROTK_TEXTURE_DIR"); return std::string(e && *e ? e : ROTK_TEXTURE_DIR); }();
            return dir;
        }

        // index.txt: each converted group's hash -> the file of each of its records.
        const std::unordered_map<uint64_t, std::vector<std::string>> &index()
        {
            static const auto idx = []
            {
                std::unordered_map<uint64_t, std::vector<std::string>> i;
                FILE *f = std::fopen((textureDir() + "/index.txt").c_str(), "r");
                if (!f)
                {
                    std::fprintf(stderr, "[rotk:2d] no converted textures at %s (tools/rotk_textures.py)\n", textureDir().c_str());
                    return i;
                }
                char line[512], hash[32], file[64];
                unsigned record = 0;
                while (std::fgets(line, sizeof(line), f))
                    if (line[0] != '#' && std::sscanf(line, "%31s %u %63s", hash, &record, file) == 3 && record < 4096)
                    {
                        auto &files = i[std::strtoull(hash, nullptr, 16)];
                        if (files.size() <= record)
                            files.resize(record + 1);
                        files[record] = file;
                    }
                std::fclose(f);
                return i;
            }();
            return idx;
        }

        // A converted picture: "ROTX", u16 width, u16 height, u32 flags, u32 0, RGBA with the GS's alpha.
        // The menus' leaf pointer has faint specks on the disc, a dotted line up from its tip (columns 46 to 53 of the
        // rows above it, apart from the leaf), which a sharp picture shows. Known by its content: the leaf without them.
        void cleanLeaf(Texture &t)
        {
            if (t.width != 64 || t.height != 64)
                return;
            uint64_t h = 0xcbf29ce484222325ull;
            for (uint32_t texel : t.rgba)
                for (int k = 0; k < 4; ++k)
                    h = (h ^ ((texel >> (k * 8)) & 0xffu)) * 0x100000001b3ull;
            if (h == 0x5f13fc88b3b41190ull)
                for (uint32_t y = 0; y < 20; ++y)
                    for (uint32_t x = 46; x < 64; ++x)
                        t.rgba[y * 64 + x] = 0;
        }

        std::shared_ptr<const Texture> readTexture(const std::string &file)
        {
            std::shared_ptr<Texture> t;
            if (FILE *f = std::fopen((textureDir() + "/" + file).c_str(), "rb"))
            {
                uint8_t h[16];
                if (std::fread(h, 1, 16, f) == 16 && std::memcmp(h, "ROTX", 4) == 0)
                {
                    t = std::make_shared<Texture>();
                    t->width = h[4] | h[5] << 8;
                    t->height = h[6] | h[7] << 8;
                    t->rgba.resize(static_cast<size_t>(t->width) * t->height);
                    t->key = std::hash<std::string>{}(file) | 1u;
                    t->version = 1;
                    if (std::fread(t->rgba.data(), 4, t->rgba.size(), f) != t->rgba.size())
                        t.reset();
                    else
                        cleanLeaf(*t);
                }
                std::fclose(f);
            }
            if (!t)
                std::fprintf(stderr, "[rotk:2d] %s cannot be read\n", file.c_str());
            return t;
        }
        FileCache<std::string, Texture> g_textures(readTexture);
        std::shared_ptr<const Texture> texture(const std::string &file)
        {
            const CostTimer timer(Cost::Texture);
            return g_textures.get(file);
        }

        // Where the game placed its textures: (TBP0, PSM) -> the picture's file ("": not converted) and size.
        struct Placed
        {
            std::string file;
            uint32_t logWidth = 0, logHeight = 0;
        };
        void io(bozo::state::Archive &a, Placed &p) { bozo::state::fields(a, p.file, p.logWidth, p.logHeight); }
        std::map<std::pair<uint32_t, uint32_t>, Placed> g_placed;

        // tools/rotk_textures.py group_hash: FNV-1a over the pixel block's 64-bit words, then its size.
        uint64_t groupHash(const uint8_t *p, size_t bytes)
        {
            uint64_t h = 0xcbf29ce484222325ull;
            for (size_t i = 0; i + 8 <= bytes; i += 8)
            {
                uint64_t v;
                std::memcpy(&v, p + i, 8);
                h = (h ^ v) * 0x100000001b3ull;
            }
            return (h ^ bytes) * 0x100000001b3ull;
        }

        // The converted files of a group's records; null when the group is not converted. The hash of its pixels is kept with
        // a thin sample of them: the level's groups, 400 KiB each, are sent several times a frame.
        const std::vector<std::string> *groupFiles(const uint8_t *rdram, uint32_t group)
        {
            const uint32_t bytes = read16(rdram, group + 0x10) * 256u, pixels = read32(rdram, group + 0x28) & kMask;
            if (!bytes || pixels + bytes > 0x2000000u)
                return nullptr;
            struct Known
            {
                uint32_t bytes = 0;
                uint64_t sample = 0;
                const std::vector<std::string> *files = nullptr;
            };
            static std::unordered_map<uint32_t, Known> known;
            uint64_t sample = bytes;
            for (uint32_t at = 0; at + 8 <= bytes; at += std::max(bytes / 256u, 8u) & ~7u)
            {
                uint64_t v;
                std::memcpy(&v, rdram + pixels + at, 8);
                sample = (sample ^ v) * 0x100000001b3ull;
            }
            Known &k = known[pixels];
            if (k.bytes != bytes || k.sample != sample)
            {
                const CostTimer timer(Cost::Group);
                const auto it = index().find(groupHash(rdram + pixels, bytes));
                k = {bytes, sample, it == index().end() ? nullptr : &it->second};
            }
            return k.files;
        }

        // A texture group in memory (0x1d0860 fixed its pointers up): +0x10 u16 pixel blocks of 256 bytes, +0x12 u16
        // records, +0x20 -> the records (0x50 bytes: +0x10 TBP0 as placed, +0x3c PSM, +0x3f / +0x40 log2 of the size),
        // +0x28 -> the pixel block.
        void placeGroup(const uint8_t *rdram, uint32_t group)
        {
            const uint32_t bytes = read16(rdram, group + 0x10) * 256u, count = read16(rdram, group + 0x12);
            const uint32_t records = read32(rdram, group + 0x20), pixels = read32(rdram, group + 0x28) & kMask;
            if (!bytes || pixels + bytes > 0x2000000u || count > 4096)
                return;
            const std::vector<std::string> *files = groupFiles(rdram, group);
            if (!files && traceLevel() >= 1)
                std::printf("[rotk:2d] frame %u: group %x (%u records, %u bytes) is not converted\n", frame(rdram), group, count, bytes);
            for (uint32_t i = 0; i < count; ++i)
            {
                const uint32_t r = records + i * 0x50;
                Placed p;
                if (files && i < files->size())
                    p.file = (*files)[i];
                p.logWidth = rdram[(r + 0x3f) & kMask];
                p.logHeight = rdram[(r + 0x40) & kMask];
                const uint32_t tbp = read16(rdram, r + 0x10), psm = rdram[(r + 0x3c) & kMask];
                if (traceLevel() >= 3)
                    std::printf("[rotk:2d] frame %u: group %x record %u at TBP0 %x PSM %x: %s\n", frame(rdram), group, i, tbp,
                                psm, p.file.empty() ? "none" : p.file.c_str());
                g_placed[{tbp, psm}] = std::move(p);
            }
        }

        // 0x1d0930(group): sends a group's pixels to where its records say, in the frame's chain. 0x1d0790(group): places a
        // group at its own base (0x1d06c0 relocates the records) and sends it.
        void sendGroup(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], group = ctx->r[4].uw[0];
            callOriginal(func_0x1d0930, rdram, ctx, rt);
            ctx->pc = ra;
            placeGroup(rdram, group);
        }
        void loadGroup(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], group = ctx->r[4].uw[0];
            callOriginal(func_0x1d0790, rdram, ctx, rt);
            ctx->pc = ra;
            placeGroup(rdram, group);
        }

        // 0x1d0860(group, ..): a group just read from the disc, its pointers fixed up. Its pictures are drawn later.
        void createGroup(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], group = ctx->r[4].uw[0];
            callOriginal(func_0x1d0860, rdram, ctx, rt);
            ctx->pc = ra;
            if (const std::vector<std::string> *files = groupFiles(rdram, group))
                for (const std::string &file : *files)
                    if (!file.empty())
                        g_textures.want(file);
        }

        // ---- Triangles -----------------------------------------------------------------------------------------------
        Vertex lerp(const Vertex &a, const Vertex &b, float t)
        {
            Vertex r = a;
            r.x = a.x + (b.x - a.x) * t;
            r.y = a.y + (b.y - a.y) * t;
            r.u = a.u + (b.u - a.u) * t;
            r.v = a.v + (b.v - a.v) * t;
            uint32_t c = 0;
            for (int k = 0; k < 4; ++k)
            {
                const float ca = static_cast<float>((a.rgba >> (k * 8)) & 0xffu), cb = static_cast<float>((b.rgba >> (k * 8)) & 0xffu);
                c |= static_cast<uint32_t>(ca + (cb - ca) * t + 0.5f) << (k * 8);
            }
            r.rgba = c;
            return r;
        }

        // Triangles cut to the rectangle [x0, x1] x [y0, y1] (Sutherland-Hodgman per triangle, then fanned again).
        std::vector<Vertex> clipTriangles(const std::vector<Vertex> &in, float x0, float y0, float x1, float y1)
        {
            std::vector<Vertex> out, poly, next;
            for (size_t t = 0; t + 2 < in.size(); t += 3)
            {
                poly.assign(in.begin() + static_cast<std::ptrdiff_t>(t), in.begin() + static_cast<std::ptrdiff_t>(t) + 3);
                for (int edge = 0; edge < 4 && !poly.empty(); ++edge)
                {
                    const auto side = [&](const Vertex &v)
                    { return edge == 0 ? v.x - x0 : edge == 1 ? x1 - v.x : edge == 2 ? v.y - y0 : y1 - v.y; };
                    next.clear();
                    for (size_t i = 0; i < poly.size(); ++i)
                    {
                        const Vertex &a = poly[i], &b = poly[(i + 1) % poly.size()];
                        const float da = side(a), db = side(b);
                        if (da >= 0)
                            next.push_back(a);
                        if ((da >= 0) != (db >= 0))
                            next.push_back(lerp(a, b, da / (da - db)));
                    }
                    poly.swap(next);
                }
                for (size_t i = 2; i < poly.size(); ++i)
                    out.insert(out.end(), {poly[0], poly[i - 1], poly[i]});
            }
            return out;
        }

        // A sprite's two corners as two triangles; its colour is the second corner's.
        void addSprite(std::vector<Vertex> &out, const Vertex &a, const Vertex &b)
        {
            Vertex c[4] = {a, a, a, b};
            c[1].x = b.x;
            c[1].u = b.u;
            c[2].y = b.y;
            c[2].v = b.v;
            for (Vertex &k : c)
                k.rgba = b.rgba;
            out.insert(out.end(), {c[0], c[1], c[2], c[1], c[3], c[2]});
        }

        void applyTest(Material &material, uint64_t test)
        {
            if (!(test & 1u)) // ATE: ATST in bits 1-3, AREF in 4-11
                return;
            material.alphaTest = true;
            material.alphaFunc = static_cast<Material::AlphaFunc>((test >> 1) & 7u);
            material.alphaRef = static_cast<uint8_t>((test >> 4) & 0xffu);
        }

        // A frame's 2D in a wider picture, held until its end (flushTwoD): the HUD's elements are drawn in many pieces, and
        // each must move as one.
        struct HeldDraw
        {
            Material material;
            std::vector<Vertex> triangles;
            std::shared_ptr<const Texture> picture;
            float lo[2], hi[2];
            bool world; // projected by the camera: it stays with the 3D
            int group;
        };
        std::vector<HeldDraw> g_held;

        // 0x251e70(render context, world point, out): where the players' markers ("1P", "2P", placed by 0x251c00, its one
        // caller) go on the screen, 0 to 1. They are drawn as the HUD is, but they follow the characters.
        struct Marker
        {
            float x, y;
            uint32_t frame;
        };
        Marker g_markers[4]{};
        void projectMarker(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], out = ctx->r[6].uw[0];
            callOriginal(func_0x251e70, rdram, ctx, rt);
            ctx->pc = ra;
            static uint32_t next = 0;
            g_markers[next++ % 4u] = {1792.0f + 512.0f * readFloat(rdram, out), 1824.0f + 448.0f * readFloat(rdram, out + 4), frame(rdram)};
        }
        bool isMarker(const uint8_t *rdram, const std::vector<Vertex> &triangles)
        {
            if (!inPlay() || triangles.empty())
                return false;
            float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
            for (const Vertex &v : triangles)
            {
                lo[0] = std::min(lo[0], v.x), hi[0] = std::max(hi[0], v.x);
                lo[1] = std::min(lo[1], v.y), hi[1] = std::max(hi[1], v.y);
            }
            const float x = 0.5f * (lo[0] + hi[0]), y = 0.5f * (lo[1] + hi[1]);
            return hi[0] - lo[0] < 64.0f && std::any_of(std::begin(g_markers), std::end(g_markers), [&](const Marker &m)
                                                        { return m.frame && frame(rdram) - m.frame <= 2u && std::fabs(m.x - x) < 26.0f && std::fabs(m.y - y) < 34.0f; });
        }

        // Cut to the game's scissor (SCISSOR_1: x0 bits 0-10, x1 16-26, y0 32-42, y1 48-58, in the frame's pixels) and
        // drawn in the overlay.
        void drawClipped(const uint8_t *rdram, uint32_t ds, const Material &material, std::vector<Vertex> triangles,
                         const std::shared_ptr<const Texture> &picture, bool world = false)
        {
            const uint64_t s = read64(rdram, ds + kDsScissor);
            const float x0 = 1792.0f + static_cast<float>(s & 0x7ffu), x1 = 1793.0f + static_cast<float>((s >> 16) & 0x7ffu),
                        y0 = 1824.0f + static_cast<float>((s >> 32) & 0x7ffu), y1 = 1825.0f + static_cast<float>((s >> 48) & 0x7ffu);
            // In a wider picture what the game parks just off its screen must not show in the sides: cut to it too. What the
            // camera projects shows there as the 3D does.
            world = world || (widescreen() && isMarker(rdram, triangles));
            const bool wide = widescreen(), whole = x0 <= 1792.0f && x1 >= 2304.0f;
            if (wide && world && whole)
                triangles = clipTriangles(triangles, 0.0f, y0, 4096.0f, y1);
            else if (wide || x0 > 1792.0f || y0 > 1824.0f || x1 < 2304.0f || y1 < 2272.0f)
                triangles = clipTriangles(triangles, std::max(x0, wide ? 1792.0f : 0.0f), y0, std::min(x1, wide ? 2304.0f : 4096.0f), y1);
            if (triangles.empty())
                return;
            if (!wide)
                return Renderer::instance().drawOverlay(material, triangles.data(), static_cast<uint32_t>(triangles.size()), picture);
            HeldDraw d{material, std::move(triangles), picture, {1e9f, 1e9f}, {-1e9f, -1e9f}, world, 0};
            for (const Vertex &v : d.triangles)
            {
                d.lo[0] = std::min(d.lo[0], v.x), d.hi[0] = std::max(d.hi[0], v.x);
                d.lo[1] = std::min(d.lo[1], v.y), d.hi[1] = std::max(d.hi[1], v.y);
            }
            g_held.push_back(std::move(d));
        }

        // ---- Primitives ----------------------------------------------------------------------------------------------
        // The matrix 0x13f7e0 takes its points with (P+0x90): 0 its own, 2 the context's projection, else local to screen.
        uint32_t matrixAddress(const uint8_t *rdram, uint32_t p)
        {
            const uint8_t mode = rdram[(p + 0x90) & kMask];
            if (mode == 0)
                return p + 0x40;
            return read32(rdram, read32(rdram, kContext)) + (mode == 2 ? 0x60 : 0x2e0);
        }

        // The Options screen's pointer, as the game last drew it, and what the port's rows change (moveMenuPointer).
        struct Pointer
        {
            Material material;
            std::shared_ptr<const Texture> picture;
            float x0 = 0, x1 = 0, height = 0;
        } g_pointer;
        float g_chosenY = 0, g_pointerBy = 0;
        Menu g_menu = Menu::None;

        void drawPrimitive(const uint8_t *rdram, uint32_t ra, uint32_t type, uint32_t xyz, uint32_t rgba, uint32_t st, uint32_t n,
                           uint32_t p, const float m[16])
        {
            // The movie player's four strips (0x1fbf50) show the picture the backdrop already is (rotk_render.cpp).
            if (ra == 0x1fc4e0u)
                return;
            const uint32_t ds = read32(rdram, kDrawState);
            const uint64_t prmode = read64(rdram, ds + kDsPrmode), alpha = read64(rdram, ds + kDsAlpha),
                           test = read64(rdram, ds + kDsTest), frameReg = read64(rdram, ds + kDsFrame),
                           tex0 = read64(rdram, ds + kDsTex0);
            const bool textured = (prmode & 0x10u) != 0, blended = (prmode & 0x40u) != 0;
            const auto skip = [&](const char *why)
            {
                if (traceLevel() >= 1)
                    std::printf("[rotk:2d] frame %u: %u points of type %u from %x not drawn: %s (TEX0 %llx FRAME %llx TEST %llx)\n",
                                frame(rdram), n, type, ra, why, static_cast<unsigned long long>(tex0),
                                static_cast<unsigned long long>(frameReg), static_cast<unsigned long long>(test));
            };
            if (n == 0 || n > 4096 || type < 3 || type > 6)
                return skip("points or lines");
            // The displayed frame is double-buffered at FBP 0 and 0x70 (512 x 448 x 4 bytes).
            const uint32_t fbp = frameReg & 0x1ffu;
            if (fbp != 0 && fbp != 0x70)
                return skip("an off-screen target");
            if (((frameReg >> 32) & 0xffffffu) == 0xffffffu)
                return skip("every colour masked");

            std::vector<Vertex> points(n);
            const bool projective = !(m[3] == 0.0f && m[7] == 0.0f && m[11] == 0.0f);
            std::vector<uint8_t> unseen(n, 0);
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint32_t a = xyz + i * 16;
                const float v[4] = {readFloat(rdram, a), readFloat(rdram, a + 4), readFloat(rdram, a + 8), readFloat(rdram, a + 12)};
                float r[4];
                for (int c = 0; c < 4; ++c)
                    r[c] = m[c] * v[0] + m[4 + c] * v[1] + m[8 + c] * v[2] + m[12 + c] * v[3];
                if (r[3] != 1.0f && r[3] != 0.0f)
                    for (int c = 0; c < 3; ++c)
                        r[c] /= r[3];
                // Behind the camera, or outside the GS's drawing space: no triangle with this point is drawn.
                unseen[i] = (projective && !(r[3] > 0.0f)) || !(r[0] >= 0.0f && r[0] <= 4096.0f && r[1] >= 0.0f && r[1] <= 4096.0f);
                Vertex &out = points[i];
                out.x = r[0];
                out.y = r[1];
                out.z = 0.0f;
                if (st)
                {
                    out.u = readFloat(rdram, st + i * 16);
                    out.v = readFloat(rdram, st + i * 16 + 4);
                }
                const uint32_t c = rgba ? rgba + i * 16 : p + 0xc0;
                uint32_t packed = 0;
                for (int k = 0; k < 4; ++k)
                    packed |= static_cast<uint32_t>(std::clamp(static_cast<int32_t>(readFloat(rdram, c + k * 4) * 255.0f), 0, 255)) << (k * 8);
                out.rgba = packed;
            }

            // An opaque untextured sprite over the whole screen is the frame's clear: the window's clear colour.
            if (type == 6 && !textured && !blended && n == 2 && std::fmin(points[0].x, points[1].x) <= 1793.0f &&
                std::fmax(points[0].x, points[1].x) >= 2303.0f && std::fmin(points[0].y, points[1].y) <= 1825.0f &&
                std::fmax(points[0].y, points[1].y) >= 2271.0f)
            {
                Renderer::instance().setClearColour(points[1].rgba & 0xffffffu);
                if (traceLevel() >= 2)
                    std::printf("[rotk:2d] frame %u: clear to %08x from %x\n", frame(rdram), points[1].rgba, ra);
                return;
            }

            Material material;
            material.depthTest = false;
            material.depthWrite = false;
            material.blend = blended ? bozo::render::blendOf(alpha) : Material::Blend::Opaque;
            applyTest(material, test);
            std::shared_ptr<const Texture> picture;
            material.textured = textured;
            if (textured)
            {
                const auto placed = g_placed.find({static_cast<uint32_t>(tex0 & 0x3fffu), static_cast<uint32_t>((tex0 >> 20) & 0x3fu)});
                if (placed == g_placed.end() || placed->second.logWidth != ((tex0 >> 26) & 0xfu) || placed->second.logHeight != ((tex0 >> 30) & 0xfu))
                    return skip("nothing was placed at its texture's address");
                if (!placed->second.file.empty())
                    picture = texture(placed->second.file);
                if (!picture)
                    return skip("its texture is not converted");
                material.tex0 = picture->key;
                material.textureAlpha = ((tex0 >> 34) & 1u) != 0;
                material.textureFunction = static_cast<Material::TextureFunction>((tex0 >> 35) & 3u);
            }

            // The pointer: the one picture at the Options screen's left edge, beside its rows.
            if (picture && type == 6 && n == 2 && points[0].x < 1800.0f && points[1].x < 1850.0f && g_menu == Menu::Options)
            {
                g_pointer = {material, picture, points[0].x, points[1].x, points[1].y - points[0].y};
                points[0].y += g_pointerBy;
                points[1].y += g_pointerBy;
            }
            // The pause menu's, a small picture left of its chosen row.
            else if (picture && type == 6 && n == 2 && g_menu == Menu::Pause && g_pointerBy != 0.0f && points[1].x < 1986.0f &&
                     points[1].x - points[0].x < 48.0f && points[1].y - points[0].y < 48.0f &&
                     std::fabs((points[0].y + points[1].y) * 0.5f - g_chosenY - 8.0f) < 14.0f)
            {
                points[0].y += g_pointerBy;
                points[1].y += g_pointerBy;
            }

            std::vector<Vertex> triangles;
            const auto add = [&](uint32_t a, uint32_t b, uint32_t c)
            {
                if (!unseen[a] && !unseen[b] && !unseen[c])
                    triangles.insert(triangles.end(), {points[a], points[b], points[c]});
            };
            if (type == 6)
            {
                for (uint32_t i = 0; i + 1 < n; i += 2)
                    if (!unseen[i] && !unseen[i + 1])
                        addSprite(triangles, points[i], points[i + 1]);
            }
            else if (type == 3)
                for (uint32_t i = 0; i + 2 < n; i += 3)
                    add(i, i + 1, i + 2);
            else
                for (uint32_t i = 2; i < n; ++i)
                    add(type == 4 ? i - 2 : 0, i - 1, i);
            if (traceLevel() >= 2)
                std::printf("[rotk:2d] frame %u: type %u, %u points from %x, %s, ALPHA %llx TEST %llx, (%.1f,%.1f)-(%.1f,%.1f) "
                            "st (%.3f,%.3f)-(%.3f,%.3f) rgba %08x\n",
                            frame(rdram), type, n, ra, picture ? g_placed[{static_cast<uint32_t>(tex0 & 0x3fffu), static_cast<uint32_t>((tex0 >> 20) & 0x3fu)}].file.c_str() : "plain",
                            static_cast<unsigned long long>(alpha), static_cast<unsigned long long>(test), points[0].x, points[0].y,
                            points[n - 1].x, points[n - 1].y, points[0].u, points[0].v, points[n - 1].u, points[n - 1].v, points[0].rgba);
            drawClipped(rdram, ds, material, std::move(triangles), picture, projective);
        }

        // 0x13f7e0(prim, xyz, rgba, st, n): n points (float4 each) with optional colours (float4, 1.0 = 255; none: P+0xc0)
        // and texture coordinates (float4), as the GS primitive `prim`. The counterpart of TTA's LLPrims 0x218910. The
        // game's own code still runs (its buffers stay as it keeps them).
        void primitive(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], type = ctx->r[4].uw[0] & 7u, xyz = ctx->r[5].uw[0], rgba = ctx->r[6].uw[0],
                           st = ctx->r[7].uw[0], n = ctx->r[8].uw[0], p = read32(rdram, kPrims);
            float m[16];
            const uint32_t at = matrixAddress(rdram, p);
            for (int i = 0; i < 16; ++i)
                m[i] = readFloat(rdram, at + i * 4);
            callOriginal(func_0x13f7e0, rdram, ctx, rt);
            ctx->pc = ra;
            drawPrimitive(rdram, ra, type, xyz, rgba, st, n, p, m);
        }

        // ---- Text ----------------------------------------------------------------------------------------------------
        // The glyph sheet a font was made from: `width` x `height` 4-bit indices, the first pixel in the low nibble.
        struct Sheet
        {
            uint32_t width = 0, height = 0;
            std::vector<uint8_t> indices;
        };
        void io(bozo::state::Archive &a, Sheet &s) { bozo::state::fields(a, s.width, s.height, s.indices); }
        std::map<uint32_t, Sheet> g_sheets; // by font object
        struct SheetTexture
        {
            uint64_t palette = 0;
            std::shared_ptr<const Texture> texture;
        };
        std::map<uint32_t, SheetTexture> g_sheetTextures;

        // 0x1343e0(file, palettes' addresses, keep the pixels): makes a font from a 'font' resource and returns it. The
        // sheet is at file + *(file+0x1c): 16 bytes (copied to font+0x420; +4 width, +6 height) then its pixels, sent to
        // the upper 4 bits of a 32-bit image (PSMT4HL / T4HH).
        void makeFont(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], file = ctx->r[4].uw[0];
            callOriginal(func_0x1343e0, rdram, ctx, rt);
            ctx->pc = ra;
            const uint32_t font = ctx->r[2].uw[0] & kMask, sheet = (file + read32(rdram, file + 0x1c)) & kMask;
            Sheet s;
            s.width = read16(rdram, sheet + 4);
            s.height = read16(rdram, sheet + 6);
            const size_t bytes = static_cast<size_t>(s.width) * s.height / 2;
            if (!font || !bytes || s.width > 1024 || s.height > 1024 || sheet + 16 + bytes > 0x2000000u)
            {
                std::fprintf(stderr, "[rotk:2d] font %x: a %u x %u glyph sheet, not drawn\n", font, s.width, s.height);
                return;
            }
            s.indices.assign(rdram + sheet + 16, rdram + sheet + 16 + bytes);
            if (traceLevel() >= 1)
                std::printf("[rotk:2d] font %x from %x: %u x %u, palette %u\n", font, file, s.width, s.height, read32(rdram, font + 0x444));
            g_sheets[font] = std::move(s);
            g_sheetTextures.erase(font);
        }

        std::shared_ptr<const Texture> sheetTexture(const uint8_t *rdram, uint32_t font)
        {
            const auto it = g_sheets.find(font);
            const uint32_t choice = read32(rdram, font + 0x444);
            if (it == g_sheets.end() || choice > 2)
                return nullptr;
            uint32_t palette[16];
            std::memcpy(palette, rdram + kFontPalettes + choice * 0x40, 0x40);
            const uint64_t hash = groupHash(reinterpret_cast<const uint8_t *>(palette), sizeof(palette));
            SheetTexture &made = g_sheetTextures[font];
            if (made.texture && made.palette == hash)
                return made.texture;
            const Sheet &s = it->second;
            auto t = std::make_shared<Texture>();
            t->width = s.width;
            t->height = s.height;
            t->rgba.resize(static_cast<size_t>(s.width) * s.height);
            for (size_t i = 0; i < t->rgba.size(); ++i)
                t->rgba[i] = palette[(s.indices[i / 2] >> ((i & 1) * 4)) & 15u];
            t->key = groupHash(s.indices.data(), s.indices.size()) ^ hash;
            t->version = 1;
            made.palette = hash;
            made.texture = t;
            return t;
        }

        // A font's text goes out in packets: 0x134e90(font, buffer, quadwords) starts one (the state it needs: ALPHA 0x44,
        // the font's TEX0), 0x1350b0(font, text object, string) appends each string's glyphs at *(font+0x41c), its shadow
        // first, and 0x135b50(font, &start) ends it. The glyphs are 64-bit GS values: with font+0x458 clear, sprites
        // {RGBAQ, UV, XYZ, UV, XYZ}; set (gradients, rotation), strips of four {RGBAQ, UV, XYZ}; *(font+0x450) counts
        // them. They are taken as a packet ends, not in 0x1350b0: it calls itself (shadows, marked-up strings), and the
        // engine leaves an override at a recursive call's return (docs/specs/kernel.md 3b), before the string itself.
        std::map<uint32_t, uint32_t> g_textStart; // font -> where its open packet's glyphs start
        void beginText(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], font = ctx->r[4].uw[0] & kMask;
            callOriginal(func_0x134e90, rdram, ctx, rt);
            ctx->pc = ra;
            g_textStart[font] = read32(rdram, font + 0x41c);
        }

        void endText(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], font = ctx->r[4].uw[0] & kMask;
            const uint32_t from = g_textStart[font], count = read32(rdram, font + 0x450), to = read32(rdram, font + 0x41c);
            const bool strips = rdram[font + 0x458] != 0;
            callOriginal(func_0x135b50, rdram, ctx, rt);
            ctx->pc = ra;
            const uint32_t record = strips ? 96 : 40;
            if (!count || !from)
                return;
            if (to - from != count * record)
            {
                if (traceLevel() >= 1)
                    std::printf("[rotk:2d] frame %u: text of font %x not drawn: %u glyphs in %u bytes\n", frame(rdram), font, count, to - from);
                return;
            }
            const auto picture = sheetTexture(rdram, font);
            if (!picture)
            {
                if (traceLevel() >= 1)
                    std::printf("[rotk:2d] frame %u: text of font %x not drawn: no glyph sheet\n", frame(rdram), font);
                return;
            }
            // The direct path (0x136920) builds the text in the scratchpad.
            const uint8_t *in = (from & 0xf0000000u) == 0x70000000u ? bozo::port::scratchpad(rt) + (from & 0x3fffu) : rdram + (from & kMask);
            const float su = 1.0f / (16.0f * static_cast<float>(picture->width)), sv = 1.0f / (16.0f * static_cast<float>(picture->height));
            const auto vertex = [&](const uint8_t *at, uint32_t rgba)
            {
                uint32_t uv, xy;
                std::memcpy(&uv, at, 4);
                std::memcpy(&xy, at + 8, 4);
                Vertex v{};
                v.x = static_cast<float>(xy & 0xffffu) / 16.0f;
                v.y = static_cast<float>(xy >> 16) / 16.0f;
                v.u = static_cast<float>(uv & 0x3fffu) * su;
                v.v = static_cast<float>((uv >> 16) & 0x3fffu) * sv;
                v.q = 1.0f;
                v.rgba = rgba;
                return v;
            };
            std::vector<Vertex> triangles;
            for (uint32_t at = 0; at + record <= to - from; at += record)
            {
                uint32_t rgba;
                std::memcpy(&rgba, in + at, 4);
                if (!strips)
                {
                    addSprite(triangles, vertex(in + at + 8, rgba), vertex(in + at + 24, rgba));
                    continue;
                }
                Vertex v[4];
                for (int i = 0; i < 4; ++i)
                {
                    std::memcpy(&rgba, in + at + i * 24, 4);
                    v[i] = vertex(in + at + i * 24 + 8, rgba);
                }
                triangles.insert(triangles.end(), {v[0], v[1], v[2], v[1], v[3], v[2]});
            }
            if (triangles.empty())
                return;
            // The chosen row's heading as the others', while one of the port's rows is the chosen one.
            if (g_pointerBy != 0.0f && triangles.front().x < 2000.0f && std::fabs(triangles.back().y - g_chosenY) < 24.0f)
                for (Vertex &v : triangles)
                    if ((v.rgba & 0xffffffu) != 0)
                        v.rgba = (v.rgba & 0xff000000u) | 0x727272u;
            Material material;
            material.depthTest = false;
            material.depthWrite = false;
            material.blend = Material::Blend::Alpha; // ALPHA 0x44, written by 0x134e90 with the text
            material.textured = true;
            material.textureAlpha = true;
            material.textureFunction = Material::TextureFunction::Modulate;
            material.tex0 = picture->key;
            if (traceLevel() >= 2)
                std::printf("[rotk:2d] frame %u: %u glyphs of font %x from (%.1f,%.1f) rgba %08x to (%.1f,%.1f) rgba %08x\n",
                            frame(rdram), count, font, triangles[0].x, triangles[0].y, triangles[0].rgba, triangles.back().x,
                            triangles.back().y, triangles.back().rgba);
            drawClipped(rdram, read32(rdram, kDrawState), material, std::move(triangles), picture);
        }
    }

    // The 2D of a wider picture. A plain draw across the whole width (a fade, a tint, a film's bars) spans the picture; the
    // rest keeps its size: in play each element (the pieces that touch) stays by the edge it is nearest to, one across the
    // middle in the middle; the menus' as a whole in the middle, where the squeezed 3D of theirs is.
    namespace
    {
        struct Box
        {
            float lo[2], hi[2];
            int into; // the group it was merged into, itself while it stands
        };
        std::vector<Box> g_groups;
        bool spans(const HeldDraw &d) { return d.lo[0] <= 1793.0f && d.hi[0] >= 2303.0f && !d.picture; }
        float sideOf(const Box &b)
        {
            const float middle = 0.5f * (b.lo[0] + b.hi[0]) - 2048.0f, shift = 256.0f * (wideHudSpan() - wideSqueeze());
            return middle < -48.0f ? -shift : middle > 48.0f ? shift : 0.0f;
        }
    }

    void layoutTwoD()
    {
        std::vector<Box> &groups = g_groups;
        groups.clear();
        if (widescreen() && inPlay())
            for (HeldDraw &d : g_held)
            {
                if (d.world || spans(d))
                    continue;
                // The pictures have empty borders: the two players' gauges meet in the middle by theirs.
                Box box{{d.lo[0], d.lo[1]}, {d.hi[0], d.hi[1]}, static_cast<int>(groups.size())};
                const float inset = d.picture ? std::min(10.0f, 0.2f * (d.hi[0] - d.lo[0])) : 0.0f;
                box.lo[0] += inset, box.hi[0] -= inset;
                d.group = box.into;
                for (bool again = true; again;)
                {
                    again = false;
                    for (int g = 0; g < static_cast<int>(groups.size()); ++g)
                    {
                        Box &o = groups[static_cast<size_t>(g)];
                        if (o.into != g || o.lo[0] > box.hi[0] + 2.0f || box.lo[0] > o.hi[0] + 2.0f || o.lo[1] > box.hi[1] + 4.0f ||
                            box.lo[1] > o.hi[1] + 4.0f)
                            continue;
                        o.into = d.group;
                        for (int c = 0; c < 2; ++c)
                            box.lo[c] = std::min(box.lo[c], o.lo[c]), box.hi[c] = std::max(box.hi[c], o.hi[c]);
                        again = true;
                    }
                }
                groups.push_back(box);
            }
    }

    namespace
    {
        // Drawn by the port: with the game's own 2D, in every shape of picture.
        void drawOwn(const Material &material, std::vector<Vertex> triangles, const std::shared_ptr<const Texture> &picture)
        {
            if (!widescreen())
                return Renderer::instance().drawOverlay(material, triangles.data(), static_cast<uint32_t>(triangles.size()), picture);
            HeldDraw d{material, std::move(triangles), picture, {1e9f, 1e9f}, {-1e9f, -1e9f}, false, 0};
            for (const Vertex &v : d.triangles)
            {
                d.lo[0] = std::min(d.lo[0], v.x), d.hi[0] = std::max(d.hi[0], v.x);
                d.lo[1] = std::min(d.lo[1], v.y), d.hi[1] = std::max(d.hi[1], v.y);
            }
            g_held.push_back(std::move(d));
        }
        Material overlayMaterial()
        {
            Material m;
            m.depthTest = false;
            m.depthWrite = false;
            m.blend = Material::Blend::Alpha;
            return m;
        }
        Vertex corner(float x, float y, float u, float v, uint32_t rgba)
        {
            Vertex p{};
            p.x = 1792.0f + x;
            p.y = 1824.0f + y;
            p.u = u;
            p.v = v;
            p.q = 1.0f;
            p.rgba = rgba;
            return p;
        }
        // A font's glyph for a character: *(font + 0x10 + 4 x code) -> floats, in screens (512 x 448): +0 width, +4 height,
        // +0x18 advance, +0x1c, +0x20 its place; +8 and +0x14 its corners in the sheet (u16 pairs, 1/16 texel) (0x1350b0).
        uint32_t glyphOf(const uint8_t *rdram, uint32_t font, char c) { return read32(rdram, font + 0x10 + 4u * static_cast<uint8_t>(c)); }
        // The fonts loaded are *(gp-0x7ed4) + 0xc + 4i; the headings' has capitals only: both cases are as high.
        uint32_t findFont(const uint8_t *rdram, Font which)
        {
            const uint32_t manager = read32(rdram, kGp - 0x7ed4);
            for (uint32_t i = 0; manager && i < 6; ++i)
            {
                const uint32_t font = read32(rdram, manager + 0xc + i * 4) & kMask;
                if (!font || !g_sheets.count(font))
                    continue;
                const uint32_t upper = glyphOf(rdram, font, 'A'), lower = glyphOf(rdram, font, 'a');
                if (upper && lower && (readFloat(rdram, upper + 4) == readFloat(rdram, lower + 4)) == (which == Font::Title))
                    return font;
            }
            return 0;
        }
    }

    bool drawText(const uint8_t *rdram, Font which, const std::string &text, float x, float y, float scale, uint32_t rgba, int align)
    {
        const uint32_t font = findFont(rdram, which);
        const auto picture = font ? sheetTexture(rdram, font) : nullptr;
        if (!picture)
            return false;
        const float sx = 512.0f * scale, sy = 448.0f * scale;
        const float su = 1.0f / (16.0f * static_cast<float>(picture->width)), sv = 1.0f / (16.0f * static_cast<float>(picture->height));
        const auto advance = [&](char c) { const uint32_t g = glyphOf(rdram, font, c); return g ? readFloat(rdram, g + 0x18) * sx : 0.0f; };
        if (align >= 0)
        {
            float width = 0.0f;
            for (char c : text)
                width += advance(c);
            x -= align > 0 ? width : 0.5f * width;
        }
        std::vector<Vertex> triangles;
        for (const bool shadow : {true, false})
        {
            float at = x + (shadow ? 1.5f : 0.0f);
            const float top = y + (shadow ? 1.5f : 0.0f);
            const uint32_t colour = shadow ? rgba & 0xff000000u : rgba;
            for (char c : text)
            {
                if (const uint32_t g = glyphOf(rdram, font, c); g && c != ' ')
                {
                    const uint32_t uv0 = read32(rdram, g + 8), uv1 = read32(rdram, g + 0x14);
                    const float left = at + readFloat(rdram, g + 0x1c) * sx, up = top + readFloat(rdram, g + 0x20) * sy;
                    addSprite(triangles, corner(left, up, static_cast<float>(uv0 & 0x3fffu) * su, static_cast<float>(uv0 >> 16) * sv, colour),
                              corner(left + readFloat(rdram, g) * sx, up + readFloat(rdram, g + 4) * sy,
                                     static_cast<float>(uv1 & 0x3fffu) * su, static_cast<float>(uv1 >> 16) * sv, colour));
                }
                at += advance(c);
            }
        }
        if (triangles.empty())
            return true;
        Material material = overlayMaterial();
        material.textured = true;
        material.textureAlpha = true;
        material.textureFunction = Material::TextureFunction::Modulate;
        material.tex0 = picture->key;
        drawOwn(material, std::move(triangles), picture);
        return true;
    }

    void drawRectangle(float x0, float y0, float x1, float y1, uint32_t rgba)
    {
        std::vector<Vertex> triangles;
        addSprite(triangles, corner(x0, y0, 0, 0, rgba), corner(x1, y1, 0, 0, rgba));
        drawOwn(overlayMaterial(), std::move(triangles), nullptr);
    }

    void moveMenuPointer(Menu menu, float y, float by)
    {
        g_menu = menu;
        g_chosenY = 1824.0f + y;
        g_pointerBy = by;
    }

    bool moveMenuGlow(float x, float &y)
    {
        if (g_pointerBy == 0.0f || std::fabs(y - g_chosenY) > 40.0f)
            return true;
        if (g_menu == Menu::Options && x > 1900.0f) // the glow on the row's value
            return false;
        y += g_pointerBy;
        return true;
    }

    void drawOptionsPointer(float y)
    {
        if (!g_pointer.picture)
            return;
        std::vector<Vertex> triangles;
        const uint32_t white = 0x7f7f7f7fu;
        addSprite(triangles, corner(g_pointer.x0 - 1792.0f, y, 0, 0, white), corner(g_pointer.x1 - 1792.0f, y + g_pointer.height, 1, 1, white));
        drawOwn(g_pointer.material, std::move(triangles), g_pointer.picture);
    }

    float hudShiftAt(float x, float y)
    {
        if (!widescreen() || !inPlay())
            return 0.0f;
        for (size_t g = 0; g < g_groups.size(); ++g)
            if (const Box &b = g_groups[g]; b.into == static_cast<int>(g) && x >= b.lo[0] && x <= b.hi[0] && y >= b.lo[1] && y <= b.hi[1])
                return sideOf(b);
        return sideOf({{x, y}, {x, y}, 0});
    }

    void flushTwoD()
    {
        const float squeeze = wideSqueeze();
        for (HeldDraw &d : g_held)
        {
            if (!spans(d))
            {
                float move = 0.0f;
                if (!g_groups.empty() && !d.world)
                {
                    int g = d.group;
                    while (g_groups[static_cast<size_t>(g)].into != g)
                        g = g_groups[static_cast<size_t>(g)].into;
                    move = sideOf(g_groups[static_cast<size_t>(g)]);
                }
                for (Vertex &v : d.triangles)
                    v.x = 2048.0f + (v.x - 2048.0f) * squeeze + move;
            }
            Renderer::instance().drawOverlay(d.material, d.triangles.data(), static_cast<uint32_t>(d.triangles.size()), d.picture);
        }
        g_held.clear();
    }

    std::shared_ptr<const bozo::render::Texture> placedTexture(uint64_t tex0, bool *solid)
    {
        const auto placed = g_placed.find({static_cast<uint32_t>(tex0 & 0x3fffu), static_cast<uint32_t>((tex0 >> 20) & 0x3fu)});
        if (placed == g_placed.end() || placed->second.file.empty() || placed->second.logWidth != ((tex0 >> 26) & 0xfu) ||
            placed->second.logHeight != ((tex0 >> 30) & 0xfu))
            return nullptr;
        auto picture = texture(placed->second.file);
        if (solid && picture)
        {
            static std::unordered_map<const Texture *, bool> known;
            auto [it, added] = known.try_emplace(picture.get(), false);
            if (added)
                it->second = std::all_of(picture->rgba.begin(), picture->rgba.end(), [](uint32_t p) { return (p >> 24) >= 0x80u; });
            *solid = it->second;
        }
        return picture;
    }

    std::shared_ptr<const bozo::render::Texture> recordTexture(const uint8_t *rdram, uint32_t group, uint32_t record)
    {
        if (!group || !record)
            return nullptr;
        const std::vector<std::string> *files = groupFiles(rdram, group);
        const uint32_t i = (record - read32(rdram, group + 0x20)) / 0x50u;
        return files && i < files->size() && !(*files)[i].empty() ? texture((*files)[i]) : nullptr;
    }

    void installTwoD(bozo::port::Registry &registry)
    {
        registry.registerFunction(0x1d0930, sendGroup);
        // The level's groups come through 0x1721a0, a lone tail jump to 0x1d0930: the recompiler calls a tail jump's target
        // directly, past the override.
        registry.registerFunction(0x1721a0, sendGroup);
        registry.registerFunction(0x1d0790, loadGroup);
        registry.registerFunction(0x1d0860, createGroup);
        registry.registerFunction(0x13f7e0, primitive);
        registry.registerFunction(0x251e70, projectMarker);
        registry.registerFunction(0x1343e0, makeFont);
        registry.registerFunction(0x134e90, beginText);
        registry.registerFunction(0x135b50, endText);
    }

    void twoDState(bozo::state::Archive &a)
    {
        bozo::state::fields(a, g_placed, g_sheets);
        if (a.loading())
            g_sheetTextures.clear();
    }
}
