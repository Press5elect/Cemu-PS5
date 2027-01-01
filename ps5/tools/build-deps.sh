#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the third-party libraries the title links, cross-built for the console.
#
#   ps5/tools/build-deps.sh            build what is missing into .deps/ps5/{include,lib}
#   ps5/tools/build-deps.sh --force    build everything again
#
# Every source is pinned in ps5/deps.lock (git: tag and commit, checked; tarball: SHA-256, checked).
# Each library is a static archive built with the payload SDK's compilers (the SDK's CMake toolchain,
# <sdk>/toolchain/prospero.cmake; OpenSSL's Configure with the same wrappers), without its tests and
# tools, with -fno-omit-frame-pointer and -ffunction-sections -fdata-sections. Each archive is then
# checked for __emutls_v symbols where it has thread-locals (the proof it was built for the target,
# ps5-homebrew toolchain reference) and for no __tls_get_addr / %fs-relative TLS (native TLS would
# be wrong on the console).
#
#   zlib, zstd, libpng, libjpeg-turbo, pugixml, fmt, glm (headers), glslang (no HLSL, no optimizer),
#   Boost (headers; nowide and program_options compiled from the release's sources),
#   OpenSSL 3 (libcrypto, libssl), curl (OpenSSL, zlib, zstd; nothing else),
#   libsmb2 and libnfs (the network shares; their master, at the commit deps.lock pins)
#
# Recipes follow Crux2's ps5/tools/build-deps.sh (the CMake common flags) and OGBox's
# ps5/tools/build-glslang.sh (glslang without SPIRV-Tools or HLSL).
set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
lock="$ps5/deps.lock"
sdk=$(bash "$ps5/tools/setup-sdk.sh")
deps="$root/.deps/ps5"
src="$deps/src"
dl="$deps/dl"
bld="$deps/build"
prefix="$deps"
mkdir -p "$src" "$dl" "$bld" "$prefix/include" "$prefix/lib"
force=false
[[ ${1:-} == --force ]] && force=true
jobs=$(nproc)

pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
step() { echo "==> [deps] $*"; }
# A library's stamp: its pinned tag or version, the SDK's revision and a hash of the flags every
# recipe gets (set below), so a new SDK or new flags rebuild it.
# (the SDK's revision without its patches' digest: they change the platform layer, which no library links)
stamp() { echo "$1 sdk=$(cut -d+ -f1 "$sdk/.ps5-sdk-revision") flags=$stamp_flags"; }
have() { ! $force && [[ -f $bld/$1.done && $(<"$bld/$1.done") == "$(stamp "$2")" ]]; }
mark() { stamp "$2" > "$bld/$1.done"; }

# A git source at its pinned tag, refused at any other commit.
fetch_git() {
    local name=$1 url tag commit dir="$src/$1"
    url=$(pin "${2}_URL") tag=$(pin "${2}_TAG") commit=$(pin "${2}_COMMIT")
    if [[ ! -d $dir/.git || $(git -C "$dir" rev-parse HEAD) != "$commit" ]]; then
        step "fetching $name $tag"
        rm -rf "$dir"
        mkdir -p "$dir"
        git -C "$dir" init -q
        git -C "$dir" remote add origin "$url"
        git -C "$dir" fetch -q --depth 1 origin "refs/tags/$tag"
        git -C "$dir" checkout -q FETCH_HEAD
    fi
    [[ $(git -C "$dir" rev-parse HEAD) == "$commit" ]] || {
        echo "$name: tag $tag is $(git -C "$dir" rev-parse HEAD), deps.lock pins $commit" >&2
        exit 1
    }
}
# A git source at a pinned commit of a branch (the nightly line: no tag names it).
fetch_git_commit() {
    local name=$1 url commit dir="$src/$1"
    url=$(pin "${2}_URL") commit=$(pin "${2}_COMMIT")
    if [[ ! -d $dir/.git || $(git -C "$dir" rev-parse HEAD) != "$commit" ]]; then
        step "fetching $name ${commit:0:12}"
        rm -rf "$dir"
        mkdir -p "$dir"
        git -C "$dir" init -q
        git -C "$dir" remote add origin "$url"
        git -C "$dir" fetch -q --depth 1 origin "$commit"
        git -C "$dir" checkout -q FETCH_HEAD
    fi
    [[ $(git -C "$dir" rev-parse HEAD) == "$commit" ]] || {
        echo "$name: $(git -C "$dir" rev-parse HEAD) is not deps.lock's $commit" >&2
        exit 1
    }
}
# A release tarball, checked against its SHA-256, unpacked into src/<name>.
fetch_tar() {
    local name=$1 url sha file
    url=$(pin "${2}_URL") sha=$(pin "${2}_SHA256")
    file="$dl/${url##*/}"
    [[ -f $file ]] || { step "downloading ${url##*/}"; curl -fsSL -o "$file.part" "$url" && mv "$file.part" "$file"; }
    printf '%s  %s\n' "$sha" "$file" | sha256sum --check --strict --quiet || {
        echo "$name: ${file##*/} does not match deps.lock's SHA-256" >&2
        exit 1
    }
    if [[ ! -f $src/$name/.unpacked || $(<"$src/$name/.unpacked") != "$sha" ]]; then
        rm -rf "$src/$name"
        mkdir -p "$src/$name"
        tar -xf "$file" -C "$src/$name" --strip-components=1
        echo "$sha" > "$src/$name/.unpacked"
    fi
}

