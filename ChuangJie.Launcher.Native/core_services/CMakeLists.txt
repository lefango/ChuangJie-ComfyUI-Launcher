cmake_minimum_required(VERSION 3.21)

project(ChuangJieCoreServices VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_CORE_NATIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(CJ_CORE_NATIVE_SRC "${CJ_CORE_NATIVE_ROOT}/src")
set(CJ_CORE_NATIVE_INCLUDE "${CJ_CORE_NATIVE_ROOT}/include")

# This target is the private implementation half of the integration build.
# The Native SHARED target must remove the same four translation units from its
# source list and link this library instead; never link the SHARED target back
# into cj_core_platform.
add_library(cj_core_platform STATIC
    "${CJ_CORE_NATIVE_SRC}/config_schema.cpp"
    "${CJ_CORE_NATIVE_SRC}/config_schema.hpp"
    "${CJ_CORE_NATIVE_SRC}/process_runner.cpp"
    "${CJ_CORE_NATIVE_SRC}/process_runner.h"
    "${CJ_CORE_NATIVE_SRC}/process_tree.hpp"
    "${CJ_CORE_NATIVE_SRC}/launch_service.cpp"
    "${CJ_CORE_NATIVE_SRC}/launch_service.h"
    "${CJ_CORE_NATIVE_SRC}/network_transport.cpp"
    "${CJ_CORE_NATIVE_SRC}/network_transport.hpp"
)

target_include_directories(cj_core_platform
    PUBLIC
        "${CJ_CORE_NATIVE_INCLUDE}"
        "${CJ_CORE_NATIVE_SRC}"
)

target_link_libraries(cj_core_platform
    PUBLIC
        Qt6::Core
        Qt6::Network
)

if(WIN32)
    target_link_libraries(cj_core_platform PUBLIC Winhttp Iphlpapi Ws2_32)
endif()

target_compile_definitions(cj_core_platform PRIVATE CJ_NATIVE_HAS_CONFIG_SCHEMA)

if(MSVC)
    target_compile_options(cj_core_platform PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_platform PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(CJ_CORE_SERVICE_MODULES
    network
    repositories
    packages
    environment
    launch
)

foreach(module IN LISTS CJ_CORE_SERVICE_MODULES)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${module}/CMakeLists.txt")
        message(FATAL_ERROR "Missing required core service module: ${module}")
    endif()
    add_subdirectory("${module}")
endforeach()

add_subdirectory("repositories/composition")
add_subdirectory("bootstrap")
