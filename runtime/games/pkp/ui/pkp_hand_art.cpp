// SPDX-License-Identifier: GPL-3.0-or-later
// [vr] hand_model: the pictures the controllers in the hands wear (nxrt/hand_art.h), read from the player's own files each time a headset's session starts. Nothing
// of them is in this repository or written to disk: here is only which file and which part of it. Installed only in a headset.
//
// The files: root.rdb lists every asset (id, where it lies, how long), root.rdx names the .fdata file of each place. An asset is a row of zlib streams of 16 KB
// each; a texture asset holds one or more block-compressed pictures in the console's block-linear order.
#ifndef HAND_ART_TEST   // tools/android/hands/hands_test.cpp
#include "ui/pkp_hand_art.h"
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "miniz.h"
#include "nxrt/hand_art.h"
#include "nxrt/log.h"
#include "nxrt/services_api.h"
#include "nxrt/vr.h"

#define BCDEC_IMPLEMENTATION
#include "bcdec/bcdec.h"

namespace nxrt::games::pkp {
namespace {
using Bytes = std::vector<uint8_t>;
using vr::HandArt;

template <class T> bool read(const Bytes& b, uint64_t at, T& out) {
    if (at > b.size() || b.size() - at < sizeof out) return false;
    std::memcpy(&out, b.data() + at, sizeof out);
    return true;
}

class Assets {
public:
    bool open() { return whole("root.rdb", list_) && whole("root.rdx", places_); }

