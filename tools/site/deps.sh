#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
set -eu

WASI_SDK_VERSION=34
MBEDTLS_VERSION=3.6.5
MBEDTLS_SHA256=4a11f1777bb95bf4ad96721cac945a26e04bf19f57d905f241fe77ebeddf46d8
BINARYEN_VERSION=132.0.0
BINARYEN_SHA256=6543555fb29bb92548f325c7dc18e9ab7dbb1215edda25993d1e3f71d85b8618
DEPS=${VDS_SITE_DEPS:-${TMPDIR:-/tmp}/vds-site-deps}

mkdir -p "$DEPS"

install_debian_packages_the_c_build_links() {
  local sudo=
  [ "$(id -u)" = 0 ] || sudo=sudo
  $sudo apt-get update -q >/dev/null
  $sudo apt-get install -yq --no-install-recommends \
    build-essential pkg-config liblcms2-dev libjpeg-dev openssl >/dev/null
}

install_wasi_sdk() {
  [ -x "$DEPS/wasi-sdk/bin/clang" ] && return 0
  mkdir -p "$DEPS/wasi-sdk"
  curl -sSfL "https://github.com/WebAssembly/wasi-sdk/releases/download/wasi-sdk-$WASI_SDK_VERSION/wasi-sdk-$WASI_SDK_VERSION.0-x86_64-linux.tar.gz" |
    tar -xz -C "$DEPS/wasi-sdk" --strip-components=1
}

install_the_mbedtls_3_6_source_sancho_builds_for_host_and_wasm() {
  local source="$DEPS/mbedtls-$MBEDTLS_VERSION"
  [ -f "$source/include/mbedtls/build_info.h" ] && return 0
  rm -rf "$source" && mkdir -p "$source"
  curl -sSfL -o "$source.tar.bz2" \
    "https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$MBEDTLS_VERSION/mbedtls-$MBEDTLS_VERSION.tar.bz2"
  echo "$MBEDTLS_SHA256  $source.tar.bz2" | sha256sum -c - >/dev/null
  tar -xjf "$source.tar.bz2" -C "$source" --strip-components=1
  rm -f "$source.tar.bz2"
}

install_binaryen_for_wasm_opt_on_node() {
  local folder="$DEPS/binaryen-$BINARYEN_VERSION"
  [ -x "$folder/bin/wasm-opt" ] && return 0
  rm -rf "$folder" && mkdir -p "$folder"
  curl -sSfL -o "$folder.tgz" \
    "https://registry.npmjs.org/binaryen/-/binaryen-$BINARYEN_VERSION.tgz"
  echo "$BINARYEN_SHA256  $folder.tgz" | sha256sum -c - >/dev/null
  tar -xzf "$folder.tgz" -C "$folder" --strip-components=1
  rm -f "$folder.tgz"
}

if [ "${1:-}" = "--with-apt" ]; then install_debian_packages_the_c_build_links; fi
install_wasi_sdk
install_the_mbedtls_3_6_source_sancho_builds_for_host_and_wasm
install_binaryen_for_wasm_opt_on_node

echo "export WASI_SDK=$DEPS/wasi-sdk"
echo "export MBEDTLS_36_DIR=$DEPS/mbedtls-$MBEDTLS_VERSION"
echo "export WASM_OPT=$DEPS/binaryen-$BINARYEN_VERSION/bin/wasm-opt"
