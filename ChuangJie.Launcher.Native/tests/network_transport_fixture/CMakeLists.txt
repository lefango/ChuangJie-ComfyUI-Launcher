cmake_minimum_required(VERSION 3.21)

project(ChuangJieNetworkTransportTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_NATIVE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../..")
set(CJ_TEST_EXECUTABLE "ChuangJie.Launcher.Native.NetworkTests")

add_executable(${CJ_TEST_EXECUTABLE}
    "${CMAKE_CURRENT_LIST_DIR}/../network_transport_tests.cpp"
    "${CJ_NATIVE_ROOT}/src/network_transport.cpp"
)

target_include_directories(${CJ_TEST_EXECUTABLE} PRIVATE
    "${CJ_NATIVE_ROOT}/src"
    "${CMAKE_CURRENT_LIST_DIR}"
)
target_link_libraries(${CJ_TEST_EXECUTABLE} PRIVATE Qt6::Core Qt6::Network)

if(MSVC)
    target_compile_options(${CJ_TEST_EXECUTABLE} PRIVATE /utf-8 /W4)
else()
    target_compile_options(${CJ_TEST_EXECUTABLE} PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_test(NAME ${CJ_TEST_EXECUTABLE}
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:${CJ_TEST_EXECUTABLE}>
    )
endif()