    // The bytes from..to of an asset, as far as it goes.
    bool get(uint32_t id, uint64_t from, uint64_t to, Bytes& out) const {
        out.clear();
        std::string file;
        uint64_t at = 0, end = 0;
        if (from >= to || to - from > kMost || !find(id, file, at, end)) return false;
        Bytes in, piece(kChunk);
        uint64_t base = at, done = 0;   // in: the file from base on
        while (at + 10 <= end && done < to) {
            if (at + kStep > base + in.size() && base + in.size() < end) {
                in.resize(std::min<uint64_t>(end - at, kWindow)), base = at;
                if (services::fsapi::romfs_game_read(file, base, in.data(), in.size()) != static_cast<int64_t>(in.size())) return false;
            }
            uint16_t n = 0;
            if (!read(in, at - base, n)) return false;
            if (!n) break;
            const uint64_t data = at - base + 10;
            if (data + n > in.size()) return false;
            const size_t got = tinfl_decompress_mem_to_mem(piece.data(), kChunk, in.data() + data, n, TINFL_FLAG_PARSE_ZLIB_HEADER);
            if (got == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED || !got) return false;
            const uint64_t a = std::max(from, done), b = std::min(to, done + got);
            if (a < b) out.insert(out.end(), piece.begin() + static_cast<ptrdiff_t>(a - done), piece.begin() + static_cast<ptrdiff_t>(b - done));
            done += got, at += 10 + n;
        }
        return !out.empty();
    }

private:
    static constexpr uint64_t kMost = 32 << 20, kWindow = 1 << 20;
    static constexpr size_t kChunk = 0x4000, kStep = 0x10010;   // a stream's length has 16 bits
    static std::string path(const char* name) { return std::string("motor_asset_re/KIDS_PLATFORM_OUNCE/") + name; }
    static bool whole(const char* name, Bytes& out) {
        const int64_t size = services::fsapi::romfs_game_file_size(path(name));
        if (size <= 0 || size > int64_t{64} << 20) return false;
        out.resize(static_cast<size_t>(size));
        return services::fsapi::romfs_game_read(path(name), 0, out.data(), out.size()) == size;
    }
    bool find(uint32_t id, std::string& file, uint64_t& at, uint64_t& end) const {
        uint32_t head = 0, count = 0;
        if (!read(list_, 8, head) || !read(list_, 16, count)) return false;
        uint64_t o = head;
        for (uint32_t i = 0; i < count; ++i) {
            uint64_t length = 0, stored = 0;
            uint32_t is = 0, offset = 0;
            uint16_t index = 0;
            if (!read(list_, o + 8, length) || !read(list_, o + 16, stored) || !read(list_, o + 36, is) || length < 48 + 13 || length > list_.size()) return false;
            if (is != id) {
                o += (length + 3) & ~uint64_t{3};
                continue;
            }
            if (stored != 13 || !read(list_, o + length - 11, offset) || !read(list_, o + length - 3, index)) return false;
            for (uint64_t p = 0; p + 8 <= places_.size(); p += 8) {
                uint16_t n = 0;
                uint32_t name = 0;
                if (!read(places_, p, n) || !read(places_, p + 4, name) || n != index) continue;
                char text[24];
                std::snprintf(text, sizeof text, "0x%08x.fdata", name);
                file = path(text);
                Bytes entry(48);
                if (services::fsapi::romfs_game_read(file, offset, entry.data(), entry.size()) != 48 || std::memcmp(entry.data(), "IDRK", 4)) return false;
                read(entry, 8, length), read(entry, 16, stored);
                if (length > uint64_t{1} << 30 || stored > length) return false;
                at = offset + length - stored, end = offset + length;
                return true;
            }
            return false;
        }
        return false;
    }
    Bytes list_, places_;
};

struct Picture {
    int w = 0, h = 0;
    std::vector<float> px;   // rgba, 0..1
    float* at(int x, int y) { return &px[static_cast<size_t>(std::clamp(y, 0, h - 1) * w + std::clamp(x, 0, w - 1)) * 4]; }
    const float* at(int x, int y) const { return const_cast<Picture*>(this)->at(x, y); }
};

struct Box { int x, y, w, h; };

// A part of picture `index` of a texture asset.
bool cut(const Assets& assets, uint32_t id, uint32_t index, Box box, Picture& out) {
    Bytes b;
    uint32_t table = 0, count = 0, offset = 0, more = 0;
    uint8_t is[3] = {};
    if (!assets.get(id, 0, 0x4000, b) || b.size() < 4 || std::memcmp(b.data(), "GT1G", 4) || !read(b, 12, table) || !read(b, 16, count) || index >= count || !read(b, uint64_t{table} + 4 * index, offset)) return false;
    const uint64_t head = uint64_t{table} + offset;
    if (!assets.get(id, head, head + 12, b) || !read(b, 0, is) || !read(b, 8, more) || more > 256) return false;
    const int format = is[1], w = 1 << (is[2] & 15), h = 1 << (is[2] >> 4), block = format == 0x60 ? 8 : format == 0x66 ? 16 : 0;
    if (!block || w > 8192 || h > 8192 || box.x < 0 || box.y < 0 || box.w <= 0 || box.h <= 0 || box.x > w - box.w || box.y > h - box.h) return false;
    const int across = (w / 4 * block + 63) / 64, rows = h / 4;
    int tall = 16;
    while (tall > 1 && rows <= 8 * tall / 2) tall /= 2;
    const uint64_t first = head + 8 + more, band = uint64_t{512} * static_cast<uint64_t>(tall * across);
    const int from = box.y / 4 / (8 * tall), to = (box.y + box.h - 1) / 4 / (8 * tall) + 1;   // only the bands it lies in
    if (!assets.get(id, first + band * static_cast<uint64_t>(from), first + band * static_cast<uint64_t>(to), b)) return false;
    out.w = box.w, out.h = box.h, out.px.assign(static_cast<size_t>(box.w * box.h) * 4, 0);
    for (int by = box.y / 4; by <= (box.y + box.h - 1) / 4; ++by)
        for (int bx = box.x / 4; bx <= (box.x + box.w - 1) / 4; ++bx) {
            const int x = bx * block, y = by - from * 8 * tall;
            const int gob = x % 64 / 32 * 256 + y % 8 / 4 * 128 + x % 32 / 16 * 64 + y % 4 / 2 * 32 + y % 2 * 16 + x % 16;
            const uint64_t at = band * static_cast<uint64_t>(y / (8 * tall)) + static_cast<uint64_t>(x / 64 * 512 * tall + y % (8 * tall) / 8 * 512 + gob);
            uint8_t texel[64];
            if (at + static_cast<uint64_t>(block) > b.size()) return false;
            block == 8 ? bcdec_bc1(&b[at], texel, 16) : bcdec_bc7(&b[at], texel, 16);
            for (int i = 0; i < 16; ++i) {
                const int px = bx * 4 + i % 4 - box.x, py = by * 4 + i / 4 - box.y;
                if (px >= 0 && py >= 0 && px < box.w && py < box.h) for (int c = 0; c < 4; ++c) out.at(px, py)[c] = texel[i * 4 + c] / 255.f;
            }
        }
    return true;
}

Picture halved(const Picture& p) {
    Picture r{p.w / 2, p.h / 2, {}};
    r.px.resize(static_cast<size_t>(r.w * r.h) * 4);
    for (int y = 0; y < r.h; ++y) for (int x = 0; x < r.w; ++x) for (int c = 0; c < 4; ++c)
        r.at(x, y)[c] = (p.at(2 * x, 2 * y)[c] + p.at(2 * x + 1, 2 * y)[c] + p.at(2 * x, 2 * y + 1)[c] + p.at(2 * x + 1, 2 * y + 1)[c]) / 4;
    return r;
}

// `times` larger with kPad texels round it, alpha as the distance to where the picture's own alpha is 1/2: so its edge stays sharp however near it is held.
constexpr int kPad = 26;
Picture edged(const Picture& p, int times) {
    Picture r{p.w * times + 2 * kPad, p.h * times + 2 * kPad, {}};
    const auto n = static_cast<size_t>(r.w * r.h);
    r.px.resize(n * 4);
    std::vector<uint8_t> in(n);
    for (int y = 0; y < r.h; ++y)
        for (int x = 0; x < r.w; ++x) {
            const float fx = (static_cast<float>(x - kPad) + .5f) / static_cast<float>(times) - .5f, fy = (static_cast<float>(y - kPad) + .5f) / static_cast<float>(times) - .5f;
            const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
            float s[4] = {};
            for (int k = 0; k < 4; ++k) {
                const int px = x0 + (k & 1), py = y0 + (k >> 1);
                if (px < 0 || px >= p.w || py < 0) continue;   // below its last row it goes on: a part that stands in the shell has no lower edge
                const float* q = p.at(px, py);
                const float w = (k & 1 ? fx - static_cast<float>(x0) : 1 - fx + static_cast<float>(x0)) * (k >> 1 ? fy - static_cast<float>(y0) : 1 - fy + static_cast<float>(y0)) * q[3];
                for (int c = 0; c < 3; ++c) s[c] += q[c] * w;
                s[3] += w;
            }
            for (int c = 0; c < 3; ++c) r.at(x, y)[c] = s[3] > .01f ? s[c] / s[3] : 1;
            in[static_cast<size_t>(y * r.w + x)] = s[3] >= .5f;
        }
    // the way to the nearest texel on the other side: down each column first, then across
    std::vector<float> d(n);
    const auto pass = [&](bool side, float sign) {
        std::vector<int> column(n, 1 << 12);
        for (int x = 0; x < r.w; ++x) {
            const auto step = [&](int y, int from) {
                int& c = column[static_cast<size_t>(y * r.w + x)];
                if ((in[static_cast<size_t>(y * r.w + x)] != 0) == side) c = 0;
                else if (from >= 0 && from < r.h) c = std::min(c, column[static_cast<size_t>(from * r.w + x)] + 1);
            };
            for (int y = 0; y < r.h; ++y) step(y, y - 1);
            for (int y = r.h; y-- > 0;) step(y, y + 1);
        }
        for (int y = 0; y < r.h; ++y)
            for (int x = 0; x < r.w; ++x) {
                int best = 1 << 24;
                for (int k = 0; k < r.w; ++k) best = std::min(best, (x - k) * (x - k) + column[static_cast<size_t>(y * r.w + k)] * column[static_cast<size_t>(y * r.w + k)]);
                if (best) d[static_cast<size_t>(y * r.w + x)] = sign * (std::sqrt(static_cast<float>(best)) - .5f);
            }
    };
    pass(true, 1), pass(false, -1);
    for (int y = 0; y < r.h; ++y)   // the mean of nine: no steps in a slanted edge
        for (int x = 0; x < r.w; ++x) {
            float sum = 0;
            for (int k = 0; k < 9; ++k) sum += d[static_cast<size_t>(std::clamp(y + k / 3 - 1, 0, r.h - 1) * r.w + std::clamp(x + k % 3 - 1, 0, r.w - 1))];
            r.at(x, y)[3] = std::clamp(.5f - sum / 9 / (2 * kPad), 0.f, 1.f);
        }
    return r;
}

// Which part of the player's files is what: by id, picture and place in it; the small ones by their number in the game's own list of such pictures.
constexpr uint32_t kEye = 0xb73d25a6, kBody = 0x209cf49e, kBars = 0xd529e8f8, kIcon = 0xbcd63ffd, kSheet = 0x93deea17, kSprites = 0x155c15cc;
constexpr Box kEyeBox = {0, 0, 256, 256}, kSkinBox = {700, 700, 1, 1}, kMouthBox = {67, 234, 228, 144}, kBarBox = {361, 206, 46, 100}, kBoltBox = {63, 56, 29, 35}, kCrestBox = {16, 0, 58, 59};

bool sprite(const Assets& assets, const Bytes& list, uint32_t number, const Box* part, Picture& out) {
    constexpr int kSheetSize = 4096;
    uint32_t count = 0, picture = 0;
    float uv[8];
    const uint64_t at = 4 + uint64_t{104} * number;
    if (!read(list, 0, count) || number >= count || !read(list, at + 64, picture) || !read(list, at + 68, uv)) return false;
    for (const float v : uv) if (!(v >= 0 && v <= 1)) return false;
    Box b = {static_cast<int>(std::lround(uv[0] * kSheetSize)), static_cast<int>(std::lround(uv[1] * kSheetSize)), 0, 0};
    b.w = static_cast<int>(std::lround(uv[6] * kSheetSize)) - b.x, b.h = static_cast<int>(std::lround(uv[7] * kSheetSize)) - b.y;
    if (b.w < 16 || b.h < 16 || b.w > 128 || b.h > 128) return false;
    if (part) {
        if (part->x + part->w > b.w || part->y + part->h > b.h) return false;
        b = {b.x + part->x, b.y + part->y, part->w, part->h};
    }
    return cut(assets, kSheet, picture, b, out);
}

float apart(const float* a, const float* b) { return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2])); }

