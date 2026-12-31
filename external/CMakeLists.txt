cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
# Suppress CMake dev warning
if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
endif()

project(neroshop_external)

if(WIN32) # monero headers include windows.h, which must not pull in the old winsock.h
    add_definitions(-DWIN32_LEAN_AND_MEAN -DNOMINMAX)
endif()

set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ../build)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ../build)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ../build)

option(RNS_DEBUG "Enable microReticulum debug settings" OFF)

# -----------------------------------------------------------------------------
# monero-cpp
# -----------------------------------------------------------------------------
set(monero_include_dirs monero-cpp/external/monero-project/contrib/epee/include/ 
    monero-cpp/external/monero-project/external/easylogging++/ 
    monero-cpp/external/monero-project/src/ 
    monero-cpp/external/monero-project/external/rapidjson/include/ 
    monero-cpp/external/monero-project/external/ 
)
set(monero_cpp "monero-cpp")
set(monero_cpp_srcs monero-cpp/src/common/monero_rpc_connection.cpp monero-cpp/src/utils/gen_utils.cpp monero-cpp/src/utils/monero_utils.cpp monero-cpp/src/daemon/monero_daemon_model.cpp monero-cpp/src/daemon/monero_daemon.cpp monero-cpp/src/daemon/monero_daemon_rpc_model.cpp monero-cpp/src/daemon/monero_daemon_rpc.cpp monero-cpp/src/wallet/monero_wallet_model.cpp monero-cpp/src/wallet/monero_wallet_keys.cpp monero-cpp/src/wallet/monero_wallet_rpc_model.cpp monero-cpp/src/wallet/monero_wallet_rpc.cpp monero-cpp/src/wallet/monero_wallet_full.cpp)
add_library(${monero_cpp} STATIC ${monero_cpp_srcs})
target_include_directories(${monero_cpp} PUBLIC monero-cpp/src/ ${monero_include_dirs})
target_compile_definitions(${monero_cpp} PUBLIC BOOST_DISABLE_PRAGMA_MESSAGE)

# -----------------------------------------------------------------------------
# QR-Code-generator
# -----------------------------------------------------------------------------
set(qrcodegen "qrcodegen")
set(QR_Code_generator_srcs QR-Code-generator/cpp/qrcodegen.cpp)
add_library(${qrcodegen} STATIC ${QR_Code_generator_srcs})
target_include_directories(${qrcodegen} PUBLIC QR-Code-generator/cpp/)

# -----------------------------------------------------------------------------
# sqlite3
# -----------------------------------------------------------------------------
set(sqlite3 "sqlite3")
set(sqlite_srcs sqlite/sqlite3.c)
add_library(${sqlite3} STATIC ${sqlite_srcs})
target_include_directories(${sqlite3} PUBLIC sqlite/)
target_compile_definitions(${sqlite3} PUBLIC SQLITE_ENABLE_FTS5)
target_compile_definitions(${sqlite3} PUBLIC SQLITE_THREADSAFE=1) # 1=serialized mode (default), 0=single-thread, 2=multi-thread

# -----------------------------------------------------------------------------
# linenoise
# -----------------------------------------------------------------------------
if(NOT WIN32) # needs termios.h. Only neroshop-console uses it
set(linenoise_target "linenoise")
set(linenoise_srcs linenoise/linenoise.c)
add_library(${linenoise_target} STATIC ${linenoise_srcs})
target_include_directories(${linenoise_target} PUBLIC linenoise/)
endif()

# -----------------------------------------------------------------------------
# lua
# -----------------------------------------------------------------------------
set(lua_target "lua")
set(lua_srcs lua/src/lapi.c lua/src/lcode.c lua/src/lctype.c lua/src/ldebug.c lua/src/ldo.c lua/src/ldump.c lua/src/lfunc.c lua/src/lgc.c lua/src/llex.c lua/src/lmem.c lua/src/lobject.c lua/src/lopcodes.c lua/src/lparser.c lua/src/lstate.c lua/src/lstring.c lua/src/ltable.c lua/src/ltm.c lua/src/lundump.c lua/src/lvm.c lua/src/lzio.c lua/src/lauxlib.c lua/src/lbaselib.c lua/src/lcorolib.c lua/src/ldblib.c lua/src/liolib.c lua/src/lmathlib.c lua/src/loadlib.c lua/src/loslib.c lua/src/lstrlib.c lua/src/ltablib.c lua/src/lutf8lib.c lua/src/linit.c)
add_library(${lua_target} STATIC ${lua_srcs})
target_include_directories(${lua_target} PUBLIC lua/src/)

