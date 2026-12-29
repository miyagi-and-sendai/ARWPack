#pragma once
// Optional editable representation. TIFF/DNG fields follow Adobe DNG 1.7.1
// sections 3 and 4. No rendered pixels are used as sensor samples.
#include "archive.hpp"
#include <libraw/libraw.h>
#include <map>
#include <utility>
namespace ap::dng {
inline constexpr int DW = 2 * AW, DH = 2 * AH, Tx = 320, Ty = 128;
inline constexpr u32 TIFF_ID = 0x002a4949;
inline constexpr u8 IDENT[] = "ARWPack Sony L source v1";
inline void set32(Bytes &b, size_t p, u32 x) {
    need(p <= b.size() && b.size() - p >= 4, "invalid TIFF patch");
    for (int i = 0; i < 4; i++)
        b[p + i] = u8(x >> (i * 8));
}
struct Field {
    u16 type;
    u32 n;
    Bytes value;
};
using Directory = std::map<unsigned, Field>;
inline unsigned tsize(unsigned type) {
    static constexpr unsigned widths[] = {0, 1, 1, 2, 4, 8, 1, 1, 2, 4, 8, 4, 8, 4};
    need(type > 0 && type < 14, "unexpected tag type");
    return widths[type];
}
inline Field octets(Bytes b) { return {1, u32(b.size()), std::move(b)}; }
inline Field ascii(const std::string &text) {
    Bytes bytes(text.begin(), text.end());
    bytes.push_back(0);
    return {2, u32(bytes.size()), std::move(bytes)};
}
inline Field shorts(std::initializer_list<unsigned> a) {
    Field f{3, u32(a.size()), {}};
    for (auto x : a) {
        need(x < 65536, "short overflow");
        put16(f.value, x);
    }
    return f;
}
inline Field longs(const std::vector<unsigned> &a) {
    Field f{4, u32(a.size()), {}};
    for (auto x : a)
        put32(f.value, x);
    return f;
}
inline Field fractions(const std::vector<double> &a, bool sign = false) {
    Field f{u16(sign ? 10 : 5), u32(a.size()), {}};
    for (auto v : a) {
        need(std::isfinite(v) && std::abs(v) < 1000 && (sign || v >= 0),
             "invalid color coefficient");
        put32(f.value, u32(int32_t(std::lround(v * 1000000))));
        put32(f.value, 1000000);
    }
    return f;
}
inline size_t write_dir(Bytes &out, const Directory &d) {
    if (out.size() & 1)
        out.push_back(0);
    size_t p = out.size();
    need(d.size() < 512, "too many fields");
    put16(out, u16(d.size()));
    out.resize(p + 2 + 12 * d.size() + 4);
    size_t i = p + 2;
    for (auto &[tag, f] : d) {
        set32(out, i, tag + (u32(f.type) << 16));
        set32(out, i + 4, f.n);
        need(f.n && size_t(f.n) * tsize(f.type) == f.value.size(), "wrong TIFF value length");
        if (f.value.size() <= 4)
            std::copy(f.value.begin(), f.value.end(), out.begin() + i + 8);
        else {
            if (out.size() & 1)
                out.push_back(0);
            set32(out, i + 8, u32(out.size()));
            append(out, f.value);
        }
        i += 12;
    }
    return p;
}
inline size_t entry(View src, u32 off, unsigned tag, bool required = true) {
    auto count = u16le(src, off);
    need(count <= 512 && size_t(off) + 2 + count * 12 + 4 <= src.size(), "invalid TIFF directory");
    for (unsigned i = 0; i < count; i++) {
        size_t p = size_t(off) + 2 + i * 12;
        if (u16le(src, p) == tag)
            return p;
    }
    if (required)
        throw std::runtime_error("missing TIFF field");
    return 0;
}
inline View payload(View src, size_t p, unsigned bound = 4096) {
    unsigned type = u16le(src, p + 2);
    size_t n = size_t(u32le(src, p + 4)) * tsize(type);
    size_t at = n <= 4 ? p + 8 : u32le(src, p + 8);
    need(n > 0 && n <= bound && at <= src.size() && n <= src.size() - at,
         "out of bounds TIFF data");
    return src.subspan(at, n);
}
inline void passthrough(View src, u32 ifd, Directory &out, std::initializer_list<unsigned> tags) {
    for (unsigned tag : tags) {
        auto p = entry(src, ifd, tag, false);
        if (!p)
            continue;
        auto data = payload(src, p);
        out[tag] = {u16(u16le(src, p + 2)), u32le(src, p + 4), Bytes(data.begin(), data.end())};
    }
}
struct DC {
    std::array<u8, 16> lengths{};
    std::array<u8, 15> symbols{}, bits{};
    std::array<u16, 15> code{};
    explicit DC(const std::array<int, 15> &hist) {
        std::array<u32, 16> weight{};
        std::array<unsigned, 16> members{}, level{}, list{};
        for (unsigned j = 0; j < 16; ++j) {
            weight[j] = j < 15 ? u32(hist[j]) + 1 : 1;
            members[j] = 1u << j;
            list[j] = j;
        }
        // The dummy least-weight leaf leaves the all-ones code unused.
        for (unsigned step = 0; step < 15; step++) {
            int a = -1, b = -1;
            for (int j = 15; j >= 0; --j)
                if (weight[j]) {
                    if (a < 0 || weight[j] < weight[a]) {
                        b = a;
                        a = j;
                    } else if (b < 0 || weight[j] < weight[b])
                        b = j;
                }
            need(a >= 0 && b >= 0, "Huffman tree");
            members[a] |= members[b];
            weight[a] += weight[b];
            weight[b] = 0;
            for (int j = 0; j < 16; j++)
                if (members[a] & (1u << j))
                    level[j]++;
        }
        std::sort(list.begin(), list.end(), [&](unsigned a, unsigned b) {
            return level[a] != level[b] ? level[a] < level[b] : a < b;
        });
        need(list.back() == 15, "invalid length ordering");
        unsigned val = 0, prev = 0;
        for (int s = 0; s < 15; s++) {
            unsigned cat = list[s], len = level[cat];
            need(len > 0 && len <= 15, "invalid code length");
            val <<= len - prev;
            prev = len;
            need(val < (1u << len) - 1, "invalid all-ones code");
            symbols[s] = u8(cat);
            lengths[len - 1]++;
            bits[cat] = u8(len);
            code[cat] = u16(val++);
        }
    }
};
struct Writer {
    Bytes &b;
    u64 acc = 0;
    int n = 0;
    void put(u32 v, int len) {
        acc = (acc << len) | v;
        n += len;
        while (n >= 8) {
            n -= 8;
            u8 x = u8(acc >> n);
            b.push_back(x);
            if (x == 255)
                b.push_back(0);
        }
    }
    void finish() {
        if (n)
            put((1u << (8 - n)) - 1, 8 - n);
        b.push_back(255);
        b.push_back(217);
    }
};
inline void mj(Bytes &b, int v) {
    b.push_back(u8(v >> 8));
    b.push_back(u8(v));
}
inline void tile(Bytes &out, const Frame &f, int x0, int y0) {
    // Repack an RGGB mosaic as two interleaved samples per JPEG location.
    // Predictor 1 is used within each component. No demosaic or quantization.
    std::array<int, 15> hist{};
    std::array<int16_t, Tx * Ty> residual;
    for (int y = 0; y < Ty; ++y) {
        int py = y0 + y;
        for (int x = 0; x < Tx; ++x) {
            int px = x0 + x;
            auto sample = [&](int xx, int yy) -> int {
                if (yy >= DH || xx >= DW)
                    return 0;
                return f.at(xx >> 1, yy >> 1)[(yy & 1) * 2 + (xx & 1)];
            };
            int pred = x >= 2 ? sample(px - 2, py) : y ? sample(px, py - 1) : 8192;
            int delta = sample(px, py) - pred;
            residual[y * Tx + x] = int16_t(delta);
            ++hist[std::bit_width(unsigned(std::abs(delta)))];
        }
    }
    DC dc(hist);
    mj(out, 0xffd8);
    mj(out, 0xffc3);
    mj(out, 14);
    out.push_back(14);
    mj(out, Ty);
    mj(out, Tx / 2);
    out.push_back(2);
    for (int j = 1; j <= 2; j++) {
        out.push_back(u8(j));
        out.push_back(17);
        out.push_back(0);
    }
    mj(out, 0xffc4);
    mj(out, 34);
    out.push_back(0);
    append(out, dc.lengths);
    append(out, dc.symbols);
    mj(out, 0xffda);
    mj(out, 10);
    out.push_back(2);
    for (int j = 1; j <= 2; j++) {
        out.push_back(u8(j));
        out.push_back(0);
    }
    out.push_back(1);
    out.push_back(0);
    out.push_back(0);
    Writer bits{out};
    for (int delta : residual) {
        unsigned n = std::bit_width(unsigned(std::abs(delta)));
        unsigned tail = delta < 0 ? unsigned(delta + int((1u << n) - 1)) : unsigned(delta);
        bits.put((u32(dc.code[n]) << n) | tail, dc.bits[n] + n);
    }
    bits.finish();
}
inline Bytes private_data(View src, const Layout &l, const Huff &h, int effort) {
    Profile profile;
    Bytes record;
    append(record, IDENT);
    put32(record, u32(src.size()));
    append(record, digest(src));
    append(record, h.header);
    append(record, pack_aux(src, l, profile, effort));
    append(record, digest(record));
    return record;
}
inline void metadata(View src, Directory &d, Directory &ex) {
    LibRaw lib;
    need(lib.open_buffer(const_cast<u8 *>(src.data()), src.size()) == LIBRAW_SUCCESS,
         "LibRaw cannot identify original");
    auto &info = lib.imgdata.idata;
    auto &color = lib.imgdata.color;
    auto &size = lib.imgdata.sizes;
    need(std::string(info.model) == "ILCE-7CM2" && size.raw_width == 2 * W &&
             size.raw_height == 2 * H && size.width == 7028 && size.height == 4688 &&
             !size.top_margin && !size.left_margin && lib.COLOR(0, 0) == 0 &&
             lib.COLOR(0, 1) == 1 && lib.COLOR(1, 0) == 3 && lib.COLOR(1, 1) == 2,
         "DNG conversion limited to the validated Sony camera and CFA");
    unsigned first = u32le(src, 4);
    Layout::IFD main{src, first};
    unsigned sub = main.get(330);
    Layout::IFD raw{src, sub};
    unsigned exif = main.get(34665);
    passthrough(src, first, d, {272, 274, 306});
    // Mixed case keeps Exiv2 from treating our DNGPrivateData as native camera MakerNotes.
    d[271] = ascii("Sony");
    passthrough(src, exif, ex, {33434, 33437, 34850, 34855, 34864, 34865, 34866, 34867, 36864,
                                36867, 36868, 36880, 36881, 36882, 37377, 37378, 37379, 37380,
                                37381, 37383, 37384, 37385, 37386, 37520, 37521, 37522, 41986,
                                41987, 41988, 41989, 41990, 42034, 42035, 42036});
    d[254] = longs({0});
    d[256] = longs({DW});
    d[257] = longs({DH});
    d[258] = shorts({14});
    d[259] = shorts({7});
    d[262] = shorts({32803});
    d[277] = shorts({1});
    d[284] = shorts({1});
    d[305] = ascii("ARWPack 1.1.0");
    d[322] = longs({Tx});
    d[323] = longs({Ty});
    d[33421] = shorts({2, 2});
    d[33422] = octets({0, 1, 1, 2});
    d[50706] = octets({1, 4, 0, 0});
    d[50707] = octets({1, 1, 0, 0});
    d[50708] = ascii("Sony ILCE-7CM2");
    d[50710] = octets({0, 1, 2});
    d[50711] = shorts({1});
    d[50713] = shorts({1, 1});
    need(color.black == 512 && color.cblack[4] == 0 && color.cblack[5] == 0 &&
             raw.get(50717) == 16383,
         "unverified black or white point");
    for (int j = 0; j < 4; j++)
        need(color.cblack[j] == 0, "unverified channel black");
    d[50714] = shorts({color.black});
    d[50717] = longs({raw.get(50717)});
    d[50718] = fractions({1, 1});
    unsigned left = raw.get(50719, 0, 2), top = raw.get(50719, 1, 2), w = raw.get(50720, 0, 2),
             h = raw.get(50720, 1, 2);
    need(left <= size.width && top <= size.height && w && h && w <= size.width - left &&
             h <= size.height - top,
         "unverified crop");
    d[50719] = longs({left, top});
    d[50720] = longs({w, h});
    std::vector<double> matrix, wb;
    for (int j = 0; j < 3; j++) {
        for (int k = 0; k < 3; k++)
            matrix.push_back(color.cam_xyz[j][k]);
        need(color.cam_mul[j] > 0, "no camera white balance");
        wb.push_back(double(color.cam_mul[1]) / color.cam_mul[j]);
    }
    need(std::abs(matrix.front()) > .001, "no camera color matrix");
    d[50721] = fractions(matrix, true);
    d[50728] = fractions(wb);
    d[50778] = shorts({21});
    d[50829] = longs({0, 0, size.height, size.width});
}
inline Bytes encode(View src, int effort = 7) {
    Layout lay(src, src.size());
    Huff codes(src.subspan(lay.start));
    Frame f;
    from_jpeg(src, lay, codes, f);
    check_pad(f);
    Directory d, ex;
    metadata(src, d, ex);
    d[50740] = octets(private_data(src, lay, codes, effort));
    d[34665] = longs({0});
    std::vector<unsigned> pos, sz;
    Bytes data;
    for (int y = 0; y < DH; y += Ty)
        for (int x = 0; x < DW; x += Tx) {
            if (data.size() & 1)
                data.push_back(0);
            pos.push_back(u32(data.size()));
            tile(data, f, x, y);
            sz.push_back(u32(data.size() - pos.back()));
        }
    d[324] = longs(pos);
    d[325] = longs(sz);
    Bytes result;
    put32(result, TIFF_ID);
    put32(result, 8);
    write_dir(result, d);
    size_t exif = write_dir(result, ex);
    set32(result, entry(result, 8, 34665) + 8, u32(exif));
    if (result.size() & 1)
        result.push_back(0);
    size_t at = u32le(result, entry(result, 8, 324) + 8);
    for (size_t i = 0; i < pos.size(); i++)
        set32(result, at + 4 * i, pos[i] + u32(result.size()));
    append(result, data);
    need(result.size() <= MAX_SIZE, "DNG too big");
    return result;
}
inline Bytes restore(View dng) {
    need(dng.size() <= MAX_SIZE && u32le(dng, 0) == TIFF_ID, "unsupported DNG container");
    auto off = u32le(dng, 4);
    auto tag = entry(dng, off, 50740);
    need(u16le(dng, tag + 2) == 1, "missing ARWPack recovery data");
    View rec = payload(dng, tag, 48u << 20);
    need(rec.size() > sizeof(IDENT) + 145 && same(rec.first(sizeof(IDENT)), IDENT),
         "not an ARWPack DNG");
    View body = rec.first(rec.size() - 32);
    need(same(digest(body), rec.last(32)), "DNG recovery metadata damaged");
    Cursor cur{body};
    cur.take(sizeof IDENT);
    size_t n = cur.take32();
    need(n >= 5u * 1024 * 1024 && n <= MAX_SIZE, "DNG original size");
    View expected = cur.take(32);
    Huff h(cur.take(Huff::SIZE));
    Aux aux = unpack_aux(cur, n);
    cur.done();
    Layout layout(aux.prefix, n);
    need(layout.start == aux.prefix.size() && layout.end + aux.tail.size() == n,
         "DNG reconstruction extents");
    LibRaw lib;
    need(lib.open_buffer(const_cast<u8 *>(dng.data()), dng.size()) == LIBRAW_SUCCESS,
         "DNG identification failed");
    auto &sz = lib.imgdata.sizes;
    need(sz.raw_width == DW && sz.raw_height == DH && lib.imgdata.idata.dng_version &&
             lib.imgdata.idata.raw_count == 1,
         "DNG shape changed");
    need(lib.unpack() == LIBRAW_SUCCESS, "DNG sensor decode failed");
    auto data = lib.imgdata.rawdata.raw_image;
    need(data && sz.raw_pitch == 2 * DW && sz.raw_width == DW && sz.raw_height == DH,
         "wrong DNG sensor geometry");
    Frame f;
    for (int y = 0; y < DH; y++)
        for (int x = 0; x < DW; x++) {
            u16 px = data[y * DW + x];
            need(px < 16384, "DNG values changed");
            f.at(x >> 1, y >> 1)[(y & 1) * 2 + (x & 1)] = px;
        }
    Bytes out = std::move(aux.prefix);
    out.reserve(n);
    to_jpeg(out, layout, h, f);
    append(out, aux.tail);
    need(out.size() == n && same(digest(out), expected), "DNG data are no longer reversible");
    return out;
}
} // namespace ap::dng
