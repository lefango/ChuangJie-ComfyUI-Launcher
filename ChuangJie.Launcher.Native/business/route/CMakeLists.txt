cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusinessRoute VERSION 0.1.0 LANGUAGES CXX)
endif()

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 6.12.1 REQUIRED COMPONENTS Core Network)

set(CJ_ROUTE_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
set(CJ_ROUTE_INCLUDE_DIR "${CJ_ROUTE_ROOT}/include")
set(CJ_ROUTE_SOURCE_DIR "${CJ_ROUTE_ROOT}/src")
set(CJ_NATIVE_ROOT "${CJ_ROUTE_ROOT}/../..")

add_subdirectory("${CJ_ROUTE_ROOT}/../models" "${CMAKE_CURRENT_BINARY_DIR}/models")
add_subdirectory("${CJ_ROUTE_ROOT}/../media" "${CMAKE_CURRENT_BINARY_DIR}/media")
add_subdirectory("${CJ_ROUTE_ROOT}/../ai" "${CMAKE_CURRENT_BINARY_DIR}/ai")
add_subdirectory("${CJ_ROUTE_ROOT}/../tela" "${CMAKE_CURRENT_BINARY_DIR}/tela")
add_subdirectory("${CJ_ROUTE_ROOT}/../sharing" "${CMAKE_CURRENT_BINARY_DIR}/sharing")
add_subdirectory("${CJ_ROUTE_ROOT}/../extensions" "${CMAKE_CURRENT_BINARY_DIR}/extensions")

add_library(cj_business_route STATIC
    "${CJ_ROUTE_INCLUDE_DIR}/cj/business/route/business_router.hpp"
    "${CJ_ROUTE_SOURCE_DIR}/business_router_impl.hpp"
    "${CJ_ROUTE_SOURCE_DIR}/business_router.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_models.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_media.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_ai.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_tela.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_sharing.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_extensions.cpp"
    "${CJ_ROUTE_SOURCE_DIR}/route_api.cpp"
)
add_library(cj::business::route ALIAS cj_business_route)

target_compile_features(cj_business_route PUBLIC cxx_std_23)
target_include_directories(cj_business_route
    PUBLIC
        $<BUILD_INTERFACE:${CJ_ROUTE_INCLUDE_DIR}>
        $<BUILD_INTERFACE:${CJ_NATIVE_ROOT}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(cj_business_route
    PUBLIC
        cj::business::models
        cj::business::media
        cj::business::ai
        cj::business::tela
        cj::business::sharing
        cj::business::extensions
        Qt6::Core
        Qt6::Network
)
set_target_properties(cj_business_route PROPERTIES
    AUTOMOC ON
    AUTOUIC OFF
    AUTORCC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
)

if(MSVC)
    target_compile_options(cj_business_route PRIVATE /utf-8 /W4 /permissive-)
else()
    target_compile_options(cj_business_route PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(GNUInstallDirs)
install(TARGETS cj_business_route
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
)
install(DIRECTORY "${CJ_ROUTE_INCLUDE_DIR}/cj"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}"
)
