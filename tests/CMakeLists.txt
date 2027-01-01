cmake_minimum_required(VERSION 3.16 FATAL_ERROR)
project(test)

add_subdirectory(openalias)

set(NEROSHOP_ROOT ..)
set(NEROSHOP_SRC_DIR ${NEROSHOP_ROOT}/src)
set(NEROSHOP_CONSOLE_SRC_DIR ${NEROSHOP_SRC_DIR}/console)
set(NEROSHOP_CORE_SRC_DIR ${NEROSHOP_SRC_DIR}/core)
set(NEROSHOP_DAEMON_SRC_DIR ${NEROSHOP_SRC_DIR}/daemon)
set(NEROSHOP_GUI_SRC_DIR ${NEROSHOP_SRC_DIR}/gui)

set(NEROSHOP_PROTO_SRC_DIR ${NEROSHOP_ROOT}/build/pb)


set(neroshop_crypto_src 
    ${NEROSHOP_CORE_SRC_DIR}/crypto/rsa.cpp
    ${NEROSHOP_CORE_SRC_DIR}/crypto/sha256.cpp
    ${NEROSHOP_CORE_SRC_DIR}/crypto/sha3.cpp
)

set(neroshop_database_src 
    ${NEROSHOP_CORE_SRC_DIR}/database/database.cpp 
    ${NEROSHOP_CORE_SRC_DIR}/database/sqlite3/sqlite3.cpp
)

set(neroshop_market_src
    ${NEROSHOP_CORE_SRC_DIR}/market/cart.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/escrow.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/listing.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/order.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/order_seal.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/product.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/seller.cpp
    ${NEROSHOP_CORE_SRC_DIR}/market/user.cpp
)

set(neroshop_network_src 
    ${NEROSHOP_CORE_SRC_DIR}/network/sam_client.cpp
    ${NEROSHOP_CORE_SRC_DIR}/network/socks5_client.cpp
    ${NEROSHOP_CORE_SRC_DIR}/network/tor_manager.cpp
)

set(neroshop_price_src 
    ${NEROSHOP_CORE_SRC_DIR}/price_api/coincodex/coincodex.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/coingecko/coingecko.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/coinmarketcap/coinmarketcap.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/cointelegraph/cointelegraph.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/cryptorank/cryptorank.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/cryptowatch/cryptowatch.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/fawazahmed0/fawazahmed0.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/haveno/haveno.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/kraken/kraken.cpp
    ${NEROSHOP_CORE_SRC_DIR}/price_api/currency_converter.cpp
)

set(neroshop_protocol_src
    ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/file_piece_hasher.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/key_mapper.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/node.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/routing_table.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/serializer.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/json_rpc.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/msgpack.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/protobuf.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/transport/client.cpp
    ${NEROSHOP_CORE_SRC_DIR}/protocol/transport/server.cpp
)

set(neroshop_tools_src
    ${NEROSHOP_CORE_SRC_DIR}/tools/base64.cpp
    ${NEROSHOP_CORE_SRC_DIR}/tools/script.cpp
    ${NEROSHOP_CORE_SRC_DIR}/tools/timestamp.cpp
)

set(neroshop_wallet_src
    ${NEROSHOP_CORE_SRC_DIR}/wallet/wallet.cpp
    #[[${NEROSHOP_CORE_SRC_DIR}/wallet/monero/monero.cpp]]
)



