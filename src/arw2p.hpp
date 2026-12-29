#pragma once
#include "sony.hpp"

namespace ap::arw2 {
inline constexpr u8 MAGIC[] = {'A', 'R', 'W', '2', 'P', 1, 13, 10};
Bytes pack(View source);
Bytes preview_prefix(View archive);
Bytes unpack(View archive);
} // namespace ap::arw2
