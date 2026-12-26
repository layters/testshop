# Offline escrow tests. Standalone so they build without Monero or Qt:
#   cmake -S tests/escrow -B build-escrow && cmake --build build-escrow && ctest --test-dir build-escrow -j4
cmake_minimum_required(VERSION 3.16)
project(neroshop_escrow_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

find_package(OpenSSL REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(Threads REQUIRED)

add_library(escrow_core STATIC
    ${ROOT}/src/core/market/escrow_envelope.cpp
    ${ROOT}/src/core/market/escrow_session.cpp
    ${ROOT}/src/core/market/escrow_session_adapter.cpp
    ${ROOT}/src/core/market/order_seal.cpp
    ${ROOT}/src/core/crypto/rsa.cpp
    ${ROOT}/src/core/crypto/sha256.cpp
    ${ROOT}/src/core/tools/base64.cpp)
target_include_directories(escrow_core PUBLIC ${ROOT}/src ${ROOT}/external/json/single_include ${ROOT}/external/fmt/include ${SQLite3_INCLUDE_DIRS})
target_compile_definitions(escrow_core PUBLIC FMT_HEADER_ONLY)
target_link_libraries(escrow_core PUBLIC OpenSSL::Crypto Threads::Threads ${SQLite3_LIBRARIES})

enable_testing()
# The databases of a test live in its own directory, so that tests can run side by side
function(escrow_test name program)
    file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run/${name})
    add_test(NAME ${name} COMMAND ${program} ${ARGN} WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/run/${name})
endfunction()

foreach(test ../escrow_session_test ../escrow_loss_test)
    get_filename_component(name ${test} NAME)
    add_executable(${name} ${test}.cpp)
    target_link_libraries(${name} PRIVATE escrow_core)
    escrow_test(${name} ${name})
endforeach()
