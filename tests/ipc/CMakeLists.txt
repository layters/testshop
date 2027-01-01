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
add_executable(late_answer_test late_answer_test.cpp ${COPY}/src/core/protocol/transport/client.cpp ${COPY}/build/pb/message.pb.cc)
target_include_directories(late_answer_test PRIVATE ${COPY}/src ${COPY}/build/pb ${ROOT}/external/json/single_include ${ROOT}/external/fmt/include ${Protobuf_INCLUDE_DIRS})
target_compile_definitions(late_answer_test PRIVATE FMT_HEADER_ONLY NEROSHOP_USE_SYSTEM_SOCKETS NEROSHOP_USE_PROTOBUF)
target_link_libraries(late_answer_test PRIVATE protobuf::libprotobuf Threads::Threads)
add_test(NAME late_answer COMMAND late_answer_test)
