#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

WASI_SDK_VERSION=34
MBEDTLS_VERSION=3.6.5
MBEDTLS_SHA256=4a11f1777bb95bf4ad96721cac945a26e04bf19f57d905f241fe77ebeddf46d8
DEPS=${VDS_SITE_DEPS:-${TMPDIR:-/tmp}/vds-site-deps}

mkdir -p "$DEPS"

install_debian_packages_the_c_build_links() {
  local sudo=
  [ "$(id -u)" = 0 ] || sudo=sudo
  $sudo apt-get update -q >/dev/null
  $sudo apt-get install -yq --no-install-recommends \
    build-essential pkg-config cmake liblcms2-dev libjpeg-dev openssl >/dev/null
}

install_wasi_sdk() {
  [ -x "$DEPS/wasi-sdk/bin/clang" ] && return 0
  mkdir -p "$DEPS/wasi-sdk"
  curl -sSfL "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-$WASI_SDK_VERSION/wasi-sdk-$WASI_SDK_VERSION.0-x86_64-linux.tar.gz" |
    tar -xz -C "$DEPS/wasi-sdk" --strip-components=1
}

install_mbedtls_3_because_distributions_ship_2() {
  [ -f "$DEPS/mbedtls/lib/pkgconfig/mbedtls.pc" ] && return 0
  local source="$DEPS/mbedtls-src"
  rm -rf "$source" && mkdir -p "$source"
  curl -sSfL -o "$source.tar.bz2" \
    "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2"
  echo "$MBEDTLS_SHA256  $source.tar.bz2" | sha256sum -c - >/dev/null
  tar -xjf "$source.tar.bz2" -C "$source" --strip-components=1
  cmake -S "$source" -B "$source/build" -DCMAKE_INSTALL_PREFIX="$DEPS/mbedtls" \
    -DENABLE_TESTING=OFF -DENABLE_PROGRAMS=OFF -DCMAKE_POSITION_INDEPENDENT_CODE=ON >/dev/null
  cmake --build "$source/build" -j "$(nproc)" >/dev/null
  cmake --install "$source/build" >/dev/null
  rm -rf "$source" "$source.tar.bz2"
}

if [ "${1:-}" = "--with-apt" ]; then install_debian_packages_the_c_build_links; fi
install_wasi_sdk
install_mbedtls_3_because_distributions_ship_2

mbedtls_lib_dir=$(dirname "$(find "$DEPS/mbedtls" -name mbedtls.pc | head -1)")
echo "export WASI_SDK=$DEPS/wasi-sdk"
echo "export PKG_CONFIG_PATH=$mbedtls_lib_dir${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
echo "export LD_LIBRARY_PATH=$(dirname "$mbedtls_lib_dir")${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
