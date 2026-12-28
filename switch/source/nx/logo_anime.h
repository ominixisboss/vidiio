// Embedded One Piece emblem for the Vidiio Anime NRO (the NRO icon, switch/icon_anime.jpg):
// shown on the boot screen and in the Home header instead of plain text.
#pragma once

#include <cstddef>

namespace vidiio {

// Rounded corner radius of the icon artwork as a fraction of its side (measured on
// icon_anime.jpg: the rounded art corners end about 18 % of the side from each corner).
// icon_anime.jpg has black corners (same style as icon.jpg); the app masks the emblem with
// this radius so its corners stay rounded on the boot screen and in the header.
constexpr float kAnimeLogoCorner = 0.18f;

// JPEG bytes of switch/icon_anime.jpg (256x256), or nullptr (and size 0) in an NRO build
// without the anime edition. The bytes stay valid for the life of the app.
const unsigned char* animeLogoJpeg(size_t& size);

}  // namespace vidiio