set(neroshop_client_src ${neroshop_crypto_src} ${neroshop_database_src} ${neroshop_market_src} #[[${neroshop_network_src}]] ${neroshop_price_src} ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/file_piece_hasher.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/serializer.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/json_rpc.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/transport/client.cpp ${neroshop_tools_src} ${neroshop_wallet_src} ${NEROSHOP_CORE_SRC_DIR}/settings.cpp)
set(neroshop_daemon_src ${neroshop_proto_src} ${neroshop_crypto_src} ${neroshop_database_src} ${neroshop_network_src} ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/file_piece_hasher.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/key_mapper.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/node.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/p2p/routing_table.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/json_rpc.cpp #[[${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/lxmf.cpp]] ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/msgpack.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/rpc/protobuf.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/transport/client.cpp ${NEROSHOP_CORE_SRC_DIR}/protocol/transport/server.cpp ${NEROSHOP_CORE_SRC_DIR}/tools/base64.cpp ${NEROSHOP_CORE_SRC_DIR}/tools/timestamp.cpp)


set(neroshop_core_src 
    ${neroshop_crypto_src}
    ${neroshop_database_src} 
    ${neroshop_market_src}
    ${neroshop_network_src}
    ${neroshop_price_src}
    ${neroshop_protocol_src}
    ${neroshop_tools_src}
    ${neroshop_wallet_src}
)

set(neroshop_include_dir ${NEROSHOP_ROOT}/include ${NEROSHOP_ROOT}/src)
include_directories(${neroshop_include_dir})
link_directories(${NEROSHOP_ROOT}/build)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ..) # will output to build/ instead of build/test/

######################################
if(WIN32)
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Linux")
# Set compiler-specific flags
if ("${CMAKE_CXX_COMPILER_ID}" STREQUAL "Clang")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -w -fPIE -fPIC") #-w=ignores all warnings # Qt requires -fPIC
    message(STATUS "Building with clang")
else()
    message(STATUS "Building with gcc/g++")
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -no-pie -fPIC") # detach # Qt requires -fPIC
endif()
endif()

if(${CMAKE_SYSTEM_NAME} MATCHES "Darwin")
endif()

######################################
set(MONERO_ROOT_DIR "${NEROSHOP_ROOT}/external/monero-cpp/external/monero-project")
set(MONERO_SRC_DIR "${MONERO_ROOT_DIR}/src")

# header includes
include_directories("${MONERO_ROOT_DIR}/contrib/epee/include")
include_directories("${MONERO_ROOT_DIR}/external/")
include_directories("${MONERO_ROOT_DIR}/external/easylogging++")
include_directories("${MONERO_ROOT_DIR}/external/rapidjson/include")
include_directories("${MONERO_SRC_DIR}/")
include_directories("${MONERO_SRC_DIR}/wallet")
include_directories("${MONERO_SRC_DIR}/wallet/api")
include_directories("${MONERO_SRC_DIR}/crypto/crypto_ops_builder/include/")

set(EXTERNAL_LIBS_DIR ${NEROSHOP_ROOT}/monero-cpp/external-libs)
message(STATUS EXTERNAL_LIBS_DIR : ${EXTERNAL_LIBS_DIR})

######################################
# Extra libraries
if (APPLE)
  if (DEPENDS)
    list(APPEND EXTRA_LIBRARIES "-framework Foundation -framework IOKit -framework AppKit")
  else()
    find_library(COREFOUNDATION CoreFoundation)
    find_library(IOKIT IOKit)
    find_library(APPKIT AppKit)
    list(APPEND EXTRA_LIBRARIES ${IOKIT})
    list(APPEND EXTRA_LIBRARIES ${COREFOUNDATION})
    list(APPEND EXTRA_LIBRARIES ${APPKIT})
  endif()
endif()
if (WIN32)
  list(APPEND EXTRA_LIBRARIES setupapi)
endif()

message(STATUS EXTRA_LIBRARIES: ${EXTRA_LIBRARIES})

######################################
# Protobuf
include(FindProtobuf)
find_package(Protobuf)
message(STATUS "Protobuf lib: ${Protobuf_LIBRARY}, inc: ${Protobuf_INCLUDE_DIR}, protoc: ${Protobuf_PROTOC_EXECUTABLE}")
include_directories(${Protobuf_INCLUDE_DIR})

######################################
# LibUSB
find_library(usb_LIBRARY NAMES usb-1.0 libusb usb)
set(LibUSB_LIBRARIES ${usb_LIBRARY})

######################################
# Boost - sudo apt install libboost-dev, sudo apt-get install libboost-all-dev
set(Boost_NO_BOOST_CMAKE 1)
set(Boost_USE_MULTITHREADED ON)
set(Boost_COMPONENTS chrono date_time filesystem program_options regex serialization wserialization system thread)
find_package(Boost 1.58 QUIET COMPONENTS ${Boost_COMPONENTS})
# Remove 'system' if Boost 1.89+
if(Boost_VERSION_MAJOR LESS 1 OR (Boost_VERSION_MAJOR EQUAL 1 AND Boost_VERSION_MINOR GREATER_EQUAL 89))
    list(REMOVE_ITEM Boost_COMPONENTS system)
endif()
# Final REQUIRED find with corrected components
find_package(Boost 1.58 QUIET REQUIRED COMPONENTS ${Boost_COMPONENTS})
message(STATUS "Using Boost include dir at ${Boost_INCLUDE_DIR}")
add_definitions(-DBOOST_DISABLE_PRAGMA_MESSAGE)
add_definitions(-DBOOST_BIND_GLOBAL_PLACEHOLDERS) # to ignore warnings

######################################
# OpenSSL - sudo apt-get install libssl-dev
if (APPLE AND NOT IOS)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=x86-64 -fvisibility=default -std=c++11")
  if (NOT OPENSSL_ROOT_DIR)
      EXECUTE_PROCESS(COMMAND brew --prefix openssl
        OUTPUT_VARIABLE OPENSSL_ROOT_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    message(STATUS "Using OpenSSL found at ${OPENSSL_ROOT_DIR}")
  endif()
endif()

find_package(OpenSSL REQUIRED)
message(STATUS "Using OpenSSL include dir at ${OPENSSL_INCLUDE_DIR}")
include_directories(${OPENSSL_INCLUDE_DIR})

if(STATIC AND NOT IOS)
  if(UNIX)
    set(OPENSSL_LIBRARIES "${OPENSSL_LIBRARIES};${CMAKE_DL_LIBS};${CMAKE_THREAD_LIBS_INIT}")
  endif()
endif()

######################################
# libsodium
set(SODIUM_INCLUDE_DIR "${CMAKE_SOURCE_DIR}/external/monero-cpp/external/libsodium/include/sodium")
find_library(SODIUM_LIBRARY sodium REQUIRED)
message(STATUS "Using libsodium: ${SODIUM_LIBRARY}")

######################################
# HIDAPI - https://github.com/libusb/hidapi/releases / sudo apt-get install libhidapi-dev / sudo apt-get install libusb-1.0-0-dev, sudo apt-get install libudev-dev (libudev.h)
if(APPLE)
  include_directories(SYSTEM /usr/include/malloc)
  if(POLICY CMP0042)
    cmake_policy(SET CMP0042 NEW)
  endif()
endif()

if (APPLE AND NOT IOS)
  set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -march=x86-64 -fvisibility=default -std=c++11")
  if (NOT OPENSSL_ROOT_DIR)
      EXECUTE_PROCESS(COMMAND brew --prefix openssl
        OUTPUT_VARIABLE OPENSSL_ROOT_DIR
        OUTPUT_STRIP_TRAILING_WHITESPACE)
    message(STATUS "Using OpenSSL found at ${OPENSSL_ROOT_DIR}")
  endif()
endif()

find_package(HIDAPI)
if(HIDAPI_FOUND)
    message(STATUS "Using HIDAPI include dir at ${HIDAPI_INCLUDE_DIR}")
    add_definitions(-DHAVE_HIDAPI)
    include_directories(${HIDAPI_INCLUDE_DIR})
    link_directories(${LIBHIDAPI_LIBRARY_DIRS})
endif()
if(NOT HIDAPI_FOUND)
    message("HIDAPI libraries not found. Will manually set libraries.")
    if(${CMAKE_SYSTEM_NAME} MATCHES "Linux")
        set(UDEV_LIBRARY libudev.so)
        set(HIDAPI_LIBRARY ${UDEV_LIBRARY} libhidapi-libusb.so) # or libhidapi-hidraw.so # has to be dynamically linked or you'll get "undefined reference to `libusb_get_device_address'" error
    endif()
endif()

######################################
# Unbound
#[[find_package(Unbound)
if ("${UNBOUND_LIBRARIES}" MATCHES "libunbound")
  message(STATUS "Using libunbound: ${UNBOUND_LIBRARIES}")
  add_library(unbound SHARED IMPORTED)
  set_target_properties(unbound PROPERTIES IMPORTED_LOCATION
      ${UNBOUND_LIBRARIES})
endif()]]

