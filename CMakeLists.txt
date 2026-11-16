cmake_minimum_required(VERSION 3.28)
project(
    dge
    VERSION 0.1.0
    DESCRIPTION "dumb game engine"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POLICY_VERSION_MINIMUM 3.28)
set(CMAKE_BUILD_TYPE "Release")
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE INTERNAL "")

# snmalloc needs some overrides in Windows
if(WIN32)
    set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
    set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/EASTL)
add_subdirectory(libs/snmalloc)
add_executable(${PROJECT_NAME})

# glob all source files and designate a main file
file(GLOB_RECURSE ALL_MODULE_FILES CONFIGURE_DEPENDS "src/*.cpp")
set(MAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/src/main.cpp")

# remove main file and allocator overrides from the module system
list(REMOVE_ITEM ALL_MODULE_FILES "${MAIN_FILE}")
list(REMOVE_ITEM ALL_MODULE_FILES "${CMAKE_CURRENT_SOURCE_DIR}/src/core/allocator.cpp")

target_link_libraries(${PROJECT_NAME} PRIVATE EASTL snmalloc)

target_sources(${PROJECT_NAME}
  PRIVATE
    ${MAIN_FILE}
    "${CMAKE_CURRENT_SOURCE_DIR}/src/core/allocator.cpp"
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src
    FILES
      ${ALL_MODULE_FILES})

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

