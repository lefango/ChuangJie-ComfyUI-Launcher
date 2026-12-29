cmake_minimum_required(VERSION 3.21)
project(LauncherCanvasQtWebEngineCheck VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)
qt_standard_project_setup(REQUIRES 6.12)

qt_add_executable(LauncherCanvasQtWebEngineCheck main.cpp)
qt_add_qml_module(LauncherCanvasQtWebEngineCheck
    URI LauncherCanvasQtWebEngineCheck
    VERSION 1.0
    QML_FILES Main.qml
)
target_link_libraries(LauncherCanvasQtWebEngineCheck PRIVATE
    Qt6::Core Qt6::Gui Qt6::Qml Qt6::Quick Qt6::QuickControls2
)
set_target_properties(LauncherCanvasQtWebEngineCheck PROPERTIES WIN32_EXECUTABLE FALSE)
if(MSVC)
    target_compile_options(LauncherCanvasQtWebEngineCheck PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(LauncherCanvasQtWebEngineCheck PRIVATE -Wall -Wextra -Wpedantic)
endif()
