// Return of the King's 3D on BozoEngine's renderer: levels, objects and characters drawn from meshes converted offline from
// the player's disc (tools/rotk_meshes.py), with the game's matrices, at the game's own node renders. No VIF or GIF
// packet is read while the game runs.
//
// From TLOTR_ROTK_Recomp's runtime/tta_3d.cpp (The Bozos), whose engine family this is: the depth-range clipping, the draw
// queue and its workers, the skinning and lighting, the interpolation keys and the shadow volumes are that file's; its
// comments' issue numbers and "TTA" are that port's. This game's own: how a mesh is recognised (by header and content: no
// resource registry), how a texture is found (by the TEX0 the game wrote, through where it placed its groups,
// rotk_2d.cpp), the draw state's and the skin context's layout, and a character's scale.
//
// The scene: 0x174460(node) renders a node (node+0x50 set: (*(node+0x4c))[+8](node+0x24)) and then its children. Node, 0x54
// bytes: +0 its record in the mesh resource (record +0x88 the shader type). The renders by type are in the table 0x288b60
// (0x44 bytes a type, +0x2c the render). RC = **(gp-0x7abc): +0x20 the object, +0x260 world to clip, +0x2e0 object to GS
// screen, +0x440 / +0x450 the viewport.
#include "rotk_loader.h"
#include "rotk_port.h"

#include "rotk_functions.h"

#include "bozo/render/renderer.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <tuple>
#include <unordered_map>
#include <vector>

namespace rotk
{
    namespace
    {
        constexpr uint32_t kDrawState = kGp - 0x7af0; // -> DS (rotk_2d.cpp)
        constexpr uint32_t kDsAlpha = 0x6e0, kDsZbuf = 0x700, kDsTest = 0x720, kDsFrame = 0x730, kDsTex0 = 0x780, kDsTime = 0xb10, kDsBias = 0xb14,
                           kDsFogK = 0xb2c, kDsWeights = 0xbac, kDsFogColour = 0xcf0;
        constexpr uint32_t kContext = kGp - 0x7abc; // -> -> RC
        // The skin context G (set by 0x17c290; the character E = G - 0x1a0): +0 the light, ten order-2 coefficients of 16
        // bytes; +0x140 the visible sections (128 bits); +0x150 -> the bones; +0x154 -> the placement; +0x158 -> the light's
        // direction for the shadow, +0x160 -> a second light or 0 (addSecondLight), +0x164 the character's scale, +0x16c the draw mode, +0x170 the shadow's strength,
        // +0x178 the fade.
        constexpr uint32_t kSkinContext = kGp + 0x3718;
        constexpr uint32_t kSkinVisible = 0x140, kSkinBones = 0x150, kSkinPlacement = 0x154, kSkinLight = 0x158, kSkinSecond = 0x160, kSkinScale = 0x164,
                           kSkinMode = 0x16c, kSkinStrength = 0x170, kSkinFade = 0x178;
        constexpr uint32_t kDefaultLight = kGp - 0x2fa0, kDefaultStrength = kGp - 0x2f90; // 0x184200

        uint64_t read64(const uint8_t *rdram, uint32_t address)
        {
            uint64_t v;
            std::memcpy(&v, rdram + (address & kMask), 8);
            return v;
        }

        // ROTK_3D_TRACE=1: per second, the nodes drawn and missing; 2: what is missing, by name.
        int traceLevel()
        {
            static const int level = [] { const char *e = env("ROTK_3D_TRACE"); return e ? std::atoi(e) : 0; }();
            return level;
        }

        uint32_t frame(const uint8_t *rdram) { return read32(rdram, kGp + 0x1f18); }

        const std::string &meshDir()
        {
            static const std::string dir = [] { const char *e = env("ROTK_MESH_DIR"); return std::string(e && *e ? e : ROTK_MESH_DIR); }();
            return dir;
        }

        // ---- The converted meshes (tools/rotk_meshes.py, format in its docstring) ----------------------------------------
        constexpr uint32_t kNoTexture = 0xffffffffu, kThroughPointer = 0x80000000u;

        // Bytes a block of a geometry's fingerprint (tools/rotk_meshes.py). The game writes pointers into a skin's tables: with
        // 512-byte blocks a small prop kept none intact, and one of the other props with the same header was drawn for it.
        constexpr uint32_t kFingerprint = 64;

        struct Batch
        {
            uint64_t texture = 0;           // the texture's name on the disc (traces)
            uint32_t source = kNoTexture;   // where the TEX0 the game wrote is, in the resource's payload
            uint16_t prim = 0;
            uint8_t colourMode = 0; // 0 RGBA, 2 RGBA animated (shader type 4)
            std::vector<std::pair<uint8_t, uint64_t>> registers;
            std::vector<bozo::render::Vertex> vertices;
            std::vector<uint8_t> adc;
            std::vector<uint32_t> colours;
            std::vector<std::array<int16_t, 4>> deltas;
            std::vector<uint8_t> weightIndex;
            // Skinned: the section (its bit in the visibility mask), per vertex the normal and four bones with weights.
            uint32_t section = 0;
            std::vector<std::array<float, 3>> normals;
            std::vector<std::array<uint8_t, 4>> bones;
            std::vector<std::array<float, 4>> weights;
            // The vertices' bounding box (found on first use): a box wholly inside the depth range needs no clipping.
            mutable bool boundsKnown = false;
            mutable float lo[3] = {0, 0, 0}, hi[3] = {0, 0, 0};
            // Texture coordinates wholly within [0, 1] on that axis: no wrap needed there.
            mutable bool insideU = false, insideV = false;
            mutable bool uvKnown = false;
        };

        struct Node
        {
            int8_t shader = 0;
            uint8_t kind = 0; // 0 static, 2 nothing to draw, 3 skinned
            uint16_t number = 0;
            std::vector<uint32_t> colours; // no indexed colours in this game
            std::vector<Batch> batches;
            mutable int maxBone = -1; // the highest bone index (found on first draw)
            uint32_t geoOffset = 0, geoLength = 0;
            std::vector<uint32_t> geoBlocks;
        };

        struct Mesh
        {
            std::string name; // "ter  101" (traces)
            std::unordered_map<uint32_t, Node> byOffset; // record offset -> node
        };

        // A converted file, read whole.
        struct Bytes
        {
            std::vector<uint8_t> data;
            size_t at = 0;
            bool open(const std::string &path)
            {
                FILE *f = std::fopen(path.c_str(), "rb");
                if (!f)
                    return false;
                std::fseek(f, 0, SEEK_END);
                const long size = std::ftell(f);
                std::fseek(f, 0, SEEK_SET);
                data.resize(size > 0 ? static_cast<size_t>(size) : 0);
                const bool ok = std::fread(data.data(), 1, data.size(), f) == data.size();
                std::fclose(f);
                return ok;
            }
        };
        size_t take(void *to, size_t size, size_t count, Bytes &f) // as fread
        {
            const size_t n = std::min(count, size ? (f.data.size() - f.at) / size : 0);
            if (n)
                std::memcpy(to, f.data.data() + f.at, n * size);
            f.at += n * size;
            return n;
        }
        template <typename T> bool get(Bytes &f, T &v) { return take(&v, sizeof(T), 1, f) == 1; }

        bool readBatch(Bytes &f, Batch &batch, bool skinned)
        {
            uint8_t registerCount = 0;
            uint32_t count = 0;
            bool ok = get(f, batch.texture) && get(f, batch.source) && get(f, batch.prim) && get(f, batch.colourMode) &&
                      get(f, registerCount) && get(f, count) && count < 0x100000u;
            for (uint32_t r = 0; ok && r < registerCount; ++r)
            {
                uint8_t reg = 0, pad[7];
                uint64_t value = 0;
                ok = get(f, reg) && take(pad, 1, 7, f) == 7 && get(f, value);
                batch.registers.emplace_back(reg, value);
            }
            if (!ok)
                return false;
            batch.vertices.resize(count);
            batch.adc.resize(count);
            batch.colours.resize(count);
            if (skinned)
            {
                batch.normals.resize(count);
                batch.bones.resize(count);
                batch.weights.resize(count);
            }
            for (uint32_t v = 0; ok && v < count; ++v)
            {
                bozo::render::Vertex &out = batch.vertices[v];
                uint8_t pad[7];
                if (skinned)
                {
                    float p[8];
                    ok = take(p, 4, 8, f) == 8 && get(f, batch.colours[v]) && take(batch.bones[v].data(), 1, 4, f) == 4 &&
                         take(batch.weights[v].data(), 4, 4, f) == 4 && get(f, batch.adc[v]) && take(pad, 1, 7, f) == 7;
                    out.x = p[0], out.y = p[1], out.z = p[2], out.u = p[6], out.v = p[7];
                    batch.normals[v] = {p[3], p[4], p[5]};
                }
                else
                {
                    float p[5];
                    ok = take(p, 4, 5, f) == 5 && get(f, batch.colours[v]) && get(f, batch.adc[v]) && take(pad, 1, 3, f) == 3;
                    out.x = p[0], out.y = p[1], out.z = p[2], out.u = p[3], out.v = p[4];
                }
            }
            if (ok && batch.colourMode == 2)
            {
                batch.deltas.resize(count);
                batch.weightIndex.resize(count);
                for (uint32_t v = 0; ok && v < count; ++v)
                {
                    uint8_t pad[3];
                    ok = take(batch.deltas[v].data(), 2, 4, f) == 4 && get(f, batch.weightIndex[v]) && take(pad, 1, 3, f) == 3;
                    batch.weightIndex[v] &= 3u;
                }
            }
            return ok;
        }

        // Batches in a row with the same texture, state and section become one (the disc has one per VU1 buffer, some seventy
        // vertices: a crowded battle was thousands of draws a frame). A strip's first two vertices draw nothing, so strips
        // join as they are; a clamped axis (texture coordinates all in [0, 1]) is not joined to one that repeats.
        void joinBatches(std::vector<Batch> &batches)
        {
            const auto inside = [](Batch &b)
            {
                b.insideU = b.insideV = true;
                for (const auto &p : b.vertices)
                {
                    b.insideU = b.insideU && p.u >= 0.0f && p.u <= 1.0f;
                    b.insideV = b.insideV && p.v >= 0.0f && p.v <= 1.0f;
                }
            };
            const auto same = [](const Batch &a, const Batch &b)
            {
                if (a.texture != b.texture || (a.source == kNoTexture) != (b.source == kNoTexture) || a.prim != b.prim ||
                    a.colourMode != b.colourMode || a.section != b.section || a.insideU != b.insideU || a.insideV != b.insideV ||
                    a.registers.size() != b.registers.size() || a.normals.empty() != b.normals.empty())
                    return false;
                for (size_t r = 0; r < a.registers.size(); ++r)
                    if (a.registers[r].first != b.registers[r].first ||
                        (a.registers[r].first != 0xf2 && a.registers[r].second != b.registers[r].second)) // 0xf2: an offset
                        return false;
                return true;
            };
            const auto append = [](auto &to, const auto &from) { to.insert(to.end(), from.begin(), from.end()); };
            std::vector<Batch> out;
            for (Batch &b : batches)
            {
                const uint32_t type = b.prim & 7u;
                if (type == 4u)
                    for (size_t v = 0; v < std::min<size_t>(2, b.adc.size()); ++v)
                        b.adc[v] = 1;
                inside(b);
                if (!out.empty() && (type == 4u || (type == 3u && out.back().vertices.size() % 3 == 0)) && same(out.back(), b))
                {
                    Batch &a = out.back();
                    append(a.vertices, b.vertices);
                    append(a.adc, b.adc);
                    append(a.colours, b.colours);
                    append(a.deltas, b.deltas);
                    append(a.weightIndex, b.weightIndex);
                    append(a.normals, b.normals);
                    append(a.bones, b.bones);
                    append(a.weights, b.weights);
                }
                else
                    out.push_back(std::move(b));
            }
            batches = std::move(out);
        }

        std::shared_ptr<const Mesh> loadMesh(const uint32_t &file)
        {
            char name[16];
            std::snprintf(name, sizeof(name), "/%05u.mesh", file);
            Bytes f;
            if (!f.open(meshDir() + name))
            {
                std::fprintf(stderr, "[rotk:3d] %s%s cannot be read: what it draws is missing until it can\n", meshDir().c_str(), name);
                return nullptr;
            }
            auto mesh = std::make_shared<Mesh>();
            char magic[4], type[5] = {};
            uint32_t version = 0, nodes = 0, index = 0, size = 0;
            bool ok = take(magic, 1, 4, f) == 4 && std::memcmp(magic, "ROTM", 4) == 0 && get(f, version) && version == 2 &&
                      get(f, nodes) && take(type, 1, 4, f) == 4 && get(f, index) && get(f, size);
            mesh->name = std::string(type) + " " + std::to_string(index);
            for (uint32_t n = 0; ok && n < nodes; ++n)
            {
                Node node;
                uint32_t offset = 0, batchCount = 0, blocks = 0;
                ok = get(f, offset) && get(f, node.shader) && get(f, node.kind) && get(f, node.number) && get(f, batchCount) &&
                     get(f, node.geoOffset) && get(f, node.geoLength) && get(f, blocks) && blocks == (node.geoLength + kFingerprint - 1) / kFingerprint;
                if (!ok)
                    break;
                node.geoBlocks.resize(blocks);
                ok = take(node.geoBlocks.data(), 4, blocks, f) == blocks;
                uint32_t sections = 1;
                if (ok && node.kind == 3)
                    ok = get(f, sections);
                for (uint32_t s = 0; ok && s < sections; ++s)
                {
                    uint32_t section = 0;
                    if (node.kind == 3)
                        ok = get(f, section) && get(f, batchCount);
                    for (uint32_t b = 0; ok && b < batchCount; ++b)
                    {
                        Batch batch;
                        batch.section = section;
                        ok = readBatch(f, batch, node.kind == 3);
                        node.batches.push_back(std::move(batch));
                    }
                }
                joinBatches(node.batches);
                mesh->byOffset.emplace(offset, std::move(node));
            }
            if (!ok)
                std::fprintf(stderr, "[rotk:3d] %s%s: truncated or malformed\n", meshDir().c_str(), name);
            return ok ? mesh : nullptr;
        }

        // CRC-32 (zlib's: reflected, polynomial 0xedb88320) of n bytes of RAM from `address`.
        uint32_t crc32(const uint8_t *rdram, uint32_t address, uint32_t n)
        {
            static const auto table = []
            {
                std::array<uint32_t, 256> t{};
                for (uint32_t i = 0; i < 256; ++i)
                {
                    uint32_t c = i;
                    for (int k = 0; k < 8; ++k)
                        c = (c & 1) ? 0xedb88320u ^ (c >> 1) : c >> 1;
                    t[i] = c;
                }
                return t;
            }();
            uint32_t c = 0xffffffffu;
            for (uint32_t i = 0; i < n; ++i)
                c = table[(c ^ rdram[(address + i) & 0x1ffffffu]) & 0xffu] ^ (c >> 8);
            return c ^ 0xffffffffu;
        }

