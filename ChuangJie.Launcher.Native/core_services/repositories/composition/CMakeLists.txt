add_library(cj_core_composition STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../include/cj/core/repositories_composition.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/repository_composition.cpp"
)

target_compile_features(cj_core_composition PUBLIC cxx_std_23)
target_include_directories(cj_core_composition PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/../include"
)
target_link_libraries(cj_core_composition
    PUBLIC
        cj_core_repositories
        Qt6::Core
        Qt6::Network
    PRIVATE
        cj_core_packages
        cj_core_environment
        cj_core_launch
)

if(MSVC)
    target_compile_options(cj_core_composition PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_composition PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