flags="-ffunction-sections -fdata-sections -fno-omit-frame-pointer -march=znver2"
common=(-G Ninja -DCMAKE_TOOLCHAIN_FILE="$sdk/toolchain/prospero.cmake" -DCMAKE_BUILD_TYPE=Release
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_PREFIX_PATH="$prefix" -DCMAKE_FIND_ROOT_PATH="$prefix"
        -DBUILD_SHARED_LIBS=OFF -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_VERBOSE_MAKEFILE=OFF
        -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_POSITION_INDEPENDENT_CODE=ON
        "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags")
stamp_flags=$(printf '%s\n' "$flags" "${common[@]}" | sha256sum | cut -c1-16)
cmake_build() {
    local name=$1 log="$bld/$1.log"
    shift
    rm -rf "$bld/$name"
    { cmake "${common[@]}" -B "$bld/$name" "$@" && cmake --build "$bld/$name" -j "$jobs" &&
        cmake --install "$bld/$name"; } > "$log" 2>&1 || { tail -40 "$log" >&2; exit 1; }
}

# The proof an archive was built for the console: its thread-locals are emulated (__emutls_v.*),
# and nothing uses native TLS (.tdata/.tbss sections, __tls_get_addr), which would be wrong there.
check_tls() {
    local archive=$1 symbols sections
    symbols=$("$sdk/bin/llvm-nm" "$archive" 2>/dev/null)
    sections=$("$("$sdk/bin/prospero-llvm-config" --bindir)/llvm-readelf" -S --wide "$archive" 2>/dev/null || true)
    if grep -q '__tls_get_addr' <<<"$symbols" || grep -Eq ' \.t(data|bss)' <<<"$sections"; then
        echo "${archive##*/}: native TLS: not built for the console" >&2
        exit 1
    fi
    if grep -q '__emutls_v\.' <<<"$symbols"; then
        printf '    %-30s ok: thread-locals emulated (%d __emutls_v)\n' "${archive##*/}" "$(grep -c '__emutls_v\.' <<<"$symbols")"
    else
        printf '    %-30s ok: no thread-locals, no native TLS\n' "${archive##*/}"
    fi
}

# ---------------------------------------------------------------- zlib
tag=$(pin ZLIB_COMMIT)
if ! have zlib "$tag"; then
    fetch_git zlib ZLIB
    step "zlib $(pin ZLIB_TAG)"
    # zlib 1.3.1's CMake always adds its shared library: only the static one is built, and the
    # headers are installed by hand (zconf.h is generated in the build directory).
    rm -rf "$bld/zlib"
    { cmake "${common[@]}" -B "$bld/zlib" -S "$src/zlib" -DZLIB_BUILD_EXAMPLES=OFF &&
        cmake --build "$bld/zlib" -j "$jobs" --target zlibstatic; } > "$bld/zlib.log" 2>&1 ||
        { tail -40 "$bld/zlib.log" >&2; exit 1; }
    rm -rf "$prefix/lib/cmake/ZLIB" "$prefix/lib/pkgconfig/zlib.pc" "$prefix/lib/libzs.a"
    mkdir -p "$prefix/include" "$prefix/lib"
    cp "$src/zlib/zlib.h" "$bld/zlib/zconf.h" "$prefix/include/"
    cp "$bld/zlib/libz.a" "$prefix/lib/libz.a"
    mark zlib "$tag"
fi

# ---------------------------------------------------------------- zstd
tag=$(pin ZSTD_COMMIT)
if ! have zstd "$tag"; then
    fetch_git zstd ZSTD
    step "zstd $(pin ZSTD_TAG)"
    cmake_build zstd -S "$src/zstd/build/cmake" -DZSTD_BUILD_PROGRAMS=OFF -DZSTD_BUILD_TESTS=OFF \
        -DZSTD_BUILD_SHARED=OFF -DZSTD_BUILD_STATIC=ON -DZSTD_MULTITHREAD_SUPPORT=ON -DZSTD_LEGACY_SUPPORT=OFF
    mark zstd "$tag"
