# Tests of the escrow wallet layer. Standalone: not part of the neroshop build.
# Links against an already built shared libmonero-cpp.
#   cmake -S tests/escrow_wallet -B build/escrow_wallet && cmake --build build/escrow_wallet
cmake_minimum_required(VERSION 3.16)
project(escrow_wallet_test CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
option(FILE_TEST_ONLY "Only build the test that needs no monero" OFF)

find_package(OpenSSL REQUIRED)
add_executable(multisig_file_test multisig_file_test.cpp "${ROOT}/src/core/wallet/monero/multisig_file.cpp")
target_include_directories(multisig_file_test PRIVATE "${ROOT}/src")
target_link_libraries(multisig_file_test PRIVATE OpenSSL::Crypto)
if(FILE_TEST_ONLY)
    return()
endif()

set(MONERO_CPP "${ROOT}/external/monero-cpp" CACHE PATH "monero-cpp source")
set(MONERO_CPP_LIBRARY "${MONERO_CPP}/build/libmonero-cpp.so" CACHE FILEPATH "built libmonero-cpp")
set(MONERO "${MONERO_CPP}/external/monero-project")
if(NOT EXISTS "${MONERO_CPP_LIBRARY}")
    message(FATAL_ERROR "Build monero-cpp first: ${MONERO_CPP_LIBRARY} is missing")
endif()
find_package(Boost 1.62 REQUIRED COMPONENTS chrono date_time filesystem program_options regex serialization system thread)
find_package(Threads REQUIRED)

add_executable(escrow_wallet_test escrow_wallet_test.cpp
    "${ROOT}/src/core/wallet/monero/multisig_file.cpp" "${ROOT}/src/core/wallet/monero/multisig_wallet.cpp")
# same definitions as monero-cpp, so that shared structs have the same layout
target_compile_definitions(escrow_wallet_test PRIVATE BOOST_UUID_DISABLE_ALIGNMENT HAVE_HIDAPI)
target_include_directories(escrow_wallet_test PRIVATE "${ROOT}/src"
    "${MONERO_CPP}/include" "${MONERO_CPP}/src"
    "${MONERO}/contrib/epee/include" "${MONERO}/external" "${MONERO}/external/easylogging++"
    "${MONERO}/external/rapidjson/include" "${MONERO}/src" "${MONERO}/src/wallet" "${MONERO}/src/wallet/api"
    "${MONERO}/src/hardforks" "${MONERO}/src/crypto" "${MONERO}/src/crypto/crypto_ops_builder/include"
    "${MONERO_CPP}/external/libsodium/include/sodium")
target_link_libraries(escrow_wallet_test PRIVATE "${MONERO_CPP_LIBRARY}"
    Boost::chrono Boost::date_time Boost::filesystem Boost::program_options Boost::regex
    Boost::serialization Boost::system Boost::thread
    OpenSSL::SSL OpenSSL::Crypto Threads::Threads sodium ${CMAKE_DL_LIBS})
