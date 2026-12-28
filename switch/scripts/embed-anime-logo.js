// Regenerates switch/source/nx/logo_anime.cpp from switch/icon_anime.jpg (the Vidiio Anime
// emblem shown on the boot screen and the Home header). Run from the repo root:
//   node switch/scripts/embed-anime-logo.js
'use strict';
const fs = require('fs');
const path = require('path');

const root = path.join(__dirname, '..', '..');
const jpgPath = path.join(root, 'switch', 'icon_anime.jpg');
const outPath = path.join(root, 'switch', 'source', 'nx', 'logo_anime.cpp');
const jpg = fs.readFileSync(jpgPath);

// 16 bytes per line keeps the generated file compact and compiles fast.
const rows = [];
for (let i = 0; i < jpg.length; i += 16) {
    const line = Array.from(jpg.subarray(i, i + 16))
        .map((v) => '0x' + v.toString(16).padStart(2, '0'))
        .join(',');
    rows.push('    ' + line + ',');
}

const out = `// Embedded Vidiio Anime emblem (switch/icon_anime.jpg, 256x256 JPEG) for the boot screen
// and the Home header. GENERATED FILE: do not edit the byte table by hand. Run
//   node switch/scripts/embed-anime-logo.js
// after changing switch/icon_anime.jpg.
#include "logo_anime.h"

#ifdef VIDIIO_ANIME_EDITION
namespace {

const unsigned char kAnimeLogoJpeg[] = {
${rows.join('\n')}
};

}  // namespace

namespace vidiio {

const unsigned char* animeLogoJpeg(size_t& size) {
    size = sizeof(kAnimeLogoJpeg);
    return kAnimeLogoJpeg;
}

}  // namespace vidiio

#else

namespace vidiio {

// The main Vidiio NRO has no anime emblem: the boot screen and Home header keep their text.
const unsigned char* animeLogoJpeg(size_t& size) {
    size = 0;
    return nullptr;
}

}  // namespace vidiio

#endif
`;
fs.writeFileSync(outPath, out, 'utf8');
console.log('logo_anime.cpp: ' + jpg.length + ' icon bytes embedded');