fi

# ---------------------------------------------------------------- libpng
# built against zlib (and curl against OpenSSL and zstd too): rebuilt when those pins move
tag="$(pin LIBPNG_COMMIT) zlib $(pin ZLIB_COMMIT)"
if ! have libpng "$tag"; then
    fetch_git libpng LIBPNG
    step "libpng $(pin LIBPNG_TAG)"
    cmake_build libpng -S "$src/libpng" -DPNG_TESTS=OFF -DPNG_STATIC=ON -DPNG_SHARED=OFF -DPNG_TOOLS=OFF \
        -DPNG_FRAMEWORK=OFF -DZLIB_ROOT="$prefix" -DZLIB_INCLUDE_DIR="$prefix/include" -DZLIB_LIBRARY="$prefix/lib/libz.a"
    mark libpng "$tag"
fi

# ---------------------------------------------------------------- libjpeg-turbo (Phone GamePad's pictures)
tag="$(pin LIBJPEG_TURBO_COMMIT) build 1"
if ! have libjpeg-turbo "$tag"; then
    command -v nasm >/dev/null || command -v yasm >/dev/null || { echo "build-deps.sh: libjpeg-turbo needs nasm or yasm" >&2; exit 1; }
    fetch_git libjpeg-turbo LIBJPEG_TURBO
    step "libjpeg-turbo $(pin LIBJPEG_TURBO_TAG)"
    cmake_build libjpeg-turbo -S "$src/libjpeg-turbo" -DENABLE_SHARED=OFF -DENABLE_STATIC=ON -DWITH_TURBOJPEG=ON \
        -DWITH_SIMD=ON -DREQUIRE_SIMD=ON -DWITH_TOOLS=OFF -DWITH_TESTS=OFF -DWITH_ARITH_DEC=OFF -DWITH_ARITH_ENC=OFF \
        -DCMAKE_SYSTEM_PROCESSOR=x86_64 -DCMAKE_ASM_NASM_OBJECT_FORMAT=elf64
    # libturbojpeg.a has all of libjpeg.a: the title's link takes every archive there is
    rm -f "$prefix/lib/libjpeg.a" "$prefix/lib/pkgconfig/libjpeg.pc" "$prefix/include/"{jpeglib,jconfig,jerror,jmorecfg}.h
    mark libjpeg-turbo "$tag"
fi

# ---------------------------------------------------------------- pugixml
tag=$(pin PUGIXML_COMMIT)
if ! have pugixml "$tag"; then
    fetch_git pugixml PUGIXML
    step "pugixml $(pin PUGIXML_TAG)"
    cmake_build pugixml -S "$src/pugixml" -DPUGIXML_BUILD_TESTS=OFF
    mark pugixml "$tag"
fi

# ---------------------------------------------------------------- fmt
tag=$(pin FMT_COMMIT)
if ! have fmt "$tag"; then
    fetch_git fmt FMT
    step "fmt $(pin FMT_TAG)"
    cmake_build fmt -S "$src/fmt" -DFMT_TEST=OFF -DFMT_DOC=OFF -DFMT_INSTALL=ON
    mark fmt "$tag"
fi

# ---------------------------------------------------------------- glm (headers)
tag=$(pin GLM_COMMIT)
if ! have glm "$tag"; then
    fetch_git glm GLM
    step "glm $(pin GLM_TAG) (headers)"
    rm -rf "$prefix/include/glm"
    cp -r "$src/glm/glm" "$prefix/include/glm"
    find "$prefix/include/glm" \( -name '*.txt' -o -name '*.cpp' \) -delete
    mark glm "$tag"
fi

# ---------------------------------------------------------------- glslang
tag=$(pin GLSLANG_COMMIT)
if ! have glslang "$tag"; then
    fetch_git glslang GLSLANG
    step "glslang $(pin GLSLANG_TAG) (no HLSL, no optimizer)"
    cmake_build glslang -S "$src/glslang" -DENABLE_OPT=OFF -DENABLE_HLSL=OFF -DENABLE_GLSLANG_BINARIES=OFF \
        -DGLSLANG_TESTS=OFF -DGLSLANG_ENABLE_INSTALL=ON -DENABLE_SPVREMAPPER=OFF -DBUILD_EXTERNAL=OFF
    mark glslang "$tag"
