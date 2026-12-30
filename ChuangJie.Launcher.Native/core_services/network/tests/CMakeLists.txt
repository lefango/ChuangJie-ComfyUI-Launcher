set(CJ_NETWORK_TEST_EXECUTABLE "cj_core_network_tests")

add_executable(${CJ_NETWORK_TEST_EXECUTABLE}
    "${CJ_CORE_NATIVE_ROOT}/tests/network_transport_tests.cpp"
)

target_include_directories(${CJ_NETWORK_TEST_EXECUTABLE} PRIVATE
    "${CJ_CORE_NATIVE_SRC}"
    "${CJ_CORE_NATIVE_ROOT}/tests/network_transport_fixture"
)

target_link_libraries(${CJ_NETWORK_TEST_EXECUTABLE} PRIVATE cj_core_network)

if(MSVC)
    target_compile_options(${CJ_NETWORK_TEST_EXECUTABLE} PRIVATE /utf-8 /W4)
else()
    target_compile_options(${CJ_NETWORK_TEST_EXECUTABLE} PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME ${CJ_NETWORK_TEST_EXECUTABLE}
    COMMAND ${CMAKE_COMMAND} -E env
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
        $<TARGET_FILE:${CJ_NETWORK_TEST_EXECUTABLE}>
)
