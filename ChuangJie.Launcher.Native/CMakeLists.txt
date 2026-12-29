cmake_minimum_required(VERSION 3.21)

project(ChuangJieLauncherNative VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_NATIVE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/include")
set(CJ_NATIVE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")

add_library(ChuangJie.Launcher.Native SHARED
    "${CJ_NATIVE_INCLUDE_DIR}/chuangjie_launcher_native.h"
    "${CJ_NATIVE_SOURCE_DIR}/launcher_native.cpp"
    "${CJ_NATIVE_SOURCE_DIR}/launch_service.cpp"
    "${CJ_NATIVE_SOURCE_DIR}/launch_service.h"
    "${CJ_NATIVE_SOURCE_DIR}/process_runner.cpp"
    "${CJ_NATIVE_SOURCE_DIR}/process_runner.h"
    "${CJ_NATIVE_SOURCE_DIR}/network_transport.cpp"
    "${CJ_NATIVE_SOURCE_DIR}/network_transport.hpp"
)

if(EXISTS "${CJ_NATIVE_SOURCE_DIR}/config_schema.cpp"
   AND EXISTS "${CJ_NATIVE_SOURCE_DIR}/config_schema.hpp")
    target_sources(ChuangJie.Launcher.Native PRIVATE "${CJ_NATIVE_SOURCE_DIR}/config_schema.cpp")
    target_compile_definitions(ChuangJie.Launcher.Native PRIVATE CJ_NATIVE_HAS_CONFIG_SCHEMA)
endif()

target_compile_definitions(ChuangJie.Launcher.Native PRIVATE CHUANGJIE_LAUNCHER_NATIVE_BUILD)
target_link_libraries(ChuangJie.Launcher.Native PRIVATE Qt6::Core Qt6::Network)
if(WIN32)
    target_link_libraries(ChuangJie.Launcher.Native PRIVATE Winhttp Iphlpapi Ws2_32)
endif()
target_include_directories(ChuangJie.Launcher.Native
    PUBLIC
        $<BUILD_INTERFACE:${CJ_NATIVE_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:include>
)
set_target_properties(ChuangJie.Launcher.Native PROPERTIES
    OUTPUT_NAME "ChuangJie.Launcher.Native"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Native PRIVATE /utf-8 /W4)
else()
    target_compile_options(ChuangJie.Launcher.Native PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    find_program(DOTNET_EXECUTABLE dotnet REQUIRED)
    set(CJ_PROCESS_FIXTURE_PROJECT
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/process_fixture/ChuangJie.Launcher.ProcessFixture.csproj")
    set(CJ_PROCESS_FIXTURE_EXECUTABLE
        "${CMAKE_BINARY_DIR}/process-fixture/ChuangJie.Launcher.ProcessFixture.exe")
    add_custom_command(
        OUTPUT "${CJ_PROCESS_FIXTURE_EXECUTABLE}"
        COMMAND "${DOTNET_EXECUTABLE}" build "${CJ_PROCESS_FIXTURE_PROJECT}"
            --configuration Release
            --output "${CMAKE_BINARY_DIR}/process-fixture"
            --nologo
        DEPENDS
            "${CJ_PROCESS_FIXTURE_PROJECT}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/process_fixture/Program.cs"
        VERBATIM
    )
    add_custom_target(ChuangJie.Launcher.ProcessFixture DEPENDS "${CJ_PROCESS_FIXTURE_EXECUTABLE}")

    add_executable(ChuangJie.Launcher.Native.Tests
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/native_tests.cpp"
    )
    add_dependencies(ChuangJie.Launcher.Native.Tests ChuangJie.Launcher.ProcessFixture)
    target_link_libraries(ChuangJie.Launcher.Native.Tests PRIVATE
        ChuangJie.Launcher.Native
        Qt6::Core
        Qt6::Network
    )
    target_compile_features(ChuangJie.Launcher.Native.Tests PRIVATE cxx_std_23)
    target_include_directories(ChuangJie.Launcher.Native.Tests PRIVATE "${CJ_NATIVE_INCLUDE_DIR}")
    set_target_properties(ChuangJie.Launcher.Native.Tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    if(MSVC)
        target_compile_options(ChuangJie.Launcher.Native.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Launcher.Native.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_test(
        NAME ChuangJie.Launcher.Native.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Launcher.Native.Tests>
            "${CJ_PROCESS_FIXTURE_EXECUTABLE}"
    )
endif()

include(GNUInstallDirs)
install(TARGETS ChuangJie.Launcher.Native
    RUNTIME DESTINATION "."
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(FILES "${CJ_NATIVE_INCLUDE_DIR}/chuangjie_launcher_native.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
