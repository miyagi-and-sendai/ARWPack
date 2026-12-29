// ARW2P v1 preserves the exact block bits written by the camera.
#include "arw2p.hpp"
#include "archive.hpp"
#include <zlib.h>

namespace ap::arw2 {
namespace {
// Each bounded zlib member begins with its uncompressed byte count.
inline Bytes deflate_block(View in, int level = 6) {
    need(in.size() <= MAX_SIZE, "large input");
    uLongf n = compressBound(in.size());
    Bytes out;
    put32(out, in.size());
    out.resize(4 + n);
    need(compress2(out.data() + 4, &n, in.data(), in.size(), level) == Z_OK, "deflate failed");
    out.resize(4 + n);
    return out;
}
inline Bytes inflate_block(View in, size_t limit) {
    Cursor c{in};
    uLongf n = c.take32();
    need(n <= limit, "unbounded block");
    auto data = c.take(c.remaining());
    Bytes out(std::max<uLongf>(1, n));
    uLongf dest = out.size();
    uLong src = data.size();
    need(uncompress2(out.data(), &dest, data.data(), &src) == Z_OK && dest == n &&
             src == data.size(),
         "invalid deflate");
    out.resize(n);
    return out;
}
constexpr int NCTX = 416;
struct Layout2 {
    unsigned w, h, off, len;
    Layout2(View b, unsigned n) {
        need(n <= MAX_SIZE && b.size() <= n && u32le(b, 0) == 0x2a4949, "not LE TIFF");
        Layout::IFD main{b, u32le(b, 4)}, sub{b, main.get(330)};
        w = sub.get(256);
        h = sub.get(257);
        auto bits = sub.get(258);
        const bool dual_depth = (w == 7040 && h == 4688) || (w == 6048 && h == 4024);
        need((dual_depth && (bits == 14 || bits == 12)) ||
                 (w == 5504 && h == 3672 && bits == 12),
             "unsupported geometry");
        off = sub.get(273);
        len = sub.get(279);
        need(sub.get(259) == 32767 && sub.get(262) == 32803 && len == w * h && off >= 1024 &&
                 off <= b.size() && off <= n && len <= n - off && n - off - len <= 1048576,
             "unsupported strip");
    }
};
inline int readbits(const u8 *p, int bit, int count) {
    int i = bit >> 3, v = p[i];
    if (i < 15)
        v |= p[i + 1] << 8;
    if (i < 14)
        v |= p[i + 2] << 16;
    return (v >> (bit & 7)) & ((1 << count) - 1);
}
inline void setbits(u8 *p, int bit, int n, int v) {
    need(v >= 0 && v < (1 << n), "field overflow");
    v <<= (bit & 7);
    int i = bit >> 3;
    p[i] |= u8(v);
    if (i < 15)
        p[i + 1] |= u8(v >> 8);
    if (i < 14)
        p[i + 2] |= u8(v >> 16);
}
inline int delta(int v) {
    return std::abs(v) * 2 - int(v < 0);
}
inline int un(int v) {
    return (v & 1) ? -((v + 1) >> 1) : (v >> 1);
}
inline int bucket(int n) {
    return std::min(14, int(std::bit_width(unsigned(n))));
}
inline int pred(int a, int b, int c, int d) {
    int med = std::clamp(a + b - c, std::min(a, b), std::max(a, b));
    int gx = std::abs(b - c) + std::abs(b - d), gy = 2 * std::abs(a - c);
    int avg = (a + b + 1) / 2;
    if (gx > 3 * gy + 6)
        avg = b;
    if (gy > 3 * gx + 6)
        avg = a;
    return (med * 2 + avg * 2 + 2) / 4;
}
inline int whichshift(int v) {
    return std::min(4, std::max(0, int(std::bit_width(unsigned(v))) - 7));
}
struct Line {
    std::vector<int> x, err, shift;
    // One parity has half the samples, one right neighbour and one shift per block.
    explicit Line(unsigned width) : x(width / 2 + 1, 512), err(width / 2, 18), shift(width / 32) {}
};
struct Writer {
    EntropyOut entropy;
    // Each 16-byte block emits at most 20 symbols, including the extrema positions.
    explicit Writer(const Layout2 &layout) : entropy(NCTX, layout.len / 16 * 20) {}
    inline int sym(int ctx, int v, int limit) {
        need(0 <= ctx && ctx < NCTX && v >= 0 && v <= limit && limit < 16384, "write bounds");
        entropy.write(ctx, v);
        return v;
    }
};
struct Reader {
    EntropyIn entropy;
    Reader(Cursor &c) : entropy(c, NCTX, inflate_block) {}
    inline int sym(int ctx, int, int limit) {
        need(0 <= ctx && ctx < NCTX, "read bounds");
        int v = entropy.read(ctx);
        need(v <= limit, "invalid code");
        return v;
    }
};
template <bool write, typename Codec>
void transform(Codec &io, const Layout2 &layout, const u8 *input, u8 *output) {
    std::vector<Line> lines(4, Line(layout.w));
    for (int y = 0; y < int(layout.h); y++) {
        int left[2] = {512, 512}, diag[2] = {512, 512}, le[2] = {18, 18}, prevshift[2] = {0, 0};
        // Even/odd lines and the two block parities keep four independent predictors.
        for (int block = 0; block < int(layout.w) / 16; block++) {
            int j = block & 1, channel = 2 * (y & 1) + j, start = (block >> 1) * 16;
            int offset = layout.off + y * int(layout.w) + block * 16;
            Line &line = lines[channel];
            int hi = 0, lo = 0, ih = 0, il = 0, sh = 0;
            if constexpr (write) {
                const u8 *q = input + offset;
                hi = readbits(q, 0, 11);
                lo = readbits(q, 11, 11);
                ih = readbits(q, 22, 4);
                il = readbits(q, 26, 4);
                sh = (hi < lo || ih == il) ? 5 : whichshift(hi - lo);
            }
            int prev = prevshift[j];
            int &above = line.shift[block >> 1];
            sh = io.sym(prev * 5 + above, sh, 5);
            // Preserve noncanonical extrema verbatim. No pixel reconstruction here.
            if (sh == 5) {
                for (int r = 0; r < 16; r++) {
                    int v = 0;
                    if constexpr (write)
                        v = input[offset + r];
                    int z = io.sym(25, v, 255);
                    if constexpr (!write)
                        output[offset + r] = u8(z);
                }
                diag[j] = line.x[start + 15];
                left[j] = diag[j];
                le[j] = line.err[start + 15];
                continue;
            }
            prevshift[j] = above = sh;
            int unit = 1 << sh, mask = unit - 1, rem = 0;
            if (sh)
                rem = io.sym(26 + sh, (lo & mask) | ((hi & mask) << sh), unit * unit - 1);
            const int base = rem & mask;
            int V[16] = {};
            int bit = 30;
            int imax = 0, imin = 0;
            for (int i = 0; i < 16; i++) {
                int x = start + i;
                int a = left[j], b = line.x[x], c = diag[j], d = line.x[x + 1];
                int p = pred(a, b, c, d);
                int pr = (p + unit / 2 - base) >> sh;
                pr = std::max(0, pr);
                int band = bucket(
                    (le[j] + line.err[x] + std::abs(a - b) + std::abs(c - b) + std::abs(d - b)) >>
                    sh);
                int index = std::min(3, b >> 9);
                int ctx = 48 + 60 * sh + 4 * band + index;
                int v = 0;
                if constexpr (write) {
                    if (i == ih)
                        v = hi >> sh;
                    else if (i == il)
                        v = lo >> sh;
                    else {
                        v = (lo >> sh) + readbits(input + offset, bit, 7);
                        bit += 7;
                    }
                }
                int q = pr + un(io.sym(ctx, delta(v - pr), 8191));
                need(q >= 0 && q <= int(2047 >> sh) + 127, "invalid level");
                V[i] = q;
                if (q > V[imax])
                    imax = i;
                if (q < V[imin])
                    imin = i;
                int val = (q << sh) + base;
                diag[j] = b;
                line.x[x] = left[j] = val;
                line.err[x] = le[j] = std::abs(val - p);
            }
            int highcount = 0, lowcount = 0;
            for (int v : V) {
                highcount += v == V[imax];
                lowcount += v == V[imin];
            }
            int ch = io.sym(350 + std::min(highcount, 12), ih == imax ? 0 : ih + 1, 16);
            int cl = io.sym(365 + std::min(lowcount, 12), il == imin ? 0 : il + 1, 16);
            if constexpr (!write) {
                ih = ch ? ch - 1 : imax;
                il = cl ? cl - 1 : imin;
                hi = (V[ih] << sh) + (rem >> sh);
                lo = (V[il] << sh) + base;
                need(ih != il && hi >= lo && hi <= 2047 && whichshift(hi - lo) == sh,
                     "bad extrema");
                u8 *q = output + offset;
                std::fill_n(q, 16, u8(0));
                setbits(q, 0, 11, hi);
                setbits(q, 11, 11, lo);
                setbits(q, 22, 4, ih);
                setbits(q, 26, 4, il);
                for (int i = 0; i < 16; i++)
                    if (i != il && i != ih) {
                        setbits(q, bit, 7, V[i] - V[il]);
                        bit += 7;
                    }
            }
            need(bit == 128, "wrong extrema");
        }
    }
}
} // namespace

Bytes pack(View b) {
    need(b.size() <= MAX_SIZE, "input size");
    const auto hash = digest(b);
    Layout2 lay(b, b.size());
    need(lay.off <= (20u << 20), "unsupported strip offset");
    Bytes out;
    append(out, MAGIC);
    put32(out, b.size());
    append(out, hash);
    chunk(out, deflate_block(b.first(lay.off), 6));
    chunk(out, deflate_block(b.subspan(lay.off + lay.len), 6));
    Writer w(lay);
    transform<true>(w, lay, b.data(), nullptr);
    w.entropy.finish(out, deflate_block, 6);
    return out;
}
namespace {
struct StripHeader {
    u32 orig;
    View expected;
    Bytes prefix, tail;
    Layout2 layout;
};
StripHeader read_strip_header(Cursor &cur) {
    need(same(cur.take(sizeof MAGIC), MAGIC), "wrong file type");
    auto n = cur.take32();
    need(n <= MAX_SIZE && n > 20000000, "bad length");
    const auto expected = cur.take(32);
    auto prefix = inflate_block(unchunk(cur), std::min(n, 20u << 20));
    auto tail = inflate_block(unchunk(cur), 1u << 20);
    Layout2 lay(prefix, n);
    need(prefix.size() == lay.off && lay.off + lay.len + tail.size() == n, "invalid lengths");
    need(cur.remaining() >= 12, "truncated ARW2P stream");
    return {n, expected, std::move(prefix), std::move(tail), lay};
}
} // namespace
Bytes preview_prefix(View b) {
    Cursor cur{b};
    return read_strip_header(cur).prefix;
}
Bytes unpack(View b) {
    Cursor cur{b};
    auto [n, expected, prefix, tail, lay] = read_strip_header(cur);
    Bytes out = std::move(prefix);
    out.resize(n);
    std::copy(tail.begin(), tail.end(), out.begin() + lay.off + lay.len);
    Reader r(cur);
    transform<false>(r, lay, nullptr, out.data());
    r.entropy.finish();
    cur.done();
    need(same(expected, digest(out)), "ARW2P source hash mismatch");
    return out;
}
} // namespace ap::arw2
