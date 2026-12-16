cmake_minimum_required(VERSION 3.16)
project(ohos_magnet)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(NATIVERENDER_ROOT_PATH ${CMAKE_CURRENT_SOURCE_DIR})

if (DEFINED PACKAGE_FIND_FILE)
    include(${PACKAGE_FIND_FILE})
endif()

# 由 scripts/build-libtorrent-ohos.sh 生成（不入库）
if (DEFINED OHOS_ARCH)
    set(ARCH_DIR ${OHOS_ARCH})
else()
    set(ARCH_DIR arm64-v8a)
endif()

set(PREBUILT_DIR ${NATIVERENDER_ROOT_PATH}/prebuilt/${ARCH_DIR})

if (NOT EXISTS ${PREBUILT_DIR}/lib/libtorrent-rasterbar.a)
    message(FATAL_ERROR "缺少 ${PREBUILT_DIR}/lib/libtorrent-rasterbar.a，请先运行 scripts/build-libtorrent-ohos.sh")
endif()

add_library(torrent_napi SHARED torrent_napi.cpp)

target_include_directories(torrent_napi PRIVATE
    ${PREBUILT_DIR}/include
)

# OHOS musl 下 boost 头（sp_thread_sleep 等）需要 _GNU_SOURCE 才有 pthread_setcancelstate 声明
target_compile_definitions(torrent_napi PRIVATE _GNU_SOURCE)

target_link_libraries(torrent_napi PUBLIC
    ${PREBUILT_DIR}/lib/libtorrent-rasterbar.a
    ${PREBUILT_DIR}/lib/libssl.a
    ${PREBUILT_DIR}/lib/libcrypto.a
    libace_napi.z.so
    libhilog_ndk.z.so
)

# 不把预编译静态库的符号导出到 so 表面
target_link_options(torrent_napi PRIVATE -Wl,--exclude-libs,ALL)
