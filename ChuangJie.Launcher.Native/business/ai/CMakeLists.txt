cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessAi VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

add_library(ChuangJie.Launcher.Business.Ai STATIC
    include/cj/business/ai/ai_service.hpp
    src/ai_service.cpp
)
add_library(cj::business::ai ALIAS ChuangJie.Launcher.Business.Ai)

target_include_directories(ChuangJie.Launcher.Business.Ai
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(ChuangJie.Launcher.Business.Ai PUBLIC Qt6::Core Qt6::Network)
target_compile_features(ChuangJie.Launcher.Business.Ai PUBLIC cxx_std_23)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Business.Ai PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ChuangJie.Launcher.Business.Ai PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
endif()

if(BUILD_TESTING AND (CJ_BUSINESS_STANDALONE OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR))
    add_executable(ChuangJie.Launcher.Business.Ai.Tests tests/ai_tests.cpp)
    target_link_libraries(ChuangJie.Launcher.Business.Ai.Tests PRIVATE ChuangJie.Launcher.Business.Ai Qt6::Core Qt6::Network)
    target_compile_features(ChuangJie.Launcher.Business.Ai.Tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(ChuangJie.Launcher.Business.Ai.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Launcher.Business.Ai.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(
        NAME ChuangJie.Launcher.Business.Ai.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Launcher.Business.Ai.Tests>
    )
    set_tests_properties(ChuangJie.Launcher.Business.Ai.Tests PROPERTIES TIMEOUT 120)
endif()

include(GNUInstallDirs)
install(TARGETS ChuangJie.Launcher.Business.Ai
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/cj
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