######################################
# Monero
set(MONERO_BUILD_DIR "${MONERO_ROOT_DIR}/build/release" CACHE STRING "Monero project build directory")
message(STATUS "Using monero-project build: " ${MONERO_BUILD_DIR})
#[[
add_library(wallet STATIC IMPORTED)
set_target_properties(wallet PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/lib/libwallet.a)

# libwallet-crypto.a provides x86_64 asm for some wallet functions
if (EXISTS ${MONERO_BUILD_DIR}/src/crypto/wallet/libwallet-crypto.a)
  add_library(wallet_crypto_lib STATIC IMPORTED)
  set_target_properties(wallet_crypto_lib PROPERTIES IMPORTED_LOCATION
      ${MONERO_BUILD_DIR}/src/crypto/wallet/libwallet-crypto.a)
  set(wallet_crypto wallet_crypto_lib)
endif()

add_library(lmdb STATIC IMPORTED)
set_target_properties(lmdb PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/external/db_drivers/liblmdb/liblmdb.a)

add_library(epee STATIC IMPORTED)
set_target_properties(epee PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/contrib/epee/src/libepee.a)

add_library(rpc_base STATIC IMPORTED)
set_target_properties(rpc_base PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/rpc/librpc_base.a)

add_library(net STATIC IMPORTED)
set_target_properties(net PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/net/libnet.a)

