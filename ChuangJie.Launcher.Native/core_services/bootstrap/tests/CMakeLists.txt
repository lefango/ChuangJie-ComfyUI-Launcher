add_executable(cj_core_bootstrap_tests
    bootstrap_tests.cpp
)

target_compile_features(cj_core_bootstrap_tests PRIVATE cxx_std_23)
target_include_directories(cj_core_bootstrap_tests PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../src"
)
target_link_libraries(cj_core_bootstrap_tests PRIVATE
    cj_core_bootstrap
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_bootstrap_tests PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_bootstrap_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(
    NAME cj_core_bootstrap.tests
    COMMAND ${CMAKE_COMMAND} -E env
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
        $<TARGET_FILE:cj_core_bootstrap_tests>
)
set_tests_properties(cj_core_bootstrap.tests PROPERTIES
    TIMEOUT 900
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
)
