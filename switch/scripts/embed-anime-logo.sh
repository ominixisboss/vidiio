#!/bin/sh
# Regenerates switch/source/nx/logo_anime.cpp from the Vidiio Anime emblem icon
# (switch/icon_anime.jpg). The Makefile "anime" target runs this before every Vidiio Anime
# build and the Makefile rule runs it when the icon or this script changes, so the emblem
# embedded in the NRO cannot drift from the icon.
#
# Usage: sh switch/scripts/embed-anime-logo.sh [icon.jpg] [out.cpp]
# Needs only od, awk, grep and wc (coreutils + awk exist in the devkitPro containers and in
# Git Bash on Windows). The output file is only replaced when its content really changes.
set -eu

here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
in=${1:-"$root/switch/icon_anime.jpg"}
out=${2:-"$root/switch/source/nx/logo_anime.cpp"}
tmp="$out.tmp"

if [ ! -f "$in" ]; then
    echo "embed-anime-logo: missing icon $in" >&2
    exit 1
fi

bytes=$(wc -c < "$in" | tr -d '[:space:]')

{
    cat <<'HEAD'
// Embedded Vidiio Anime emblem (switch/icon_anime.jpg, 256x256 JPEG) for the boot screen
// and the Home header. GENERATED FILE: do not edit the byte table by hand. The Makefile
// "anime" target regenerates it from switch/icon_anime.jpg through
// switch/scripts/embed-anime-logo.sh whenever the icon changes (manual run:
//   sh switch/scripts/embed-anime-logo.sh).
#include "logo_anime.h"

#ifdef VIDIIO_ANIME_EDITION
namespace {

const unsigned char kAnimeLogoJpeg[] = {
HEAD
    od -An -v -tx1 "$in" | awk '
        {
            for (i = 1; i <= NF; i++) {
                line = line (n % 16 == 0 ? "    " : "") "0x" $i ","
                n++
                if (n % 16 == 0) { print line; line = "" }
            }
        }
        END {
            if (line != "") print line
        }'
    cat <<'TAIL'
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
TAIL
} > "$tmp"

# Safety check: the table must hold exactly one byte per icon byte, or the emblem would be
# cut short or padded. A bad run never replaces the existing file.
got=$(grep -o '0x[0-9a-f][0-9a-f]' "$tmp" | wc -l | tr -d '[:space:]')
if [ "$got" != "$bytes" ]; then
    rm -f "$tmp"
    echo "embed-anime-logo: byte count mismatch ($got in table, $bytes in $in)" >&2
    exit 1
fi

if [ -f "$out" ] && [ "$(cat "$out")" = "$(cat "$tmp")" ]; then
    rm -f "$tmp"
    echo "embed-anime-logo: $out is up to date ($bytes bytes)"
else
    mv -f "$tmp" "$out"
    echo "embed-anime-logo: $bytes icon bytes -> $out"
fi