add_library(hardforks STATIC IMPORTED)
set_target_properties(hardforks PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/hardforks/libhardforks.a)

add_library(easylogging STATIC IMPORTED)
set_target_properties(easylogging PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/external/easylogging++/libeasylogging.a)

add_library(cryptonote_core STATIC IMPORTED)
set_target_properties(cryptonote_core PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/cryptonote_core/libcryptonote_core.a)

    add_library(cryptonote_protocol STATIC IMPORTED)
set_target_properties(cryptonote_protocol PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/cryptonote_protocol/libcryptonote_protocol.a)

add_library(cryptonote_basic STATIC IMPORTED)
set_target_properties(cryptonote_basic PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/cryptonote_basic/libcryptonote_basic.a)

add_library(cryptonote_format_utils_basic STATIC IMPORTED)
set_target_properties(cryptonote_format_utils_basic PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/cryptonote_basic/libcryptonote_format_utils_basic.a)

add_library(mnemonics STATIC IMPORTED)
set_target_properties(mnemonics PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/mnemonics/libmnemonics.a)

add_library(common STATIC IMPORTED)
set_target_properties(common PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/common/libcommon.a)

add_library(cncrypto STATIC IMPORTED)
set_target_properties(cncrypto PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/crypto/libcncrypto.a)

add_library(ringct STATIC IMPORTED)
set_target_properties(ringct PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/ringct/libringct.a)

add_library(ringct_basic STATIC IMPORTED)
set_target_properties(ringct_basic PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/ringct/libringct_basic.a)

add_library(blockchain_db STATIC IMPORTED)
set_target_properties(blockchain_db PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/blockchain_db/libblockchain_db.a)

add_library(blocks STATIC IMPORTED)
set_target_properties(blocks PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/blocks/libblocks.a)

add_library(checkpoints STATIC IMPORTED)
set_target_properties(checkpoints PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/checkpoints/libcheckpoints.a)

add_library(device STATIC IMPORTED)
set_target_properties(device PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/device/libdevice.a)

add_library(device_trezor STATIC IMPORTED)
set_target_properties(device_trezor PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/device_trezor/libdevice_trezor.a)

add_library(multisig STATIC IMPORTED)
set_target_properties(multisig PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/multisig/libmultisig.a)

add_library(version STATIC IMPORTED)
set_target_properties(version PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/src/libversion.a)

add_library(randomx STATIC IMPORTED)
set_target_properties(randomx PROPERTIES IMPORTED_LOCATION
    ${MONERO_BUILD_DIR}/external/randomx/librandomx.a)
]]
######################################