# -----------------------------------------------------------------------------
# fmt
# -----------------------------------------------------------------------------
set(fmt_target "fmt")
set(fmt_srcs fmt/src/format.cc fmt/src/os.cc)
add_library(${fmt_target} STATIC ${fmt_srcs})
target_include_directories(${fmt_target} PUBLIC fmt/include/)

# -----------------------------------------------------------------------------
# protobuf
# -----------------------------------------------------------------------------
include(FindProtobuf)
find_package(Protobuf)
find_program(PROTOC_EXECUTABLE protoc)
if(Protobuf_FOUND AND PROTOC_EXECUTABLE)
    set(proto_path "${CMAKE_SOURCE_DIR}/../proto")
    set(proto_files "${proto_path}/message.proto")
    set(protoc_out_dir "${CMAKE_SOURCE_DIR}/../build/pb")
    file(MAKE_DIRECTORY ${protoc_out_dir})
    add_custom_command(
        OUTPUT "${proto_out_dir}/message.pb.cc" "${protoc_out_dir}/message.pb.h"
        COMMAND ${PROTOC_EXECUTABLE} --proto_path=${proto_path} --cpp_out=${protoc_out_dir} ${proto_files}
        DEPENDS ${proto_files}
        COMMENT "Running 'protoc' command..."
    )
    add_custom_target(pb ALL
        DEPENDS "${protoc_out_dir}/message.pb.cc" "${protoc_out_dir}/message.pb.h"
    )
endif()

# -----------------------------------------------------------------------------
# zlib
# -----------------------------------------------------------------------------
#[[set(zlib_target "zlib") # required by libi2pd
set(zlib_srcs zlib/adler32.c zlib/compress.c zlib/crc32.c zlib/deflate.c zlib/gzclose.c zlib/gzlib.c zlib/gzread.c zlib/gzwrite.c zlib/infback.c zlib/inffast.c zlib/inflate.c zlib/inftrees.c zlib/trees.c zlib/uncompr.c zlib/zutil.c)
add_library(${zlib_target} STATIC ${zlib_srcs})
target_include_directories(${zlib_target} PUBLIC zlib/)
set_target_properties(${zlib_target} PROPERTIES OUTPUT_NAME "z")
target_compile_options(${zlib_target} PUBLIC -Wno-implicit-function-declaration)

if(EXISTS "${CMAKE_SOURCE_DIR}/../build/libz.a")
    set(ZLIB_LIBRARY "${CMAKE_SOURCE_DIR}/../build/libz.a" CACHE FILEPATH "Custom zlib library" FORCE)
    set(ZLIB_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/zlib/" CACHE PATH "Custom zlib include dir" FORCE)
else()
    find_package(ZLIB)
endif()
]]
set(BUILD_SHARED_LIBS OFF CACHE BOOL "Build static libraries" FORCE) # used by i2pd, msgpack, and microReticulum

# -----------------------------------------------------------------------------
# i2pd
# -----------------------------------------------------------------------------
#[[# both WITH_BINARY and WITH_LIBRARY options should be ON by default
add_subdirectory(i2pd/build)
set_target_properties(libi2pd PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)
set_target_properties(libi2pdclient PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)
set_target_properties(libi2pdlang PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)
set_target_properties(i2pd PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)]]

# -----------------------------------------------------------------------------
# tor
# -----------------------------------------------------------------------------


# -----------------------------------------------------------------------------
# microReticulum
# -----------------------------------------------------------------------------
#[[set(RNS_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(RNS_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(RNS_BUILD_INTEROP OFF CACHE BOOL "" FORCE)
set(USTORE_USE_POSIXFS ON CACHE BOOL "" FORCE)
set(RNS_USE_PROVISIONING OFF CACHE BOOL "" FORCE)
if(RNS_DEBUG)
    set(RNS_DEBUG_MEMORY ON CACHE BOOL "" FORCE)
    set(RNS_SANITIZE ON CACHE BOOL "" FORCE)
endif()
set(FETCHCONTENT_BASE_DIR "${CMAKE_SOURCE_DIR}/../build/_deps"
    CACHE PATH "FetchContent base directory" FORCE)
add_subdirectory(microReticulum)
set_target_properties(microReticulum PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)
set_target_properties(CryptoLib PROPERTIES
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/../build"
)
if(RNS_DEBUG)
    #target_compile_definitions(microReticulum PRIVATE USTORE_ENABLE_LOG)
endif()]]

# cmake .
# make -j$(nproc)
