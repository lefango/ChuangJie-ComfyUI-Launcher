cmake_minimum_required(VERSION 3.21)

if(NOT TARGET Qt6::Core OR NOT TARGET Qt6::Network)
    find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)
endif()

if(NOT TARGET cj_core_platform)
    set(CJ_LAUNCH_NATIVE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")
    add_library(cj_core_platform STATIC
        "${CJ_LAUNCH_NATIVE_ROOT}/src/config_schema.cpp"
        "${CJ_LAUNCH_NATIVE_ROOT}/src/process_runner.cpp"
        "${CJ_LAUNCH_NATIVE_ROOT}/src/launch_service.cpp"
        "${CJ_LAUNCH_NATIVE_ROOT}/src/network_transport.cpp"
    )
    target_include_directories(cj_core_platform PUBLIC
        "${CJ_LAUNCH_NATIVE_ROOT}/include"
        "${CJ_LAUNCH_NATIVE_ROOT}/src"
    )
    target_link_libraries(cj_core_platform PUBLIC Qt6::Core Qt6::Network)
    if(WIN32)
        target_link_libraries(cj_core_platform PUBLIC Winhttp Iphlpapi Ws2_32)
    endif()
    if(MSVC)
        target_compile_options(cj_core_platform PRIVATE /utf-8 /W4)
    endif()
endif()

add_library(cj_core_launch STATIC
    "include/cj/core/launch.hpp"
    "src/launch_control.cpp"
    "src/launch_plan.cpp"
    "src/lora_environment_lease.hpp"
    "src/lora_environment_lease.cpp"
    "src/launch_internal.hpp"
)

target_compile_features(cj_core_launch PUBLIC cxx_std_23)
target_include_directories(cj_core_launch PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(cj_core_launch PUBLIC
    cj_core_platform
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_launch PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_launch PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    set(CJ_LAUNCH_TEST_ROOT "${CMAKE_BINARY_DIR}/test-tmp")
    file(MAKE_DIRECTORY "${CJ_LAUNCH_TEST_ROOT}")
    add_executable(cj_core_launch_fixture
        "tests/launch_fixture.cpp"
    )
    target_compile_features(cj_core_launch_fixture PRIVATE cxx_std_23)
    target_link_libraries(cj_core_launch_fixture PRIVATE
        Qt6::Core
        Qt6::Network
    )
    add_executable(cj_core_launch_lock_fixture
        "tests/lock_fixture.cpp"
    )
    target_compile_features(cj_core_launch_lock_fixture PRIVATE cxx_std_23)
    target_include_directories(cj_core_launch_lock_fixture PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(cj_core_launch_lock_fixture PRIVATE
        cj_core_launch
        Qt6::Core
        Qt6::Network
    )
    if(MSVC)
        target_compile_options(cj_core_launch_fixture PRIVATE /utf-8 /W4)
        target_compile_options(cj_core_launch_lock_fixture PRIVATE /utf-8 /W4)
    else()
        target_compile_options(cj_core_launch_fixture PRIVATE -Wall -Wextra -Wpedantic)
        target_compile_options(cj_core_launch_lock_fixture PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_executable(cj_core_launch_tests
        "tests/launch_tests.cpp"
    )
    target_compile_features(cj_core_launch_tests PRIVATE cxx_std_23)
    target_include_directories(cj_core_launch_tests PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/src"
    )
    target_link_libraries(cj_core_launch_tests PRIVATE
        cj_core_launch
        Qt6::Core
        Qt6::Network
    )
    if(MSVC)
        target_compile_options(cj_core_launch_tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(cj_core_launch_tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(
        NAME cj_core_launch_tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            "CJ_TEST_RUNTIME_ROOT=${CJ_LAUNCH_TEST_ROOT}"
            $<TARGET_FILE:cj_core_launch_tests>
        WORKING_DIRECTORY "${CJ_LAUNCH_TEST_ROOT}"
    )
    set_tests_properties(cj_core_launch_tests PROPERTIES TIMEOUT 120)
endif()
