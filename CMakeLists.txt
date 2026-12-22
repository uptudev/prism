cmake_minimum_required(VERSION 3.28)
set(CMAKE_POLICY_VERSION_MINIMUM 3.28)
project(
    prism
    VERSION 0.1.0
    DESCRIPTION "A data-first game engine"
    LANGUAGES C CXX)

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
  set(LLVM_HOST_TRIPLE "x86_64-pc-windows-msvc" CACHE STRING "" FORCE)
  set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
  set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/EASTL)
add_subdirectory(libs/glm)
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

file(GLOB_RECURSE MODULE_FILES CONFIGURE_DEPENDS "src/*.cppm")
file(GLOB_RECURSE NONMODULE_FILES CONFIGURE_DEPENDS "src/*.cpp")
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
  glm::glm-header-only
  Tracy::TracyClient
)

target_compile_definitions(${PROJECT_NAME} PRIVATE
  GLM_FORCE_RADIANS
  GLM_FORCE_DEPTH_ZERO_TO_ONE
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

# --- SDL_shadercross CLI & Offline Shader Compilation ---
set(SDLSHADERCROSS_CLI ON CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_VENDORED ON CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_SPIRVCROSS_SHARED OFF CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_WERROR OFF CACHE BOOL "" FORCE)
set(SDLSHADERCROSS_INSTALL OFF CACHE BOOL "" FORCE)

# Load prebuilt DXC binaries so we don't compile LLVM from source
set(DirectXShaderCompiler_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/libs/SDL_shadercross/external/DirectXShaderCompiler-binaries")
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/libs/SDL_shadercross/cmake")
find_package(DirectXShaderCompiler REQUIRED)

# Temporarily set SDLSHADERCROSS_DXC OFF so SDL_shadercross skips building
# external/DirectXShaderCompiler from source, then wire prebuilt DXC manually:
set(SDLSHADERCROSS_DXC OFF CACHE BOOL "" FORCE)
add_subdirectory(libs/SDL_shadercross EXCLUDE_FROM_ALL)
set(SDLSHADERCROSS_DXC ON CACHE BOOL "" FORCE)

foreach(_sc_target SDL3_shadercross-shared SDL3_shadercross-static)
  if(TARGET ${_sc_target})
    target_compile_definitions(${_sc_target} PRIVATE SDL_SHADERCROSS_DXC)
    target_link_libraries(${_sc_target} PRIVATE DirectXShaderCompiler::dxcompiler)
  endif()
endforeach()

# Copy prebuilt dxcompiler.dll and dxil.dll next to shadercross.exe
add_custom_command(
  OUTPUT "${CMAKE_BINARY_DIR}/$<CONFIGURATION>/dxcompiler.dll"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    $<TARGET_FILE:DirectXShaderCompiler::dxcompiler>
    $<TARGET_FILE:DirectXShaderCompiler::dxil>
    $<TARGET_FILE_DIR:shadercross>
  DEPENDS shadercross
  VERBATIM
)

set(SHADER_SRC_DIR "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(SHADER_OUT_DIR "${CMAKE_BINARY_DIR}/$<CONFIGURATION>/shaders")

set(HLSL_SHADERS
  "${SHADER_SRC_DIR}/sphere.vert.hlsl"
  "${SHADER_SRC_DIR}/sphere.frag.hlsl"
)

set(COMPILED_SHADERS "")

foreach(SHADER_SRC IN LISTS HLSL_SHADERS)
  get_filename_component(SHADER_NAME "${SHADER_SRC}" NAME_WLE) # e.g., sphere.vert

  foreach(EXT spv dxil msl)
    set(SHADER_OUT "${SHADER_OUT_DIR}/${SHADER_NAME}.${EXT}")
    add_custom_command(
      OUTPUT "${SHADER_OUT}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${SHADER_OUT_DIR}"
      COMMAND $<TARGET_FILE:shadercross> "${SHADER_SRC}" -o "${SHADER_OUT}"
      DEPENDS "${SHADER_SRC}" shadercross
      COMMENT "Compiling ${SHADER_NAME}.hlsl -> ${SHADER_NAME}.${EXT}"
      VERBATIM
    )
    list(APPEND COMPILED_SHADERS "${SHADER_OUT}")
  endforeach()
endforeach()

add_custom_target(prism_shaders DEPENDS
  "${CMAKE_BINARY_DIR}/$<CONFIGURATION>/dxcompiler.dll"
  ${COMPILED_SHADERS}
)
add_dependencies(${PROJECT_NAME} prism_shaders)

install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

