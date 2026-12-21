cmake_minimum_required(VERSION 3.28)
set(CMAKE_POLICY_VERSION_MINIMUM 3.28)
project(
    prism
    VERSION 0.1.0
    DESCRIPTION "A data-first game engine"
    LANGUAGES CXX)

# set the output directory for built objects.
# This makes sure that the dynamic library goes into the build directory automatically.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/$<CONFIGURATION>")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE INTERNAL "")

set(CMAKE_CONFIGURATION_TYPES "Release;RelWithDebInfo;Debug" CACHE STRING "" FORCE)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

if(WIN32)
    set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
    set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/EASTL)
set(SNMALLOC_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(libs/snmalloc)
add_subdirectory(libs/SDL)

option(PRISM_ENABLE_TRACY "Enable Tracy frame & memory profiler" ON)

set(TRACY_ENABLE ${PRISM_ENABLE_TRACY} CACHE BOOL "" FORCE)
set(TRACY_STATIC ON CACHE BOOL "" FORCE)
set(TRACY_LTO ON CACHE BOOL "" FORCE)
set(TRACY_NO_CALLSTACK OFF CACHE BOOL "" FORCE)
set(TRACY_NO_EXIT ON CACHE BOOL "" FORCE)
set(TRACY_ON_DEMAND ON CACHE BOOL "" FORCE)
set(TRACY_ONLY_LOCALHOST ON CACHE BOOL "" FORCE)
add_subdirectory(libs/tracy)

file(GLOB_RECURSE MODULE_FILES CONFIGURE_DEPENDS "src/*.cpp")
file(GLOB_RECURSE NONMODULE_FILES CONFIGURE_DEPENDS "src/*.cc")
add_executable(${PROJECT_NAME} ${NONMODULE_FILES})
target_sources(${PROJECT_NAME}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src
    FILES ${MODULE_FILES}
)
target_link_libraries(${PROJECT_NAME} PRIVATE
  EASTL
  snmalloc
  SDL3::SDL3
  Tracy::TracyClient
)

if(PRISM_ENABLE_TRACY)
  target_compile_definitions(${PROJECT_NAME} PRIVATE
    TRACY_ENABLE
    TRACY_ON_DEMAND
  )
endif()

if(MSVC)
  target_compile_options(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Release>:/arch:AVX2>
    # $<$<CONFIG:Release>:/Qvec-report:2>
  )
elseif(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  target_compile_options(${PROJECT_NAME} PRIVATE
    $<$<CONFIG:Release>:-mavx2 -mfma>
    # $<$<CONFIG:Release>:-Rpass=loop-vectorize>
  )
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT lto_supported)
if(lto_supported)
  set_property(TARGET ${PROJECT_NAME} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
endif()

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

