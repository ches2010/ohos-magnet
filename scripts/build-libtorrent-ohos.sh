#!/usr/bin/env bash
# ---------------------------------------------------------------------------
# ohos-magnet · M1
# 交叉编译 OpenSSL + libtorrent（aarch64-linux-ohos，静态库）供 NAPI 模块链接
#
# 用法：
#   export OHOS_NDK=/path/to/sdk/default/openharmony/native   # 需含 llvm/ 与 sysroot/
#   bash scripts/build-libtorrent-ohos.sh
#
# 产物（不入库，.gitignore 已排除）：
#   entry/src/main/cpp/prebuilt/arm64-v8a/lib/{libtorrent-rasterbar.a,libssl.a,libcrypto.a}
#   entry/src/main/cpp/prebuilt/arm64-v8a/include/{libtorrent,boost}/...
# 可选环境变量：OPENSSL_VER / BOOST_VER / LIBTORRENT_VER / MAGNET_WORK / JOBS
# ---------------------------------------------------------------------------
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="${MAGNET_WORK:-${ROOT}/.build}"
PREBUILT="${ROOT}/entry/src/main/cpp/prebuilt/arm64-v8a"

OPENSSL_VER="${OPENSSL_VER:-3.0.15}"
BOOST_VER="${BOOST_VER:-1.86.0}"
LIBTORRENT_VER="${LIBTORRENT_VER:-2.0.11}"

if [ -z "${JOBS:-}" ]; then
  if command -v nproc >/dev/null 2>&1; then JOBS="$(nproc)"
  elif command -v sysctl >/dev/null 2>&1; then JOBS="$(sysctl -n hw.ncpu)"
  else JOBS=4; fi
fi