fi

# ---------------------------------------------------------------- Boost
tag=$(pin BOOST_SHA256)
if ! have boost "$tag"; then
    fetch_tar boost BOOST
    step "Boost $(pin BOOST_VERSION) (headers; nowide, program_options)"
    rm -rf "$prefix/include/boost"
    cp -r "$src/boost/boost" "$prefix/include/boost"
    rm -rf "$bld/boost"
    mkdir -p "$bld/boost"
    for lib in nowide program_options; do
        objects=()
        for source in "$src/boost/libs/$lib/src/"*.cpp; do
            [[ ${source##*/} == winmain.cpp ]] && continue   # Windows only
            object="$bld/boost/$lib-$(basename "$source" .cpp).o"
            "$sdk/bin/prospero-clang++" -std=c++20 -O2 $flags -DNDEBUG -DBOOST_ALL_NO_LIB \
                -I"$prefix/include" -c "$source" -o "$object" >> "$bld/boost.log" 2>&1 ||
                { tail -40 "$bld/boost.log" >&2; exit 1; }
            objects+=("$object")
        done
        rm -f "$prefix/lib/libboost_$lib.a"
        "$sdk/bin/prospero-ar" rcs "$prefix/lib/libboost_$lib.a" "${objects[@]}"
    done
    mark boost "$tag"
fi

# ---------------------------------------------------------------- OpenSSL 3
tag=$(pin OPENSSL_SHA256)
if ! have openssl "$tag"; then
    fetch_tar openssl OPENSSL
    step "OpenSSL $(pin OPENSSL_VERSION) (a long build)"
    rm -rf "$bld/openssl"
    cp -r "$src/openssl" "$bld/openssl"
    # BSD-x86_64 with the SDK's wrappers. Off: shared libraries, tests, apps' install, DSO loading
    # (no dlopen), engines, the async job API (makecontext/swapcontext), secure heap (mlock), the
    # console UI. Assembly stays on: the console's CPU is Zen 2, the perlasm output is plain ELF.
    (
        cd "$bld/openssl"
        CC="$sdk/bin/prospero-clang" AR="$sdk/bin/prospero-ar" RANLIB="$sdk/bin/prospero-ranlib" \
            ./Configure BSD-x86_64 no-shared no-tests no-dso no-engine no-async no-secure-memory \
            no-ui-console no-docs no-apps no-module no-afalgeng no-ktls \
            --prefix="$prefix" --libdir=lib --openssldir=/app0/ssl \
            $flags -DOPENSSL_NO_SECURE_MEMORY &&
            make -j "$jobs" build_libs &&
            make install_dev
    ) > "$bld/openssl.log" 2>&1 || { tail -40 "$bld/openssl.log" >&2; exit 1; }
    mark openssl "$tag"
fi

# ---------------------------------------------------------------- curl
tag="$(pin CURL_SHA256) zlib $(pin ZLIB_COMMIT) zstd $(pin ZSTD_COMMIT) openssl $(pin OPENSSL_SHA256) build 3"
if ! have curl "$tag"; then
    fetch_tar curl CURL
    step "curl $(pin CURL_VERSION) (OpenSSL, zlib, zstd)"
    cmake_build curl -S "$src/curl" -DBUILD_CURL_EXE=OFF -DBUILD_TESTING=OFF -DBUILD_EXAMPLES=OFF \
        -DBUILD_LIBCURL_DOCS=OFF -DBUILD_MISC_DOCS=OFF -DENABLE_CURL_MANUAL=OFF -DBUILD_STATIC_LIBS=ON \
        -DCURL_USE_OPENSSL=ON -DOPENSSL_ROOT_DIR="$prefix" -DOPENSSL_USE_STATIC_LIBS=ON \
        -DCURL_ZLIB=ON -DZLIB_ROOT="$prefix" -DZLIB_LIBRARY="$prefix/lib/libz.a" -DZLIB_INCLUDE_DIR="$prefix/include" \
        -DCURL_ZSTD=ON -DZstd_INCLUDE_DIR="$prefix/include" -DZstd_LIBRARY="$prefix/lib/libzstd.a" \
        -DCURL_BROTLI=OFF -DUSE_NGHTTP2=OFF -DUSE_LIBIDN2=OFF -DCURL_USE_LIBPSL=OFF -DCURL_USE_LIBSSH2=OFF \
        -DCURL_USE_LIBSSH=OFF -DCURL_USE_GSSAPI=OFF -DCURL_DISABLE_LDAP=ON -DCURL_DISABLE_LDAPS=ON \
        -DENABLE_THREADED_RESOLVER=ON -DENABLE_UNIX_SOCKETS=OFF -DCURL_CA_FALLBACK=OFF \
        -DHAVE_FNMATCH=OFF -DHAVE_FCNTL_O_NONBLOCK=OFF
    # HAVE_FCNTL_O_NONBLOCK: O_NONBLOCK does not take on a console socket (vfs/ps5_socket.h), FIONBIO
    # does; curl uses the first it has.
    # HAVE_FNMATCH: the probe links against the SDK's stubs, and only libScePosixForWebKit's (a
    # module titles do not load) defines fnmatch, so the import would be null: curl's own matcher.
    mark curl "$tag"
fi

# ---------------------------------------------------------------- libsmb2 and libnfs
# The network shares (src/platform/ps5/vfs: ps5_vfs_smb.cpp, ps5_vfs_nfs.cpp). Neither has threads of
# its own here: the share layer serialises the calls on a context.
#   - setsockopt is renamed in both to the share layer's (ps5vfs_net_setsockopt, ps5_vfs_net.cpp):
#     when a library sets TCP_NODELAY on its socket, before it connects, the socket's receive and
#     send buffers are made large too (OGBox 0.1.29, there a wrap of every setsockopt in the title;
#     here only these two libraries' sockets). Without it a share reads at about 18 MB/s.
#   - libsmb2: no Kerberos, GSSAPI, QUIC, SMB Direct or libdcerpc (Linux and FreeBSD hosts build it:
#     not needed for share lists, which are libsmb2's own NetrShareEnum). Random bytes for signing are
#     libsmb2's own: it calls arc4random_buf directly, which the console's libc provides through the
#     platform layer (no smb2_set_random_provider is set here).
#   - libnfs: as Crux2 builds it (ps5/tools/build-deps.sh there): the SDK's FreeBSD headers name the
#     coarse clock CLOCK_MONOTONIC_FAST, so it is given CLOCK_MONOTONIC; NO_SRV_AUTOSCAN leaves out
#     nfs_find_local_servers (interfaces listed through ioctl); getservbyport, getuid and getgid go to
#     the share layer's own (no system module exports getservbyport; the ids are always replaced).
net_flags="$flags -Dsetsockopt=ps5vfs_net_setsockopt"
tag="$(pin LIBSMB2_COMMIT) build 1"
if ! have libsmb2 "$tag"; then
    fetch_git_commit libsmb2 LIBSMB2
    step "libsmb2 master ${tag:0:12}"
    rm -rf "$prefix/include/smb2" "$prefix/lib/libsmb2.a"
    cmake_build libsmb2 -S "$src/libsmb2" -DENABLE_EXAMPLES=OFF -DENABLE_UTILS=OFF -DENABLE_LIBKRB5=OFF \
        -DENABLE_GSSAPI=OFF -DENABLE_LIBQUIC=OFF -DENABLE_RDMA=OFF -DENABLE_LIBDCERPC=OFF -DENABLE_OPENSSL=OFF \
        "-DCMAKE_C_FLAGS=$net_flags"
    rm -rf "$prefix/lib/cmake/libsmb2" "$prefix/lib/pkgconfig/libsmb2.pc"
    mark libsmb2 "$tag"
fi
tag="$(pin LIBNFS_COMMIT) build 1"
if ! have libnfs "$tag"; then
    fetch_git_commit libnfs LIBNFS
    step "libnfs master ${tag:0:12}"
    rm -rf "$prefix/include/nfsc" "$prefix/lib/libnfs.a"
    nfs_flags="$net_flags -DCLOCK_MONOTONIC_COARSE=CLOCK_MONOTONIC -DNO_SRV_AUTOSCAN"
    nfs_flags+=" -Dgetservbyport=ps5vfs_nfs_getservbyport -Dgetuid=ps5vfs_nfs_getuid -Dgetgid=ps5vfs_nfs_getgid"
    cmake_build libnfs -S "$src/libnfs" -DENABLE_TLS=OFF -DENABLE_MULTITHREADING=OFF -DENABLE_UTILS=OFF \
        -DENABLE_EXAMPLES=OFF -DENABLE_TESTS=OFF -DENABLE_DOCUMENTATION=OFF "-DCMAKE_C_FLAGS=$nfs_flags"
    rm -rf "$prefix/lib/cmake/libnfs" "$prefix/lib/pkgconfig/libnfs.pc"
    mark libnfs "$tag"
fi

# ---------------------------------------------------------------- checks
step "checking the archives were built for the console"
for archive in "$prefix/lib/"*.a; do
    check_tls "$archive"
done
step "ready in $prefix"