        // How many 64-byte blocks of a mesh's geometry the resource at `payload` still has as they were on the disc: the
        // game writes TEX0 and TEX1 into static geometry and pointers into a skin's tables, nothing else.
        uint32_t geometryScore(const uint8_t *rdram, const Mesh &m, uint32_t payload)
        {
            const CostTimer timer(Cost::Match);
            uint32_t score = 0;
            for (const auto &[offset, node] : m.byOffset)
                for (uint32_t b = 0; b < node.geoBlocks.size(); ++b)
                {
                    const uint32_t at = b * kFingerprint, n = std::min<uint32_t>(kFingerprint, node.geoLength - at);
                    if (crc32(rdram, payload + node.geoOffset + at, n) == node.geoBlocks[b])
                        ++score;
                }
            return score;
        }

        // meshes.idx: (node count, size word, slot count) of a resource's header -> the meshes with that header.
        const std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::vector<uint32_t>> &meshIndex()
        {
            static const auto index = []
            {
                std::map<std::tuple<uint32_t, uint32_t, uint32_t>, std::vector<uint32_t>> i;
                Bytes f;
                char magic[4];
                uint32_t count = 0, e[5];
                if (f.open(meshDir() + "/meshes.idx") && take(magic, 1, 4, f) == 4 && std::memcmp(magic, "ROTI", 4) == 0 && get(f, count))
                    for (uint32_t n = 0; n < count && take(e, 4, 5, f) == 5; ++n)
                        i[{e[1], e[2], e[3]}].push_back(e[0]);
                else
                    std::fprintf(stderr, "[rotk:3d] no converted meshes at %s (tools/rotk_meshes.py)\n", meshDir().c_str());
                return i;
            }();
            return index;
        }

        // The mesh resources seen in memory: a node's record -> its resource's payload, a payload -> its mesh. Dropped when
        // one is created (0x13ecd0) or a save state is loaded.
        std::unordered_map<uint32_t, uint32_t> g_payloadOf;
        std::unordered_map<uint32_t, std::shared_ptr<const Mesh>> g_meshAt;

        // The payload a record lies in: its container's header ("OBF ", version 0x104), found back from the record (the
        // resources are 128-byte aligned in memory). 0 when there is none.
        uint32_t payloadOf(const uint8_t *rdram, uint32_t record)
        {
            if (const auto it = g_payloadOf.find(record); it != g_payloadOf.end())
                return it->second;
            uint32_t found = 0;
            for (uint32_t at = record & kMask & ~0x7fu, n = 0; at >= 0x100000u && n < 0x4000u && !found; at -= 0x80u, ++n)
                if (read32(rdram, at) == 0x2046424fu && read32(rdram, at + 4) == 0x104u && read32(rdram, at + 8) == 0x44414548u)
                    found = at;
            return g_payloadOf[record] = found;
        }

        FileCache<uint32_t, Mesh> g_meshes(loadMesh); // by file number
        std::tuple<uint32_t, uint32_t, uint32_t> headerOf(const uint8_t *rdram, uint32_t payload)
        {
            return {read32(rdram, payload + 0x10) & 0xffffu, read32(rdram, payload + 0x14), read32(rdram, payload + 0x18)};
        }
        // A mesh resource just read from the disc: every converted mesh with its header, before it is drawn.
        void wantMeshes(const uint8_t *rdram, uint32_t payload)
        {
            if (const auto it = meshIndex().find(headerOf(rdram, payload)); it != meshIndex().end())
                for (uint32_t file : it->second)
                    g_meshes.want(file);
        }

        const Mesh *meshAt(const uint8_t *rdram, uint32_t payload)
        {
            if (const auto it = g_meshAt.find(payload); it != g_meshAt.end())
                return it->second.get();
            const auto key = headerOf(rdram, payload);
            std::shared_ptr<const Mesh> best;
            uint32_t bestScore = 0, second = 0;
            bool unread = false;
            if (const auto it = meshIndex().find(key); it != meshIndex().end())
                for (uint32_t file : it->second)
                {
                    std::shared_ptr<const Mesh> mesh;
                    {
                        const CostTimer timer(Cost::Mesh);
                        mesh = g_meshes.get(file);
                    }
                    if (!mesh)
                    {
                        unread = true;
                        continue;
                    }
                    const uint32_t score = it->second.size() == 1 ? 1 : geometryScore(rdram, *mesh, payload);
                    if (!best || score > bestScore)
                        second = bestScore, best = mesh, bestScore = score;
                    else
                        second = std::max(second, score);
                }
            if (unread) // not kept: the file is tried again (g_meshes keeps what was read)
                return best.get();
            if (!best)
                std::fprintf(stderr, "[rotk:3d] frame %u: the mesh at %x (%u nodes, size %x, %u slots) is not converted\n", frame(rdram), payload,
                            std::get<0>(key), std::get<1>(key), std::get<2>(key));
            else if (traceLevel() >= 2)
                std::printf("[rotk:3d] frame %u: mesh at %x is %s%s (%u blocks, the next best %u)\n", frame(rdram), payload, best->name.c_str(),
                            bestScore <= second ? ", AMBIGUOUS" : "", bestScore, second);
            return (g_meshAt[payload] = std::move(best)).get();
        }

        void forgetMeshes()
        {
            g_payloadOf.clear();
            g_meshAt.clear();
        }

        // ---- Drawing -----------------------------------------------------------------------------------------------------
        // a * b (column-major 4x4: column c is m[4c..4c+3], p' = M p).
        void multiply(const float a[16], const float b[16], float out[16])
        {
            for (int c = 0; c < 4; ++c)
                for (int r = 0; r < 4; ++r)
                    out[c * 4 + r] = a[r] * b[c * 4] + a[4 + r] * b[c * 4 + 1] + a[8 + r] * b[c * 4 + 2] + a[12 + r] * b[c * 4 + 3];
        }

        uint32_t g_frameSeen = 0, g_drawn = 0, g_missing = 0, g_offscreen = 0, g_untextured = 0, g_skins = 0;

        void count(const uint8_t *rdram, uint32_t &which)
        {
            if (traceLevel() >= 1 && frame(rdram) != g_frameSeen)
            {
                if (g_frameSeen % 60 == 0 && (g_drawn || g_missing || g_skins))
                    std::printf("[rotk:3d] frame %u: %u nodes drawn, %u skins, %u without a mesh, %u off-screen, %u batches without their texture\n",
                                g_frameSeen, g_drawn, g_skins, g_missing, g_offscreen, g_untextured);
                g_frameSeen = frame(rdram);
                g_drawn = g_missing = g_offscreen = g_untextured = g_skins = 0;
            }
            ++which;
        }