# --- 定位 OHOS NDK -----------------------------------------------------------
if [ -z "${OHOS_NDK:-}" ]; then
  for cand in "${DEVECO_SDK_HOME:-}/default/openharmony/native" \
              "${HOME}"/.ohos/sdk/*/native \
              "${HOME}"/Library/OpenHarmony/Sdk/*/native \
              "${HOME}"/Library/Huawei/Sdk/*/openharmony/native; do
    if [ -d "$cand/llvm" ]; then OHOS_NDK="$cand"; break; fi
  done
fi
if [ -z "${OHOS_NDK:-}" ] || [ ! -d "${OHOS_NDK}/llvm" ]; then
  echo "!! 未找到 OHOS NDK（需含 llvm/ 与 sysroot/）。" >&2
  echo "   请执行： export OHOS_NDK=<sdk>/default/openharmony/native" >&2
  exit 1
fi
echo ">> OHOS_NDK = ${OHOS_NDK}"
echo ">> JOBS     = ${JOBS}"

mkdir -p "${WORK}/toolchain" "${WORK}/stage" "${WORK}/src" "${PREBUILT}/lib" "${PREBUILT}/include"

# --- 目标编译器 wrapper（OpenSSL / CMake 都走它）------------------------------
cat > "${WORK}/toolchain/ohos-cc" <<EOF
#!/bin/sh
exec "${OHOS_NDK}/llvm/bin/clang" --target=aarch64-linux-ohos --sysroot="${OHOS_NDK}/sysroot" "\$@"
EOF
cat > "${WORK}/toolchain/ohos-cxx" <<EOF
#!/bin/sh
exec "${OHOS_NDK}/llvm/bin/clang++" --target=aarch64-linux-ohos --sysroot="${OHOS_NDK}/sysroot" "\$@"
EOF
chmod +x "${WORK}/toolchain/ohos-cc" "${WORK}/toolchain/ohos-cxx"

fetch() { # url out
  local url="$1" out="$2"
  [ -f "$out" ] && return 0
  echo ">> download $url"
  curl -fL --retry 3 --retry-delay 3 -o "$out.part" "$url"
  mv "$out.part" "$out"
}

SRC="${WORK}/src"
fetch "https://github.com/openssl/openssl/releases/download/openssl-${OPENSSL_VER}/openssl-${OPENSSL_VER}.tar.gz" "${SRC}/openssl.tar.gz"
BOOST_TARBALL="boost_$(echo "${BOOST_VER}" | tr '.' '_')"
fetch "https://archives.boost.io/release/${BOOST_VER}/source/${BOOST_TARBALL}.tar.bz2" "${SRC}/boost.tar.bz2"
fetch "https://github.com/arvidn/libtorrent/releases/download/v${LIBTORRENT_VER}/libtorrent-rasterbar-${LIBTORRENT_VER}.tar.gz" "${SRC}/libtorrent.tar.gz"

[ -d "${WORK}/openssl-${OPENSSL_VER}" ] || tar -xzf "${SRC}/openssl.tar.gz" -C "${WORK}"
BOOST_DIR="${WORK}/boost_$(echo "${BOOST_VER}" | tr '.' '_')"
[ -d "${BOOST_DIR}" ] || tar -xjf "${SRC}/boost.tar.bz2" -C "${WORK}"
# OHOS musl：boost sp_thread_sleep 的 Linux 分支调用 pthread_setcancelstate（OHOS 头未声明），禁用该分支
BOOST_SLEEP="${BOOST_DIR}/boost/core/detail/sp_thread_sleep.hpp"
if [ -f "${BOOST_SLEEP}" ]; then
  sed -i 's/#if defined(BOOST_HAS_PTHREADS) \&\& !defined(__ANDROID__)/#if 0/' "${BOOST_SLEEP}"
fi
[ -d "${WORK}/libtorrent-rasterbar-${LIBTORRENT_VER}" ] || tar -xzf "${SRC}/libtorrent.tar.gz" -C "${WORK}"

# --- OpenSSL（静态 libssl.a / libcrypto.a）----------------------------------
if [ ! -f "${WORK}/stage/openssl/lib/libcrypto.a" ]; then
  echo ">> building OpenSSL ${OPENSSL_VER}"
  (
    cd "${WORK}/openssl-${OPENSSL_VER}"
    ./Configure linux-aarch64 no-shared no-tests \
      CC="${WORK}/toolchain/ohos-cc" \
      AR="${OHOS_NDK}/llvm/bin/llvm-ar" \
      RANLIB="${OHOS_NDK}/llvm/bin/llvm-ranlib" \
      --prefix="${WORK}/stage/openssl" --openssldir="${WORK}/stage/openssl/ssl"
    make -j"${JOBS}" build_libs
    make install_sw
  )
fi

# --- libtorrent（仅需 Boost 头；加密依赖 OpenSSL）---------------------------
LT_A="$(find "${WORK}/lt-build" -name 'libtorrent-rasterbar.a' 2>/dev/null | head -1 || true)"
if [ -z "${LT_A}" ]; then
  echo ">> building libtorrent ${LIBTORRENT_VER}"
  cmake -S "${WORK}/libtorrent-rasterbar-${LIBTORRENT_VER}" -B "${WORK}/lt-build" \
    -DCMAKE_TOOLCHAIN_FILE="${OHOS_NDK}/build/cmake/ohos.toolchain.cmake" \
    -DOHOS_ARCH=arm64-v8a -DOHOS_PLATFORM=OHOS \
    -DCMAKE_BUILD_TYPE=Release \
    -DBUILD_SHARED_LIBS=OFF \
    -Dbuild_tests=OFF -Dbuild_examples=OFF -Dbuild_tools=OFF -Dpython-bindings=OFF \
    -Ddeprecated-functions=OFF \
    -Dencryption=ON \
    -DOPENSSL_ROOT_DIR="${WORK}/stage/openssl" \
    -DOPENSSL_INCLUDE_DIR="${WORK}/stage/openssl/include" \
    -DOPENSSL_SSL_LIBRARY="${WORK}/stage/openssl/lib/libssl.a" \
    -DOPENSSL_CRYPTO_LIBRARY="${WORK}/stage/openssl/lib/libcrypto.a" \
    -DBoost_INCLUDE_DIR="${BOOST_DIR}" \
    -DCMAKE_CXX_FLAGS="-fPIC -D_GNU_SOURCE"
  cmake --build "${WORK}/lt-build" -j"${JOBS}"
  LT_A="$(find "${WORK}/lt-build" -name 'libtorrent-rasterbar.a' | head -1)"
fi

# --- 汇总到 prebuilt/ --------------------------------------------------------
[ -n "${LT_A}" ] || { echo "!! 未找到 libtorrent-rasterbar.a" >&2; exit 1; }
cp -f "${LT_A}" "${PREBUILT}/lib/"
cp -f "${WORK}/stage/openssl/lib/libssl.a" "${WORK}/stage/openssl/lib/libcrypto.a" "${PREBUILT}/lib/"

rm -rf "${PREBUILT}/include/libtorrent" "${PREBUILT}/include/boost"
cp -R "${WORK}/libtorrent-rasterbar-${LIBTORRENT_VER}/include/libtorrent" "${PREBUILT}/include/libtorrent"
cp -R "${BOOST_DIR}/boost" "${PREBUILT}/include/boost"

echo ">> done. prebuilt:"
ls -lh "${PREBUILT}/lib"
echo ">> 提示：prebuilt/ 已被 .gitignore 排除；如缺失符号，请在 CMakeLists 里追加 -latomic"