set(monero_include_dirs ${MONERO_ROOT_DIR}/contrib/epee/include
    ${MONERO_ROOT_DIR}/external/
    ${MONERO_ROOT_DIR}/external/easylogging++
    ${MONERO_ROOT_DIR}/external/rapidjson/include
    ${MONERO_SRC_DIR}/
    ${MONERO_SRC_DIR}/wallet
    ${MONERO_SRC_DIR}/wallet/api
    ${MONERO_SRC_DIR}/hardforks
    ${MONERO_SRC_DIR}/crypto
    ${MONERO_SRC_DIR}/crypto/crypto_ops_builder/include/
    ${Protobuf_INCLUDE_DIR}
    ${Boost_INCLUDE_DIR}
    ${OPENSSL_INCLUDE_DIR}
    ${SODIUM_INCLUDE_DIR}
    #[[${CMAKE_CURRENT_SOURCE_DIR}/external/monero-cpp/external/openssl-sdk/include]]
    ${HIDAPI_INCLUDE_DIR}
    ${UNBOUND_INCLUDE_DIR}
)
set(monero_src wallet rpc_base net lmdb unbound easylogging cryptonote_core cryptonote_protocol cryptonote_basic cryptonote_format_utils_basic mnemonics ringct ringct_basic common blockchain_db blocks checkpoints device device_trezor cncrypto multisig version randomx epee hardforks ${wallet_crypto}
${UNBOUND_LIBRARIES} ${Boost_LIBRARIES} ${Protobuf_LIBRARY} ${Abseil_LIBRARY} ${LibUSB_LIBRARIES} ${OPENSSL_LIBRARIES} ${SODIUM_LIBRARY} ${HIDAPI_LIBRARY} ${EXTRA_LIBRARIES})

######################################
# monero-cpp (wrapper) v0.5.1 => v0.5.5 => v0.5.10 => v0.6.4 => v0.7.0
include_directories(${monero_include_dirs} ${NEROSHOP_ROOT}/external/monero-cpp/src/)
set(monero_cpp_src libmonero-cpp.a)#set(monero_cpp_src external/monero-cpp/src/utils/gen_utils.cpp external/monero-cpp/src/utils/monero_utils.cpp external/monero-cpp/src/daemon/monero_daemon_model.cpp external/monero-cpp/src/daemon/monero_daemon.cpp external/monero-cpp/src/wallet/monero_wallet_model.cpp external/monero-cpp/src/wallet/monero_wallet_keys.cpp external/monero-cpp/src/wallet/monero_wallet_full.cpp)

######################################
# libbcrypt (optional)
include_directories(${NEROSHOP_ROOT}/external/libbcrypt)
set(bcrypt_src libbcrypt.a)#set(bcrypt_src external/libbcrypt/crypt_blowfish/crypt_blowfish.c external/libbcrypt/crypt_blowfish/crypt_gensalt.c external/libbcrypt/crypt_blowfish/wrapper.c external/libbcrypt/bcrypt.c)

######################################
# sqlite3 (will be built-in/bundled with neroshop)
#[[find_package(SQLite3)
if(SQLite3_FOUND)
    message(STATUS "Using SQLite3: ${SQLite3_LIBRARY} (v${SQLite3_VERSION})")
    include_directories(${SQLite3_INCLUDE_DIRS})
    set(sqlite_src ${SQLite3_LIBRARY}) # or ${SQLite3_LIBRARIES}
endif()
if(NOT SQLite3_FOUND)
    include_directories(${NEROSHOP_ROOT}/external/sqlite)
    set(sqlite_src ${NEROSHOP_ROOT}/external/sqlite/sqlite3.c) # amalgamation - runs a bit faster
endif()]]
include_directories(${NEROSHOP_ROOT}/external/sqlite)
set(sqlite_src libsqlite3.a)#set(sqlite_src ${NEROSHOP_ROOT}/external/sqlite/sqlite3.c)

