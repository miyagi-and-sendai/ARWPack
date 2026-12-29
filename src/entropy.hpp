#pragma once
#include "sony.hpp"
#include <zstd.h>
namespace ap {
inline void put16(Bytes &b, u32 n) {
    b.push_back(u8(n));
    b.push_back(u8(n >> 8));
}
inline void put32(Bytes &b, u32 n) {
    put16(b, n);
    put16(b, n >> 16);
}
struct Cursor {
    View data;
    size_t off = 0;
    size_t remaining() const { return data.size() - off; }
    View take(size_t n) {
        need(n <= remaining(), "truncated block");
        View p = data.subspan(off, n);
        off += n;
        return p;
    }
    unsigned take16() { return u16le(take(2), 0); }
    unsigned take32() { return u32le(take(4), 0); }
    void done() const { need(off == data.size(), "unexpected trailing data"); }
};
inline void append(Bytes &out, View b) {
    out.insert(out.end(), b.begin(), b.end());
}
inline Bytes zpack(View in, int level = 7) {
    Bytes out(ZSTD_compressBound(in.size()));
    size_t len = ZSTD_compress(out.data(), out.size(), in.data(), in.size(), level);
    need(!ZSTD_isError(len), "metadata compression failed");
    out.resize(len);
    return out;
}
inline Bytes zunpack(View in, size_t limit) {
    auto want = ZSTD_getFrameContentSize(in.data(), in.size());
    need(want <= limit && ZSTD_findFrameCompressedSize(in.data(), in.size()) == in.size(),
         "invalid metadata block");
    Bytes out(want);
    size_t n = ZSTD_decompress(out.data(), out.size(), in.data(), in.size());
    need(!ZSTD_isError(n) && n == want, "metadata decompression failed");
    return out;
}
inline void chunk(Bytes &target, View b) {
    need(b.size() <= MAX_SIZE, "oversize block");
    put32(target, u32(b.size()));
    append(target, b);
}
inline View unchunk(Cursor &r) {
    return r.take(r.take32());
}
inline constexpr unsigned SCALE = 15, TOTAL = 1 << SCALE, NORM = 1 << 23, BASE = 64, EXTRA = 5,
                          NSYM = BASE + 8 * (BASE / 2);
inline unsigned token(unsigned x) {
    if (x < BASE)
        return x;
    unsigned k = std::bit_width(x) - 1 - EXTRA;
    return BASE / 2 + (k - 1) * (BASE / 2) + (x >> k);
}
inline unsigned nb_extra(unsigned t) {
    return t < BASE ? 0 : (t >> (EXTRA)) - 1;
}
inline unsigned unpack_symbol(unsigned t, unsigned extra) {
    return t < BASE ? t : (((BASE / 2) | (t & (BASE / 2 - 1))) << nb_extra(t)) | extra;
}
struct Desc {
    u16 start = 0, freq = 0;
};
using Histogram = std::array<u32, NSYM>;
using Dictionary = std::array<Desc, NSYM>;
inline Dictionary normalize(const Histogram &h) {
    Dictionary dict{};
    u32 n = std::accumulate(h.begin(), h.end(), 0u);
    if (n == 0)
        return dict;
    unsigned idx = unsigned(std::max_element(h.begin(), h.end()) - h.begin());
    int sum = 0;
    for (unsigned i = 0; i < NSYM; i++) {
        if (!h[i])
            continue;
        unsigned f = std::max(1u, u32((u64(h[i]) * TOTAL + n / 2) / n));
        dict[i].freq = u16(f);
        sum += int(f);
    }
    // Keeping all observed symbols nonzero must be possible even with flat histograms.
    if (sum < int(TOTAL))
        dict[idx].freq += u16(TOTAL - sum);
    while (sum > int(TOTAL)) {
        unsigned can = std::min(unsigned(sum - TOTAL), unsigned(dict[idx].freq) - 1);
        dict[idx].freq -= u16(can);
        sum -= int(can);
        if (sum > int(TOTAL)) {
            idx = 0;
            for (unsigned j = 1; j < NSYM; j++)
                if (dict[j].freq > dict[idx].freq)
                    idx = j;
            need(dict[idx].freq > 1, "frequency normalization failed");
        }
    }
    sum = 0;
    for (auto &d : dict) {
        d.start = u16(sum);
        sum += d.freq;
    }
    need(sum == int(TOTAL), "frequency sum");
    return dict;
}
class EntropyIn {
    std::vector<Dictionary> tables;
    std::vector<std::vector<u16>> reverse;
    const u8 *ptr = nullptr, *end = nullptr;
    u32 x = NORM;
    inline void refill() {
        while (x < NORM) {
            need(ptr < end, "ended inside a symbol");
            x = (x << 8) | *ptr++;
        }
    }

