add_executable(cj_core_composition_tests
    composition_tests.cpp
)

target_compile_features(cj_core_composition_tests PRIVATE cxx_std_23)
target_link_libraries(cj_core_composition_tests PRIVATE
    cj_core_composition
    Qt6::Core
    Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_composition_tests PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_composition_tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_test(
    NAME cj_core_composition.tests
    COMMAND ${CMAKE_COMMAND} -E env
        "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
        $<TARGET_FILE:cj_core_composition_tests>
)
set_tests_properties(cj_core_composition.tests PROPERTIES TIMEOUT 600)
