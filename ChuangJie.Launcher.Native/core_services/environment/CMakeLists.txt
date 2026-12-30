cmake_minimum_required(VERSION 3.21)

if(NOT TARGET Qt6::Core OR NOT TARGET Qt6::Network)
    find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)
endif()

if(NOT TARGET cj_core_platform)
    add_library(cj_core_platform INTERFACE)
    target_include_directories(cj_core_platform INTERFACE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../include"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../src"
    )
    target_link_libraries(cj_core_platform INTERFACE Qt6::Core Qt6::Network)
endif()

add_library(cj_core_environment STATIC
    "include/cj/core/environment.hpp"
    "src/environment_detail.hpp"
    "src/environment_detail.cpp"
    "src/environment_service.cpp"
)

target_compile_features(cj_core_environment PUBLIC cxx_std_23)
target_include_directories(cj_core_environment PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(cj_core_environment PUBLIC
    cj_core_platform
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_environment PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_environment PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    set(CJ_ENV_TEST_ROOT "${CMAKE_BINARY_DIR}/test-tmp")
    file(MAKE_DIRECTORY "${CJ_ENV_TEST_ROOT}")
    add_executable(cj_core_environment_tests
        "tests/environment_tests.cpp"
    )
    target_compile_features(cj_core_environment_tests PRIVATE cxx_std_23)
    target_link_libraries(cj_core_environment_tests PRIVATE
        cj_core_environment
        Qt6::Core
        Qt6::Network
    )
    if(MSVC)
        target_compile_options(cj_core_environment_tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(cj_core_environment_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(
        NAME cj_core_environment_tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            "CJ_TEST_RUNTIME_ROOT=${CJ_ENV_TEST_ROOT}"
            $<TARGET_FILE:cj_core_environment_tests>
        WORKING_DIRECTORY "${CJ_ENV_TEST_ROOT}"
    )
endif()