  public:
    // Both formats share the integer coder but use different table containers.
    EntropyIn(Cursor &in, int n, Bytes (*decode_table)(View, size_t) = zunpack)
        : tables(n), reverse(n) {
        auto dec = decode_table(unchunk(in), size_t(n) * NSYM * 2);
        Cursor c{dec};
        for (int i = 0; i < n; i++) {
            unsigned start = 0;
            auto &arr = reverse[i];
            for (unsigned j = 0; j < NSYM; j++) {
                unsigned f = c.take16();
                if (!f)
                    continue;
                need(start + f <= TOTAL, "invalid frequencies");
                if (arr.empty())
                    arr.resize(TOTAL);
                tables[i][j] = {u16(start), u16(f)};
                std::fill_n(arr.begin() + start, f, u16(j));
                start += f;
            }
            need(start == 0 || start == TOTAL, "incomplete frequency table");
        }
        c.done();
        x = in.take32();
        need(x >= NORM && x < (NORM << 8), "invalid normalized state");
        auto part = in.take(in.remaining());
        ptr = part.data();
        end = ptr + part.size();
    }
    inline unsigned read(unsigned ctx) {
        need(ctx < reverse.size(), "context out of range");
        auto &table = reverse[ctx];
        need(!table.empty(), "missing entropy context");
        unsigned v = x & (TOTAL - 1), t = table[v];
        Desc d = tables[ctx][t];
        x = (x >> SCALE) * d.freq + v - d.start;
        refill();
        if (t < BASE)
            return t;
        unsigned extra = nb_extra(t);
        unsigned y = unpack_symbol(t, x & ((1u << extra) - 1));
        x >>= extra;
        refill();
        return y;
    }
    void finish() { need(x == NORM && ptr == end, "wrong final entropy state"); }
};
class EntropyOut {
    std::vector<Histogram> counts;
    std::vector<u32> data;
    Bytes rev;
    u32 x = NORM;
    inline void renorm(unsigned lim) {
        while (x >= lim) {
            rev.push_back(u8(x));
            x >>= 8;
        }
    }

  public:
    explicit EntropyOut(int n, size_t reserve = PIXELS) : counts(n) { data.reserve(reserve); }
    inline void write(unsigned ctx, unsigned sym) {
        need(ctx < counts.size() && sym < 16384, "symbol out of range");
        ++counts[ctx][token(sym)];
        data.push_back((ctx << 16) | sym);
    }
    void finish(Bytes &blob, Bytes (*encode_table)(View, int) = zpack, int level = 7) {
        std::vector<Dictionary> enc;
        Bytes meta;
        meta.reserve(counts.size() * NSYM * 2);
        for (auto &h : counts) {
            auto d = normalize(h);
            for (auto t : d)
                put16(meta, t.freq);
            enc.push_back(d);
        }
        chunk(blob, encode_table(meta, level));
        rev.reserve(data.size() * 5 / 4);
        for (auto it = data.rbegin(); it != data.rend(); ++it) {
            unsigned s = (*it) & 65535, t = token(s), ctx = (*it) >> 16;
            unsigned extra = nb_extra(t);
            if (extra > 0) {
                renorm((NORM << 8) >> extra);
                x = (x << extra) | (s & ((1u << extra) - 1));
            }
            auto d = enc[ctx][t];
            renorm(((NORM >> SCALE) << 8) * d.freq);
            x = (x / d.freq) * TOTAL + (x % d.freq) + d.start;
        }
        put32(blob, x);
        blob.insert(blob.end(), rev.rbegin(), rev.rend());
    }
};
inline unsigned fold(int v, int p) {
    int r = v - p, m = std::min(p, 16383 - p);
    return unsigned(std::abs(r) > m ? m + std::abs(r) : 2 * std::abs(r) - int(r < 0));
}
inline int unfold(int v, int p) {
    int m = std::min(p, 16383 - p);
    if (v > 2 * m)
        return p <= 8191 ? v : 16383 - v;
    return p + ((v & 1) ? -((v + 1) / 2) : v / 2);
}
} // namespace ap
