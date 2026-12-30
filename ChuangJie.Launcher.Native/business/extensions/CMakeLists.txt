cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessExtensions VERSION 0.1.0 LANGUAGES CXX)
    include(CTest)
    set(CJ_EXTENSIONS_IS_TOP_LEVEL ON)
else()
    set(CJ_EXTENSIONS_IS_TOP_LEVEL OFF)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core)

set(CJ_EXTENSIONS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CJ_EXTENSIONS_INCLUDE_DIR "${CJ_EXTENSIONS_ROOT}/include")
set(CJ_EXTENSIONS_SOURCE_DIR "${CJ_EXTENSIONS_ROOT}/src")
set(CJ_EXTENSIONS_SIDECAR_PROJECT
    "${CJ_EXTENSIONS_ROOT}/sidecar/ChuangJie.Launcher.ExtensionHost.csproj")

option(CJ_EXTENSIONS_BUILD_SIDECAR "Build the managed extension host sidecar" ON)
if((CJ_EXTENSIONS_IS_TOP_LEVEL OR CJ_BUSINESS_STANDALONE) AND BUILD_TESTING)
    set(CJ_EXTENSIONS_TESTS_DEFAULT ON)
else()
    set(CJ_EXTENSIONS_TESTS_DEFAULT OFF)
endif()
option(CJ_EXTENSIONS_BUILD_TESTS "Build isolated extension host tests" ${CJ_EXTENSIONS_TESTS_DEFAULT})

add_library(ChuangJie.Launcher.Business.Extensions STATIC
    "${CJ_EXTENSIONS_INCLUDE_DIR}/cj/business/extensions/extension_manager.hpp"
    "${CJ_EXTENSIONS_SOURCE_DIR}/extension_manager.cpp"
)
add_library(cj::business::extensions ALIAS ChuangJie.Launcher.Business.Extensions)

