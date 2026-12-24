#!/usr/bin/env bash
# Build and install the static Switch libcurl that Vidiio links against.
#
# devkitPro's switch-curl uses the console's ssl service ("libnx" TLS backend).
# Emulators can leak one bsd socket slot per HTTPS connection in that service:
# Lichii's ISslConnection duplicates the app socket fd and never closes the
# duplicate. After about 100 HTTPS calls the 128-slot bsd table is full and
# new sockets fail, including the local stream socket that mpv connects to.
# With the mbedTLS backend, TLS runs inside the app over ordinary sockets, so
# the ssl service is not used at all.
set -euo pipefail

if [ -f /opt/devkitpro/switchvars.sh ]; then
    # shellcheck disable=SC1091
    source /opt/devkitpro/switchvars.sh
fi

: "${DEVKITPRO:=/opt/devkitpro}"
: "${DEVKITA64:=$DEVKITPRO/devkitA64}"
: "${PORTLIBS_PREFIX:=$DEVKITPRO/portlibs/switch}"
export PATH="$DEVKITPRO/tools/bin:$DEVKITA64/bin:$PORTLIBS_PREFIX/bin:$PATH"
export PKG_CONFIG_PATH="$PORTLIBS_PREFIX/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"

curl_ver=7.69.1
work="${TMPDIR:-/tmp}/switch-curl-mbedtls"
rm -rf "$work"
mkdir -p "$work"
cd "$work"

curl -sSL --retry 3 -o curl.tar.xz \
    "https://github.com/curl/curl/releases/download/curl-7_69_1/curl-${curl_ver}.tar.xz"
curl -sSL --retry 3 -o switch-curl.patch \
    "https://raw.githubusercontent.com/devkitPro/pacman-packages/master/switch/curl/switch-curl.patch"

tar xf curl.tar.xz
cd "curl-${curl_ver}"
# devkitPro's patch adds the Switch specifics (sys/select.h include, nifm proxy,
# libnx backend). USE_LIBNX is never defined by the configure run below, so the
# libnx backend is left out. The tarball's configure script already knows
# --with-mbedtls, so buildconf is not needed.
patch -Np1 -i "$work/switch-curl.patch"

export CPPFLAGS="-I$PORTLIBS_PREFIX/include ${CPPFLAGS:-}"
export LDFLAGS="-L$PORTLIBS_PREFIX/lib -specs=$DEVKITPRO/libnx/switch.specs ${LDFLAGS:-}"

./configure --prefix="$PORTLIBS_PREFIX" --host=aarch64-none-elf \
    --disable-shared --enable-static --disable-ipv6 --disable-unix-sockets \
    --disable-manual --disable-ntlm-wb --disable-threaded-resolver \
    --without-ssl --without-polar-ssl --without-cyassl --without-wolfssl \
    --without-gnutls --without-nss --without-mesalink --without-bearssl \
    --without-amissl \
    --with-mbedtls --with-default-ssl-backend=mbedtls

make -C lib -j"$(nproc 2>/dev/null || echo 4)"
make -C lib install
make -C include install
make install-binSCRIPTS install-pkgconfigDATA
