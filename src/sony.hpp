#pragma once
// Sony ILCE-7CM2, 14-bit Lossless Compressed L. Strictly limited to the
// observed TIFF layout. Never pass a file through on the basis of its extension.
#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <limits>
#include <numeric>
#include <span>
#include <stdexcept>
#include <string>
#include <vector>
namespace ap {
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using Bytes = std::vector<u8>;
using View = std::span<const u8>;
inline void need(bool v, const char *why) {
    if (!v)
        throw std::runtime_error(why);
}
constexpr int TW = 256, TH = 256, NX = 14, NY = 10, TILES = NX * NY, W = NX * TW, H = NY * TH;
constexpr size_t PIXELS = size_t(W) * H * 4;
constexpr size_t MAX_SIZE = 128u << 20;
struct Frame {
    std::vector<u16> data;
    Frame() : data(PIXELS) {}
    u16 *at(int x, int y) { return data.data() + 4 * (y * W + x); }
    const u16 *at(int x, int y) const { return data.data() + 4 * (y * W + x); }
};
inline u32 u16le(View x, size_t p) {
    need(p <= x.size() && x.size() - p >= 2, "short u16");
    return u32(x[p]) | (u32(x[p + 1]) << 8);
}
inline u32 u32le(View x, size_t p) {
    need(p <= x.size() && x.size() - p >= 4, "short u32");
    return u16le(x, p) | (u16le(x, p + 2) << 16);
}
struct Layout {
    struct IFD {
        View v;
        u32 ptr;
        u32 get(unsigned tag, int idx = 0, unsigned expected = 1) const {
            unsigned n = u16le(v, ptr);
            need(n <= 512, "unsupported TIFF directory");
            for (unsigned k = 0; k < n; ++k) {
                size_t p = size_t(ptr) + 2 + k * 12;
                if (u16le(v, p) != tag)
                    continue;
                unsigned fmt = u16le(v, p + 2), count = u32le(v, p + 4);
                need((fmt == 3 || fmt == 4) && count == expected && idx >= 0 &&
                         unsigned(idx) < count,
                     "unsupported TIFF field");
                size_t width = fmt == 3 ? 2 : 4;
                size_t start = count * width > 4 ? size_t(u32le(v, p + 8)) : p + 8;
                start += width * idx;
                return width == 2 ? u16le(v, start) : u32le(v, start);
            }
            throw std::runtime_error("missing Sony TIFF field");
        }
    };
    u32 start = 0, end = 0;
    std::array<u32, TILES> pos{}, len{};
    Layout(View v, size_t orig) {
        need(orig >= 5 * 1024 * 1024 && orig <= MAX_SIZE && v.size() <= orig,
             "unsupported total size");
        need(u32le(v, 0) == 0x002a4949u, "expected little-endian TIFF");
        IFD main{v, u32le(v, 4)};
        IFD sub{v, main.get(330)};
        need(sub.get(256) == 2 * W && sub.get(257) == 2 * H && sub.get(258) == 14 &&
                 sub.get(259) == 7 && sub.get(262) == 32803 && sub.get(322) == 2 * TW &&
                 sub.get(323) == 2 * TH,
             "not a supported full-size lossless ARW");
        start = sub.get(273);
        need(start >= 16384 && start <= v.size() && start < (40u << 20), "invalid prefix");
        size_t p = start;
        for (int i = 0; i < TILES; i++) {
            int dir = (i % NY) * NX + i / NY;
            pos[i] = sub.get(324, dir, TILES);
            len[i] = sub.get(325, dir, TILES);
            need(p == pos[i] && len[i] >= 128 && len[i] <= (2u << 20) && len[i] % 16 == 0 &&
                     p + len[i] <= orig,
                 "unexpected tile boundaries");
            p += len[i];
        }
        need(p - start == sub.get(279) && orig - p <= (1 << 20), "wrong strip extent");
        end = u32(p);
    }
};
struct Huff {
    // SOF3, four components multiplexed as (u,v,4) cells, predictor 1, point transform 0.
    static constexpr size_t SIZE = 76;
    std::array<u8, SIZE> header{};
    u16 code[16]{};
    u8 bits[16]{};
    std::array<u16, (1 << 12)> lookup{};
    explicit Huff(View hdr) {
        need(hdr.size() >= SIZE, "short JPEG header");
        const u8 prefix[] = {255, 216, 255, 195, 0,  20, 14, 1,  0, 1,   0,   4, 1,  17, 0,
                             2,   17,  0,   3,   17, 0,  4,  17, 0, 255, 196, 0, 34, 0};
        const u8 suffix[] = {255, 218, 0, 14, 4, 1, 0, 2, 0, 3, 0, 4, 0, 1, 0, 0};
        need(memcmp(hdr.data(), prefix, sizeof(prefix)) == 0 &&
                 memcmp(hdr.data() + SIZE - sizeof(suffix), suffix, sizeof(suffix)) == 0,
             "unexpected Sony JPEG parameters");
        std::copy_n(hdr.begin(), SIZE, header.begin());
        unsigned v = 0, s = 0;
        for (unsigned b = 1; b <= 16; b++) {
            for (int j = 0; j < hdr[28 + b]; j++) {
                need(s < 15 && b <= 12 && v < (1u << b), "unsupported entropy table");
                unsigned cat = hdr[45 + s++];
                need(cat <= 14 && !bits[cat], "invalid entropy code");
                code[cat] = u16(v);
                bits[cat] = u8(b);
                for (unsigned l = v << (12 - b); l < ((v + 1) << (12 - b)); ++l)
                    lookup[l] = u16((b << 8) | cat);
                ++v;
            }
            v <<= 1;
        }
        need(s == 15, "incomplete entropy table");
    }
};
class BitIn {
    const u8 *cur, *end;
    u64 acc = 0;
    unsigned have = 0;
    void fill() {
        while (have <= 48 && cur < end) {
            u8 v = *cur++;
            if (v == 255) {
                if (cur == end || *cur != 0) {
                    --cur;
                    break;
                }
                ++cur;
            }
            acc = (acc << 8) | v;
            have += 8;
        }
    }

