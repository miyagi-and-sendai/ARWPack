#pragma once
#include "archive.hpp"

namespace ap {
// The main Sony IFD contains a screen preview. Some cameras also supply a
// full-size JPEG after the thumbnail IFD. Never scan arbitrary metadata for SOI.
inline Bytes camera_preview(View prefix) {
    need(u32le(prefix, 0) == 0x002a4949u, "expected little-endian Sony TIFF");
    u32 offset = u32le(prefix, 4);
    const auto orientation = Layout::IFD{prefix, offset}.get(274);
    need(orientation >= 1 && orientation <= 8, "bad camera orientation");
    View best;
    for (int i = 0; offset && i < 3; ++i) {
        const auto count = u16le(prefix, offset);
        need(count <= 512, "oversized preview directory");
        if (i != 1) {
            Layout::IFD dir{prefix, offset};
            const size_t pos = dir.get(513), len = dir.get(514);
            need(pos <= prefix.size() && len <= prefix.size() - pos, "invalid preview range");
            auto jpg = prefix.subspan(pos, len);
            if (len > best.size() && len >= 8 && len <= (32u << 20) &&
                jpg[0] == 255 && jpg[1] == 216 && jpg[2] == 255 && jpg[3] == 219 &&
                jpg[len - 2] == 255 && jpg[len - 1] == 217)
                best = jpg;
        }
        offset = u32le(prefix, size_t(offset) + 2 + 12 * count);
    }
    need(!best.empty(), "no supported camera JPEG");
    // Sony keeps orientation outside this JPEG. Supply only that tag in the
    // output stream, leaving the compressed image and archive untouched.
    Bytes out;
    out.reserve(best.size() + 36);
    append(out, best.first(2));
    if (orientation != 1) {
        const u8 app1[] = {255, 225, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'I', 'I',
                           42, 0, 8, 0, 0, 0, 1, 0, 18, 1, 3, 0, 1, 0, 0, 0,
                           u8(orientation), 0, 0, 0, 0, 0, 0, 0};
        append(out, app1);
    }
    append(out, best.subspan(2));
    return out;
}
} // namespace ap
