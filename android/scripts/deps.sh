#!/bin/bash
# android/scripts/deps.sh: the libraries of the Android build, once: zstd, Opus and libvpx (static), SDL3 (shared), headers, and
# the shader compiler (the packages tools/build/dist.py pins, checked by sha256). Needs curl, cmake, ninja, make, uv.
. "$(dirname "$0")/env.sh"
for t in curl cmake ninja make uv; do need $t; done
[ -d "$NDK" ] || { echo "no NDK at $NDK: unpack android-ndk-r28c there or set ANDROID_NDK" >&2; exit 1; }
API=33 S=$W/dl/src
mkdir -p "$S" "$P/include" "$P/lib"
get() { [ -s "$S/$2" ] || { curl -sSfL -o "$S/$2.part" "$1" && mv "$S/$2.part" "$S/$2"; }; }
say sources
get https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz zstd.tgz
get https://github.com/libsdl-org/SDL/releases/download/release-3.4.18/SDL3-3.4.18.tar.gz sdl.tgz
get https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.368.tar.gz vkh.tgz
get https://downloads.xiph.org/releases/opus/opus-1.5.2.tar.gz opus.tgz
get https://github.com/webmproject/libvpx/archive/refs/tags/v1.15.2.tar.gz vpx.tgz
get https://raw.githubusercontent.com/Cyan4973/xxHash/v0.8.3/xxhash.h xxhash.h
get https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/v3.4.0/include/vk_mem_alloc.h vk_mem_alloc.h
get https://raw.githubusercontent.com/iOrange/bcdec/main/bcdec.h bcdec.h
echo "134520764d96f70a27db814173616c89ad85db95fbd3328417c7a8c77e7ca189  $S/bcdec.h" | sha256sum -c --quiet   # bcdec v0.985, MIT
for f in zstd sdl vkh opus vpx; do tar xzf "$S/$f.tgz" -C "$S"; done
cp "$S"/{xxhash,vk_mem_alloc,bcdec}.h "$P/include/"
cp -r "$S"/Vulkan-Headers-1.4.368/include/* "$P/include/"
cm() {   # <source> <name> <options>: configured, built and installed
    local src=$1 b=$S/b-$2; shift 2
    cmake -S "$src" -B "$b" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE="$NDK/build/cmake/android.toolchain.cmake" \
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-$API -DCMAKE_INSTALL_PREFIX="$P" -DCMAKE_INSTALL_LIBDIR=lib "$@" > "$b.log" 2>&1 &&
        cmake --build "$b" >> "$b.log" 2>&1 && cmake --install "$b" >> "$b.log" 2>&1 || { tail -20 "$b.log" >&2; return 1; }
}
say "zstd, Opus, SDL3, libvpx"
cm "$S/zstd-1.5.7/build/cmake" zstd -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF
cm "$S/opus-1.5.2" opus -DBUILD_SHARED_LIBS=OFF -DOPUS_BUILD_TESTING=OFF -DOPUS_BUILD_PROGRAMS=OFF
cm "$S/SDL3-3.4.18" sdl -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_ANDROID_JAR=OFF -DSDL_TEST_LIBRARY=OFF
mkdir -p "$S/b-vpx"
(cd "$S/b-vpx" && export CC=$TC/aarch64-linux-android$API-clang CXX=$TC/aarch64-linux-android$API-clang++ AR=$TC/llvm-ar \
    AS=$TC/aarch64-linux-android$API-clang STRIP=$TC/llvm-strip NM=$TC/llvm-nm LD=$TC/aarch64-linux-android$API-clang &&
    ../libvpx-1.15.2/configure --target=arm64-android-gcc --prefix="$P" --disable-examples --disable-tools --disable-docs \
        --disable-unit-tests --enable-pic --disable-vp8-encoder --disable-vp9-encoder --enable-static --disable-shared &&
    make -j"$(nproc)" && make install) > "$S/b-vpx.log" 2>&1 || { tail -20 "$S/b-vpx.log" >&2; exit 1; }
say "Python and the shader compiler"
[ -x "$PY" ] || uv venv -q --python 3.15 "$W/venv"
uv pip install -q --python "$PY" capstone lz4 numpy
"$PY" "$ROOT/android/scripts/glslc_kit.py" "$W/dl/conda" "$KIT"
LD_LIBRARY_PATH=$KIT/lib "$KIT/bin/glslc" --version | head -1
ls "$P/lib"
