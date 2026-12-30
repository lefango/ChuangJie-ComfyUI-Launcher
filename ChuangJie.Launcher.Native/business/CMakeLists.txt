cmake_minimum_required(VERSION 3.21)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(ChuangJieLauncherBusiness LANGUAGES CXX)
    set(CJ_BUSINESS_STANDALONE ON)
    include(CTest)
endif()

add_subdirectory(models)
add_subdirectory(media)
add_subdirectory(ai)
add_subdirectory(tela)
add_subdirectory(sharing)
add_subdirectory(extensions)
