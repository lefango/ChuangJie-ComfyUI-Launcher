cmake_minimum_required(VERSION 3.21)

project(ChuangJie.Launcher.Qt VERSION 1.0.0 LANGUAGES CXX)

if(NOT WIN32 OR NOT MSVC OR NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "ChuangJie.Launcher.Qt production host requires Windows x64 and MSVC.")
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)

set(CJ_QT_BUILD_TESTING "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
add_subdirectory(
    "${CMAKE_CURRENT_SOURCE_DIR}/../ChuangJie.Launcher.Native"
    "${CMAKE_CURRENT_BINARY_DIR}/native"
    EXCLUDE_FROM_ALL
)
set(BUILD_TESTING "${CJ_QT_BUILD_TESTING}")
unset(CJ_QT_BUILD_TESTING)

set(WEBVIEW2_SDK_ROOT "" CACHE PATH "Root of the Microsoft.Web.WebView2 NuGet package")
if(NOT WEBVIEW2_SDK_ROOT AND DEFINED ENV{WEBVIEW2_SDK_ROOT})
    set(WEBVIEW2_SDK_ROOT "$ENV{WEBVIEW2_SDK_ROOT}")
endif()
if(NOT EXISTS "${WEBVIEW2_SDK_ROOT}/build/native/include/WebView2.h"
   OR NOT EXISTS "${WEBVIEW2_SDK_ROOT}/build/native/x64/WebView2LoaderStatic.lib")
    message(FATAL_ERROR "WebView2 x64 SDK files were not found under ${WEBVIEW2_SDK_ROOT}. Set WEBVIEW2_SDK_ROOT to the installed package.")
endif()

qt_standard_project_setup(REQUIRES 6.12)

qt_add_executable(ChuangJie.Launcher.Qt
    main.cpp
    NativeLauncherBackend.hpp
    NativeLauncherBackend.cpp
    ../prototypes/launcher-canvas/CanvasHost.cpp
    ../prototypes/launcher-canvas/CanvasHost.hpp
    ../prototypes/launcher-canvas/CanvasPolicy.cpp
    ../prototypes/launcher-canvas/CanvasPolicy.hpp
)

qt_add_qml_module(ChuangJie.Launcher.Qt
    URI ChuangJie.Launcher
    VERSION 1.0
    SOURCES
        LauncherAdapter.hpp
        LauncherAdapter.cpp
        LauncherBackend.hpp
        LauncherProtocol.hpp
        LauncherProtocol.cpp
        MockLauncherBackend.hpp
        MockLauncherBackend.cpp
    QML_FILES
        qml/Main.qml
        qml/DashboardPage.qml
        qml/LogsPage.qml
        qml/NavRail.qml
        qml/SettingsPage.qml
        qml/Theme.qml
)

add_dependencies(ChuangJie.Launcher.Qt ChuangJie.Launcher.Native)

target_include_directories(ChuangJie.Launcher.Qt
    PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../prototypes/launcher-canvas"
        "${WEBVIEW2_SDK_ROOT}/build/native/include"
)

target_include_directories(ChuangJie.Launcher.Qt
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}
)

target_link_libraries(ChuangJie.Launcher.Qt
    PRIVATE
        Qt6::Core
        Qt6::Gui
        Qt6::Qml
        Qt6::Quick
        Qt6::QuickControls2
        "${WEBVIEW2_SDK_ROOT}/build/native/x64/WebView2LoaderStatic.lib"
        user32
        ole32
        shell32
)

target_compile_features(ChuangJie.Launcher.Qt PRIVATE cxx_std_23)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Qt PRIVATE /utf-8 /W4)
else()
    target_compile_options(ChuangJie.Launcher.Qt PRIVATE -Wall -Wextra -Wpedantic)
endif()

set_target_properties(ChuangJie.Launcher.Qt PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

if(BUILD_TESTING)
    find_package(Qt6 6.12.1 REQUIRED COMPONENTS Test)
    target_sources(ChuangJie.Launcher.Qt PRIVATE
        tests/LauncherSmoke.cpp
        tests/LauncherSmoke.hpp
    )
    target_link_libraries(ChuangJie.Launcher.Qt PRIVATE Qt6::Test)
    target_compile_definitions(ChuangJie.Launcher.Qt PRIVATE CHUANGJIE_LAUNCHER_QT_ENABLE_SMOKE)
    add_test(
        NAME ChuangJie.Launcher.Qt.Smoke
        COMMAND ${CMAKE_COMMAND} -E env
            "QT_QPA_PLATFORM=offscreen" "QT_QUICK_CONTROLS_STYLE=Basic"
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            "QT_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../plugins"
            "QML2_IMPORT_PATH=$<TARGET_FILE_DIR:Qt6::Core>/../qml"
            $<TARGET_FILE:ChuangJie.Launcher.Qt> --smoke -o "$<TARGET_FILE_DIR:ChuangJie.Launcher.Qt>/smoke-output.txt,txt"
    )
    set_tests_properties(ChuangJie.Launcher.Qt.Smoke PROPERTIES
        TIMEOUT 30
    )
endif()