  public:
    explicit BitIn(View src) : cur(src.data()), end(src.data() + src.size()) {}
    inline int diff(const Huff &t) {
        if (have < 26)
            fill();
        unsigned key =
            (have >= 12 ? unsigned(acc >> (have - 12)) : unsigned(acc << (12 - have))) & 4095;
        unsigned ent = t.lookup[key], b = ent >> 8, n = ent & 255;
        need(b != 0 && b + n <= have, "bad or truncated entropy stream");
        have -= b + n;
        if (!n)
            return 0;
        unsigned mask = (1u << n) - 1;
        int v = int(acc >> have) & int(mask);
        return v < (1 << (n - 1)) ? v - int(mask) : v;
    }
    void check_end() {
        need(have <= 7 && ((acc + 1) & ((1u << have) - 1)) == 0, "unexpected entropy pad");
        need(end - cur >= 2 && end - cur <= 17 && cur[0] == 255 && cur[1] == 217,
             "missing end marker");
        for (cur += 2; cur < end; cur++)
            need(*cur == 255, "nonstandard tile tail");
    }
};
class BitOut {
    Bytes &dst;
    unsigned have = 0;
    u64 acc = 0;

  public:
    explicit BitOut(Bytes &value) : dst(value) {}
    inline void emit(unsigned v, unsigned b) {
        acc = (acc << b) | v;
        have += b;
        while (have >= 8) {
            have -= 8;
            u8 x = static_cast<u8>(acc >> have);
            dst.push_back(x);
            if (x == 255)
                dst.push_back(0);
        }
    }
    inline void diff(int s, const Huff &t) {
        unsigned n = std::bit_width(unsigned(std::abs(s)));
        need(n <= 14, "bad predictor delta");
        unsigned value = (s < 0 ? s + int((1u << n) - 1) : s);
        emit((unsigned(t.code[n]) << n) | value, n + t.bits[n]);
    }
    void finish(size_t end) {
        if (have)
            emit((1u << (8 - have)) - 1, 8 - have);
        dst.push_back(255);
        dst.push_back(217);
        need(dst.size() <= end && end - dst.size() < 16, "tile size mismatch");
        dst.resize(end, 255);
    }
};
inline void from_jpeg(View src, const Layout &l, const Huff &h, Frame &a) {
    for (int tile = 0; tile < TILES; tile++) {
        need(size_t(l.pos[tile]) + l.len[tile] <= src.size(), "incomplete tile");
        View part = src.subspan(l.pos[tile], l.len[tile]);
        need(memcmp(part.data(), h.header.data(), Huff::SIZE) == 0,
             "different per-tile entropy table");
        BitIn r(part.subspan(Huff::SIZE));
        for (int y = 0; y < TH; y++) {
            u16 *row = a.at((tile / NY) * TW, (tile % NY) * TH + y);
            for (int x = 0; x < TW * 4; ++x) {
                int prev = x >= 4 ? row[x - 4] : (y ? row[x - W * 4] : 8192);
                int val = prev + r.diff(h);
                need(unsigned(val) < 16384, "sample outside 14-bit domain");
                row[x] = u16(val);
            }
        }
        r.check_end();
    }
}
inline void to_jpeg(Bytes &dst, const Layout &l, const Huff &h, const Frame &a) {
    for (int tile = 0; tile < TILES; tile++) {
        need(dst.size() == l.pos[tile], "tile offset mismatch");
        dst.insert(dst.end(), h.header.begin(), h.header.end());
        BitOut w(dst);
        for (int y = 0; y < TH; y++) {
            const u16 *row = a.at((tile / NY) * TW, (tile % NY) * TH + y);
            for (int x = 0; x < 4 * TW; x++) {
                int prev = x >= 4 ? row[x - 4] : (y ? row[x - W * 4] : 8192);
                w.diff(int(row[x]) - prev, h);
            }
        }
        w.finish(l.pos[tile] + l.len[tile]);
    }
}
} // namespace ap