######################################
# QR-Code-generator
include_directories(${NEROSHOP_ROOT}/external/QR-Code-generator/cpp)
set(qr_code_generator_src libqrcodegen.a)#set(qr_code_generator_src ${NEROSHOP_ROOT}/external/QR-Code-generator/cpp/qrcodegen.cpp) # or ${NEROSHOP_ROOT}/external/QR-Code-generator/c/qrcodegen.c

######################################
# json
include_directories(${NEROSHOP_ROOT}/external/json/single_include)

######################################
# curl
find_package(CURL) # if curl is found on the system, use the system default shared library, otherwise use the curl that we've built from source
if(CURL_FOUND) 
    message(STATUS "Using CURL: ${CURL_LIBRARIES} (v${CURL_VERSION_STRING})")
    include_directories(${CURL_INCLUDE_DIRS})
    set(curl_src ${CURL_LIBRARIES})
endif()
if(NOT CURL_FOUND)
    include_directories(${NEROSHOP_ROOT}/external/curl/include ${NEROSHOP_ROOT}/external/curl/lib)
    set(curl_src ${NEROSHOP_ROOT}/external/curl/lib/.libs/libcurl.a)
    add_definitions(-DCURL_STATICLIB)
    set(CMAKE_CXX_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE} -lldap -llber -lnghttp2 -lpsl -lidn2 -lbrotlidec -lzstd -lrtmp") # for Arch (Manjaro) # https://stackoverflow.com/questions/68368557/linking-nghttp2-static-library#comment120830125_68368557
endif()

######################################
# willemt/raft (BSD and has zero dependencies)
include_directories(${NEROSHOP_ROOT}/external/raft/include)
set(raft_src libraft.a)#set(raft_src ${NEROSHOP_ROOT}/external/raft/src/raft_log.c ${NEROSHOP_ROOT}/external/raft/src/raft_node.c ${NEROSHOP_ROOT}/external/raft/src/raft_server.c ${NEROSHOP_ROOT}/external/raft/src/raft_server_properties.c)

######################################
# stduuid (header-only MIT library for generating uuids)
include_directories(${NEROSHOP_ROOT}/external/stduuid ${NEROSHOP_ROOT}/external/stduuid/catch ${NEROSHOP_ROOT}/external/stduuid/include)

######################################
# linenoise (BSD replacement for GNU readline)
include_directories(${NEROSHOP_ROOT}/external/linenoise)
set(linenoise_src liblinenoise.a)

######################################
# lua
include_directories(${NEROSHOP_ROOT}/external/lua/src) # v5.4.4
set(lua_src liblua.a)

######################################
# libi2pd (and i2pd_client)
include_directories(${NEROSHOP_ROOT}/external/i2pd/libi2pd ${NEROSHOP_ROOT}/external/i2pd/libi2pd_client)
set(i2pd_src libi2pd.a libi2pd_client.a)

######################################
# fmt
include_directories(${NEROSHOP_ROOT}/external/fmt/include) # v11.1.4
set(fmt_src libfmt.a)

######################################
# subprocess
include_directories(${NEROSHOP_ROOT}/external/subprocess.h)

######################################
# protoc-generated .pb.cc files
if(EXISTS "${NEROSHOP_PROTO_SRC_DIR}/message.pb.cc" AND NEROSHOP_USE_PROTOBUF)
    set(neroshop_proto_src ${NEROSHOP_PROTO_SRC_DIR}/message.pb.cc)
    message(STATUS "Found PB files: ${neroshop_proto_src}")
endif()

######################################
# All Tests go here...

# Encryption, Decryption, Signing, & Verifying tests by @yuriio147
set(test_sign_verify_yuriio147 "sign_verify_test_yuriio147")
add_executable(${test_sign_verify_yuriio147} sign_verify_test_yuriio147.cpp)
target_sources(${test_sign_verify_yuriio147} PUBLIC ${neroshop_crypto_src})
target_link_libraries(${test_sign_verify_yuriio147} ${monero_cpp_src} ${monero_src} ${fmt_src})

