add_library(cj_core_bootstrap STATIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include/cj/core/bootstrap.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap_filesystem.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap_filesystem.hpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/bootstrap_service.cpp"
)

target_compile_features(cj_core_bootstrap PUBLIC cxx_std_23)
target_include_directories(cj_core_bootstrap PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_link_libraries(cj_core_bootstrap
    PUBLIC
        cj_core_composition
        cj_core_environment
        cj_core_launch
        cj_core_packages
        Qt6::Core
        Qt6::Network
)

if(WIN32)
    target_link_libraries(cj_core_bootstrap PRIVATE Advapi32)
endif()

if(MSVC)
    target_compile_options(cj_core_bootstrap PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_bootstrap PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
