cmake_minimum_required(VERSION 3.21)

project(ChuangJieConfigSchemaFixture LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core)

add_executable(ChuangJie.ConfigSchema.Tests
    config_schema_tests.cpp
    ../../src/config_schema.cpp
    ../../src/config_schema.hpp
)
target_include_directories(ChuangJie.ConfigSchema.Tests PRIVATE
    ../../src
)
target_link_libraries(ChuangJie.ConfigSchema.Tests PRIVATE Qt6::Core)

if(MSVC)
    target_compile_options(ChuangJie.ConfigSchema.Tests PRIVATE /utf-8 /W4)
else()
    target_compile_options(ChuangJie.ConfigSchema.Tests PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_test(
        NAME ChuangJie.ConfigSchema.Tests
        COMMAND cmake -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.ConfigSchema.Tests>
    )
endif()
