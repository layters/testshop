cmake_minimum_required(VERSION 3.16)
project(neroshop_listing_image_test LANGUAGES CXX)

# Configure this directory on its own. No wallet, daemon or graphics hardware needed.
enable_testing()
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt5 5.15 REQUIRED COMPONENTS Quick Qml Gui)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(Threads REQUIRED)
get_filename_component(ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.." ABSOLUTE)

add_library(image_test_common STATIC ${ROOT}/src/core/crypto/sha3.cpp)
target_compile_definitions(image_test_common PUBLIC NEROSHOP_USE_QT FMT_HEADER_ONLY)
target_include_directories(image_test_common PUBLIC ${ROOT}/src
    ${ROOT}/external/fmt/include ${ROOT}/external/json/single_include)
target_link_libraries(image_test_common PUBLIC Qt5::Gui OpenSSL::Crypto Threads::Threads)

add_executable(product_photo_test ../product_photo.cpp)
target_link_libraries(product_photo_test PRIVATE image_test_common)
if(MSVC)
    target_compile_options(product_photo_test PRIVATE /UNDEBUG)
else()
    target_compile_options(product_photo_test PRIVATE -UNDEBUG)
endif()
add_test(NAME product_photo COMMAND product_photo_test)

add_executable(listing_image_test
    listing_image.cpp
    images.qrc
    ${ROOT}/src/gui/image_provider.cpp
    ${ROOT}/src/gui/image_loader.cpp)
target_link_libraries(listing_image_test PRIVATE image_test_common Qt5::Quick Qt5::Qml)
add_test(NAME listing_image COMMAND listing_image_test)
set_tests_properties(listing_image product_photo PROPERTIES TIMEOUT 30)
