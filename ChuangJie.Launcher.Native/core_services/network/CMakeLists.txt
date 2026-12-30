add_library(cj_core_network INTERFACE)

# The transport implementation is compiled once by cj_core_platform; this module
# target exposes that contract to repositories, packages and environment without
# duplicating the translation unit.
target_link_libraries(cj_core_network INTERFACE cj_core_platform)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
