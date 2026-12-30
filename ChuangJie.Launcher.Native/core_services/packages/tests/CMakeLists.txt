set(CJ_PACKAGES_TEST_EXECUTABLE "cj_core_packages_tests")
set(CJ_PACKAGES_TEST_ROOT "${CMAKE_BINARY_DIR}/packages-test-runtime")
file(MAKE_DIRECTORY "${CJ_PACKAGES_TEST_ROOT}")

add_executable(${CJ_PACKAGES_TEST_EXECUTABLE}
    "packages_tests.cpp"
)

target_compile_features(${CJ_PACKAGES_TEST_EXECUTABLE} PRIVATE cxx_std_23)
target_link_libraries(${CJ_PACKAGES_TEST_EXECUTABLE} PRIVATE
    cj_core_packages
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(${CJ_PACKAGES_TEST_EXECUTABLE} PRIVATE /utf-8 /W4)
else()
    target_compile_options(${CJ_PACKAGES_TEST_EXECUTABLE} PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(NAME ${CJ_PACKAGES_TEST_EXECUTABLE}
    COMMAND ${CMAKE_COMMAND} -E env
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
        "CJ_PACKAGES_TEST_ROOT=${CJ_PACKAGES_TEST_ROOT}"
        $<TARGET_FILE:${CJ_PACKAGES_TEST_EXECUTABLE}>
    WORKING_DIRECTORY "${CJ_PACKAGES_TEST_ROOT}"
)
