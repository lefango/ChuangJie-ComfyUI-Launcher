add_library(cj_core_repositories STATIC
    include/cj/core/repositories.hpp
    src/filesystem_support.cpp
    src/filesystem_support.hpp
    src/git_service.cpp
    src/kernel_service.cpp
    src/kernel_service.hpp
    src/plugin_service.cpp
    src/plugin_service.hpp
    src/repositories.cpp
    src/repository_internal.hpp
    src/repository_support.cpp
)

target_include_directories(cj_core_repositories
    PUBLIC
        "${CMAKE_CURRENT_SOURCE_DIR}/include"
)

target_link_libraries(cj_core_repositories
    PUBLIC
        cj_core_platform
        Qt6::Core
        Qt6::Network
)

if(MSVC)
    target_compile_options(cj_core_repositories PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_core_repositories PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