bool wear(HandArt& art) {
    Assets assets;
    Picture skin, eye, mouth, bar, p;
    // without a face there is nothing to wear; each of the others may be missing
    if (!assets.open() || !cut(assets, kBody, 0, kSkinBox, skin) || !cut(assets, kEye, 0, kEyeBox, eye) || !cut(assets, kBody, 0, kMouthBox, mouth) || !cut(assets, kBars, 0, kBarBox, bar)) return false;
    std::copy(skin.px.data(), skin.px.data() + 3, art.skin);
    art.rgba.assign(size_t{4} * HandArt::kSize * HandArt::kSize, 0);
    int x = 0, y = 0, tall = 0;
    const auto put = [&](HandArt::Place what, const Picture& q, int pad) {
        if (x + q.w > HandArt::kSize) x = 0, y += tall + 2, tall = 0;
        if (q.w > HandArt::kSize || y + q.h > HandArt::kSize) return;
        for (int r = 0; r < q.h; ++r) for (int c = 0; c < 4 * q.w; ++c) art.rgba[static_cast<size_t>(((y + r) * HandArt::kSize + x) * 4 + c)] = static_cast<uint8_t>(std::lround(q.at(0, r)[c] * 255));
        constexpr float k = 1.f / HandArt::kSize;
        art.place[what] = {(static_cast<float>(x) + .5f) * k, (static_cast<float>(y) + .5f) * k, (static_cast<float>(x + q.w) - .5f) * k, (static_cast<float>(y + q.h) - .5f) * k, static_cast<float>(pad)};
        x += q.w + 2, tall = std::max(tall, q.h);
    };
    if (cut(assets, kIcon, 0, kBoltBox, p)) put(HandArt::Bolt, edged(p, 4), kPad);
    if (Bytes list; assets.get(kSprites, 0, 1 << 16, list)) {
        if (sprite(assets, list, 236, &kCrestBox, p)) {
            for (int i = 0; i < p.w * p.h; ++i) {
                float* q = &p.px[static_cast<size_t>(i) * 4];   // red, not green: the glow round it is ours
                q[3] *= std::clamp(q[0] / std::max(q[1], .01f) - .8f, 0.f, 1.f);
            }
            put(HandArt::Crest, edged(p, 2), kPad);
        }
        if (sprite(assets, list, 238, nullptr, p)) put(HandArt::SparkWide, edged(p, 2), kPad);
        if (sprite(assets, list, 239, nullptr, p)) put(HandArt::SparkSlim, edged(p, 2), kPad);
        if (sprite(assets, list, 244, nullptr, p)) put(HandArt::Note, edged(p, 2), kPad);
    }
    for (int i = 0; i < eye.w * eye.h; ++i) {   // the oval in its square
        const float u = (static_cast<float>(i % eye.w) + .5f) / static_cast<float>(eye.w) - .53f, v = (static_cast<float>(i / eye.w) + .5f) / static_cast<float>(eye.h) - .49f;
        const float a = (.966f * u + .259f * v) / .385f, b = (.966f * v - .259f * u) / .535f;
        eye.px[static_cast<size_t>(i) * 4 + 3] = std::clamp((1 - std::sqrt(a * a + b * b)) * 60 + .5f, 0.f, 1.f);
    }
    put(HandArt::Eye, halved(eye), 0);
    for (int i = 0; i < mouth.w * mouth.h; ++i) mouth.px[static_cast<size_t>(i) * 4 + 3] = std::clamp((apart(&mouth.px[static_cast<size_t>(i) * 4], art.skin) - .1f) / .12f, 0.f, 1.f);
    put(HandArt::Mouth, halved(mouth), 0), put(HandArt::Bar, halved(bar), 0);
    return art.place[HandArt::Eye].u1 > 0 && art.place[HandArt::Mouth].u1 > 0;
}

bool read_art(HandArt& art) {
    const bool ok = wear(art);
    services::fsapi::romfs_game_release();
    int n = 0;
    for (const auto& p : art.place) n += p.u1 > 0;
    if (ok) NXLOG_I("vr", "the controllers' pictures: %d of %d from the game's files", n, static_cast<int>(HandArt::kPlaces));
    else NXLOG_W("vr", "the controllers' pictures are not in these game files: plain controllers");
    return ok;
}
}  // namespace

#ifndef HAND_ART_TEST
namespace {
void install(const FeatureInstall&) {
    if (vr::hand_model()) vr::hand_art.store(&read_art, std::memory_order_release);
}
}  // namespace
const Feature kHandArtFeature = {.name = "hand_art", .install = &install};
#endif
}  // namespace nxrt::games::pkp
