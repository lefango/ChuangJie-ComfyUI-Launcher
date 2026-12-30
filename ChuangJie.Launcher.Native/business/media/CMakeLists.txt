cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessMedia VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core)

add_library(ChuangJie.Launcher.Business.Media STATIC
    include/cj/business/media/media_library.hpp
    src/media_library.cpp
)
add_library(cj::business::media ALIAS ChuangJie.Launcher.Business.Media)

target_include_directories(ChuangJie.Launcher.Business.Media
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(ChuangJie.Launcher.Business.Media PUBLIC Qt6::Core)
target_compile_features(ChuangJie.Launcher.Business.Media PUBLIC cxx_std_23)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Business.Media PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ChuangJie.Launcher.Business.Media PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
endif()

if(BUILD_TESTING AND (CJ_BUSINESS_STANDALONE OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR))
    add_executable(ChuangJie.Launcher.Business.Media.Tests tests/media_tests.cpp)
    target_link_libraries(ChuangJie.Launcher.Business.Media.Tests PRIVATE ChuangJie.Launcher.Business.Media Qt6::Core)
    target_compile_features(ChuangJie.Launcher.Business.Media.Tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(ChuangJie.Launcher.Business.Media.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Launcher.Business.Media.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(
        NAME ChuangJie.Launcher.Business.Media.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Launcher.Business.Media.Tests>
    )
    set_tests_properties(ChuangJie.Launcher.Business.Media.Tests PROPERTIES TIMEOUT 120)
endif()

include(GNUInstallDirs)
install(TARGETS ChuangJie.Launcher.Business.Media
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/cj
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
