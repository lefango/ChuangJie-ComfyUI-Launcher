cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieBusinessModels VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_MODELS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CJ_MODELS_INCLUDE_DIR "${CJ_MODELS_ROOT}/include")
set(CJ_MODELS_SOURCE_DIR "${CJ_MODELS_ROOT}/src")

add_library(cj_business_models STATIC
    "${CJ_MODELS_INCLUDE_DIR}/cj/business/models/bridge.hpp"
    "${CJ_MODELS_INCLUDE_DIR}/cj/business/models/files.hpp"
    "${CJ_MODELS_INCLUDE_DIR}/cj/business/models/models.hpp"
    "${CJ_MODELS_INCLUDE_DIR}/cj/business/models/service.hpp"
    "${CJ_MODELS_SOURCE_DIR}/bridge.cpp"
    "${CJ_MODELS_SOURCE_DIR}/files.cpp"
    "${CJ_MODELS_SOURCE_DIR}/service.cpp"
)
add_library(cj::business::models ALIAS cj_business_models)

target_compile_features(cj_business_models PUBLIC cxx_std_23)
target_link_libraries(cj_business_models PUBLIC Qt6::Core Qt6::Network)
if(WIN32)
    target_link_libraries(cj_business_models PRIVATE Iphlpapi)
endif()
target_include_directories(cj_business_models
    PUBLIC
        $<BUILD_INTERFACE:${CJ_MODELS_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:include>
)
set_target_properties(cj_business_models PROPERTIES
    AUTOMOC OFF
    AUTOUIC OFF
    AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(MSVC)
    target_compile_options(cj_business_models PRIVATE /utf-8 /W4)
else()
    target_compile_options(cj_business_models PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
endif()

if(BUILD_TESTING AND (CJ_BUSINESS_STANDALONE OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR))
    find_package(Python3 COMPONENTS Interpreter)
    set(CJ_MODELS_TEST_EXECUTABLE "${CMAKE_BINARY_DIR}/bin/ChuangJie.Business.Models.Tests.exe")
    if(NOT WIN32)
        set(CJ_MODELS_TEST_EXECUTABLE "${CMAKE_BINARY_DIR}/bin/ChuangJie.Business.Models.Tests")
    endif()
    add_executable(ChuangJie.Business.Models.Tests
        "${CJ_MODELS_ROOT}/tests/models_tests.cpp"
    )
    target_link_libraries(ChuangJie.Business.Models.Tests PRIVATE cj_business_models)
    target_compile_features(ChuangJie.Business.Models.Tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(ChuangJie.Business.Models.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Business.Models.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(ChuangJie.Business.Models.Tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    if(Python3_Interpreter_FOUND)
        target_compile_definitions(ChuangJie.Business.Models.Tests PRIVATE
            CJ_MODELS_TEST_PYTHON="${Python3_EXECUTABLE}"
            CJ_MODELS_REPOSITORY_ROOT="${CMAKE_CURRENT_SOURCE_DIR}/../../.."
        )
    endif()
    add_test(
        NAME ChuangJie.Business.Models.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Business.Models.Tests>
    )
    set_tests_properties(ChuangJie.Business.Models.Tests PROPERTIES
        TIMEOUT 180
    )
    set(CJ_BRIDGE_FIXTURE_SOURCE "$ENV{CJ_BRIDGE_FIXTURE_SOURCE}" CACHE PATH
        "Read-only source tree of the installed Python lora service for isolated integration tests")
    if(CJ_BRIDGE_FIXTURE_SOURCE)
        find_package(Python3 REQUIRED COMPONENTS Interpreter)
        add_test(NAME ChuangJie.Business.Models.ProductionBridge
            COMMAND ${CMAKE_COMMAND} -E env
                "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
                "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/production_bridge.py"
                "${CJ_BRIDGE_FIXTURE_SOURCE}" $<TARGET_FILE:ChuangJie.Business.Models.Tests>)
        set_tests_properties(ChuangJie.Business.Models.ProductionBridge PROPERTIES TIMEOUT 180)
    endif()
endif()

include(GNUInstallDirs)
install(TARGETS cj_business_models
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY "${CJ_MODELS_INCLUDE_DIR}/cj"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
