cmake_minimum_required(VERSION 3.21)
project(LauncherCanvasHost VERSION 0.1.0 LANGUAGES CXX)

if(NOT WIN32)
    message(FATAL_ERROR "LauncherCanvasHost requires Windows WebView2.")
endif()
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.12)

set(WEBVIEW2_SDK_ROOT "" CACHE PATH "Root of the Microsoft.Web.WebView2 NuGet package")
if(NOT WEBVIEW2_SDK_ROOT AND DEFINED ENV{WEBVIEW2_SDK_ROOT})
    set(WEBVIEW2_SDK_ROOT "$ENV{WEBVIEW2_SDK_ROOT}")
endif()
if(NOT WEBVIEW2_SDK_ROOT)
    set(WEBVIEW2_SDK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../.runtime/packages/microsoft.web.webview2/1.0.4443.33")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8 OR NOT MSVC)
    message(FATAL_ERROR "LauncherCanvasHost requires the Qt 6.12.1 MSVC x64 kit and an MSVC x64 developer environment.")
endif()
if(NOT EXISTS "${WEBVIEW2_SDK_ROOT}/build/native/include/WebView2.h"
   OR NOT EXISTS "${WEBVIEW2_SDK_ROOT}/build/native/x64/WebView2LoaderStatic.lib")
    message(FATAL_ERROR "WebView2 x64 SDK files were not found under ${WEBVIEW2_SDK_ROOT}. Run tools/bootstrap-webview2-sdk.ps1 or set WEBVIEW2_SDK_ROOT.")
endif()

qt_add_executable(LauncherCanvasHost
    main.cpp
    CanvasHost.cpp
    CanvasHost.hpp
    CanvasPolicy.cpp
    CanvasPolicy.hpp
)
qt_add_qml_module(LauncherCanvasHost
    URI LauncherCanvas
    VERSION 1.0
    QML_FILES qml/Main.qml
)
target_include_directories(LauncherCanvasHost PRIVATE "${WEBVIEW2_SDK_ROOT}/build/native/include")
target_link_libraries(LauncherCanvasHost PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
    "${WEBVIEW2_SDK_ROOT}/build/native/x64/WebView2LoaderStatic.lib"
    user32 ole32 shell32
)
target_compile_features(LauncherCanvasHost PRIVATE cxx_std_23)
if(MSVC)
    target_compile_options(LauncherCanvasHost PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(LauncherCanvasHost PRIVATE -Wall -Wextra -Wpedantic)
endif()
set_target_properties(LauncherCanvasHost PROPERTIES
    WIN32_EXECUTABLE TRUE
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
)

include(CTest)
if(BUILD_TESTING)
    get_filename_component(QT_RUNTIME_ROOT "${Qt6_DIR}/../../.." ABSOLUTE)
    add_test(NAME LauncherCanvasHostPolicy
        COMMAND "${CMAKE_COMMAND}" -E env
            "PATH=${QT_RUNTIME_ROOT}/bin;$ENV{PATH}"
            "QT_PLUGIN_PATH=${QT_RUNTIME_ROOT}/plugins"
            "QML2_IMPORT_PATH=${QT_RUNTIME_ROOT}/qml"
            "QT_QPA_PLATFORM=offscreen"
            "$<TARGET_FILE:LauncherCanvasHost>" --smoke
    )
endif()