target_compile_features(ChuangJie.Launcher.Business.Extensions PUBLIC cxx_std_23)
target_include_directories(ChuangJie.Launcher.Business.Extensions
    PUBLIC
        $<BUILD_INTERFACE:${CJ_EXTENSIONS_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(ChuangJie.Launcher.Business.Extensions PUBLIC Qt6::Core)
set_target_properties(ChuangJie.Launcher.Business.Extensions PROPERTIES
    AUTOMOC ON
    AUTOUIC OFF
    AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Business.Extensions PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ChuangJie.Launcher.Business.Extensions PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(CJ_EXTENSIONS_HOST_EXECUTABLE "")
if(CJ_EXTENSIONS_BUILD_SIDECAR)
    find_program(DOTNET_EXECUTABLE dotnet REQUIRED)
    set(CJ_EXTENSIONS_SIDECAR_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/sidecar")
    set(CJ_EXTENSIONS_SIDECAR_OBJ_DIR "${CMAKE_CURRENT_BINARY_DIR}/obj/ExtensionHost")
    set(CJ_EXTENSIONS_SIDECAR_PACKAGES_DIR "${CMAKE_CURRENT_BINARY_DIR}/packages")
    set(CJ_EXTENSIONS_HOST_EXECUTABLE
        "${CJ_EXTENSIONS_SIDECAR_OUTPUT_DIR}/ChuangJie.Launcher.ExtensionHost.exe")
    set(CJ_EXTENSIONS_CORE_PROJECT "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.Core/ChuangJie.Launcher.Core.csproj")

    add_custom_command(
        OUTPUT "${CJ_EXTENSIONS_HOST_EXECUTABLE}"
        COMMAND "${DOTNET_EXECUTABLE}" build "${CJ_EXTENSIONS_SIDECAR_PROJECT}"
            --configuration Release
            --output "${CJ_EXTENSIONS_SIDECAR_OUTPUT_DIR}"
            --nologo
            --disable-build-servers
            "-p:BaseIntermediateOutputPath=${CJ_EXTENSIONS_SIDECAR_OBJ_DIR}/"
            "-p:RestorePackagesPath=${CJ_EXTENSIONS_SIDECAR_PACKAGES_DIR}"
        DEPENDS
            "${CJ_EXTENSIONS_SIDECAR_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/sidecar/Program.cs"
            "${CJ_EXTENSIONS_ROOT}/sidecar/ExtensionSession.cs"
            "${CJ_EXTENSIONS_ROOT}/sidecar/JsonLineTransport.cs"
            "${CJ_EXTENSIONS_CORE_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.Core/Extensions.cs"
            "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.Core/Models.cs"
        VERBATIM
    )
    add_custom_target(ChuangJie.Launcher.ExtensionHost ALL
        DEPENDS "${CJ_EXTENSIONS_HOST_EXECUTABLE}"
    )
endif()

if(CJ_EXTENSIONS_BUILD_TESTS)
    if(NOT CJ_EXTENSIONS_BUILD_SIDECAR)
        message(FATAL_ERROR "CJ_EXTENSIONS_BUILD_TESTS requires CJ_EXTENSIONS_BUILD_SIDECAR")
    endif()

    enable_testing()

    set(CJ_EXTENSIONS_SAMPLE_PROJECT
        "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.SampleExtension/ChuangJie.Launcher.SampleExtension.csproj")
    set(CJ_EXTENSIONS_SAMPLE_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/fixtures/sample")
    set(CJ_EXTENSIONS_SAMPLE_DLL
        "${CJ_EXTENSIONS_SAMPLE_OUTPUT_DIR}/ChuangJie.Launcher.SampleExtension.dll")
    add_custom_command(
        OUTPUT "${CJ_EXTENSIONS_SAMPLE_DLL}"
        COMMAND "${DOTNET_EXECUTABLE}" build "${CJ_EXTENSIONS_SAMPLE_PROJECT}"
            --configuration Release
            --output "${CJ_EXTENSIONS_SAMPLE_OUTPUT_DIR}"
            --nologo
            --disable-build-servers
            "-p:BaseIntermediateOutputPath=${CMAKE_CURRENT_BINARY_DIR}/obj/SampleExtension/"
            "-p:RestorePackagesPath=${CJ_EXTENSIONS_SIDECAR_PACKAGES_DIR}"
        DEPENDS
            "${CJ_EXTENSIONS_SAMPLE_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.SampleExtension/SampleModule.cs"
            "${CJ_EXTENSIONS_CORE_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.Core/Extensions.cs"
        VERBATIM
    )
    add_custom_target(ChuangJie.Launcher.Extensions.SampleFixture
        DEPENDS "${CJ_EXTENSIONS_SAMPLE_DLL}"
    )

    set(CJ_EXTENSIONS_FIXTURE_PROJECT
        "${CJ_EXTENSIONS_ROOT}/tests/fixture/ChuangJie.Launcher.Extensions.Fixture.csproj")
    set(CJ_EXTENSIONS_FIXTURE_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/fixtures/extension-fixture")
    set(CJ_EXTENSIONS_FIXTURE_DLL
        "${CJ_EXTENSIONS_FIXTURE_OUTPUT_DIR}/ChuangJie.Launcher.Extensions.Fixture.dll")
    add_custom_command(
        OUTPUT "${CJ_EXTENSIONS_FIXTURE_DLL}"
        COMMAND "${DOTNET_EXECUTABLE}" build "${CJ_EXTENSIONS_FIXTURE_PROJECT}"
            --configuration Release
            --output "${CJ_EXTENSIONS_FIXTURE_OUTPUT_DIR}"
            --nologo
            --disable-build-servers
            "-p:BaseIntermediateOutputPath=${CMAKE_CURRENT_BINARY_DIR}/obj/ExtensionFixture/"
            "-p:RestorePackagesPath=${CJ_EXTENSIONS_SIDECAR_PACKAGES_DIR}"
        DEPENDS
            "${CJ_EXTENSIONS_FIXTURE_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/tests/fixture/FixtureModule.cs"
            "${CJ_EXTENSIONS_CORE_PROJECT}"
            "${CJ_EXTENSIONS_ROOT}/../../../ChuangJie.Launcher.Core/Extensions.cs"
        VERBATIM
    )
    add_custom_target(ChuangJie.Launcher.Extensions.FixtureExtension
        DEPENDS "${CJ_EXTENSIONS_FIXTURE_DLL}"
    )

    set(CJ_EXTENSIONS_TEST_DATA_ROOT "${CMAKE_CURRENT_BINARY_DIR}/test-data")
    file(MAKE_DIRECTORY "${CJ_EXTENSIONS_TEST_DATA_ROOT}")
    add_executable(ChuangJie.Launcher.Business.Extensions.Tests
        "${CJ_EXTENSIONS_ROOT}/tests/extensions_tests.cpp"
    )
    add_dependencies(ChuangJie.Launcher.Business.Extensions.Tests
        ChuangJie.Launcher.ExtensionHost
        ChuangJie.Launcher.Extensions.SampleFixture
        ChuangJie.Launcher.Extensions.FixtureExtension
    )
    target_link_libraries(ChuangJie.Launcher.Business.Extensions.Tests PRIVATE
        ChuangJie.Launcher.Business.Extensions
        Qt6::Core
    )
    target_compile_features(ChuangJie.Launcher.Business.Extensions.Tests PRIVATE cxx_std_23)
    target_compile_definitions(ChuangJie.Launcher.Business.Extensions.Tests PRIVATE
        CJ_EXTENSIONS_TEST_HOST="${CJ_EXTENSIONS_HOST_EXECUTABLE}"
        CJ_EXTENSIONS_TEST_SAMPLE_DLL="${CJ_EXTENSIONS_SAMPLE_DLL}"
        CJ_EXTENSIONS_TEST_FIXTURE_DLL="${CJ_EXTENSIONS_FIXTURE_DLL}"
        CJ_EXTENSIONS_TEST_ROOT="${CJ_EXTENSIONS_TEST_DATA_ROOT}"
    )
    set_target_properties(ChuangJie.Launcher.Business.Extensions.Tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    if(MSVC)
        target_compile_options(ChuangJie.Launcher.Business.Extensions.Tests PRIVATE /utf-8 /W4 /permissive-)
    else()
        target_compile_options(ChuangJie.Launcher.Business.Extensions.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    add_test(
        NAME ChuangJie.Launcher.Business.Extensions.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Launcher.Business.Extensions.Tests>
        WORKING_DIRECTORY "${CJ_EXTENSIONS_TEST_DATA_ROOT}"
    )
    set_tests_properties(ChuangJie.Launcher.Business.Extensions.Tests PROPERTIES TIMEOUT 180)
endif()

include(GNUInstallDirs)
install(TARGETS ChuangJie.Launcher.Business.Extensions
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY "${CJ_EXTENSIONS_INCLUDE_DIR}/cj"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
if(CJ_EXTENSIONS_BUILD_SIDECAR)
    install(DIRECTORY "${CJ_EXTENSIONS_SIDECAR_OUTPUT_DIR}/"
        DESTINATION "${CMAKE_INSTALL_BINDIR}/extension-host"
    )
endif()
