#pragma once
#include "sony.hpp"

namespace ap::arw2 {
Bytes pack(View source);
Bytes unpack(View archive);
} // namespace ap::arw2
