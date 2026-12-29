cmake_minimum_required(VERSION 3.21)

project(ChuangJie.Launcher.Qt VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(CTest)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2)

qt_standard_project_setup(REQUIRES 6.12)

qt_add_executable(ChuangJie.Launcher.Qt
    main.cpp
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
            $<TARGET_FILE:ChuangJie.Launcher.Qt> --smoke -o "$<TARGET_FILE_DIR:ChuangJie.Launcher.Qt>/smoke-output.txt,txt"
    )
    set_tests_properties(ChuangJie.Launcher.Qt.Smoke PROPERTIES
        TIMEOUT 30
    )
endif()

