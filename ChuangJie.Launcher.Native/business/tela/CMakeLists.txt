cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessTela VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)
find_package(Qt6ZlibPrivate 6.12.1 REQUIRED)

add_library(ChuangJie.Launcher.Business.Tela STATIC
    include/cj/business/tela/tela_service.hpp
    src/tela_policy.cpp
    src/tela_http.cpp
    src/tela_process.cpp
    src/tela_server.cpp
    src/tela_service_impl.cpp
    src/tela_zip.cpp
    src/tela_zip.hpp
    src/tela_update.cpp
)
add_library(cj::business::tela ALIAS ChuangJie.Launcher.Business.Tela)

target_include_directories(ChuangJie.Launcher.Business.Tela
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(ChuangJie.Launcher.Business.Tela
    PUBLIC Qt6::Core Qt6::Network
    PRIVATE Qt6::ZlibPrivate
)
target_compile_features(ChuangJie.Launcher.Business.Tela PUBLIC cxx_std_23)

if(MSVC)
    target_compile_options(ChuangJie.Launcher.Business.Tela PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(ChuangJie.Launcher.Business.Tela PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    include(CTest)
endif()

if(BUILD_TESTING AND (CJ_BUSINESS_STANDALONE OR CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR))
    add_executable(ChuangJie.Launcher.Business.Tela.Tests tests/tela_tests.cpp)
    target_link_libraries(ChuangJie.Launcher.Business.Tela.Tests
        PRIVATE ChuangJie.Launcher.Business.Tela Qt6::Core Qt6::Network Qt6::ZlibPrivate
    )
    target_compile_features(ChuangJie.Launcher.Business.Tela.Tests PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(ChuangJie.Launcher.Business.Tela.Tests PRIVATE /utf-8 /W4)
    else()
        target_compile_options(ChuangJie.Launcher.Business.Tela.Tests PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(
        NAME ChuangJie.Launcher.Business.Tela.Tests
        COMMAND ${CMAKE_COMMAND} -E env
            "PATH=$<TARGET_FILE_DIR:Qt6::Core>;$ENV{PATH}"
            $<TARGET_FILE:ChuangJie.Launcher.Business.Tela.Tests>
    )
    set_tests_properties(ChuangJie.Launcher.Business.Tela.Tests PROPERTIES TIMEOUT 180)
endif()

include(GNUInstallDirs)
install(TARGETS ChuangJie.Launcher.Business.Tela
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY include/cj
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
