# 宿主机基准构建：把 ember 核心按安卓版同一份源码清单编成静态库（x86_64），
# 用于测量「-O0 vs -O3」的单帧耗时差距。
#
# 为什么不直接复用安卓工程：安卓工程要 NDK 交叉编译，产物跑不了；
# 这里保持**源码清单完全一致**（同一份排除清单），只换编译器和优化级别。

cmake_minimum_required(VERSION 3.25)
project(ember_bench LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

set(EMBER_ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../../ember)
set(EMBER_CORE ${EMBER_ROOT}/core)
set(EMBER_THIRD_PARTY ${EMBER_CORE}/third_party)
set(EMBER_WEB_API ${CMAKE_CURRENT_SOURCE_DIR}/../../ember-web/src)
set(EMBER_CORE_VERSION "0.0.0-bench" CACHE STRING "核心版本")

add_library(ember_json INTERFACE)
target_include_directories(ember_json SYSTEM INTERFACE ${EMBER_THIRD_PARTY}/nlohmann-json/include)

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
target_compile_options(ember_miniz PRIVATE -w)

# 与安卓 CMakeLists.txt 完全一致的源码清单与排除项。
file(GLOB_RECURSE EMBER_CORE_SOURCES CONFIGURE_DEPENDS ${EMBER_CORE}/src/*.cpp)
list(FILTER EMBER_CORE_SOURCES EXCLUDE REGEX "-win\\.cpp$")
list(FILTER EMBER_CORE_SOURCES EXCLUDE REGEX "-mac\\.cpp$")
set(EMBER_EXCLUDED
  ${EMBER_CORE}/src/platform/audio/miniaudio-capture.cpp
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
list(REMOVE_ITEM EMBER_CORE_SOURCES ${EMBER_EXCLUDED})

# miniaudio：安卓端用它做 AAudio 输出；宿主机基准只测跑帧，编译它只为满足头文件依赖。
add_library(ember_miniaudio STATIC ${EMBER_THIRD_PARTY}/miniaudio/miniaudio-impl.c)
target_include_directories(ember_miniaudio SYSTEM PUBLIC ${EMBER_THIRD_PARTY}/miniaudio)
target_compile_definitions(ember_miniaudio PUBLIC MA_NO_ENCODING MA_NO_DECODING MA_NO_GENERATION MA_NO_ENGINE MA_NO_NODE_GRAPH MA_NO_RESOURCE_MANAGER)
set_target_properties(ember_miniaudio PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON)
target_compile_options(ember_miniaudio PRIVATE -w)

add_library(ember_core STATIC ${EMBER_CORE_SOURCES})
target_include_directories(ember_core PUBLIC ${EMBER_CORE}/src)
target_link_libraries(ember_core PUBLIC ember_json ember_miniz PRIVATE ember_quickjs ember_miniaudio)
target_compile_definitions(ember_core PUBLIC EMBER_CORE_VERSION="${EMBER_CORE_VERSION}")
target_compile_options(ember_core PRIVATE -fexceptions)

add_executable(bench_frame ${CMAKE_CURRENT_SOURCE_DIR}/bench_frame_native.cpp
               ${EMBER_WEB_API}/platform/web/ember_web_api.cpp)
target_include_directories(bench_frame PRIVATE ${EMBER_WEB_API} ${EMBER_CORE}/src)
target_link_libraries(bench_frame PRIVATE ember_core dl pthread)
target_compile_options(bench_frame PRIVATE -fexceptions)

# 键盘链路实测（直接构造 YuxingMachine，绕过 C API）
add_executable(bench_keyboard ${CMAKE_CURRENT_SOURCE_DIR}/bench_keyboard.cpp)
target_include_directories(bench_keyboard PRIVATE ${EMBER_CORE}/src)
target_link_libraries(bench_keyboard PRIVATE ember_core dl pthread)
target_compile_options(bench_keyboard PRIVATE -fexceptions)

# 存档/读档链路验证（排查「点存档没反应」用）
add_executable(check_save_state ${CMAKE_CURRENT_SOURCE_DIR}/check_save_state.cpp
               ${EMBER_WEB_API}/platform/web/ember_web_api.cpp)
target_include_directories(check_save_state PRIVATE ${EMBER_WEB_API} ${EMBER_CORE}/src)
target_link_libraries(check_save_state PRIVATE ember_core dl pthread)
target_compile_options(check_save_state PRIVATE -fexceptions)
