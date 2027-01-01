cmake_minimum_required(VERSION 3.16)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(OpenAliasTests LANGUAGES CXX)
    enable_testing()
    option(NEROSHOP_BUILD_GUI "Include the offline Qt tests" OFF)
endif()

set(src "${CMAKE_CURRENT_SOURCE_DIR}/../../src")
add_executable(openalias_test ../openalias_test.cpp ${src}/core/network/openalias.cpp)
target_include_directories(openalias_test PRIVATE ${src})
target_compile_features(openalias_test PRIVATE cxx_std_17)
add_test(NAME openalias_parser COMMAND openalias_test)

if(NEROSHOP_BUILD_GUI)
    find_package(Qt5 5.15 REQUIRED COMPONENTS Network Test QuickTest)
    set(CMAKE_AUTOMOC ON)
    add_executable(openalias_transport_test transport_test.cpp
        ${src}/gui/openalias_resolver.cpp ${src}/core/network/openalias.cpp)
    target_include_directories(openalias_transport_test PRIVATE ${src})
    target_compile_features(openalias_transport_test PRIVATE cxx_std_17)
    target_link_libraries(openalias_transport_test PRIVATE Qt5::Network Qt5::Test)
    add_test(NAME openalias_transport COMMAND openalias_transport_test)

    add_executable(openalias_dialog_test dialog_test.cpp)
    target_link_libraries(openalias_dialog_test PRIVATE Qt5::QuickTest)
    add_test(NAME openalias_dialog COMMAND openalias_dialog_test -input "${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(openalias_dialog PROPERTIES
        ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_QUICK_BACKEND=software")
endif()
