# Ember Android 原生核心：NDK 交叉编译 ember 核心库 + JNI 绑定。
#
# 与 ember-web/CMakeLists.txt（强制 Emscripten）并列，不改动 Web 构建。
# 核心源码、第三方库全部复用 ember/core，平台无关部分原样编译。

cmake_minimum_required(VERSION 3.25)
project(ember_android LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(EMBER_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../ember)
set(EMBER_CORE ${EMBER_ROOT}/core)
set(EMBER_THIRD_PARTY ${EMBER_CORE}/third_party)
set(EMBER_CORE_VERSION "0.0.0-android" CACHE STRING "核心版本")

# ---------------------------------------------------------------- 第三方库

add_library(ember_json INTERFACE)
target_include_directories(ember_json SYSTEM INTERFACE ${EMBER_THIRD_PARTY}/nlohmann-json/include)

# mapper 插件沙箱：只编译引擎核心，不编译提供文件与进程访问的 quickjs-libc。
add_library(ember_quickjs STATIC
  ${EMBER_THIRD_PARTY}/quickjs-ng/quickjs.c
  ${EMBER_THIRD_PARTY}/quickjs-ng/libregexp.c
  ${EMBER_THIRD_PARTY}/quickjs-ng/libunicode.c
  ${EMBER_THIRD_PARTY}/quickjs-ng/dtoa.c)
target_include_directories(ember_quickjs SYSTEM PUBLIC ${EMBER_THIRD_PARTY}/quickjs-ng)
set_target_properties(ember_quickjs PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_definitions(ember_quickjs PRIVATE _GNU_SOURCE)
target_compile_options(ember_quickjs PRIVATE -w -funsigned-char)

add_library(ember_miniz STATIC ${EMBER_THIRD_PARTY}/miniz/miniz.c)
target_include_directories(ember_miniz SYSTEM PUBLIC ${EMBER_THIRD_PARTY}/miniz)
target_compile_definitions(ember_miniz PUBLIC MINIZ_NO_ZLIB_COMPATIBLE_NAMES)
set_target_properties(ember_miniz PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_options(ember_miniz PRIVATE -w)

# ---------------------------------------------------------------- 核心库

# 平台分开实现：*-win.cpp / *-mac.cpp 不参与安卓编译（安卓走 UNIX 分支）。
file(GLOB_RECURSE EMBER_CORE_SOURCES CONFIGURE_DEPENDS ${EMBER_CORE}/src/*.cpp)
list(FILTER EMBER_CORE_SOURCES EXCLUDE REGEX "-win\\.cpp$")
list(FILTER EMBER_CORE_SOURCES EXCLUDE REGEX "-mac\\.cpp$")

# 与 Web 版一致的排除清单（ember-web/CMakeLists.txt 73-117 行）：安卓同样直接用
# Machine 层，不编桌面端装配层。桌面端专有实现（FFmpeg 磁带解码、TCP/WebSocket
# 服务端、线程池、调试服务、媒体管理器、后台模拟线程、声卡采集）不参与。
#   例外：miniaudio-output 不排除——安卓用 miniaudio 的 AAudio 后端做音频输出
#   （Web 版用 Web Audio API，所以 Web 排除它）。
set(EMBER_ANDROID_EXCLUDED_SOURCES
  ${EMBER_CORE}/src/platform/audio/miniaudio-capture.cpp
  ${EMBER_CORE}/src/platform/audio/miniaudio-device-id.hpp
  ${EMBER_CORE}/src/platform/audio/audio-capture-open.cpp
  ${EMBER_CORE}/src/platform/audio/audio-device-list.cpp
  ${EMBER_CORE}/src/platform/audio/audio-endpoints.cpp
  ${EMBER_CORE}/src/platform/audio/process-loopback-capture.cpp
  ${EMBER_CORE}/src/infra/devices/capture-tape-source.cpp
  ${EMBER_CORE}/src/infra/devices/platform-audio-device-catalog.cpp
  ${EMBER_CORE}/src/infra/devices/playback-tape-sink.cpp
  ${EMBER_CORE}/src/infra/devices/json-attachment-store.cpp
  ${EMBER_CORE}/src/bootstrap/modules/devices.cpp
  ${EMBER_CORE}/src/infra/media/disk-tape-store.cpp
  ${EMBER_CORE}/src/infra/output/debug-text-file-writer.cpp
  ${EMBER_CORE}/src/platform/network/tcp-socket.cpp
  ${EMBER_CORE}/src/platform/network/websocket.cpp
  ${EMBER_CORE}/src/platform/threading/thread-pool.cpp
  ${EMBER_CORE}/src/infra/debug/debug-host.cpp
  ${EMBER_CORE}/src/infra/debug/debug-server.cpp
  ${EMBER_CORE}/src/infra/debug/debug-session.cpp
  ${EMBER_CORE}/src/logic/media/media-manager.cpp
  ${EMBER_CORE}/src/logic/runtime/simulation-runtime.cpp
  ${EMBER_CORE}/src/bootstrap/core.cpp
  ${EMBER_CORE}/src/bootstrap/module-list.cpp
  ${EMBER_CORE}/src/bootstrap/modules/output.cpp
  ${EMBER_CORE}/src/bootstrap/modules/media.cpp
  ${EMBER_CORE}/src/bootstrap/modules/debug.cpp
  ${EMBER_CORE}/src/bootstrap/modules/runtime.cpp)
list(REMOVE_ITEM EMBER_CORE_SOURCES ${EMBER_ANDROID_EXCLUDED_SOURCES})

# miniaudio：只编译播放设备部分（与 core/CMakeLists.txt 一致），安卓走 AAudio。
add_library(ember_miniaudio STATIC ${EMBER_THIRD_PARTY}/miniaudio/miniaudio-impl.c)
target_include_directories(ember_miniaudio SYSTEM PUBLIC ${EMBER_THIRD_PARTY}/miniaudio)
target_compile_definitions(ember_miniaudio PUBLIC MA_NO_ENCODING MA_NO_DECODING MA_NO_GENERATION MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER)
set_target_properties(ember_miniaudio PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_options(ember_miniaudio PRIVATE -w)
# Android 的 pthread 在 libc 内（无独立 libpthread），只链 dl 与 m。
target_link_libraries(ember_miniaudio PUBLIC ${CMAKE_DL_LIBS} m)

add_library(ember_core STATIC ${EMBER_CORE_SOURCES})
target_include_directories(ember_core PUBLIC ${EMBER_CORE}/src)
target_link_libraries(ember_core PUBLIC ember_json ember_miniz PRIVATE ember_quickjs ember_miniaudio)
target_compile_definitions(ember_core PUBLIC EMBER_CORE_VERSION="${EMBER_CORE_VERSION}")
target_compile_options(ember_core PRIVATE -Wall -Wextra -UPAGE_SIZE -UPAGE_MASK -fexceptions)
if(EXISTS ${EMBER_CORE}/pch/ember-core-pch.hpp)
  target_precompile_headers(ember_core PRIVATE ${EMBER_CORE}/pch/ember-core-pch.hpp)
endif()

# ---------------------------------------------------------------- JNI 绑定

# 与 Web 版共用同一套 C API（ember_web_api.cpp），JNI 只做参数转换。
set(EMBER_WEB_API_DIR ${EMBER_ROOT}/../ember-web/src)
add_library(ember_jni SHARED
  ${CMAKE_CURRENT_SOURCE_DIR}/ember_jni.cpp
  ${EMBER_WEB_API_DIR}/platform/web/ember_web_api.cpp)
target_include_directories(ember_jni PRIVATE ${EMBER_WEB_API_DIR} ${EMBER_CORE}/src)
target_link_libraries(ember_jni PRIVATE ember_core android log)
target_compile_options(ember_jni PRIVATE -Wall -Wextra -UPAGE_SIZE -UPAGE_MASK -fexceptions)
