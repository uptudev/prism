cmake_minimum_required(VERSION 3.28)
project(
    dge
    VERSION 0.1.0
    DESCRIPTION "dumb game engine"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(WIN32)
    set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
    set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/EASTL)
add_subdirectory(libs/snmalloc)

add_executable(${PROJECT_NAME})
file(GLOB_RECURSE ALL_MODULE_FILES CONFIGURE_DEPENDS "src/*.cc")
set(MAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cc")
list(REMOVE_ITEM ALL_MODULE_FILES "${MAIN_FILE}")

target_link_libraries(${PROJECT_NAME} PRIVATE EASTL snmalloc)

target_sources(${PROJECT_NAME}
  PRIVATE
    ${MAIN_FILE}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src
    FILES
      ${ALL_MODULE_FILES})

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