        // The VU programs only send triangles that land inside the GS's guard band and Z range (ADC otherwise; the
        // nodes that reach the camera go through the clipping programs). The renderer divides z by w per vertex and
        // wraps GS Z past its range as the GS does, so a triangle reaching behind the camera or past the near Z gets a
        // wrong depth and disappears. Cut here instead, in clip space where the planes are linear: w > 0, the GS Z
        // (z / w) >= 0 and <= the 24-bit range.
        // The range kept is the GS's 24 bits less a margin: a cut vertex lands on the plane, and the renderer computes
        // its Z again as z / w in floats. There w is small (0.07 in the forest) and comes out of a sum of terms in the
        // hundreds, so its last bits move Z by thousands of units; on the maximum itself some vertices came out past
        // it, where the renderer wraps Z as the GS does, to the far end. The triangle's depth went wrong, and the coarse
        // ground under the forest's grass layer showed through at the camera's feet for single frames as the camera
        // moved (issue #5). 1/64 of the range off the near end: a few millimetres of world in front of the lens.
        constexpr float kDepthClip = 16777215.0f * (1.0f - 1.0f / 64.0f);
        void clipToDepthRange(std::vector<bozo::render::Vertex> &triangles, const float m[16])
        {
            constexpr float kWMin = 1.0e-3f;
            const auto distance = [m](const bozo::render::Vertex &v, int plane)
            {
                const float w = m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15];
                if (plane == 0)
                    return w - kWMin;
                const float z = m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14];
                return plane == 1 ? z : kDepthClip * w - z;
            };
            bool change = false;
            for (size_t i = 0; i < triangles.size() && !change; ++i)
                for (int p = 0; p < 3 && !change; ++p)
                    change = !(distance(triangles[i], p) >= 0.0f);
            if (!change)
                return;
            const auto lerp = [](const bozo::render::Vertex &a, const bozo::render::Vertex &b, float t)
            {
                bozo::render::Vertex o = a;
                o.x = a.x + t * (b.x - a.x), o.y = a.y + t * (b.y - a.y), o.z = a.z + t * (b.z - a.z);
                o.u = a.u + t * (b.u - a.u), o.v = a.v + t * (b.v - a.v), o.fog = a.fog + t * (b.fog - a.fog);
                o.q = a.q + t * (b.q - a.q);
                uint32_t rgba = 0;
                for (int ch = 0; ch < 32; ch += 8)
                {
                    const float ca = static_cast<float>((a.rgba >> ch) & 0xffu), cb = static_cast<float>((b.rgba >> ch) & 0xffu);
                    rgba |= static_cast<uint32_t>(std::lround(ca + t * (cb - ca))) << ch;
                }
                o.rgba = rgba;
                return o;
            };
            thread_local std::vector<bozo::render::Vertex> out; // reused (swapped with the caller's buffer), per thread
            out.clear();
            out.reserve(triangles.size());
            for (size_t t = 0; t + 2 < triangles.size(); t += 3)
            {
                bozo::render::Vertex poly[12], next[12];
                int n = 3;
                for (int k = 0; k < 3; ++k)
                    poly[k] = triangles[t + static_cast<size_t>(k)];
                for (int p = 0; p < 3 && n >= 3; ++p)
                {
                    float d[12];
                    bool allIn = true;
                    for (int k = 0; k < n; ++k)
                        allIn = (d[k] = distance(poly[k], p)) >= 0.0f && allIn;
                    if (allIn)
                        continue;
                    int n2 = 0;
                    for (int k = 0; k < n && n2 < 11; ++k)
                    {
                        const int k1 = (k + 1) % n;
                        if (d[k] >= 0.0f)
                            next[n2++] = poly[k];
                        // The cut always from the inside vertex: two triangles sharing an edge walk it in opposite
                        // directions, and computed each way the cut point can differ in its last bits (a sliver drawn
                        // twice or not at all). No capture changed with it.
                        if (d[k] >= 0.0f && !(d[k1] >= 0.0f))
                            next[n2++] = lerp(poly[k], poly[k1], d[k] / (d[k] - d[k1]));
                        else if (!(d[k] >= 0.0f) && d[k1] >= 0.0f)
                            next[n2++] = lerp(poly[k1], poly[k], d[k1] / (d[k1] - d[k]));
                    }
                    for (int k = 0; k < n2; ++k)
                        poly[k] = next[k];
                    n = n2;
                }
                for (int f = 1; f + 1 < n; ++f)
                    out.insert(out.end(), {poly[0], poly[f], poly[f + 1]});
            }
            triangles.swap(out);
        }

        // Whether the box lo..hi lies wholly inside clipToDepthRange's planes (w > kWMin, 0 <= z <= the 24-bit range
        // x w): the planes are linear in position, so its eight corners decide.
        bool boxInsideDepthRange(const float lo[3], const float hi[3], const float m[16])
        {
            constexpr float kWMin = 1.0e-3f;
            for (int c = 0; c < 8; ++c)
            {
                const float x = (c & 1) ? hi[0] : lo[0], y = (c & 2) ? hi[1] : lo[1], z = (c & 4) ? hi[2] : lo[2];
                const float w = m[3] * x + m[7] * y + m[11] * z + m[15];
                const float gz = m[2] * x + m[6] * y + m[10] * z + m[14];
                if (!(w - kWMin >= 0.0f && gz >= 0.0f && kDepthClip * w - gz >= 0.0f))
                    return false;
            }
            return true;
        }

        // ---- The draw queue: the per-vertex work off the game thread ----
        //
        // The 3D draws go to the renderer in the game's order, but their vertex work (a static batch's colours, fog,
        // triangles and clipping; later the skinning) is a job run by a pool of workers. The game thread records each
        // draw (its material, matrix, texture and what the job needs, copied out of RAM where RAM can change), and the
        // queue is flushed, its jobs run in parallel and its draws submitted in order, before any other use of the
        // renderer (the 2D, the screen filters, the frame's end: rotk::flushDraws). Ready draws (vertices already built)
        // queue as they are. ROTK_DRAW_THREADS=<n> sets the workers (0: the jobs run on the game thread at the flush).
        void transformPoint(const float m[16], const float in[3], float w, float out[3]);

        // A box wholly past one side of the picture, a fifth of it to spare (the camera moves on between the game's frames).
        bool boxOffScreen(const float lo[3], const float hi[3], const float m[16])
        {
            bool left = true, right = true, above = true, below = true;
            for (int i = 0; i < 8; ++i)
            {
                const float x = (i & 1) ? hi[0] : lo[0], y = (i & 2) ? hi[1] : lo[1], z = (i & 4) ? hi[2] : lo[2];
                const float sx = m[0] * x + m[4] * y + m[8] * z + m[12], sy = m[1] * x + m[5] * y + m[9] * z + m[13],
                            w = m[3] * x + m[7] * y + m[11] * z + m[15];
                // As half planes, w as it is: right behind the camera too.
                left = left && sx < 1692.0f * w;
                right = right && sx > 2404.0f * w;
                above = above && sy < 1734.0f * w;
                below = below && sy > 2362.0f * w;
            }
            return left || right || above || below;
        }

        struct Deferred
        {
            bozo::render::Material material;
            float matrix[16];
            std::shared_ptr<const bozo::render::Texture> texture;
            std::vector<bozo::render::Vertex> vertices; // the job's output, or the ready draw's
            // A static batch (drawNode): its source data stays in the mesh cache for the program's life.
            const Batch *batch = nullptr;
            const Node *node = nullptr;
            float fogK = 0.0f;
            bool fogged = false, clip = false;
            // Set 1's texture animation (shader type 5): added to every vertex's s / t.
            float stShift[2] = {0.0f, 0.0f};
            bool fullWidth = false; // covers the whole picture: widescreen does not squeeze it
            // Shader type 4's colour animation: VU 4..7's w (DS+0x5cc + 0x10 i, the set-up 0x2201a8's doubled
            // instance values) and VU 130.y less 8388608 (DS+0x534: 128).
            float colourWeights[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            float colourBias = 128.0f;
            // A skinned batch (drawSkin): the batch, its draw's inputs (SkinInputs, by index), and for the silhouette
            // pass the fog colour its vertices take.
            const Batch *skin = nullptr;
            size_t skinInputs = 0;
            bool silhouette = false;
            uint32_t silhouetteColour = 0;
            // A second pass over the same vertices (the skins' alpha split): the entry whose vertices it draws.
            long copyFrom = -1;
            // The object it belongs to, stable from one game frame to the next (Renderer::setKey: a window frame rate
            // above the game's draws it between its two frames' matrices); 0 none (drawn as the newest frame has it).
            uint64_t key = 0, base = 0; // base: what alike instances share (Renderer::setKey's)
            // Screen-space triangles tracked from one game frame to the next (Renderer::drawTracked): one id per
            // triangle (0: none); empty for an ordinary draw.
            std::vector<uint64_t> ids;
        };

        // A skinned draw's inputs, copied out of RAM when it is recorded: the bones it uses, W, the lighting, the fade.
        struct SkinInputs
        {
            std::vector<std::array<float, 16>> bones;
            float w[16];
            float lighting[10][3];
            uint32_t fade = 0;
            bool fresh = true; // false: the node's own bind pose (the bones are the identity)
        };

        // The skinning of drawSkin's batches (the same arithmetic): each vertex blended by its four bones, lit on its
        // world-space normal, then the triangles and the clipping.
        void buildSkinBatch(Deferred &d, const SkinInputs &in)
        {
            static const std::array<float, 16> identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            const Batch &batch = *d.skin;
            const uint32_t type = batch.prim & 7u;
            thread_local std::vector<bozo::render::Vertex> skinned;
            skinned = batch.vertices;
            for (size_t v = 0; v < skinned.size(); ++v)
            {
                float p[3] = {}, n[3] = {};
                const float inPos[3] = {batch.vertices[v].x, batch.vertices[v].y, batch.vertices[v].z};
                for (int k = 0; k < 4; ++k)
                {
                    const float weight = batch.weights[v][k];
                    if (weight == 0.0f)
                        continue;
                    const uint8_t b = batch.bones[v][k];
                    const auto &m = in.fresh && b < in.bones.size() ? in.bones[b] : identity;
                    float bp[3], bn[3];
                    transformPoint(m.data(), inPos, 1.0f, bp);
                    transformPoint(m.data(), batch.normals[v].data(), 0.0f, bn);
                    for (int c = 0; c < 3; ++c)
                    {
                        p[c] += weight * bp[c];
                        n[c] += weight * bn[c];
                    }
                }
                skinned[v].x = p[0];
                skinned[v].y = p[1];
                skinned[v].z = p[2];
                float wn[3];
                transformPoint(in.w, n, 0.0f, wn);
                const float len = std::sqrt(wn[0] * wn[0] + wn[1] * wn[1] + wn[2] * wn[2]);
                if (len > 0.0f)
                    for (float &c : wn)
                        c /= len;
                const float terms[10] = {1.0f, wn[0] * wn[0], wn[1] * wn[1], wn[2] * wn[2], wn[0] * wn[1],
                                         wn[0] * wn[2], wn[1] * wn[2], wn[0], wn[1], wn[2]};
                uint32_t rgba = 0;
                for (int c = 0; c < 3; ++c)
                {
                    float light = 0.0f;
                    for (int k = 0; k < 10; ++k)
                        light += in.lighting[k][c] * terms[k];
                    const float value = static_cast<float>((batch.colours[v] >> (c * 8)) & 0xffu) * (light > 0.0f ? light : 0.0f);
                    rgba |= static_cast<uint32_t>(value < 255.0f ? value : 255.0f) << (c * 8);
                }
                const uint32_t alpha = ((batch.colours[v] >> 24) & 0xffu) * in.fade / 0x80u;
                skinned[v].rgba = rgba | std::min<uint32_t>(alpha, 0xffu) << 24;
            }
            std::vector<bozo::render::Vertex> &triangles = d.vertices;
            triangles.clear();
            for (size_t i = 2; i < skinned.size(); ++i)
            {
                if (batch.adc[i])
                    continue;
                if (type == 3)
                {
                    if (i % 3 == 2)
                        triangles.insert(triangles.end(), {skinned[i - 2], skinned[i - 1], skinned[i]});
                }
                else if (type == 4)
                    triangles.insert(triangles.end(), {skinned[i - 2], skinned[i - 1], skinned[i]});
                else
                    triangles.insert(triangles.end(), {skinned[0], skinned[i - 1], skinned[i]});
            }
            if (!triangles.empty())
                clipToDepthRange(triangles, d.matrix);
            if (d.silhouette)
                for (auto &v : triangles)
                    v.rgba = (v.rgba & 0xff000000u) | d.silhouetteColour;
        }

        void buildStaticBatch(Deferred &d)
        {
            const Batch &batch = *d.batch;
            const Node &node = *d.node;
            const uint32_t type = batch.prim & 7u;
            const float *matrix = d.matrix;
            thread_local std::vector<bozo::render::Vertex> v;
            v.assign(batch.vertices.begin(), batch.vertices.end());
            for (size_t i = 0; i < v.size(); ++i)
            {
                const uint32_t c = batch.colours[i];
                v[i].u += d.stShift[0];
                v[i].v += d.stShift[1];
                v[i].rgba = batch.colourMode == 1 ? (node.colours.empty() ? 0x80808080u : node.colours[c & 0xffu]) : c;
                // Set 0's program 0x3b38 (type 4): RGBA = colour + (delta - bias) x weight, FTOI0 (truncated), the GS
                // keeping each field's low byte.
                if (batch.colourMode == 2)
                {
                    const float w = d.colourWeights[batch.weightIndex[i]];
                    uint32_t rgba = 0;
                    for (int k = 0; k < 4; ++k)
                    {
                        const float base = static_cast<float>((c >> (k * 8)) & 0xffu);
                        const float value = base + (static_cast<float>(batch.deltas[i][k]) - d.colourBias) * w;
                        rgba |= (static_cast<uint32_t>(static_cast<int32_t>(value)) & 0xffu) << (k * 8);
                    }
                    v[i].rgba = rgba;
                }
                // The VU programs' fog (fog_spec 1): F = min(K / clip.w, 255), K = DS+0x54c; GS F 255 = no fog.
                if (d.fogged)
                {
                    const float w = matrix[3] * v[i].x + matrix[7] * v[i].y + matrix[11] * v[i].z + matrix[15];
                    const float f = d.fogK / w;
                    v[i].fog = w > 0.0f ? (f < 255.0f ? f : 255.0f) / 255.0f : 1.0f;
                }
            }
            std::vector<bozo::render::Vertex> &triangles = d.vertices;
            triangles.clear();
            for (size_t i = 2; i < v.size(); ++i)
            {
                if (batch.adc[i])
                    continue;
                if (type == 3)
                {
                    if (i % 3 == 2)
                        triangles.insert(triangles.end(), {v[i - 2], v[i - 1], v[i]});
                }
                else if (type == 4)
                    triangles.insert(triangles.end(), {v[i - 2], v[i - 1], v[i]});
                else
                    triangles.insert(triangles.end(), {v[0], v[i - 1], v[i]});
            }
            if (d.clip && !triangles.empty())
                clipToDepthRange(triangles, matrix);
        }

        class DrawQueue
        {
        public:
            DrawQueue()
            {
                const char *n = env("ROTK_DRAW_THREADS");
                const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
                const unsigned want = n ? static_cast<unsigned>(std::atoi(n)) : std::min(6u, cores > 4u ? cores / 2u : 1u);
                for (unsigned i = 0; i < want; ++i)
                    m_workers.emplace_back([this] { work(); });
            }
            ~DrawQueue()
            {
                {
                    std::lock_guard lock(m_mutex);
                    m_stop = true;
                }
                m_wake.notify_all();
                for (auto &t : m_workers)
                    t.join();
            }

            // The next entry, in order; `job`: its vertices come from a job (a static batch), else they are set now.
            Deferred &push(bool job)
            {
                if (m_count == m_entries.size())
                    m_entries.emplace_back();
                Deferred &d = m_entries[m_count++];
                d.batch = nullptr;
                d.node = nullptr;
                d.stShift[0] = d.stShift[1] = 0.0f; // else a static draw keeps the last animated one's (issue #57)
                d.fullWidth = false;
                d.skin = nullptr;
                d.silhouette = false;
                d.copyFrom = -1;
                d.key = m_key;
                d.base = m_base;
                d.ids.clear();
                m_jobs += job ? 1 : 0;
                return d;
            }
            // The key push() gives the entries that follow (0: none), and what alike instances share (0: the key).
            void setKey(uint64_t key, uint64_t base = 0)
            {
                m_key = key;
                m_base = base;
            }
            long index(const Deferred &d) const { return static_cast<long>(&d - m_entries.data()); }
            Deferred &lastEntry() { return m_entries[m_count - 1]; }

            // A skinned draw's inputs, kept until the flush (by index: the pool grows).
            size_t pushSkinInputs()
            {
                if (m_skinCount == m_skins.size())
                    m_skins.emplace_back();
                return m_skinCount++;
            }
            SkinInputs &skinInputs(size_t i) { return m_skins[i]; }

            // ROTK_PICK=x,y,frame (x and y 0..1 of the picture): prints every triangle over that point in that frame, in
            // drawing order, with its material: the answer to "what is this on the screen".
            void pick()
            {
                static const std::array<double, 3> at = []
                {
                    std::array<double, 3> a{-1, -1, -1};
                    if (const char *e = env("ROTK_PICK"))
                        std::sscanf(e, "%lf,%lf,%lf", &a[0], &a[1], &a[2]);
                    return a;
                }();
                static uint32_t frames = 0;
                if (at[2] < 0 || ++frames != static_cast<uint32_t>(at[2]))
                    return;
                const float px = 1792.0f + 512.0f * static_cast<float>(at[0]), py = 1824.0f + 448.0f * static_cast<float>(at[1]);
                for (size_t i = 0; i < m_count; ++i)
                {
                    const Deferred &d = m_entries[i];
                    const auto &v = d.copyFrom >= 0 ? m_entries[static_cast<size_t>(d.copyFrom)].vertices : d.vertices;
                    for (size_t t = 0; t + 2 < v.size(); t += 3)
                    {
                        float s[3][3];
                        bool front = true;
                        for (int k = 0; k < 3; ++k)
                        {
                            const float p[4] = {v[t + k].x, v[t + k].y, v[t + k].z, 1.0f};
                            float o[4] = {};
                            for (int r = 0; r < 4; ++r)
                                for (int c = 0; c < 4; ++c)
                                    o[r] += d.matrix[4 * c + r] * p[c];
                            front = front && o[3] > 0.0f;
                            for (int r = 0; r < 3; ++r)
                                s[k][r] = o[r] / o[3];
                        }
                        const auto edge = [&](int a, int b)
                        { return (s[b][0] - s[a][0]) * (py - s[a][1]) - (s[b][1] - s[a][1]) * (px - s[a][0]); };
                        const float e0 = edge(0, 1), e1 = edge(1, 2), e2 = edge(2, 0);
                        if (!front || !((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0)))
                            continue;
                        const auto &m = d.material;
                        std::printf("[rotk:3d] pick: draw %zu %s blend %d gs %d (%d%d%d%d fix %d) function %d alpha %d, alpha test %d/%d/%d z test %d write %d texture %ux%u %016llx",
                                    i, d.skin ? "skin" : d.batch ? "mesh" : "strip", static_cast<int>(m.blend), m.gsBlend, m.blendA,
                                    m.blendB, m.blendC, m.blendD, m.blendFix, static_cast<int>(m.textureFunction), m.textureAlpha, m.alphaTest,
                                    static_cast<int>(m.alphaFunc), m.alphaRef, m.depthTest, m.depthWrite, d.texture ? d.texture->width : 0,
                                    d.texture ? d.texture->height : 0, d.texture ? (unsigned long long)d.texture->key : 0ull);
                        for (int k = 0; k < 3; ++k)
                            std::printf(" (%.0f %.0f %.0f st %.2f %.2f %08x)", s[k][0] - 1792.0f, s[k][1] - 1824.0f, s[k][2], v[t + k].u,
                                        v[t + k].v, v[t + k].rgba);
                        std::printf("\n");
                    }
                }
            }

            void flush()
            {
                if (m_count == 0)
                    return;
                if (m_jobs > 0)
                    runJobs();
                pick();
                auto &renderer = bozo::render::Renderer::instance();
                const float squeeze = wideSqueeze();
                uint64_t lastKey = 0;
                renderer.setKey(0);
                for (size_t i = 0; i < m_count; ++i)
                {
                    Deferred &d = m_entries[i];
                    const auto &vertices = d.copyFrom >= 0 ? m_entries[static_cast<size_t>(d.copyFrom)].vertices : d.vertices;
                    // Widescreen: x' = 2048 + (x - 2048) s after the projection, i.e. row 0 = s row 0 + 2048 (1 - s) row 3.
                    if (widescreen() && !d.fullWidth)
                        for (int c = 0; c < 4; ++c)
                            d.matrix[4 * c] = squeeze * d.matrix[4 * c] + 2048.0f * (1.0f - squeeze) * d.matrix[4 * c + 3];
                    if (!vertices.empty())
                    {
                        if (d.key != lastKey)
                            renderer.setKey(lastKey = d.key, d.base);
                        if (!d.ids.empty() && d.ids.size() * 3 == vertices.size())
                        {
                            // Tracked draws are in screen space (no matrix): widescreen's squeeze on the vertices.
                            const bozo::render::Vertex *v = vertices.data();
                            static std::vector<bozo::render::Vertex> wide;
                            if (widescreen())
                            {
                                wide.assign(vertices.begin(), vertices.end());
                                // The interface's glows (no depth test, on its plane: Z 694428 in play, 694532 in the
                                // menus) go with the HUD element they are on.
                                float move = 0.0f;
                                if (!d.material.depthTest && vertices[0].z > 694000.0f && vertices[0].z < 695000.0f)
                                {
                                    float x = 0.0f, y = 0.0f;
                                    for (const auto &q : wide)
                                        x += q.x, y += q.y;
                                    move = hudShiftAt(x / static_cast<float>(wide.size()), y / static_cast<float>(wide.size()));
                                }
                                for (auto &q : wide)
                                    q.x = wideX(q.x) + move;
                                v = wide.data();
                            }
                            renderer.drawTracked(d.material, v, static_cast<uint32_t>(vertices.size()), d.texture, d.ids.data());
                        }
                        else
                            renderer.draw(d.material, d.matrix, vertices.data(), static_cast<uint32_t>(vertices.size()), d.texture);
                    }
                    d.texture.reset();
                }
                renderer.setKey(0); // the 2D and the screen filters that follow: not interpolated
                m_count = 0;
                m_jobs = 0;
                m_skinCount = 0;
            }

        private:
            // The entries [0, m_count) shared out: the workers and the game thread take them by index until none is
            // left. m_total is what the takers compare with: 0 outside a run, so a worker late out of the last run
            // never touches entries the game thread is filling.
            void runJobs()
            {
                m_done.store(0);
                m_total.store(m_count);
                m_next.store(0);
                if (!m_workers.empty())
                {
                    {
                        std::lock_guard lock(m_mutex);
                        ++m_generation;
                    }
                    m_wake.notify_all();
                }
                drain();
                if (!m_workers.empty())
                {
                    std::unique_lock lock(m_mutex);
                    m_finished.wait(lock, [&] { return m_done.load() >= m_count; });
                }
                m_total.store(0);
            }
            void drain()
            {
                for (;;)
                {
                    const size_t i = m_next.fetch_add(1);
                    if (i >= m_total.load())
                        return;
                    Deferred &d = m_entries[i];
                    if (d.batch)
                        buildStaticBatch(d);
                    else if (d.skin)
                        buildSkinBatch(d, m_skins[d.skinInputs]);
                    if (m_done.fetch_add(1) + 1 >= m_total.load())
                    {
                        std::lock_guard lock(m_mutex);
                        m_finished.notify_all();
                    }
                }
            }
            void work()
            {
                uint64_t seen = 0;
                for (;;)
                {
                    {
                        std::unique_lock lock(m_mutex);
                        m_wake.wait(lock, [&] { return m_stop || m_generation != seen; });
                        if (m_stop)
                            return;
                        seen = m_generation;
                    }
                    drain();
                }
            }

            std::vector<Deferred> m_entries; // reused: their vertex buffers keep their capacity
            size_t m_count = 0;
            std::vector<SkinInputs> m_skins;
            size_t m_skinCount = 0;
            int m_jobs = 0;
            std::vector<std::thread> m_workers;
            std::mutex m_mutex;
            std::condition_variable m_wake, m_finished;
            uint64_t m_generation = 0;
            bool m_stop = false;
            uint64_t m_key = 0, m_base = 0;
            std::atomic<size_t> m_next{0}, m_done{0}, m_total{0};
        };

        DrawQueue &drawQueue()
        {
            static DrawQueue queue;
            return queue;
        }

        // A draw whose vertices are ready, queued in order (the vertices copied).
        void queueDraw(const bozo::render::Material &material, const float matrix[16], const bozo::render::Vertex *vertices,
                       uint32_t count, std::shared_ptr<const bozo::render::Texture> texture = nullptr)
        {
            if (count == 0)
                return;
            Deferred &d = drawQueue().push(false);
            d.material = material;
            std::memcpy(d.matrix, matrix, sizeof(d.matrix));
            d.texture = std::move(texture);
            d.vertices.assign(vertices, vertices + count);
        }

        // Shader type 5's texture animation: the VU program reads the parameter qword P after each PRIM tag (kept by the
        // converter as pseudo-registers 0xf0 = (x, y), 0xf1 = (z, w)) and adds floor(frac(P.xy x T) x P.z) x P.w to s and t,
        // T = the time the set-up 0x14a980 stores at DS+0xb10 before the render.
        void textureAnimation(const uint8_t *rdram, const Batch &batch, float shift[2])
        {
            uint64_t xy = 0, zw = 0;
            bool found = false;
            for (const auto &[reg, value] : batch.registers)
                if (reg == 0xf0)
                    xy = value, found = true;
                else if (reg == 0xf1)
                    zw = value;
            if (!found)
                return;
            const auto asFloat = [](uint64_t bits)
            {
                const uint32_t low = static_cast<uint32_t>(bits);
                float f;
                std::memcpy(&f, &low, 4);
                return f;
            };
            const float time = readFloat(rdram, read32(rdram, kDrawState) + kDsTime);
            const float p[4] = {asFloat(xy), asFloat(xy >> 32), asFloat(zw), asFloat(zw >> 32)};
            for (int c = 0; c < 2; ++c)
            {
                const float a = p[c] * time;
                const float f = a - static_cast<float>(static_cast<int32_t>(a)); // FTOI0 truncates
                const float steps = static_cast<float>(static_cast<int32_t>(f * p[2]));
                // A still surface has P = (0, 0, 0, +inf bits); the VU has no infinity, 0 times it is 0 (here a NaN: the
                // third level's sky cards showed one texel).
                shift[c] = steps != 0.0f ? steps * p[3] : 0.0f;
            }
        }

        // A key told apart from the same `base` drawn earlier in this game frame (its n-th draw: base ^ n x a large odd
        // constant; the first keeps the base), so each draw of an object drawn several times has its own key.
        uint64_t instanceKey(const uint8_t *rdram, uint64_t base)
        {
            static std::unordered_map<uint64_t, uint32_t> seen;
            static uint32_t seenFrame = ~0u;
            if (frame(rdram) != seenFrame)
            {
                seen.clear();
                seenFrame = frame(rdram);
            }
            const uint32_t n = seen[base]++;
            return n == 0 ? base : base ^ (static_cast<uint64_t>(n) * 0xc2b2ae3d27d4eb4full);
        }

        // instanceKey for a node drawn at screen point (x, y) that may be drawn several times a frame: each draw takes
        // the key of the nearest unclaimed draw of that node the frame before, not of the draw at its rank. By rank, the
        // battle's selection ring paired with another character's ring whenever the rings' number or order changed, and
        // the frames between the game's drew it part way between the two: off its character's feet (issue #27, seen at
        // more than 60 frames a second). A node drawn once keeps its plain key.
        uint64_t instanceKeyNear(const uint8_t *rdram, uint64_t base, float x, float y)
        {
            struct Draw
            {
                float x, y;
                uint64_t key;
                bool claimed;
            };
            static std::unordered_map<uint64_t, std::vector<Draw>> before, now;
            static uint32_t nowFrame = ~0u;
            if (frame(rdram) != nowFrame)
            {
                before.swap(now);
                now.clear();
                nowFrame = frame(rdram);
            }
            auto &mine = now[base];
            if (mine.size() >= 32) // a node drawn this often (foliage): by rank, the matching would cost too much
            {
                const uint64_t key = base ^ (static_cast<uint64_t>(mine.size()) * 0xc2b2ae3d27d4eb4full);
                mine.push_back({x, y, key, true});
                return key;
            }
            const auto taken = [&](uint64_t key)
            {
                return std::any_of(mine.begin(), mine.end(), [&](const Draw &d) { return d.key == key; });
            };
            uint64_t key = 0;
            bool found = false;
            if (auto prev = before.find(base); prev != before.end())
            {
                Draw *best = nullptr;
                float bestDistance = 0.0f;
                for (Draw &d : prev->second)
                {
                    const float distance = (d.x - x) * (d.x - x) + (d.y - y) * (d.y - y);
                    if (!d.claimed && !taken(d.key) && (!best || distance < bestDistance))
                    {
                        best = &d;
                        bestDistance = distance;
                    }
                }
                if (best)
                {
                    best->claimed = true;
                    key = best->key;
                    found = true;
                }
            }
            if (!found)
                for (uint64_t n = 0;; ++n)
                {
                    key = n == 0 ? base : base ^ (n * 0xc2b2ae3d27d4eb4full);
                    if (!taken(key))
                        break;
                }
            mine.push_back({x, y, key, false});
            return key;
        }

        // A batch's TEX1 as the game wrote it when it loaded the mesh (0 on the disc): 0xffffffc10000016c on the ground
        // (three levels below the image, blended). The levels go through the renderer's GS LOD (-log2(1/w) 2^L + K), only
        // with texture smoothing off ("as the console does"); the PC's smoothing keeps its own.
        void gsTex1(uint64_t tex1, bozo::render::Material &material)
        {
            if (bozo::render::Renderer::instance().textureSmoothing() > 0)
                return;
            const uint32_t mxl = static_cast<uint32_t>((tex1 >> 2) & 7u), mmin = static_cast<uint32_t>((tex1 >> 6) & 7u);
            if (mxl == 0u || mmin < 2u) // one level: what the batch draws already
                return;
            auto &mip = material.mipmap;
            mip.levels = static_cast<uint8_t>(mxl);
            mip.linearTexel = mmin == 4u || mmin == 5u;
            mip.linearLevels = mmin == 3u || mmin == 5u;
            mip.lod = (tex1 & 1u) ? bozo::render::Material::Mipmap::Lod::Fixed : bozo::render::Material::Mipmap::Lod::FromQ;
            mip.shift = static_cast<uint8_t>((tex1 >> 19) & 3u);
            const int32_t k = static_cast<int32_t>(static_cast<uint32_t>(tex1 >> 32) << 20) >> 20; // signed 12 bits, 7.4
            mip.bias = static_cast<float>(k) / 16.0f;
        }

        // A solid texture the game draws without levels gets the GPU's own, chosen by the distance as the GS would: from the
        // full image its distant texels change from frame to frame as the camera moves (The Third Age's issue #24; three
        // levels and K -5 are its measured choice).
        void distantLevels(bozo::render::Material &material)
        {
            auto &mip = material.mipmap;
            if (mip.levels != 0u || bozo::render::Renderer::instance().textureSmoothing() > 0)
                return;
            mip.levels = 3;
            mip.linearTexel = true;
            mip.linearLevels = true;
            mip.lod = bozo::render::Material::Mipmap::Lod::FromQ;
            mip.shift = 0;
            mip.bias = -5.0f;
        }

        // The TEX0 / TEX1 the game gave a batch, 0 without one.
        uint64_t tex0Of(const uint8_t *rdram, uint32_t payload, const Batch &batch, uint64_t *tex1 = nullptr)
        {
            if (batch.source == kNoTexture)
                return 0;
            const uint32_t at = payload + (batch.source & ~kThroughPointer);
            if (!(batch.source & kThroughPointer))
                return read64(rdram, at);
            const uint32_t binding = read32(rdram, at); // {u64 TEX0, u64 MIPTBP1, u64 TEX1}
            if (binding < 0x100000u || binding >= 0x2000000u)
                return 0;
            if (tex1)
                *tex1 = read64(rdram, binding + 0x10);
            return read64(rdram, binding);
        }

        void missingTexture(const uint8_t *rdram, const Mesh &mesh, const Batch &batch, uint64_t tex0)
        {
            count(rdram, g_untextured);
            if (traceLevel() < 2)
                return;
            static std::set<std::pair<uint64_t, uint64_t>> told;
            char name[9] = {};
            std::memcpy(name, &batch.texture, 8);
            if (told.insert({batch.texture, tex0}).second)
                std::printf("[rotk:3d] frame %u: %s: no texture '%s' at TBP0 %x PSM %x\n", frame(rdram), mesh.name.c_str(), name,
                            static_cast<uint32_t>(tex0 & 0x3fffu), static_cast<uint32_t>((tex0 >> 20) & 0x3fu));
        }

        // An ALPHA register's blend.
        void gsBlend(bozo::render::Material &material, uint64_t alpha)
        {
            material.gsBlend = true;
            material.blendA = static_cast<uint8_t>(alpha & 3u);
            material.blendB = static_cast<uint8_t>((alpha >> 2) & 3u);
            material.blendC = static_cast<uint8_t>((alpha >> 4) & 3u);
            material.blendD = static_cast<uint8_t>((alpha >> 6) & 3u);
            material.blendFix = static_cast<uint8_t>((alpha >> 32) & 0xffu);
        }

        // The displayed frame is double-buffered at FBP 0 and 0x70; a pass into another target has its own camera.
        bool intoFrame(const uint8_t *rdram)
        {
            const uint32_t fbp = read32(rdram, read32(rdram, kDrawState) + kDsFrame) & 0x1ffu;
            return fbp == 0 || fbp == 0x70;
        }

        uint32_t renderContext(const uint8_t *rdram) { return read32(rdram, read32(rdram, kContext)); }

        void drawNode(const uint8_t *rdram, const Mesh &mesh, const Node &node, uint32_t payload, const float matrix[16])
        {
            const uint32_t ds = read32(rdram, kDrawState);
            const float fogK = readFloat(rdram, ds + kDsFogK);
            const uint32_t fogColour = read32(rdram, ds + kDsFogColour) & 0xffffffu;
            const uint64_t alphaNow = read64(rdram, ds + kDsAlpha), testNow = read64(rdram, ds + kDsTest);
            const bool zWrites = ((read64(rdram, ds + kDsZbuf) >> 32) & 1u) == 0;
            for (const Batch &batch : node.batches)
            {
                const uint32_t type = batch.prim & 7u;
                if (type < 3 || type > 5 || batch.vertices.size() < 3)
                    continue;
                if (!batch.boundsKnown)
                {
                    for (int c = 0; c < 3; ++c)
                        batch.lo[c] = 1e30f, batch.hi[c] = -1e30f;
                    batch.insideU = batch.insideV = true;
                    for (const auto &p : batch.vertices)
                    {
                        const float q[3] = {p.x, p.y, p.z};
                        for (int c = 0; c < 3; ++c)
                        {
                            batch.lo[c] = std::fmin(batch.lo[c], q[c]);
                            batch.hi[c] = std::fmax(batch.hi[c], q[c]);
                        }
                        batch.insideU = batch.insideU && p.u >= 0.0f && p.u <= 1.0f;
                        batch.insideV = batch.insideV && p.v >= 0.0f && p.v <= 1.0f;
                    }
                    batch.boundsKnown = true;
                }
                if (boxOffScreen(batch.lo, batch.hi, matrix))
                    continue;
                const bool fogged = (batch.prim & 0x20u) != 0;
                bozo::render::Material material;
                material.depthTest = true;
                // Z writes follow ZBUF_1's ZMSK, not PRIM.ABE: the scene is drawn blended with opaque texels, and a cut-out
                // texel fails the alpha test, which writes nothing on the GS either.
                material.depthWrite = zWrites;
                material.blend = (batch.prim & 0x40u) ? bozo::render::Material::Blend::Alpha : bozo::render::Material::Blend::Opaque;
                uint64_t alpha = alphaNow, test = testNow;
                for (const auto &[reg, value] : batch.registers)
                {
                    if (reg == 0x42 || reg == 0x43) // ALPHA_1 / 2
                        alpha = value;
                    else if (reg == 0x47 || reg == 0x48) // TEST_1 / 2
                        test = value;
                    else if (reg == 0x08 || reg == 0x09) // CLAMP_1 / 2
                    {
                        material.clampU = (value & 3u) == 1u;
                        material.clampV = ((value >> 2) & 3u) == 1u;
                    }
                    else if (reg == 0xf2) // TEX1, where the game wrote it
                        gsTex1(read64(rdram, payload + static_cast<uint32_t>(value)), material);
                }
                if (batch.prim & 0x40u)
                {
                    gsBlend(material, alpha);
                }
                if ((test & 0x10000u) && ((test >> 17) & 3u) == 1u) // ZTST ALWAYS
                    material.depthTest = false;
                if (test & 1u)
                {
                    material.alphaTest = true;
                    material.alphaFunc = static_cast<bozo::render::Material::AlphaFunc>((test >> 1) & 7u);
                    material.alphaRef = static_cast<uint8_t>((test >> 4) & 0xffu);
                }
                // A batch whose coordinates stay within [0, 1] on an axis is clamped there (the GPU's bilinear filter through
                // REPEAT mixes in the opposite edge); the animated ones (types 4 and 5) keep wrapping.
                if (node.shader != 4 && node.shader != 5)
                {
                    material.clampU = material.clampU || batch.insideU;
                    material.clampV = material.clampV || batch.insideV;
                }
                std::shared_ptr<const bozo::render::Texture> texture;
                if (batch.prim & 0x10u)
                {
                    const uint64_t tex0 = tex0Of(rdram, payload, batch);
                    bool solid = false;
                    texture = placedTexture(tex0, &solid);
                    if (!texture)
                        missingTexture(rdram, mesh, batch, tex0);
                    else if (solid)
                        distantLevels(material);
                }
                material.fog = fogged;
                material.fogColour = fogColour;
                material.textured = texture != nullptr;
                if (texture)
                    material.tex0 = texture->key;
                Deferred &d = drawQueue().push(true); // the vertices (colours, fog, triangles, clipping) are the queue's job
                d.material = material;
                std::memcpy(d.matrix, matrix, sizeof(d.matrix));
                d.texture = texture;
                d.batch = &batch;
                d.node = &node;
                d.fogK = fogK;
                d.fogged = fogged;
                d.clip = !boxInsideDepthRange(batch.lo, batch.hi, matrix);
                if (node.shader == 5 || node.shader == 4)
                    textureAnimation(rdram, batch, d.stShift);
                if (batch.colourMode == 2)
                {
                    for (uint32_t k = 0; k < 4; ++k)
                        d.colourWeights[k] = readFloat(rdram, ds + kDsWeights + 0x10 * k);
                    d.colourBias = readFloat(rdram, ds + kDsBias) - 8388608.0f;
                }
            }
        }

        // The converted node of a node in memory, and its resource; null (counted) without one.
        const Node *findNode(const uint8_t *rdram, uint32_t node, const Mesh *&mesh, uint32_t &payload)
        {
            const uint32_t record = read32(rdram, node);
            payload = record ? payloadOf(rdram, record) : 0;
            mesh = payload ? meshAt(rdram, payload) : nullptr;
            const auto it = mesh ? mesh->byOffset.find((record & kMask) - payload) : decltype(mesh->byOffset)::const_iterator{};
            if (!mesh || it == mesh->byOffset.end())
            {
                count(rdram, g_missing);
                if (traceLevel() >= 2)
                {
                    static std::set<uint32_t> told;
                    if (told.insert(record).second)
                        std::printf("[rotk:3d] frame %u: node %x, record %x, payload %x: no mesh\n", frame(rdram), node, record, payload);
                }
                return nullptr;
            }
            return &it->second;
        }

        void drawStatic(const uint8_t *rdram, uint32_t node)
        {
            if (!intoFrame(rdram))
                return count(rdram, g_offscreen);
            const Mesh *mesh = nullptr;
            uint32_t payload = 0;
            const Node *n = findNode(rdram, node, mesh, payload);
            if (!n || n->kind != 0)
                return;
            const uint32_t rc = renderContext(rdram);
            float screen[16];
            for (uint32_t i = 0; i < 16; ++i)
                screen[i] = readFloat(rdram, rc + 0x2e0 + i * 4);
            const uint64_t base = (1ull << 40) | node;
            const float w = screen[15] != 0.0f ? screen[15] : 1.0f;
            drawQueue().setKey(instanceKeyNear(rdram, base, screen[12] / w, screen[13] / w), base);
            drawNode(rdram, *mesh, *n, payload, screen);
            drawQueue().setKey(0);
            count(rdram, g_drawn);
        }

        // ---- Characters: shader type 17, WeightedSkin, render 0x17c960 ---------------------------------------------------
        // Screen = viewport x RC+0x260 x placement x bones x vertex, on the CPU (the draw queue's workers); the light, order-2
        // coefficients on the skinned world normal, times the vertex colour (0x17c580 builds both for the VU).
        void transformPoint(const float m[16], const float in[3], float w, float out[3])
        {
            for (int r = 0; r < 3; ++r)
                out[r] = m[r] * in[0] + m[4 + r] * in[1] + m[8 + r] * in[2] + m[12 + r] * w;
        }

        bool g_characterDraw = false; // inside 0x1fd300, which sets the skin context for the nodes it draws
        std::vector<std::array<float, 3>> g_shadowWorld; // the shadow section's skinned triangles, in world space
        float g_shadowScreen[16];
        struct QueuedShadow
        {
            float matrix[16];
            std::vector<bozo::render::Vertex> up, down;
            uint32_t strength = 0;
            uint64_t key = 0; // the character's volume (frames between the game's)
        };
        // This frame's volumes (the first g_shadowCount), drawn at the shadow layer (flushShadows). The entries stay between
        // frames, so their vertex storage is reused instead of copied into the queue each frame.
        std::vector<QueuedShadow> g_shadowQueue;
        size_t g_shadowCount = 0;
        uint32_t g_shadowQueueFrame = 0;
        void flushShadows(const uint8_t *rdram);

        // The skins' textures wrap as the static batches' do (drawFor): the GS samples them nearest, the GPU bilinear,
        // which mixes a texture's last texel with its first through REPEAT; an axis whose coordinates stay within [0, 1]
        // is clamped instead.
        void skinEdgeClamp(const Batch &batch, bozo::render::Material &material)
        {
            if (!batch.uvKnown)
            {
                batch.insideU = batch.insideV = true;
                for (const auto &p : batch.vertices)
                {
                    batch.insideU = batch.insideU && p.u >= 0.0f && p.u <= 1.0f;
                    batch.insideV = batch.insideV && p.v >= 0.0f && p.v <= 1.0f;
                }
                batch.uvKnown = true;
            }
            material.clampU = batch.insideU;
            material.clampV = batch.insideV;
        }

        // Ten order-2 coefficients (1, xx, yy, zz, xy, xz, yz, x, y, z) seen through a matrix: out on n is in on M n, as
        // 0x17c2f0 does it in place.
        void turnLight(const float in[10][3], const float m[16], float out[10][3])
        {
            for (int c = 0; c < 3; ++c)
            {
                const float q[3][3] = {{in[1][c], in[4][c] * 0.5f, in[5][c] * 0.5f},
                                       {in[4][c] * 0.5f, in[2][c], in[6][c] * 0.5f},
                                       {in[5][c] * 0.5f, in[6][c] * 0.5f, in[3][c]}};
                const auto form = [&](int a, int b)
                {
                    float sum = 0.0f;
                    for (int i = 0; i < 3; ++i)
                        for (int j = 0; j < 3; ++j)
                            sum += m[a * 4 + i] * q[i][j] * m[b * 4 + j];
                    return sum;
                };
                out[0][c] = in[0][c];
                out[1][c] = form(0, 0);
                out[2][c] = form(1, 1);
                out[3][c] = form(2, 2);
                out[4][c] = 2.0f * form(0, 1);
                out[5][c] = 2.0f * form(0, 2);
                out[6][c] = 2.0f * form(1, 2);
                for (int a = 0; a < 3; ++a)
                    out[7 + a][c] = m[a * 4] * in[7][c] + m[a * 4 + 1] * in[8][c] + m[a * 4 + 2] * in[9][c];
            }
        }

        // The context's second light (0x17c580): with mode 0x10000 it hangs on the camera, turned by the view matrix, over
        // the world's (the character screens: nothing else lights them); without it both are turned by the clip matrix.
        void addSecondLight(const uint8_t *rdram, uint32_t g, uint32_t rc, uint32_t mode, float lighting[10][3])
        {
            const uint32_t second = read32(rdram, g + kSkinSecond);
            if (!second)
                return;
            const bool camera = (mode & 0x10000u) != 0;
            const uint32_t matrix = camera ? read32(rdram, rc + 0x10) + 0x40 : rc + 0x260;
            float m[16], in[10][3], turned[10][3];
            for (uint32_t i = 0; i < 16; ++i)
                m[i] = readFloat(rdram, matrix + i * 4);
            for (uint32_t k = 0; k < 10; ++k)
                for (uint32_t c = 0; c < 3; ++c)
                    in[k][c] = readFloat(rdram, second + k * 16 + c * 4) + (camera ? 0.0f : lighting[k][c]);
            turnLight(in, m, turned);
            for (uint32_t k = 0; k < 10; ++k)
                for (uint32_t c = 0; c < 3; ++c)
                    lighting[k][c] = turned[k][c] + (camera ? lighting[k][c] : 0.0f);
        }

        void drawSkin(const uint8_t *rdram, uint32_t node, bool shadowPass)
        {
            if (!intoFrame(rdram))
                return;
            const Mesh *mesh = nullptr;
            uint32_t payload = 0;
            const Node *n = findNode(rdram, node, mesh, payload);
            if (!n || n->kind != 3)
                return;
            const uint32_t g = read32(rdram, kSkinContext);
            const uint32_t bones = read32(rdram, g + kSkinBones), placement = read32(rdram, g + kSkinPlacement);
            const uint32_t fade = rdram[(g + kSkinFade) & kMask], mode = read32(rdram, g + kSkinMode);
            if (!bones || !placement || fade == 0)
                return;
            struct KeyScope
            {
                explicit KeyScope(uint64_t key) { drawQueue().setKey(key); }
                ~KeyScope() { drawQueue().setKey(0); }
            } keyScope(instanceKey(rdram, ((2ull << 40) | node | (static_cast<uint64_t>(mode % 65521u) << 48)) ^
                                              (static_cast<uint64_t>(g) * 0x9e3779b97f4a7c15ull)));
            uint32_t visible[4];
            for (uint32_t i = 0; i < 4; ++i)
                visible[i] = read32(rdram, g + kSkinVisible + i * 4);
            const uint32_t rc = renderContext(rdram);
            float w[16], clip[16], viewport[16] = {}, screen[16], matrix[16];
            for (uint32_t i = 0; i < 16; ++i)
            {
                w[i] = readFloat(rdram, (g_characterDraw ? placement : rc + 0x20) + i * 4);
                clip[i] = readFloat(rdram, rc + 0x260 + i * 4);
            }
            for (uint32_t r = 0; r < 3; ++r)
            {
                viewport[r * 4 + r] = readFloat(rdram, rc + 0x440 + r * 4);
                viewport[12 + r] = readFloat(rdram, rc + 0x450 + r * 4);
            }
            viewport[15] = 1.0f;
            multiply(viewport, clip, screen);
            multiply(screen, w, matrix);
            if (n->maxBone < 0)
            {
                int top = 0;
                for (const Batch &b : n->batches)
                    for (const auto &four : b.bones)
                        for (uint8_t bone : four)
                            top = std::max(top, static_cast<int>(bone));
                n->maxBone = top;
            }
            // Outside a character's draw the context is another's: the node's own bind pose.
            const bool fresh = g_characterDraw;
            std::vector<std::array<float, 16>> palette(fresh ? static_cast<size_t>(n->maxBone) + 1u : 0u);
            for (size_t b = 0; b < palette.size(); ++b)
                std::memcpy(palette[b].data(), rdram + ((bones + static_cast<uint32_t>(b) * 64u) & kMask), 64);

            if (shadowPass)
            {
                static const std::array<float, 16> identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
                static std::vector<std::array<float, 3>> posed;
                for (const Batch &batch : n->batches)
                {
                    // The visible sections are the shadow's own here: a low-detail body (378 vertices, the same in most
                    // characters) that the skin's own render never shows, drawn as strips like the rest.
                    if (batch.section < 128 && !(visible[batch.section / 32] & (1u << (batch.section % 32))))
                        continue;
                    std::memcpy(g_shadowScreen, screen, sizeof(g_shadowScreen));
                    posed.clear();
                    for (size_t v = 0; v < batch.vertices.size(); ++v)
                    {
                        float p[3] = {};
                        const float in[3] = {batch.vertices[v].x, batch.vertices[v].y, batch.vertices[v].z};
                        for (int k = 0; k < 4; ++k)
                        {
                            const float weight = batch.weights[v][k];
                            if (weight == 0.0f)
                                continue;
                            float bp[3];
                            transformPoint((fresh ? palette[batch.bones[v][k]] : identity).data(), in, 1.0f, bp);
                            for (int c = 0; c < 3; ++c)
                                p[c] += weight * bp[c];
                        }
                        std::array<float, 3> out;
                        transformPoint(w, p, 1.0f, out.data());
                        posed.push_back(out);
                    }
                    const uint32_t type = batch.prim & 7u;
                    for (size_t v = 2; v < posed.size(); ++v)
                        if (type == 3u ? v % 3 == 2 : !batch.adc[v])
                            g_shadowWorld.insert(g_shadowWorld.end(), {posed[v - 2], posed[v - 1], posed[v]});
                }
                return;
            }

            // Fading (mode 0x2000): ALPHA 0x64 = (Cs - Cd) FIX + Cd, FIX the fade, Z still written.
            const bool fixFade = fade < 0x80 && (mode & 0x2000u) && !(mode & 0x81200u);
            DrawQueue &q = drawQueue();
            const size_t inputs = q.pushSkinInputs();
            SkinInputs &in = q.skinInputs(inputs);
            in.fresh = fresh;
            in.bones.swap(palette);
            std::memcpy(in.w, w, sizeof(in.w));
            for (uint32_t k = 0; k < 10; ++k)
                for (uint32_t c = 0; c < 3; ++c)
                    in.lighting[k][c] = readFloat(rdram, g + k * 16 + c * 4);
            if (g_characterDraw)
                addSecondLight(rdram, g, rc, mode, in.lighting);
            in.fade = fixFade ? 0x80u : fade;
            for (const Batch &batch : n->batches)
            {
                const uint32_t type = batch.prim & 7u;
                if ((batch.prim & 0x8000u) || type < 3 || type > 5 || batch.vertices.size() < 3)
                    continue;
                if (batch.section < 128 && !(visible[batch.section / 32] & (1u << (batch.section % 32))))
                    continue;
                bozo::render::Material material;
                material.depthTest = true;
                material.depthWrite = fade >= 0x80;
                material.blend = fade < 0x80 ? bozo::render::Material::Blend::Alpha : bozo::render::Material::Blend::Opaque;
                const uint64_t tex0 = tex0Of(rdram, payload, batch);
                bool solid = false;
                const std::shared_ptr<const bozo::render::Texture> texture = placedTexture(tex0, &solid);
                if (!texture)
                    missingTexture(rdram, *mesh, batch, tex0);
                material.textured = texture != nullptr;
                if (texture)
                    material.tex0 = texture->key;
                skinEdgeClamp(batch, material);
                const auto job = [&](const bozo::render::Material &m, std::shared_ptr<const bozo::render::Texture> t) -> Deferred &
                {
                    Deferred &d = q.push(true);
                    d.material = m;
                    std::memcpy(d.matrix, matrix, sizeof(d.matrix));
                    d.texture = std::move(t);
                    d.skin = &batch;
                    d.skinInputs = inputs;
                    return d;
                };
                // The layers: 0x200 ALPHA 0x68 = Cs FIX + Cd, 0x1000 0x62 = Cd - Cs FIX, FIX the fade (0x17cd0c, 0x17cd50).
                if (mode & 0x1200u)
                {
                    material.gsBlend = true;
                    material.blendA = (mode & 0x200u) ? 0 : 2;
                    material.blendB = (mode & 0x200u) ? 2 : 0;
                    material.blendC = 2;
                    material.blendD = 1;
                    material.blendFix = static_cast<uint8_t>(std::min<uint32_t>(fade, 0x80u));
                    material.depthWrite = false;
                }
                else if (fixFade)
                {
                    material.gsBlend = true;
                    material.blendA = 0;
                    material.blendB = 1;
                    material.blendC = 2;
                    material.blendD = 1;
                    material.blendFix = static_cast<uint8_t>(fade);
                    material.depthWrite = true;
                }
                // The default material: ALPHA 0x44 and TEST 0x5180b, alpha >= 0x80, a failing texel still written in colour
                // but not in Z (AFAIL FB_ONLY). The renderer has no AFAIL: two passes over the same vertices.
                if (!(mode & 0x1200u) && texture && (fade >= 0x80 || fixFade))
                {
                    if (!fixFade)
                        material.blend = bozo::render::Material::Blend::Alpha;
                    material.alphaTest = true;
                    material.alphaFunc = bozo::render::Material::AlphaFunc::GreaterEqual;
                    material.alphaRef = 0x80;
                    const long first = q.index(job(material, texture));
                    if (solid) // no texel fails the test (the vertices' alpha is full)
                        continue;
                    material.alphaFunc = bozo::render::Material::AlphaFunc::Less;
                    material.depthWrite = false;
                    Deferred &second = q.push(false);
                    second.material = material;
                    std::memcpy(second.matrix, matrix, sizeof(second.matrix));
                    second.texture = texture;
                    second.copyFrom = first;
                    continue;
                }
                job(material, texture);
            }
            count(rdram, g_skins);
        }

        // The shadow volume: each triangle of the shadow mesh swept along the light (G+0x298: the light's direction, the
        // default 0x377990 = (2, -2, 0); y is down) into a closed prism, its faces counted into the stencil (z-pass: up for
        // one screen winding, down for the other; a pixel whose surface lies inside the swept body keeps a count), then the
        // frame darkened where the count is not 0. The game does the same with set 5's program 0x178 (the silhouette edges
        // and caps, +/-) and its full-screen pass (0x21ae10: the frame x (1 - TA0/128) where the count is not 0; checked in a PCSX2 GS dump).
        // The sweep is the game's: program 0x178 puts the far cap at clip(v) + clip(L), L = VU row 8 = the light in the
        // character's object space (W's rotation transposed times G+0x298: (1.99999, -2, 0.00623) for (2, -2, 0) in the
        // first battle), and the near cap and the silhouette's near ends at + 0 (factors VU row 11 .y = 0, .z = 1). W is
        // rigid, so in world space every vertex moves by the light vector itself, unnormalised: 2.83 units for the
        // default light, about 1.5 x a character's height. ROTK_NO_SHADOWS=1 turns it off; ROTK_SHADOW_REACH scales the
        // sweep (1 by default) and ROTK_SHADOW_ALPHA (0..0x80) the strength.
        void drawShadowVolume(const uint8_t *rdram)
        {
            if (g_shadowWorld.size() < 3)
                return;
            const uint32_t g = read32(rdram, kSkinContext), lightAt = read32(rdram, g + kSkinLight);
            const uint32_t light = lightAt ? lightAt : kDefaultLight;
            float d[3] = {readFloat(rdram, light), readFloat(rdram, light + 4), readFloat(rdram, light + 8)};
            const float dl = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (!(dl > 0.0f))
                return;
            const float scale = readFloat(rdram, g + kSkinScale); // the character's own size (0x184200 scales the sweep by it)
            const float reach = dl * scale;
            for (float &c : d)
                c *= scale;
            const float *m = g_shadowScreen;
            const auto vertex = [](const std::array<float, 3> &p)
            {
                bozo::render::Vertex v;
                v.x = p[0];
                v.y = p[1];
                v.z = p[2];
                v.rgba = 0x80808080u;
                return v;
            };
            // Built straight into this frame's next queue entry, whose storage is reused between frames (a character's
            // volume is a few thousand faces each frame).
            if (g_shadowQueueFrame != frame(rdram))
            {
                g_shadowCount = 0;
                g_shadowQueueFrame = frame(rdram);
            }
            if (g_shadowCount == g_shadowQueue.size())
                g_shadowQueue.emplace_back();
            QueuedShadow &q = g_shadowQueue[g_shadowCount++];
            std::vector<bozo::render::Vertex> &up = q.up, &down = q.down;
            static std::vector<bozo::render::Vertex> face;
            up.clear();
            down.clear();
            up.reserve(g_shadowWorld.size() * 8);
            down.reserve(g_shadowWorld.size() * 8);
            constexpr float kWMin = 1.0e-3f;
            // A prism corner, projected once: each corner is in up to six of the prism's eight faces (projected per
            // face, the sweep was a tenth of the main thread in Helm's Deep's crowded battle).
            struct Corner
            {
                std::array<float, 3> p;
                float sx, sy;
                bool inside; // in front of the camera and inside the Z range
            };
            const auto corner = [&](const std::array<float, 3> &q)
            {
                Corner k{q, 0.0f, 0.0f, false};
                const float w = m[3] * q[0] + m[7] * q[1] + m[11] * q[2] + m[15];
                const float z = m[2] * q[0] + m[6] * q[1] + m[10] * q[2] + m[14];
                k.inside = w > kWMin && z >= 0.0f && z <= kDepthClip * w;
                if (k.inside)
                {
                    k.sx = (m[0] * q[0] + m[4] * q[1] + m[8] * q[2] + m[12]) / w;
                    k.sy = (m[1] * q[0] + m[5] * q[1] + m[9] * q[2] + m[13]) / w;
                }
                return k;
            };
            // A prism: its six corners (the triangle's, then swept along the light) and its eight faces, each turned
            // outward (away from the prism's centre) and sorted into the count's lists.
            struct Face
            {
                uint8_t a, b, c; // corners, in the drawn order
                int8_t list;     // 0: up, 1: down (both unclipped), 2: clipped to the Z range first, -1: none (edge-on)
            };
            struct Prism
            {
                Corner k[6];
                Face f[8];
                bool sideDropped[3] = {false, false, false};
            };
            // Outward faces: kFaces as listed are outward when the triangle's normal points along the sweep (n . d > 0)
            // but for the near cap (face 0); the other way, every face but the near cap turns. Taken face by face from
            // the prism's centre, a prism of a triangle nearly edge-on to the light (the flat blade of Berethor's sword)
            // had its centre almost on every face: some faces turned the wrong way, the count no longer closed, and the
            // blade's shadow came out as a long dark strip for single frames (seen on issue #5's slope).
            const auto classify = [](const Corner (&k)[6], uint8_t ia, uint8_t ib0, uint8_t ic0, bool flip)
            {
                const Corner &ka = k[ia];
                const uint8_t ib = flip ? ic0 : ib0, ic = flip ? ib0 : ic0;
                const Corner &kb = k[ib], &kc = k[ic];
                // The common case: all three in front of the camera and inside the Z range: no clipping, the screen
                // winding from the projected points directly.
                if (ka.inside && kb.inside && kc.inside)
                {
                    const float area = (kb.sx - ka.sx) * (kc.sy - ka.sy) - (kb.sy - ka.sy) * (kc.sx - ka.sx);
                    return Face{ia, ib, ic, static_cast<int8_t>(area > 0.0f ? 0 : 1)};
                }
                return Face{ia, ib, ic, 2};
            };
            const auto emit = [&](const Corner (&k)[6], const Face &f)
            {
                if (f.list < 0)
                    return;
                const std::array<float, 3> &a = k[f.a].p, &b = k[f.b].p, &c = k[f.c].p;
                if (f.list < 2)
                {
                    auto &into = f.list == 0 ? up : down;
                    into.push_back(vertex(a));
                    into.push_back(vertex(b));
                    into.push_back(vertex(c));
                    return;
                }
                face = {vertex(a), vertex(b), vertex(c)};
                clipToDepthRange(face, m);
                for (size_t i = 0; i + 2 < face.size(); i += 3)
                {
                    float sx[3], sy[3];
                    for (int j = 0; j < 3; ++j)
                    {
                        const auto &v = face[i + j];
                        const float w = m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15];
                        sx[j] = (m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12]) / w;
                        sy[j] = (m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13]) / w;
                    }
                    const float area = (sx[1] - sx[0]) * (sy[2] - sy[0]) - (sy[1] - sy[0]) * (sx[2] - sx[0]);
                    auto &into = area > 0.0f ? up : down;
                    into.insert(into.end(), face.begin() + static_cast<std::ptrdiff_t>(i),
                                face.begin() + static_cast<std::ptrdiff_t>(i) + 3);
                }
            };
            // The faces, in the order they were always drawn: the two caps, then each edge's side (two faces).
            static constexpr uint8_t kFaces[8][3] = {{0, 1, 2}, {3, 4, 5}, {0, 1, 4}, {0, 4, 3},
                                                     {1, 2, 5}, {1, 5, 4}, {2, 0, 3}, {2, 3, 5}};
            static std::vector<Prism> prisms;
            prisms.clear();
            for (size_t i = 0; i + 2 < g_shadowWorld.size(); i += 3)
            {
                const auto &a = g_shadowWorld[i], &b = g_shadowWorld[i + 1], &c = g_shadowWorld[i + 2];
                std::array<float, 3> a2, b2, c2;
                for (int k = 0; k < 3; ++k)
                {
                    a2[k] = a[k] + d[k];
                    b2[k] = b[k] + d[k];
                    c2[k] = c[k] + d[k];
                }
                // A triangle edge-on to the light sweeps no volume.
                const float u[3] = {b[0] - a[0], b[1] - a[1], b[2] - a[2]}, t[3] = {c[0] - a[0], c[1] - a[1], c[2] - a[2]};
                const float n[3] = {u[1] * t[2] - u[2] * t[1], u[2] * t[0] - u[0] * t[2], u[0] * t[1] - u[1] * t[0]};
                const float nl = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
                const float facing = n[0] * d[0] + n[1] * d[1] + n[2] * d[2];
                if (!(nl > 0.0f) || std::fabs(facing) < 1e-4f * nl * reach)
                    continue;
                Prism &p = prisms.emplace_back();
                p.k[0] = corner(a);
                p.k[1] = corner(b);
                p.k[2] = corner(c);
                p.k[3] = corner(a2);
                p.k[4] = corner(b2);
                p.k[5] = corner(c2);
                for (int f = 0; f < 8; ++f)
                    p.f[f] = classify(p.k, kFaces[f][0], kFaces[f][1], kFaces[f][2], (f == 0) != (facing < 0.0f));
            }
            // Two neighbours' sides along a shared edge are the same flat quad (the edge swept along the light). When
            // both are unclipped and land in opposite lists, one adds 1 and the other takes 1 from the same pixels:
            // the counts wrap, so the pair changes nothing and is left out (most of a character's sides: what stays is
            // its outline as the light sees it).
            {
                struct Slot
                {
                    uint32_t key[6];
                    uint32_t gen = 0;
                    uint32_t side = 0; // prism * 3 + edge, waiting for its neighbour (UINT32_MAX: none)
                };
                static std::vector<Slot> table;
                static uint32_t gen = 0;
                size_t size = 64;
                while (size < prisms.size() * 6)
                    size *= 2;
                if (table.size() < size)
                {
                    table.assign(size, Slot{});
                    gen = 0;
                }
                size = table.size();
                ++gen;
                for (uint32_t pi = 0; pi < prisms.size(); ++pi)
                {
                    Prism &p = prisms[pi];
                    for (uint32_t e = 0; e < 3; ++e)
                    {
                        const Face &f0 = p.f[2 + 2 * e], &f1 = p.f[3 + 2 * e];
                        if (f0.list < 0 || f0.list > 1 || f1.list != f0.list)
                            continue; // clipped or edge-on: drawn
                        // The edge's two ends by their bits, the lower first, so both neighbours find the same key.
                        uint32_t s[3], r[3];
                        std::memcpy(s, p.k[e].p.data(), sizeof(s));
                        std::memcpy(r, p.k[(e + 1) % 3].p.data(), sizeof(r));
                        uint32_t key[6];
                        const bool swap = std::lexicographical_compare(r, r + 3, s, s + 3);
                        std::memcpy(key, swap ? r : s, sizeof(s));
                        std::memcpy(key + 3, swap ? s : r, sizeof(s));
                        uint64_t h = 0x9e3779b97f4a7c15ull;
                        for (uint32_t w : key)
                            h = (h ^ w) * 0xff51afd7ed558ccdull;
                        size_t at = static_cast<size_t>(h ^ (h >> 29)) & (size - 1);
                        while (table[at].gen == gen && std::memcmp(table[at].key, key, sizeof(key)) != 0)
                            at = (at + 1) & (size - 1);
                        Slot &slot = table[at];
                        const uint32_t side = pi * 3 + e;
                        if (slot.gen != gen)
                        {
                            std::memcpy(slot.key, key, sizeof(key));
                            slot.gen = gen;
                            slot.side = side;
                            continue;
                        }
                        if (slot.side != UINT32_MAX)
                        {
                            Prism &o = prisms[slot.side / 3];
                            if (o.f[2 + 2 * (slot.side % 3)].list != f0.list)
                            {
                                o.sideDropped[slot.side % 3] = true;
                                p.sideDropped[e] = true;
                                slot.side = UINT32_MAX;
                                continue;
                            }
                        }
                        slot.side = side;
                    }
                }
            }
            for (const Prism &p : prisms)
                for (int f = 0; f < 8; ++f)
                    if (f < 2 || !p.sideDropped[(f - 2) / 2])
                        emit(p.k, p.f[f]);
            // Queued, drawn at the game's shadow layer (flushShadows at 0x21ae10): after the whole scene, as the
            // console's layer 4 is, so the ground's depth is there to count against. Drawn here, in the scene's
            // traversal, the ground came later: closed volumes counted nothing (only the near plane's cuts, the
            // straight-edged wedges by the camera).
            const uint32_t strength = (lightAt ? read32(rdram, g + kSkinStrength) : read32(rdram, kDefaultStrength)) & 0xffu;
            std::memcpy(q.matrix, m, sizeof(q.matrix));
            q.strength = strength;
            q.key = instanceKey(rdram, (3ull << 40) ^ (static_cast<uint64_t>(g) * 0x9e3779b97f4a7c15ull));
        }

        // Whether a volume still counts right under the cameras between the last game frame's and this one's (the window's
        // frame rate above the game's). Its faces are cut to the depth range and sorted by winding for this frame's
        // camera: under one in between, a cut corner's Z can pass the range (it wraps, near to far) and a face can turn,
        // and the count no longer closes: dark strips by the boots for single pictures (issue #58).
        bool shadowHoldsBetween(const QueuedShadow &q, const std::array<float, 16> &last)
        {
            // w and z change linearly from one camera to the other and hold under this frame's, so the last frame's tells
            // for all between; the winding is looked at there and halfway.
            for (const float t : {0.0f, 0.5f})
            {
                float m[16];
                for (int i = 0; i < 16; ++i)
                    m[i] = last[i] + (q.matrix[i] - last[i]) * t;
                for (const auto *list : {&q.up, &q.down})
                    for (size_t i = 0; i + 2 < list->size(); i += 3)
                    {
                        float x[3], y[3];
                        for (size_t k = 0; k < 3; ++k)
                        {
                            const auto &v = (*list)[i + k];
                            const float w = m[3] * v.x + m[7] * v.y + m[11] * v.z + m[15];
                            const float z = m[2] * v.x + m[6] * v.y + m[10] * v.z + m[14];
                            if (!(w > 0.0f && z >= 0.0f && z < 16777216.0f * w))
                                return false;
                            x[k] = (m[0] * v.x + m[4] * v.y + m[8] * v.z + m[12]) / w;
                            y[k] = (m[1] * v.x + m[5] * v.y + m[9] * v.z + m[13]) / w;
                        }
                        // Up faces have a positive area. A turned one smaller than 8 pixels does not show.
                        const float area = (x[1] - x[0]) * (y[2] - y[0]) - (y[1] - y[0]) * (x[2] - x[0]);
                        if ((list == &q.up ? area : -area) < -16.0f)
                            return false;
                    }
            }
            return true;
        }

        // The shadow layer (0x21ae10, the console's darkening): this frame's queued volumes counted into the stencil where
        // the depth test fails (z-fail, as the console's GREATER test against its inverted Z counts the faces behind the
        // scene), then the frame darkened once where a count is left.
        void flushShadows(const uint8_t *rdram)
        {
            if (g_shadowCount == 0 || g_shadowQueueFrame != frame(rdram))
            {
                g_shadowCount = 0;
                return;
            }
            const std::span<QueuedShadow> queued(g_shadowQueue.data(), g_shadowCount);
            static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            // The whole GS window (TTA draws to 1792..2304 x 1824..2272).
            const auto wholeScreen = [&](const bozo::render::Material &material, uint32_t rgba)
            {
                bozo::render::Vertex q[6];
                const float corners[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
                for (int k = 0; k < 6; ++k)
                {
                    q[k].x = 1792.0f + corners[k][0] * 512.0f;
                    q[k].y = 1824.0f + corners[k][1] * 448.0f;
                    q[k].z = 0.0f;
                    q[k].rgba = rgba;
                }
                queueDraw(material, identity, q, 6u);
                drawQueue().lastEntry().fullWidth = true; // else the sides' shadows end at the 4:3 edges (issue #58)
            };
            bozo::render::Material volume;
            volume.textured = false;
            volume.blend = bozo::render::Material::Blend::Opaque;
            volume.depthTest = false;
            volume.depthWrite = false;
            volume.colourMask = 0u;
            volume.stencilClear = true;
            wholeScreen(volume, 0u);
            volume.stencilClear = false;
            volume.depthTest = true;
            // Counted where the depth test fails (z-fail): the prisms are closed, so a volume the camera is in, or one
            // the near plane cuts (a character right by the camera in a battle), counts right; counted where it passed
            // (z-pass) such a volume darkened a large straight-edged wedge of the ground.
            volume.stencilDepthFail = true;
            // Moved between the game's frames only where the count holds; else shown as the newest frame has it.
            static std::unordered_map<uint64_t, std::array<float, 16>> last, now;
            static uint32_t lastFrame = 0;
            const bool interpolating = bozo::render::Renderer::instance().interpolating();
            last.swap(now);
            now.clear();
            if (!interpolating || lastFrame + 1u != frame(rdram))
                last.clear();
            lastFrame = frame(rdram);
            for (const QueuedShadow &q : queued)
            {
                uint64_t key = q.key;
                if (interpolating)
                {
                    std::memcpy(now[q.key].data(), q.matrix, sizeof(q.matrix));
                    if (const auto it = last.find(q.key); it != last.end() && !shadowHoldsBetween(q, it->second))
                        key = 0;
                }
                drawQueue().setKey(key);
                volume.stencilOp = bozo::render::Material::StencilOp::IncrementWrap;
                if (!q.up.empty())
                    queueDraw(volume, q.matrix, q.up.data(), static_cast<uint32_t>(q.up.size()));
                volume.stencilOp = bozo::render::Material::StencilOp::DecrementWrap;
                if (!q.down.empty())
                    queueDraw(volume, q.matrix, q.down.data(), static_cast<uint32_t>(q.down.size()));
            }
            drawQueue().setKey(0);
            bozo::render::Material darken;
            darken.textured = false;
            darken.blend = bozo::render::Material::Blend::Alpha;
            darken.depthTest = false;
            darken.depthWrite = false;
            darken.stencilNotZero = true;
            darken.colourMask = 7u;
            // The game's strength (0x21ae10's TEXA.TA0 = *(0x3779a0), set by 0x225218 from G+0x2b4 when the character has
            // its own light at G+0x298): the frame times 1 - TA0 / 128 where a volume counted (0x13..0x20 seen: -15..25%).
            uint32_t strength = 0;
            for (const QueuedShadow &q : queued)
                strength = std::max(strength, q.strength);
            wholeScreen(darken, std::min<uint32_t>(strength, 0x80u) << 24);
            g_shadowCount = 0;
        }

        // ---- Particles: shader type 9, the engine's Glows ----------------------------------------------------------------
        // TTA's drawGlow with this game's system S = *(instance + 4): +0x84 bit 2 attached (the matrix at +0x94), +0xa8 the
        // ring's blocks (of 16 particles), +0xaa which half of the double buffer is written, +0xc0 / +0xc4 per half {u16 live
        // particles, u16 the first}, +0xcc its texture's record, +0xd0 the record's group, +0xec -> its description (the
        // texture's name at +0x70), +0xf0 -> the constants, +0x100 the state's A+D packet (TEX0, ALPHA), +0x1f0 -> the blocks,
        // 0x300 bytes for each half. A block (0x1480a0 lays it out): +0xc three 16-float columns: A the age, B the size at
        // birth, C the alpha's rate; +0xd0 16 x {position xyz + angle w, velocity xyz + spin w}; +0x2d4 16 tints, RGBA5551
        // (0x10 is 1.0; the top bit mirrors the texture across U).
        // The constants: +0x10 gravity g (w: the atlas jitter), +0x20 the colour's rate, +0x30 / +0x40 the colour's floor /
        // ceiling, +0x50 the colour at birth, +0x60 (-, -, the spin's age cap, its damping), +0x70 (drag, size cap,
        // growth, the velocity's reach), +0x80 (atlas rate x y, the alpha cap's rate, the alpha cap), +0x90 (atlas count x y,
        // a frame's width and height).
        // Per particle (A the age): position + d (1 - 1 / (1 + drag A)^4) + g A, d = (velocity - g) x reach; angle + spin
        // (1 - damping t) t, t = min(A, cap); half size (B + growth A, 0..cap) x focal / w, y by the aspect; colour
        // (birth + rate A) x tint, alpha min(birth + C A, cap + capRate A), both clamped to floor..ceiling; a screen-space
        // quad, two triangles.
        void drawGlow(const uint8_t *rdram, uint32_t s, uint32_t half)
        {
            const uint32_t packet = read32(rdram, s + 0xf0);
            if (!packet || !intoFrame(rdram))
                return;
            const auto c = [&](int q, int i) { return readFloat(rdram, packet + 0x10u + static_cast<uint32_t>(q - 24) * 16u + i * 4u); };
            const uint32_t ds = read32(rdram, kDrawState), rc = renderContext(rdram);
            float m[16];
            for (int i = 0; i < 16; ++i)
                m[i] = readFloat(rdram, rc + 0x2e0 + i * 4);
            const float focal = readFloat(rdram, rc + 0x524), 
                        aspect = std::fabs(readFloat(rdram, rc + 0x444) / readFloat(rdram, rc + 0x440)) * readFloat(rdram, rc + 0x540) /
                                 readFloat(rdram, rc + 0x544); // the viewport's over the view's half slopes
            uint64_t tex0 = 0, alpha = read64(rdram, ds + kDsAlpha);
            const uint64_t test = read64(rdram, ds + kDsTest);
            for (uint32_t at = s + 0x140; at < s + 0x1f0; at += 16)
                if (const uint32_t reg = read32(rdram, at + 8); reg == 0x06)
                    tex0 = read64(rdram, at);
                else if (reg == 0x42)
                    alpha = read64(rdram, at);
            const auto texture = recordTexture(rdram, read32(rdram, s + 0xd0), read32(rdram, s + 0xcc));
            static std::vector<bozo::render::Vertex> triangles;
            static std::vector<uint64_t> ids; // per triangle: the system, the ring's slot, the particle's birth data
            triangles.clear();
            ids.clear();
            const uint32_t blocks = read16(rdram, s + 0xa8), slots = blocks * 16u;
            uint32_t left = std::min<uint32_t>(read16(rdram, s + 0xc0 + half * 4u), slots), slot = read16(rdram, s + 0xc2 + half * 4u);
            while (left && slots)
            {
                slot %= slots;
                const uint32_t ringBlock = slot / 16u, first = slot % 16u, run = std::min(left, 16u - first);
                slot += run;
                left -= run;
                const uint32_t start = read32(rdram, s + 0x1f0 + ringBlock * 4u);
                if (start < 0x100000u || start >= 0x2000000u)
                    break;
                const uint32_t block = start + half * 0x300u;
                for (uint32_t i = first; i < first + run; ++i)
                {
                    const float age = readFloat(rdram, block + 0xc + i * 4), birthSize = readFloat(rdram, block + 0x4c + i * 4);
                    const float alphaRate = readFloat(rdram, block + 0x8c + i * 4);
                    const uint32_t p = block + 0xd0 + i * 32;
                    const auto f = [&](uint32_t o) { return readFloat(rdram, p + o); };
                    const uint16_t tint = read16(rdram, block + 0x2d4 + i * 2);
                    // Spin, damped, over the capped age.
                    const float t = std::min(c(29, 2), age);
                    float angle = f(0xc) + f(0x1c) * (1.0f - c(29, 3) * t) * t;
                    angle -= 6.2831853f * std::nearbyint(angle / 6.2831853f);
                    // Motion: the velocity fades by the drag, gravity adds up.
                    const float drag = 1.0f + c(30, 0) * age, fade = 1.0f / (drag * drag * drag * drag);
                    float world[3];
                    for (int k = 0; k < 3; ++k)
                    {
                        const float d = (f(0x10 + k * 4) - c(24, k)) * c(30, 3);
                        world[k] = f(k * 4) + d * (1.0f - fade) + c(24, k) * age;
                    }
                    const float cx = m[0] * world[0] + m[4] * world[1] + m[8] * world[2] + m[12];
                    const float cy = m[1] * world[0] + m[5] * world[1] + m[9] * world[2] + m[13];
                    const float cz = m[2] * world[0] + m[6] * world[1] + m[10] * world[2] + m[14];
                    const float cw = m[3] * world[0] + m[7] * world[1] + m[11] * world[2] + m[15];
                    if (!(cw > 1.0e-4f))
                        continue;
                    // The GS Z is z / w, the scale of the scene's meshes and skins. The microcode's FTOI4 on Z (0xae0 ..
                    // 0xaf8) suggests 16 z / w, but the console's GS dumps give Z x w ~1.2e6 (1.68e6 in the other shot)
                    // for the glows and the scene alike (TTA's issue #3): 16 z / w hazed every scene.
                    const float q = 1.0f / cw, sx = cx * q, sy = cy * q, sz = cz * q;
                    if (sz < 0.0f || sz > 16777215.0f)
                        continue;
                    const float size = std::min(std::max(birthSize + c(30, 2) * age, 0.0f), c(30, 1)) * focal * q;
                    const float cs = std::cos(angle) * size, sn = std::sin(angle) * size;
                    const float ax = cs, ay = sn * aspect, bx = -sn, by = cs * aspect;
                    // The texture atlas: a frame from the age, jittered per particle by VU1's random seeded from the position.
                    uint32_t bits = 0;
                    const float px = f(0);
                    std::memcpy(&bits, &px, 4);
                    const float random = 1.0f + static_cast<float>(bits & 0x7fffffu) / 8388608.0f;
                    // The microcode rounds by adding and taking away 1.5 x 2^23 (0x0f2 .. 0x0f5, 0x0fe .. 0x108). VU1 rounds every
                    // result toward zero, so that gives floor, not the nearest: rounded to the nearest, each row of frames
                    // started halfway through its third and played 3, 4, 1, 2, the swirl in the Scenes menu's palantir
                    // jumping back once a row and its frames' bright bands flashing across the ball (TTA's issue #25).
                    const float jitter = std::floor(random * 2048.0f) - random * 2048.0f;
                    const float atlasAge = age - jitter * c(24, 3);
                    float u0 = 0.0f, v0 = 0.0f;
                    for (int k = 0; k < 2; ++k)
                    {
                        const float x = c(31, k) * atlasAge, frac = std::floor(x) - x;
                        (k ? v0 : u0) = std::floor(-c(32, k) * frac) * c(32, 2 + k);
                    }
                    float du = c(32, 2);
                    const float dv = c(32, 3);
                    if (tint & 0x8000u)
                    {
                        u0 = -u0;
                        du = -du;
                    }
                    // Colour: (birth + rate x age) x the tint, alpha by its own rate and cap; clamped.
                    uint32_t rgba = 0;
                    for (int k = 0; k < 4; ++k)
                    {
                        float v;
                        if (k < 3)
                            v = (c(28, k) + c(25, k) * age) * static_cast<float>(((tint >> (k * 5)) & 31u) << 3) / 128.0f;
                        else
                            v = std::min(c(28, 3) + alphaRate * age, c(31, 3) + c(31, 2) * age);
                        v = std::min(std::max(v, c(26, k)), k == 3 ? c(27, 3) : c(27, k));
                        rgba |= static_cast<uint32_t>(std::clamp(v, 0.0f, 255.0f)) << (k * 8);
                    }
                    // The quad: corners P +- a +- b, centred (the program at 0x16d9f8 in the ELF file: SUB / ADD at its 0x7d ..
                    // 0x85). TTA's has an anchor in c29.xy; this game's program never reads c29.x.
                    bozo::render::Vertex corner[4];
                    bool inside = true;
                    for (int j = 0; j < 2; ++j)
                        for (int i = 0; i < 2; ++i)
                        {
                            const float ka = 2.0f * static_cast<float>(i) - 1.0f, kb = 2.0f * static_cast<float>(j) - 1.0f;
                            bozo::render::Vertex &v = corner[j * 2 + i];
                            v.x = sx + ax * ka + bx * kb;
                            v.y = sy + ay * ka + by * kb;
                            v.z = sz;
                            v.u = u0 + du * static_cast<float>(i);
                            v.v = v0 + dv * static_cast<float>(j);
                            v.q = q;
                            v.rgba = rgba;
                            // Corners past the GS's coordinate range are skipped.
                            constexpr float guard = 2048.0f;
                            inside = inside && std::fabs(v.x - 2048.0f) <= guard && std::fabs(v.y - 2048.0f) <= guard;
                        }
                    if (!inside)
                        continue;
                    triangles.insert(triangles.end(), {corner[0], corner[1], corner[2], corner[1], corner[3], corner[2]});
                    // The birth data tells a slot's new particle from the one that died in it: matched to it, the frames
                    // between the game's drew it on its way from the old one's place (TTA's issue #59).
                    uint64_t particle = (static_cast<uint64_t>(s) << 32) ^ (ringBlock << 4) ^ static_cast<uint64_t>(i);
                    const auto mix = [&](uint32_t word)
                    {
                        particle = (particle ^ word) * 0x9e3779b97f4a7c15ull;
                        particle ^= particle >> 29;
                    };
                    mix(read32(rdram, block + 0x4c + static_cast<uint32_t>(i) * 4u));
                    for (uint32_t o = 0; o < 32u; o += 4u)
                        mix(read32(rdram, p + o));
                    particle &= ~3ull;
                    ids.insert(ids.end(), {particle | 1u, particle | 2u});
                }
            }
            // Light mist (rotk_cheats.cpp): the blended smoke thinned. What a level lays out (+0x84 bit 1) piles up by the hundred,
            // 1,700 puffs at alpha 116 over the last bridges of Pat03, and hides the ground; the dust of falling rocks less so.
            if (const uint32_t name = read32(rdram, s + 0xec) + 0x70; cheat(LightMist) && (alpha & 0xff) == 0x44 && std::memcmp(rdram + (name & kMask), "smoke", 5) == 0)
            {
                const float kept = read32(rdram, s + 0x84) & 2u ? 0.05f : 0.3f;
                for (bozo::render::Vertex &v : triangles)
                    v.rgba = (v.rgba & 0xffffffu) | static_cast<uint32_t>(static_cast<float>(v.rgba >> 24) * kept + 0.5f) << 24;
            }
            if (triangles.empty())
                return;
            // The menus' pointer goes with the port's rows (rotk_menu.cpp).
            {
                float x = 0.0f, y = 0.0f;
                for (const auto &v : triangles)
                    x += v.x, y += v.y;
                const float n = static_cast<float>(triangles.size()), at = y / n;
                float moved = at;
                if (!moveMenuGlow(x / n, moved))
                    return;
                if (moved != at)
                    for (auto &v : triangles)
                        v.y += moved - at;
            }
            bozo::render::Material material;
            material.useQ = true;
            material.textured = texture != nullptr;
            if (texture)
                material.tex0 = texture->key;
            material.textureAlpha = ((tex0 >> 34) & 1u) != 0;
            material.textureFunction = static_cast<bozo::render::Material::TextureFunction>((tex0 >> 35) & 3u);
            gsBlend(material, alpha);
            material.depthTest = ((test >> 17) & 3u) >= 2u;
            material.depthWrite = false; // the particles never write Z on the console
            if (test & 1u)
            {
                material.alphaTest = true;
                material.alphaFunc = static_cast<bozo::render::Material::AlphaFunc>((test >> 1) & 7u);
                material.alphaRef = static_cast<uint8_t>((test >> 4) & 0xffu);
            }
            static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            queueDraw(material, identity, triangles.data(), static_cast<uint32_t>(triangles.size()), texture);
            // Frames between the game's: each particle's two triangles tracked (drawTracked moves their corners).
            if (ids.size() * 3 == triangles.size())
                drawQueue().lastEntry().ids = ids;
        }

        // 0x1491e0: the particles' render.
        void glowRender(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], s = read32(rdram, ctx->r[4].uw[0] + 4);
            const uint32_t half = 1u - (rdram[(s + 0xaa) & kMask] & 1u); // the half that was filled last
            callOriginal(func_0x1491e0, rdram, ctx, rt);
            ctx->pc = ra;
            static const bool none = env("ROTK_NO_GLOWS") != nullptr; // a test: what is under them
            if (!none && !(read16(rdram, s + 0xde) & 0x2000u)) // its texture is not there yet
                drawGlow(rdram, s, half);
        }

        // ---- Dynamic models: strips the game writes each frame (the weapons' trails, 0x20a880 / 0x20c490) ----------------
        // 0x14a330(model, description, reset) turns arrays into a packet, 0x14a1d0(model) draws it with the object's matrix and
        // the draw state. description: +0 u16 strips (or indices, when +4 is null), +4 -> the strips {u8 kind: 0 a strip, 1 a
        // list; u16 first, u16 count}, +8 -> u16 indices, +0xc -> positions (float4), +0x10 -> colours (RGBA, 0x80 = 1.0),
        // +0x14 -> texture coordinates (s16 x 2, 4096 = 1.0). model: +8 -> its packet, the same address at both ends.
        std::unordered_map<uint32_t, std::vector<bozo::render::Vertex>> g_models; // by packet
        void buildModel(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], model = ctx->r[4].uw[0], d = ctx->r[5].uw[0], reset = ctx->r[6].uw[0];
            const uint32_t parts = read16(rdram, d), strips = read32(rdram, d + 4), indices = read32(rdram, d + 8),
                           positions = read32(rdram, d + 0xc), colours = read32(rdram, d + 0x10), sts = read32(rdram, d + 0x14);
            std::vector<bozo::render::Vertex> out;
            const auto vertex = [&](uint32_t index)
            {
                const uint32_t i = read16(rdram, index), st = sts ? read32(rdram, sts + i * 4) : 0;
                bozo::render::Vertex v;
                v.x = readFloat(rdram, positions + i * 16);
                v.y = readFloat(rdram, positions + i * 16 + 4);
                v.z = readFloat(rdram, positions + i * 16 + 8);
                v.u = static_cast<float>(static_cast<int16_t>(st & 0xffffu)) / 4096.0f;
                v.v = static_cast<float>(static_cast<int16_t>(st >> 16)) / 4096.0f;
                v.rgba = colours ? read32(rdram, colours + i * 4) : 0x80808080u;
                return v;
            };
            const auto part = [&](uint32_t kind, uint32_t first, uint32_t n)
            {
                for (uint32_t v = 2; v < n && n < 0x4000u; v += kind == 1u ? 3 : 1)
                    for (uint32_t k = 0; k < 3; ++k)
                        out.push_back(vertex(indices + (first + v - 2 + k) * 2));
            };
            if (strips)
                for (uint32_t p = 0; p < parts; ++p)
                    part(rdram[(strips + p * 6) & kMask], read16(rdram, strips + p * 6 + 2), read16(rdram, strips + p * 6 + 4));
            else
                part(0, 0, parts);
            callOriginal(func_0x14a330, rdram, ctx, rt);
            ctx->pc = ra;
            auto &kept = g_models[read32(rdram, model + 8)];
            if (reset)
                kept.clear();
            kept.insert(kept.end(), out.begin(), out.end());
        }

        void drawModel(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], model = ctx->r[4].uw[0];
            callOriginal(func_0x14a1d0, rdram, ctx, rt);
            ctx->pc = ra;
            const auto it = g_models.find(read32(rdram, model + 8));
            if (it == g_models.end() || it->second.empty() || !intoFrame(rdram))
                return;
            const uint32_t ds = read32(rdram, kDrawState), rc = renderContext(rdram);
            const uint64_t tex0 = read64(rdram, ds + kDsTex0), test = read64(rdram, ds + kDsTest);
            float screen[16];
            for (uint32_t i = 0; i < 16; ++i)
                screen[i] = readFloat(rdram, rc + 0x2e0 + i * 4);
            const auto texture = placedTexture(tex0);
            if (!texture && traceLevel() >= 1)
                std::printf("[rotk:3d] frame %u: a dynamic model's texture at TBP0 %x is missing\n", frame(rdram), static_cast<uint32_t>(tex0 & 0x3fffu));
            bozo::render::Material material;
            material.textured = texture != nullptr;
            if (texture)
                material.tex0 = texture->key;
            material.textureAlpha = ((tex0 >> 34) & 1u) != 0;
            material.textureFunction = static_cast<bozo::render::Material::TextureFunction>((tex0 >> 35) & 3u);
            gsBlend(material, read64(rdram, ds + kDsAlpha));
            material.depthTest = ((test >> 17) & 3u) >= 2u;
            material.depthWrite = false;
            std::vector<bozo::render::Vertex> triangles = it->second;
            clipToDepthRange(triangles, screen);
            queueDraw(material, screen, triangles.data(), static_cast<uint32_t>(triangles.size()), texture);
        }

        // ---- The overrides -----------------------------------------------------------------------------------------------
        // A static node's render, instance = node + 0x24. The game's own first: it sets the draw state (types 4 and 5: the
        // blending, the animation's time and weights) and builds a packet nobody sends.
        template <void (*Original)(uint8_t *, R5900Context *, Runtime *)>
        void staticRender(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], node = ctx->r[4].uw[0] - 0x24u;
            callOriginal(Original, rdram, ctx, rt);
            ctx->pc = ra;
            drawStatic(rdram, node);
        }

        // 0x17c960: the skin's render.
        void skinRender(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], node = ctx->r[4].uw[0] - 0x24u;
            drawSkin(rdram, node, false);
            callOriginal(func_0x17c960, rdram, ctx, rt);
            ctx->pc = ra;
        }

        // 0x184520: the shadow volume's render (type 18) on a skin's node. Queued: the scene's depth is counted against at
        // the end of the 3D (flushShadows).
        void shadowRender(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], node = ctx->r[4].uw[0] - 0x24u;
            g_shadowWorld.clear();
            drawSkin(rdram, node, true);
            drawShadowVolume(rdram);
            callOriginal(func_0x184520, rdram, ctx, rt);
            ctx->pc = ra;
        }

        // 0x202660: the shadow layer's darkening pass, after the scene.
        void shadowLayer(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            callOriginal(func_0x202660, rdram, ctx, rt);
            ctx->pc = ra;
            flushShadows(rdram);
        }

        // 0x1fd300 and 0x1be130: a character's draw and its shadow's, which set the skin context (0x17c290, 0x1841a0).
        template <void (*Original)(uint8_t *, R5900Context *, Runtime *)>
        void characterDraw(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0];
            const bool outer = g_characterDraw;
            g_characterDraw = true;
            callOriginal(Original, rdram, ctx, rt);
            g_characterDraw = outer;
            ctx->pc = ra;
        }

        // 0x1392f0(from, to, bytes): unpacks a scene pack's block (docs/RECOMP_NOTES.md, Scene packs). A load unpacks
        // megabytes within one vblank. The copies keep the game's order (sixteen bytes, or eight, read before they are
        // written), which shows where a copy overlaps itself.
        void unpackBlock(uint8_t *rdram, uint32_t from, uint32_t to, uint32_t bytes)
        {
            const auto byte = [&](uint32_t at) -> uint8_t & { return rdram[at & kMask]; };
            const auto copy = [&](uint32_t &d, uint32_t &s, uint32_t n)
            {
                uint8_t piece[16];
                std::memcpy(piece, rdram + (s & kMask), n);
                std::memcpy(rdram + (d & kMask), piece, n);
                d += n;
                s += n;
            };
            const uint32_t end = to + bytes;
            while (to < end)
            {
                const uint32_t word = byte(from) << 8 | byte(from + 1);
                from += 2;
                if ((word & 0x8800u) == 0x8800u)
                {
                    if (const uint32_t low = (word >> 12) & 7u; low == 0) // bytes as they are
                    {
                        const uint32_t n = word & 0x7ffu;
                        std::memmove(rdram + (to & kMask), rdram + (from & kMask), n);
                        from += n;
                        to += n;
                    }
                    else // one byte repeated
                    {
                        const uint32_t n = (word & 0xffu) + 3;
                        std::memset(rdram + (to & kMask), byte(to - (low | ((word >> 5) & 0x38u))), n);
                        to += n;
                    }
                    continue;
                }
                uint32_t n = (word >> 12) & 7u;
                if (n == 7)
                    n += byte(from++);
                n += 3;
                uint32_t s = to - (word & 0xfffu);
                if (word & 0x8000u) // backwards
                {
                    s += 2;
                    for (; n >= 8; n -= 8, to += 8, s -= 8)
                    {
                        uint8_t piece[8];
                        for (uint32_t i = 0; i < 8; ++i)
                            piece[i] = byte(s - i);
                        std::memcpy(rdram + (to & kMask), piece, 8);
                    }
                    for (; n; --n)
                        byte(to++) = byte(s--);
                    continue;
                }
                if (to & s & 1u)
                    copy(to, s, 1), --n;
                const bool even = ((to | s) & 1u) == 0;
                const uint32_t piece = even ? 16 : 8;
                for (; n >= piece; n -= piece)
                    copy(to, s, piece);
                for (; even && n >= 2; n -= 2)
                    copy(to, s, 2);
                for (; n; --n)
                    copy(to, s, 1);
            }
        }
        void unpack(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t from = ctx->r[4].uw[0], to = ctx->r[5].uw[0], bytes = ctx->r[6].uw[0];
            (void)rt;
            unpackBlock(rdram, from, to, bytes);
            ret(ctx);
        }

        // 0x13ecd0(payload): makes a loaded mesh resource's nodes.
        void createMesh(uint8_t *rdram, R5900Context *ctx, Runtime *rt)
        {
            const uint32_t ra = ctx->r[31].uw[0], payload = ctx->r[4].uw[0];
            callOriginal(func_0x13ecd0, rdram, ctx, rt);
            ctx->pc = ra;
            forgetMeshes();
            wantMeshes(rdram, payload);
        }
    }

    void flushDraws()
    {
        const CostTimer timer(Cost::Draw);
        drawQueue().flush();
    }

    void threeDState(bozo::state::Archive &archive)
    {
        if (archive.loading())
        {
            forgetMeshes();
            g_models.clear();
            g_shadowCount = 0;
        }
    }

    void installThreeD(bozo::port::Registry &registry)
    {
        registry.registerFunction(0x149eb0, staticRender<func_0x149eb0>); // type 0
        registry.registerFunction(0x149620, staticRender<func_0x149620>); // 1
        registry.registerFunction(0x14a790, staticRender<func_0x14a790>); // 2
        registry.registerFunction(0x149900, staticRender<func_0x149900>); // 3
        registry.registerFunction(0x149ca0, staticRender<func_0x149ca0>); // 4
        registry.registerFunction(0x14aab0, staticRender<func_0x14aab0>); // 5
        registry.registerFunction(0x149410, staticRender<func_0x149410>); // 8
        registry.registerFunction(0x1491e0, glowRender);
        registry.registerFunction(0x14a330, buildModel);
        registry.registerFunction(0x14a1d0, drawModel);
        registry.registerFunction(0x17c960, skinRender);
        registry.registerFunction(0x184520, shadowRender);
        registry.registerFunction(0x202660, shadowLayer);
        registry.registerFunction(0x1fd300, characterDraw<func_0x1fd300>);
        registry.registerFunction(0x1be130, characterDraw<func_0x1be130>);
        registry.registerFunction(0x13ecd0, createMesh);
        registry.registerFunction(0x1392f0, unpack);
    }
}
