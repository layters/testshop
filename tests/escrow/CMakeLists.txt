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
    ${ROOT}/src/core/market/escrow_controller.cpp
    ${ROOT}/src/core/market/direct_payment.cpp
    ${ROOT}/src/core/market/order_shipping.cpp
    ${ROOT}/src/core/market/escrow_envelope.cpp
    ${ROOT}/src/core/market/escrow_session.cpp
    ${ROOT}/src/core/market/escrow_session_adapter.cpp
    ${ROOT}/src/core/market/escrow_worker.cpp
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

foreach(test direct_test shipping_test shipping_worker_test orders_test adversarial_test flow_test latency_test ../escrow_session_test ../escrow_loss_test)
    get_filename_component(name ${test} NAME)
    if(NOT name MATCHES "^escrow_")
        set(name escrow_${name})
    endif()
    add_executable(${name} ${test}.cpp)
    target_link_libraries(${name} PRIVATE escrow_core)
    if(NOT name MATCHES "^escrow_(flow|latency)_test$")
        escrow_test(${name} ${name})
    endif()
endforeach()
# A power cut at every single step takes a while: split, together the parts cover all of them
foreach(part RANGE 1 8)
    escrow_test(escrow_flow_test_${part} escrow_flow_test ${part}/8)
endforeach()
# Everybody loses power again and again: 18 seeds are every ending with every rate of lost messages.
# Many more, by hand, in ranges that can run side by side in different directories: escrow_flow_test chaos 1000 1999
# A seed that fails: escrow_flow_test shrink <seed> prints the few power cuts that are enough
escrow_test(escrow_flow_test_chaos_1 escrow_flow_test chaos 0 17)
escrow_test(escrow_flow_test_chaos_2 escrow_flow_test chaos 18 35)
# Waiting times and request counts in simulated time; without `quick` it prints the whole table
escrow_test(escrow_latency_test escrow_latency_test quick)