# Utility test
set(test_utility "utility_test")
add_executable(${test_utility} utility_test.cpp)
target_sources(${test_utility} PUBLIC ${neroshop_proto_src} ${neroshop_client_src})
target_link_libraries(${test_utility} #[[${i2pd_src}]] ${monero_cpp_src} ${sqlite_src} #[[${qrcodegen_src}]] ${curl_src} ${monero_src} #[[${zlib_src}]] ${fmt_src} ${lua_src} ${linenoise_src})
target_compile_definitions(${test_utility} PUBLIC NEROSHOP_DEBUG)
if(NEROSHOP_USE_PROTOBUF)
    target_compile_definitions(${test_utility} PUBLIC NEROSHOP_USE_PROTOBUF)
endif()

# UUID test
set(test_uuid "uuid_test")
add_executable(${test_uuid} uuid_test.cpp)

# Database test

# Encryption & Decryption test
set(test_encrypt_decrypt "encrypt_decrypt_test")
add_executable(${test_encrypt_decrypt} encrypt_decrypt_test.cpp)
target_sources(${test_encrypt_decrypt} PUBLIC ${neroshop_crypto_src})
target_link_libraries(${test_encrypt_decrypt} ${monero_cpp_src} ${monero_src} ${fmt_src})

# Signing & Verifying test
set(test_sign_verify "sign_verify_test")
add_executable(${test_sign_verify} sign_verify_test.cpp)
target_sources(${test_sign_verify} PUBLIC ${neroshop_crypto_src})
target_link_libraries(${test_sign_verify} ${monero_cpp_src} ${monero_src} ${fmt_src})

# haveno.markets price parsing test (offline)
add_executable(haveno_price_test haveno_price_test.cpp ${NEROSHOP_CORE_SRC_DIR}/price_api/haveno/haveno.cpp)
add_test(NAME haveno_price_test COMMAND haveno_price_test)
set_tests_properties(haveno_price_test PROPERTIES TIMEOUT 10)

# GUI test (Qt)
if(NEROSHOP_BUILD_GUI)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    set(CMAKE_AUTOUIC ON)
    set(test_gui_qt "gui_qt_test")
    add_executable(${test_gui_qt} main_window.ui main_window.cpp gui_qt_test.cpp)
    #target_sources(${test_gui_qt} PUBLIC ${neroshop_proto_src} ${NEROSHOP_GUI_SRC_DIR}/main.cpp ${NEROSHOP_GUI_SRC_DIR}/settings_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/wallet_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/user_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/image_loader.cpp ${NEROSHOP_GUI_SRC_DIR}/image_provider.cpp ${NEROSHOP_GUI_SRC_DIR}/wallet_qr_provider.cpp ${NEROSHOP_GUI_SRC_DIR}/currency_rate_provider.cpp ${NEROSHOP_GUI_SRC_DIR}/daemon_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/enum_wrapper.cpp ${NEROSHOP_GUI_SRC_DIR}/proxy_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/notification_manager.cpp ${NEROSHOP_GUI_SRC_DIR}/wallet_node_provider.cpp ${NEROSHOP_GUI_SRC_DIR}/backend.cpp]] ${neroshop_client_src})
    include_directories(#[[${test_gui_qt} ]] /usr/include/x86_64-linux-gnu/qt5/ /usr/include/x86_64-linux-gnu/qt5/QtWidgets/)
    target_include_directories(${test_gui_qt} PUBLIC #[[${CMAKE_CURRENT_SOURCE_DIR}/src/]] ${monero_include_dirs} ${monero_cpp_include_dir} ${sqlite_include_dir} ${json_include_dir} ${zlib_include_dir} #[[${i2pd_include_dirs}]] ${fmt_include_dir} ${lua_include_dir} ${qrcodegen_include_dir})
    target_link_libraries(${test_gui_qt} #[[${i2pd_src}]] ${monero_cpp_src} ${sqlite_src} ${qrcodegen_src} ${monero_src} #[[${zlib_src}]] ${fmt_src} ${lua_src})
    target_compile_definitions(${test_gui_qt} PUBLIC NEROSHOP_BUILD_GUI)
    target_compile_definitions(${test_gui_qt} PUBLIC NEROSHOP_DEBUG)
    if(NEROSHOP_USE_PROTOBUF)
        target_compile_definitions(${test_gui_qt} PUBLIC NEROSHOP_USE_PROTOBUF)
    endif()
endif()

# Search query test (Qt)
if(NEROSHOP_BUILD_GUI)
    set(test_search_query "search_query_test")
    add_executable(${test_search_query} search_query_test.cpp)
    target_include_directories(${test_search_query} PUBLIC ${sqlite_include_dir})
    target_link_libraries(${test_search_query} ${sqlite_src})
endif()

# Escrow test
set(test_escrow "escrow_test")
add_executable(${test_escrow} escrow.cpp)
set(neroshop_client_src_no_escrow ${neroshop_client_src})
list(REMOVE_ITEM neroshop_client_src_no_escrow "${NEROSHOP_CORE_SRC_DIR}/market/escrow.cpp" "${NEROSHOP_CORE_SRC_DIR}/market/escrow.hpp")
target_sources(${test_escrow} PUBLIC ${neroshop_proto_src} ${neroshop_client_src_no_escrow})
target_link_libraries(${test_escrow} ${monero_cpp_src} ${sqlite_src} ${curl_src} ${monero_src} ${fmt_src} ${lua_src})
if(NEROSHOP_USE_PROTOBUF)
    target_compile_definitions(${test_escrow} PUBLIC NEROSHOP_USE_PROTOBUF)
endif()

#[[
set(test_ "")
add_executable(${test_} .cpp ${neroshop__srcs})
target_link_libraries(${test_} ${monero_cpp_src} ${sqlite_src} ${qr_code_generator_src} ${curl_src} ${monero_src} ${fmt_src} ${lua_src})
]]

######################################
if(WIN32)
    set(winsock2_src ws2_32.lib) # -lglfw3 -lgdi32 -lopengl32 -limm32
    #target_link_libraries(${test_network} ${winsock2_src})
    #target_link_libraries(${test_network_uv} ${winsock2_src})
    #target_link_libraries(${test_} ${winsock2_src})
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)

    foreach(test_target
        ${test_utility}
        #${test_uuid}
        ${test_encrypt_decrypt}
        ${test_sign_verify}
        ${test_gui_qt}
        ${test_escrow}
        ${test_search_query}

        ${test_sign_verify_yuriio147}
        ${test_routing_table}
    )
        if(TARGET ${test_target})
            target_link_libraries(${test_target}
                Threads::Threads
                ${CMAKE_DL_LIBS}
                m
            )
        endif()
    endforeach()
endif()

# Qt
if(NEROSHOP_BUILD_GUI)
find_package(Qt5 COMPONENTS Widgets Qml Quick Gui Concurrent Network REQUIRED)
qt5_add_resources(neroshop_res ${NEROSHOP_ROOT}/qml.qrc)
if(Qt5_FOUND)
    message(STATUS "Using Qt5 Qt5::Widgets")
    target_link_libraries(${test_gui_qt} Qt5::Widgets Qt5::Qml Qt5::Quick Qt5::Gui Qt5::Concurrent)
    target_link_libraries(${test_search_query} Qt5::Core)
    target_compile_definitions(haveno_price_test PRIVATE NEROSHOP_USE_QT)
    target_link_libraries(haveno_price_test Qt5::Network)

    add_executable(price_source_test price_source_test.cpp
        ${NEROSHOP_CORE_SRC_DIR}/price_api/currency_converter.cpp
        ${NEROSHOP_GUI_SRC_DIR}/settings_manager.cpp
        ${NEROSHOP_GUI_SRC_DIR}/currency_rate_provider.cpp)
    target_compile_definitions(price_source_test PRIVATE NEROSHOP_USE_QT)
    target_link_libraries(price_source_test Qt5::Qml Qt5::Concurrent ${fmt_src})
    add_test(NAME price_source_test COMMAND price_source_test)
    set_tests_properties(price_source_test PROPERTIES TIMEOUT 10)
endif()
endif()
# refer to https://doc.qt.io/qt-5/cmake-get-started.html
