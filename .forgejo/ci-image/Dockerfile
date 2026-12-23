FROM node:26-trixie

ARG ARM_TOOLCHAIN_VERSION=14.2.rel1
ARG ARM_TOOLCHAIN_SHA256=62a63b981fe391a9cbad7ef51b17e49aeaa3e7b0d029b36ca1e9c3b2a9b78823
ARG PICO_SDK_VERSION=2.2.0
ARG PICOTOOL_VERSION=2.2.0
ARG TLA_VERSION=v1.7.4
ARG TLA_SHA256=936a262061c914694dfd669a543be24573c45d5aa0ff20a8b96b23d01e050e88

ENV CLANG_FORMAT_VERSION=23.1.3 \
    WASI_SDK=/opt/wasi-sdk \
    ARM_TOOLCHAIN=/opt/arm-gnu-toolchain \
    PICO_SDK_PATH=/opt/pico-sdk \
    PICOTOOL=/opt/picotool \
    TLA_JAR=/opt/tla2tools.jar \
    UV_CACHE_DIR=/opt/uv-cache
ENV PATH=$ARM_TOOLCHAIN/bin:$PATH

RUN apt-get update -q \
 && apt-get install -yq --no-install-recommends \
      build-essential pkg-config liblcms2-dev libjpeg-dev libmbedtls-dev openssl \
      cmake ninja-build python3 xz-utils bzip2 jq \
      default-jre-headless postgresql-client \
 && apt-get install -yq chromium mesa-vulkan-drivers \
 && rm -rf /var/lib/apt/lists/*

RUN name="arm-gnu-toolchain-$ARM_TOOLCHAIN_VERSION-x86_64-arm-none-eabi.tar.xz" \
 && curl -sSfL -o "/tmp/$name" \
      "https://developer.arm.com/-/media/Files/downloads/gnu/$ARM_TOOLCHAIN_VERSION/binrel/$name" \
 && echo "$ARM_TOOLCHAIN_SHA256  /tmp/$name" | sha256sum -c - \
 && mkdir -p "$ARM_TOOLCHAIN" \
 && tar -xJf "/tmp/$name" -C "$ARM_TOOLCHAIN" --strip-components=1 \
 && rm "/tmp/$name" \
 && arm-none-eabi-gcc --version | head -1

RUN git -c advice.detachedHead=false clone -q --depth 1 --branch "$PICO_SDK_VERSION" \
      https://github.com/raspberrypi/pico-sdk.git "$PICO_SDK_PATH" \
 && git -C "$PICO_SDK_PATH" submodule update -q --init --depth 1 \
      lib/cyw43-driver lib/lwip lib/mbedtls lib/tinyusb \
 && rm -rf "$PICO_SDK_PATH/.git" "$PICO_SDK_PATH"/lib/*/.git

RUN src=/tmp/picotool-src \
 && git -c advice.detachedHead=false clone -q --depth 1 --branch "$PICOTOOL_VERSION" \
      https://github.com/raspberrypi/picotool.git "$src" \
 && cmake -S "$src" -B "$src/build" -G Ninja -DCMAKE_BUILD_TYPE=Release \
      -DPICO_SDK_PATH="$PICO_SDK_PATH" -DPICOTOOL_NO_LIBUSB=1 \
      -DPICOTOOL_FLAT_INSTALL=1 -DCMAKE_INSTALL_PREFIX="$PICOTOOL" \
 && cmake --build "$src/build" \
 && cmake --install "$src/build" \
 && rm -rf "$src" \
 && "$PICOTOOL/picotool/picotool" version

RUN curl -sSfL -o "$TLA_JAR" \
      "https://github.com/tlaplus/tlaplus/releases/download/$TLA_VERSION/tla2tools.jar" \
 && echo "$TLA_SHA256  $TLA_JAR" | sha256sum -c -

COPY --from=ghcr.io/astral-sh/uv:0.13.9 /uv /uvx /usr/local/bin/
RUN uvx "clang-format==$CLANG_FORMAT_VERSION" --version

COPY tools/site/deps.sh /tmp/deps.sh
RUN VDS_SITE_DEPS="$(dirname "$WASI_SDK")" /tmp/deps.sh && rm /tmp/deps.sh

ARG WGPU_NATIVE_VERSION=v29.0.1.1
ARG WGPU_NATIVE_SHA256=95a4d90c071005a98d03eab348beaa6b07e16eb00d1dcdb9f8348f75eb97ec5a
RUN dir="/opt/wgpu-native-$WGPU_NATIVE_VERSION" \
 && curl -sSfL -o /tmp/wgpu-native.zip \
      "https://github.com/gfx-rs/wgpu-native/releases/download/$WGPU_NATIVE_VERSION/wgpu-linux-x86_64-release.zip" \
 && echo "$WGPU_NATIVE_SHA256  /tmp/wgpu-native.zip" | sha256sum -c - \
 && python3 -m zipfile -e /tmp/wgpu-native.zip "$dir" \
 && rm /tmp/wgpu-native.zip "$dir/lib/libwgpu_native.so" \
 && grep -qx "$WGPU_NATIVE_VERSION" "$dir/wgpu-native-meta/wgpu-native-git-tag"

COPY .forgejo/ci-image/ft-checkout /usr/local/bin/ft-checkout
