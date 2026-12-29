#pragma once
#include "predict.hpp"
#include <jxl/decode.h>
#include <jxl/encode.h>
#include <openssl/evp.h>
#include <memory>

namespace ap {
using Hash = std::array<u8, 32>;
inline Hash digest(View x) {
    Hash out{};
    unsigned n = 0;
    need(EVP_Digest(x.data(), x.size(), out.data(), &n, EVP_sha256(), nullptr) == 1 && n == 32,
         "local SHA-256 unavailable");
    return out;
}
inline bool same(View a, View b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin());
}
inline Bytes jpg_pack(View b, int effort) {
    using E = std::unique_ptr<JxlEncoder, decltype(&JxlEncoderDestroy)>;
    E e(JxlEncoderCreate(nullptr), JxlEncoderDestroy);
    need(e != nullptr, "JXL encoder unavailable");
    auto check = [](JxlEncoderStatus result) {
        need(result == JXL_ENC_SUCCESS, "embedded JPEG not reversible via libjxl");
    };
    check(JxlEncoderUseContainer(e.get(), JXL_TRUE));
    check(JxlEncoderStoreJPEGMetadata(e.get(), JXL_TRUE));
    auto f = JxlEncoderFrameSettingsCreate(e.get(), nullptr);
    need(f != nullptr, "JXL settings unavailable");
    check(JxlEncoderFrameSettingsSetOption(f, JXL_ENC_FRAME_SETTING_EFFORT, effort));
    check(JxlEncoderAddJPEGFrame(f, b.data(), b.size()));
    JxlEncoderCloseInput(e.get());
    Bytes out(b.size());
    u8 *p = out.data();
    size_t n = out.size();
    auto status = JxlEncoderProcessOutput(e.get(), &p, &n);
    if (status == JXL_ENC_NEED_MORE_OUTPUT)
        return {};
    check(status);
    out.resize(out.size() - n);
    return out;
}
inline Bytes jpg_unpack(View src, size_t expected) {
    need(expected > 0 && expected <= (40u << 20), "invalid JPEG size");
    using D = std::unique_ptr<JxlDecoder, decltype(&JxlDecoderDestroy)>;
    D d(JxlDecoderCreate(nullptr), JxlDecoderDestroy);
    need(d != nullptr, "JXL decoder unavailable");
    need(JxlDecoderSubscribeEvents(d.get(), JXL_DEC_BASIC_INFO | JXL_DEC_JPEG_RECONSTRUCTION |
                                                JXL_DEC_FULL_IMAGE) == JXL_DEC_SUCCESS &&
             JxlDecoderSetInput(d.get(), src.data(), src.size()) == JXL_DEC_SUCCESS,
         "JXL input failure");
    JxlDecoderCloseInput(d.get());
    Bytes jpg(expected + 1);
    bool info = false, recon = false, done = false;
    for (int i = 0; i < 8; i++) {
        auto ev = JxlDecoderProcessInput(d.get());
        if (ev == JXL_DEC_BASIC_INFO) {
            JxlBasicInfo b{};
            need(!info && JxlDecoderGetBasicInfo(d.get(), &b) == JXL_DEC_SUCCESS &&
                     b.xsize <= 10000 && b.ysize <= 10000 && u64(b.xsize) * b.ysize <= 40000000 &&
                     !b.have_animation && !b.num_extra_channels,
                 "unexpected preview dimensions");
            info = true;
        } else if (ev == JXL_DEC_JPEG_RECONSTRUCTION) {
            need(info && !recon &&
                     JxlDecoderSetJPEGBuffer(d.get(), jpg.data(), jpg.size()) == JXL_DEC_SUCCESS,
                 "JPEG reconstruction unavailable");
            recon = true;
        } else if (ev == JXL_DEC_FULL_IMAGE) {
            need(recon && !done, "unexpected JPEG frames");
            done = true;
        } else if (ev == JXL_DEC_SUCCESS) {
            need(info && recon && done && JxlDecoderReleaseJPEGBuffer(d.get()) == 1,
                 "wrong reconstructed JPEG length");
            jpg.resize(expected);
            return jpg;
        } else
            throw std::runtime_error("JPEG reconstruction failed");
    }
    throw std::runtime_error("unexpected JPEG decoder state");
}
struct Profile {
    size_t stream = 0, pixels = 0, previews = 0, jpeg_raw = 0, jpeg_packed = 0, orig = 0,
           archive = 0;
};
struct Aux {
    Bytes prefix, tail;
};
inline Bytes pack_aux(View src, const Layout &l, Profile &stats, int effort) {
    View pre = src.first(l.start);
    Bytes rest, parts;
    size_t at = 0;
    // Only try ordinary fixed-camera embedded JPEGs. Unknown metadata, maker
    // notes, small thumbnails, and nonreversible segments stay verbatim.
    for (size_t p = 16384; p + 3 < pre.size() && stats.previews < 4; p++) {
        if (pre[p] != 255 || pre[p + 1] != 216 || pre[p + 2] != 255 || pre[p + 3] != 219)
            continue;
        size_t end = p + 4;
        while (end + 1 < pre.size() && !(pre[end] == 255 && pre[end + 1] == 217))
            ++end;
        if (end + 1 >= pre.size())
            continue;
        end += 2;
        if (end - p < 24576)
            continue;
        View jpg = pre.subspan(p, end - p);
        Bytes rec;
        try {
            rec = jpg_pack(jpg, effort);
            if (rec.empty() || rec.size() >= jpg.size() || !same(jpg_unpack(rec, jpg.size()), jpg))
                continue;
        } catch (const std::runtime_error &) {
            continue;
        }
        append(rest, pre.subspan(at, p - at));
        at = end;
        put32(parts, u32(p));
        put32(parts, u32(jpg.size()));
        chunk(parts, rec);
        stats.previews++;
        stats.jpeg_raw += jpg.size();
        stats.jpeg_packed += rec.size();
        p = end - 1;
    }
    append(rest, pre.subspan(at));
    append(rest, src.subspan(l.end));
    Bytes out;
    put32(out, l.start);
    put32(out, u32(src.size() - l.end));
    put32(out, u32(stats.previews));
    chunk(out, zpack(rest, 10));
    append(out, parts);
    return out;
}
inline Aux unpack_aux(Cursor &r, size_t orig) {
    size_t pre = r.take32(), post = r.take32(), count = r.take32();
    need(pre >= 16384 && pre < (40u << 20) && post <= (1u << 20) && pre + post < orig &&
             count <= 4,
         "invalid prefix or trailer");
    Bytes rest = zunpack(unchunk(r), pre + post);
    Cursor q{rest};
    Aux data;
    data.prefix.reserve(pre);
    for (size_t i = 0; i < count; i++) {
        size_t p = r.take32(), n = r.take32();
        need(n > 0 && p >= data.prefix.size() && p <= pre && n <= pre - p, "bad preview extent");
        append(data.prefix, q.take(p - data.prefix.size()));
        append(data.prefix, jpg_unpack(unchunk(r), n));
    }
    append(data.prefix, q.take(pre - data.prefix.size()));
    append(data.tail, q.take(post));
    q.done();
    return data;
}
constexpr u8 MAGIC[] = {'A', 'R', 'W', 'P', 'A', 'C', 'K', 0x1a};
constexpr u32 VERSION = 1;
inline Bytes encode_archive(View src, Profile &profile, int effort = 7) {
    profile = {};
    Layout l(src, src.size());
    Huff h(src.subspan(l.start));
    Frame frame;
    from_jpeg(src, l, h, frame);
    profile.orig = src.size();
    profile.stream = l.end - l.start;
    Bytes result;
    append(result, MAGIC);
    put32(result, VERSION);
    put32(result, u32(src.size()));
    append(result, digest(src));
    append(result, h.header);
    append(result, pack_aux(src, l, profile, effort));
    auto compressed = encode_pixels(frame);
    profile.pixels = compressed.size();
    append(result, compressed);
    auto check = digest(result);
    append(result, check);
    profile.archive = result.size();
    need(result.size() <= MAX_SIZE, "archive too large");
    return result;
}
struct TileHeader {
    size_t orig;
    View expected;
    Huff huffman;
    Aux aux;
    Layout layout;
    View pixels;
};
inline TileHeader read_tile_header(View packed) {
    need(packed.size() <= MAX_SIZE && packed.size() >= 176, "unsupported archive length");
    auto body = packed.first(packed.size() - 32);
    need(same(digest(body), packed.last(32)), "archive SHA-256 mismatch");
    Cursor in{body};
    need(same(in.take(sizeof MAGIC), MAGIC) && in.take32() == VERSION,
         "not an ARWPACK v1 archive");
    size_t orig = in.take32();
    need(orig >= 5u * 1024 * 1024 && orig <= MAX_SIZE, "invalid original length");
    View expected = in.take(32);
    Huff h(in.take(Huff::SIZE));
    Aux aux = unpack_aux(in, orig);
    Layout l(aux.prefix, orig);
    need(aux.prefix.size() == l.start && orig - aux.tail.size() == l.end,
         "inconsistent image layout");
    return {orig, expected, h, std::move(aux), l, in.take(in.remaining())};
}
inline Bytes decode_archive(View packed) {
    auto [orig, expected, h, aux, l, pixels] = read_tile_header(packed);
    Frame frame;
    decode_pixels(pixels, frame);
    Bytes out = std::move(aux.prefix);
    out.reserve(orig);
    to_jpeg(out, l, h, frame);
    append(out, aux.tail);
    need(out.size() == orig && same(digest(out), expected), "reconstructed ARW SHA-256 mismatch");
    return out;
}
} // namespace ap
