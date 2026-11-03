cmake_minimum_required(VERSION 3.10)
project(
    dge
    VERSION 0.1.0
    DESCRIPTION "dumb game engine"
    LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)


file(GLOB_RECURSE SRC_FILES CONFIGURE_DEPENDS "src/*.cc")
add_executable(
    ${PROJECT_NAME}
    ${SRC_FILES})
target_include_directories(${PROJECT_NAME} PRIVATE src)

add_subdirectory(libs/EASTL)
target_link_libraries(${PROJECT_NAME} PRIVATE EASTL)

if(WIN32)
    set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
    set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/snmalloc)
target_link_libraries(${PROJECT_NAME} PRIVATE snmalloc)

install(
	TARGETS ${PROJECT_NAME}
	RUNTIME DESTINATION ${CMAKE_INSTALL_PREFIX}/bin)
