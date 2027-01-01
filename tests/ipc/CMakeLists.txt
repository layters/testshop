# The connection between neroshop and neroshopd, with a slow stand-in for the daemon. Linux, no Monero or Qt:
#   cmake -S tests/ipc -B build-ipc && cmake --build build-ipc && ctest --test-dir build-ipc --output-on-failure
cmake_minimum_required(VERSION 3.16)
project(neroshop_ipc_test CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

find_package(Protobuf REQUIRED)
find_package(Threads REQUIRED)

# The sources include ../../../../build/pb/message.pb.h, so they get the same directories here
set(COPY ${CMAKE_CURRENT_BINARY_DIR}/copy)
file(MAKE_DIRECTORY ${COPY}/build/pb)
file(COPY ${ROOT}/src DESTINATION ${COPY})
add_custom_command(OUTPUT ${COPY}/build/pb/message.pb.cc ${COPY}/build/pb/message.pb.h
    COMMAND protobuf::protoc --cpp_out=${COPY}/build/pb -I ${ROOT}/proto ${ROOT}/proto/message.proto DEPENDS ${ROOT}/proto/message.proto)

enable_testing()
add_library(ipc_client STATIC ${COPY}/src/core/protocol/transport/client.cpp ${COPY}/build/pb/message.pb.cc)
target_include_directories(ipc_client PUBLIC ${COPY}/src ${COPY}/build/pb ${ROOT}/external/json/single_include ${ROOT}/external/fmt/include ${Protobuf_INCLUDE_DIRS})
target_compile_definitions(ipc_client PUBLIC FMT_HEADER_ONLY NEROSHOP_USE_SYSTEM_SOCKETS NEROSHOP_USE_PROTOBUF)
target_link_libraries(ipc_client PUBLIC protobuf::libprotobuf Threads::Threads)
add_executable(late_answer_test late_answer_test.cpp)
target_link_libraries(late_answer_test PRIVATE ipc_client)
add_test(NAME late_answer COMMAND late_answer_test)

# Exercise the daemon's real accept loop without starting a DHT node. Use a
# kernel-assigned loopback port and tell the test when listen has succeeded.
file(READ "${COPY}/src/daemon/main.cpp" daemon)
string(FIND "${daemon}" "void ipc_session(" start)
string(FIND "${daemon}" "void dht_server(" end)
math(EXPR length "${end} - ${start}")
string(SUBSTRING "${daemon}" ${start} ${length} ipc)
string(REPLACE "NEROSHOP_IPC_DEFAULT_PORT" "0" ipc "${ipc}")
string(REPLACE "server.listen();" "CHECK(server.listen()); node.listening(server);" ipc "${ipc}")
file(WRITE "${COPY}/src/ipc.inc" "${ipc}")

add_executable(status_capacity_test status_capacity_test.cpp ${COPY}/src/gui/value_loader.cpp
    ${COPY}/src/core/protocol/transport/server.cpp)
target_link_libraries(status_capacity_test PRIVATE ipc_client)
add_test(NAME status_capacity COMMAND status_capacity_test)
add_test(NAME status_busy COMMAND status_capacity_test --busy)
set_tests_properties(status_capacity status_busy PROPERTIES TIMEOUT 30)
