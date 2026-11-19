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
set(CMAKE_EXPORT_COMPILE_COMMANDS ON CACHE INTERNAL "")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

if(WIN32)
    set(SNMALLOC_EXPATRIATE_MALLOC ON CACHE BOOL "" FORCE)
    set(SNMALLOC_WIN8COMPAT ON CACHE BOOL "" FORCE)
endif()

add_subdirectory(libs/EASTL)
set(SNMALLOC_BUILD_TESTING OFF CACHE BOOL "" FORCE)
add_subdirectory(libs/snmalloc)

# core subsystems
add_library(${PROJECT_NAME}_core STATIC)
file(GLOB CORE_MODULE_FILES CONFIGURE_DEPENDS "src/core/*.cpp")
file(GLOB CORE_NONMODULE_FILES CONFIGURE_DEPENDS "src/core/*.cc")
# allocator has to be put directly in the main executable sadly
list(REMOVE_ITEM CORE_NONMODULE_FILES "src/core/allocator.cc")
target_sources(${PROJECT_NAME}_core
  PRIVATE ${CORE_NONMODULE_FILES}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src/core
    FILES ${CORE_MODULE_FILES}
)
target_link_libraries(${PROJECT_NAME}_core PUBLIC EASTL snmalloc)

# debug subsystems
add_library(${PROJECT_NAME}_debug STATIC)
file(GLOB DEBUG_MODULE_FILES CONFIGURE_DEPENDS "src/debug/*.cpp")
file(GLOB DEBUG_NONMODULE_FILES CONFIGURE_DEPENDS "src/debug/*.cc")
target_sources(${PROJECT_NAME}_debug
  PRIVATE ${DEBUG_NONMODULE_FILES}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src/debug
    FILES ${DEBUG_MODULE_FILES}
)
target_link_libraries(${PROJECT_NAME}_debug PUBLIC ${PROJECT_NAME}_core EASTL)

# ecs subsystem
add_library(${PROJECT_NAME}_ecs STATIC)
file(GLOB ECS_MODULE_FILES CONFIGURE_DEPENDS "src/ecs/*.cpp")
file(GLOB ECS_NONMODULE_FILES CONFIGURE_DEPENDS "src/ecs/*.cc")
target_sources(${PROJECT_NAME}_ecs
  PRIVATE ${ECS_NONMODULE_FILES}
  PUBLIC
    FILE_SET CXX_MODULES
    BASE_DIRS src/ecs
    FILES ${ECS_MODULE_FILES}
)
target_link_libraries(${PROJECT_NAME}_ecs PUBLIC ${PROJECT_NAME}_core EASTL)

add_executable(${PROJECT_NAME} src/main.cc src/core/allocator.cc)
target_link_libraries(${PROJECT_NAME}
  PRIVATE
    ${PROJECT_NAME}_core
    ${PROJECT_NAME}_debug
    ${PROJECT_NAME}_ecs
)

if(MSVC)
  foreach(tgt
      ${PROJECT_NAME}
      ${PROJECT_NAME}_core
      ${PROJECT_NAME}_debug
      ${PROJECT_NAME}_ecs)
    target_compile_options(${tgt} PRIVATE
      $<$<CONFIG:Release>:/arch:AVX2>
      # $<$<CONFIG:Release>:/Qvec-report:2>
    )
  endforeach()
endif()

include(CheckIPOSupported)
check_ipo_supported(RESULT lto_supported)
if(lto_supported)
  set_property(
    TARGET
      ${PROJECT_NAME}_core
      ${PROJECT_NAME}_debug
      ${PROJECT_NAME}_ecs
      ${PROJECT_NAME}
    PROPERTY
      INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE
  )
endif()

include(GNUInstallDirs)
install(TARGETS ${PROJECT_NAME} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

