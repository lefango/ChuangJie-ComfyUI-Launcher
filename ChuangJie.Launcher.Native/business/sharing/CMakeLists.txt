cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessSharing VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_SHARING_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CJ_SHARING_INCLUDE_DIR "${CJ_SHARING_ROOT}/include")
set(CJ_SHARING_SOURCE_DIR "${CJ_SHARING_ROOT}/src")

add_library(cj_business_sharing STATIC
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_store.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/zip_writer.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_relay.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_tunnel.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_preview.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_http_server.hpp"
    "${CJ_SHARING_INCLUDE_DIR}/cj/business/sharing/share_service.hpp"
    "${CJ_SHARING_SOURCE_DIR}/share_store.cpp"
    "${CJ_SHARING_SOURCE_DIR}/zip_writer.cpp"
    "${CJ_SHARING_SOURCE_DIR}/share_relay.cpp"
    "${CJ_SHARING_SOURCE_DIR}/share_tunnel.cpp"
    "${CJ_SHARING_SOURCE_DIR}/share_preview.cpp"
    "${CJ_SHARING_SOURCE_DIR}/share_http_server.cpp"
    "${CJ_SHARING_SOURCE_DIR}/share_service.cpp"
)
add_library(cj::business::sharing ALIAS cj_business_sharing)

target_compile_features(cj_business_sharing PUBLIC cxx_std_23)
target_link_libraries(cj_business_sharing PUBLIC Qt6::Core Qt6::Network)
target_include_directories(cj_business_sharing
    PUBLIC
        $<BUILD_INTERFACE:${CJ_SHARING_INCLUDE_DIR}>
        $<INSTALL_INTERFACE:include>
)
set_target_properties(cj_business_sharing PROPERTIES
    AUTOMOC ON
    AUTOUIC OFF
    AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(MSVC)
    target_compile_options(cj_business_sharing PRIVATE /utf-8 /W4 /permissive-)
    target_link_libraries(cj_business_sharing PRIVATE bcrypt crypt32)
else()
    target_compile_options(cj_business_sharing PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
endif()

option(CJ_SHARING_BUILD_COMPAT "Build the Windows share password compatibility helper" ${WIN32})
if(CJ_SHARING_BUILD_COMPAT)
    find_program(CJ_SHARING_DOTNET dotnet REQUIRED)
    set(CJ_SHARING_COMPAT_DIR "${CMAKE_CURRENT_BINARY_DIR}/share-protector")
    set(CJ_SHARING_COMPAT_EXE "${CJ_SHARING_COMPAT_DIR}/ChuangJie.Launcher.ShareProtector.exe")
    set(CJ_SHARING_COMPAT_PROJECT "${CJ_SHARING_ROOT}/compat/ChuangJie.Launcher.ShareProtector.csproj")
    add_custom_command(OUTPUT "${CJ_SHARING_COMPAT_EXE}"
        COMMAND "${CJ_SHARING_DOTNET}" build "${CJ_SHARING_COMPAT_PROJECT}"
            --configuration Release --output "${CJ_SHARING_COMPAT_DIR}" --disable-build-servers --nologo
            "-p:BaseIntermediateOutputPath=${CMAKE_CURRENT_BINARY_DIR}/obj/ShareProtector/"
        DEPENDS "${CJ_SHARING_COMPAT_PROJECT}" "${CJ_SHARING_ROOT}/compat/Program.cs"
        VERBATIM)
    add_custom_target(ChuangJie.Launcher.ShareProtector ALL DEPENDS "${CJ_SHARING_COMPAT_EXE}")
    add_dependencies(cj_business_sharing ChuangJie.Launcher.ShareProtector)
endif()

if(BUILD_TESTING AND (CJ_BUSINESS_STANDALONE OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR))
    add_executable(ChuangJie.Business.Sharing.Tests
        "${CJ_SHARING_ROOT}/tests/share_tests.cpp"
    )
    target_link_libraries(ChuangJie.Business.Sharing.Tests PRIVATE cj_business_sharing)
    if(CJ_SHARING_BUILD_COMPAT)
        target_compile_definitions(ChuangJie.Business.Sharing.Tests PRIVATE
            CJ_SHARING_TEST_COMPAT="${CJ_SHARING_COMPAT_EXE}")
    endif()
    target_compile_features(ChuangJie.Business.Sharing.Tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(ChuangJie.Business.Sharing.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Business.Sharing.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    set_target_properties(ChuangJie.Business.Sharing.Tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    )
    add_test(
        NAME ChuangJie.Business.Sharing.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Business.Sharing.Tests>
            "--static-dir=${CJ_SHARING_ROOT}/../../../ChuangJie.Launcher.App/share"
    )
    set_tests_properties(ChuangJie.Business.Sharing.Tests PROPERTIES TIMEOUT 240)
endif()

include(GNUInstallDirs)
if(CJ_SHARING_BUILD_COMPAT)
    install(DIRECTORY "${CJ_SHARING_COMPAT_DIR}/" DESTINATION "${CMAKE_INSTALL_BINDIR}/share-protector")
endif()
install(TARGETS cj_business_sharing
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY "${CJ_SHARING_INCLUDE_DIR}/cj"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
