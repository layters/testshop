# Offline order signing/encryption tests. Standalone so they build without Monero or Qt:
#   cmake -S tests/order_seal -B build-order && cmake --build build-order && ctest --test-dir build-order
cmake_minimum_required(VERSION 3.16)
project(neroshop_order_seal_test CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

find_package(OpenSSL REQUIRED)

enable_testing()
add_executable(order_seal_test
    order_seal_test.cpp
    ${ROOT}/src/core/market/order_seal.cpp
    ${ROOT}/src/core/crypto/rsa.cpp
    ${ROOT}/src/core/tools/base64.cpp)
target_include_directories(order_seal_test PRIVATE ${ROOT}/src ${ROOT}/external/json/single_include ${ROOT}/external/fmt/include)
target_compile_definitions(order_seal_test PRIVATE FMT_HEADER_ONLY)
target_link_libraries(order_seal_test PRIVATE OpenSSL::Crypto)
add_test(NAME order_seal COMMAND order_seal_test)

add_executable(order_inbox_test order_inbox_test.cpp ${ROOT}/src/core/crypto/sha3.cpp)
target_include_directories(order_inbox_test PRIVATE ${ROOT}/src ${ROOT}/external/fmt/include)
target_compile_definitions(order_inbox_test PRIVATE FMT_HEADER_ONLY)
target_link_libraries(order_inbox_test PRIVATE OpenSSL::Crypto)
add_test(NAME order_inbox COMMAND order_inbox_test)

add_executable(checkout_test checkout_test.cpp)
target_include_directories(checkout_test PRIVATE ${ROOT}/src ${ROOT}/external/json/single_include)
add_test(NAME checkout COMMAND checkout_test)
