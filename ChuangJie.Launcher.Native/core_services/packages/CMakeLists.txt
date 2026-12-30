if(NOT TARGET Qt6::Core OR NOT TARGET Qt6::Network)
    find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)
endif()

if(NOT DEFINED CJ_CORE_NATIVE_ROOT)
    set(CJ_CORE_NATIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    set(CJ_CORE_NATIVE_SRC "${CJ_CORE_NATIVE_ROOT}/src")
    set(CJ_CORE_NATIVE_INCLUDE "${CJ_CORE_NATIVE_ROOT}/include")
endif()

if(NOT TARGET cj_core_platform)
    add_library(cj_core_platform INTERFACE)
    target_include_directories(cj_core_platform INTERFACE
        "${CJ_CORE_NATIVE_INCLUDE}"
        "${CJ_CORE_NATIVE_SRC}"
    )
    target_link_libraries(cj_core_platform INTERFACE Qt6::Core Qt6::Network)
endif()

if(NOT TARGET cj_core_network)
    add_library(cj_core_network INTERFACE)
    target_link_libraries(cj_core_network INTERFACE cj_core_platform)
endif()

add_library(cj_core_packages STATIC
    "include/cj/core/packages.hpp"
    "src/packages_service.cpp"
    "src/tool_archive.hpp"
)

target_compile_features(cj_core_packages PUBLIC cxx_std_23)
target_include_directories(cj_core_packages PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(cj_core_packages PUBLIC
    cj_core_platform
    cj_core_network
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_packages PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_packages PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
