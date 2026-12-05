cmake_minimum_required(VERSION 3.16 FATAL_ERROR)

# CMakeModules holds MacOSXBundleInfo.plist.in, the template for the macOS Info.plist
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/CMakeModules")

# Mac: macOS 11 is the first release that runs on Apple Silicon, and the
#      oldest one supported by current SDL3 and Vulkan-on-Metal drivers.
#      Has to be set before project is declared.
set(CMAKE_OSX_DEPLOYMENT_TARGET 11.0 CACHE STRING "Minimum macOS version")

# Binary name
set(PROJECT_TARGETBIN "GLMaze")
# Human-readable project name
set(PROJECT_NAME "GLMaze")
set(PROJECT_DESCRIPTION "GLMaze is a Windows 95 Maze screensaver clone.")
# Identifier of project
set(PROJECT_IDENTIFIER "tech.ulti.glmaze")
# Versioning format: http://semver.org
set(PROJECT_MAJOR_VERSION 1)
set(PROJECT_MINOR_VERSION 0)
set(PROJECT_PATCH_VERSION 0)
set(PROJECT_COMPANY "ultitech")
string(TIMESTAMP YEAR "%Y")
set(PROJECT_COPYRIGHT "Copyright © 2006-${YEAR}, ${PROJECT_COMPANY}. All rights reserved.")

find_package(Git)
if(GIT_FOUND)
    execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE PROJECT_REVISION
            OUTPUT_STRIP_TRAILING_WHITESPACE)
endif()

# Define project name and language
project(${PROJECT_TARGETBIN} C)

# Add all source and header files
file(GLOB SRC
    "src/*.h"
    "src/*.c"
)
list(APPEND SRC "${PROJECT_SOURCE_DIR}/third_party/stb/stb_impl.c")

# ---------------------------------------------------------------------------
# Third-party libraries
# ---------------------------------------------------------------------------

# SDL3: use an installed SDL3 if one is found, otherwise download and build
# the pinned release as a static library (nothing extra to ship).
set(GLMAZE_SDL3_TAG "release-3.4.22" CACHE STRING "SDL3 git tag to build when no installed SDL3 is found")
option(GLMAZE_FETCH_SDL3 "Always download and build SDL3 instead of using an installed copy" OFF)

if(NOT GLMAZE_FETCH_SDL3)
  find_package(SDL3 CONFIG QUIET)
endif()
if(NOT SDL3_FOUND)
  message(STATUS "Building SDL3 ${GLMAZE_SDL3_TAG} from source")
  include(FetchContent)
  set(SDL_SHARED OFF CACHE BOOL "" FORCE)
  set(SDL_STATIC ON CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG ${GLMAZE_SDL3_TAG}
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(SDL3)
endif()

# Vulkan SDK (loader, headers and the glslc shader compiler).
# Located now so a missing SDK fails at configure time; the renderer
# starts using it when drawer.c is ported.
find_package(Vulkan REQUIRED COMPONENTS glslc)

# OpenGL + GLEW: only needed until drawer.c is ported to Vulkan.
find_package(OpenGL REQUIRED)
find_package(GLEW REQUIRED)

# stb_image / stb_image_write (vendored, replaces FreeImage)
set(STB_INCLUDE_DIR "${PROJECT_SOURCE_DIR}/third_party/stb")

# ---------------------------------------------------------------------------
# Platform specifics
# ---------------------------------------------------------------------------

if(WIN32)
  # Hide console on Windows
  set(GUI_TYPE WIN32)

  set(PRODUCT_ICON ${PROJECT_SOURCE_DIR}/Win/glmaze.ico)

  set(_VersionInfoFile ${CMAKE_CURRENT_BINARY_DIR}/VersionInfo.h)
  set(_VersionResourceFile ${CMAKE_CURRENT_BINARY_DIR}/VersionResource.rc)

  configure_file(
        ${PROJECT_SOURCE_DIR}/Win/VersionInfo.in
        ${_VersionInfoFile}
        @ONLY)
  configure_file(
      ${PROJECT_SOURCE_DIR}/Win/VersionResource.rc
      ${_VersionResourceFile}
      COPYONLY)
  list(APPEND SRC ${_VersionInfoFile} ${_VersionResourceFile})
endif()

if(APPLE)
  # Create a .app bundle
  set(GUI_TYPE MACOSX_BUNDLE)

  # Copy resources into bundle
  set(RESOURCES ${PROJECT_SOURCE_DIR}/res/config.txt
                ${PROJECT_SOURCE_DIR}/res/Shader
                ${PROJECT_SOURCE_DIR}/res/Textures
                ${PROJECT_SOURCE_DIR}/Xcode/glmaze.icns
                ${PROJECT_SOURCE_DIR}/Xcode/English.lproj
                ${PROJECT_SOURCE_DIR}/Xcode/de.lproj
                ${PROJECT_SOURCE_DIR}/Xcode/dsa_pub.pem)

  set_source_files_properties(${RESOURCES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

  # Set Info.plist values
  set(MACOSX_BUNDLE_EXECUTABLE_NAME ${PROJECT_TARGETBIN})
  set(MACOSX_BUNDLE_BUNDLE_NAME ${PROJECT_NAME})
  set(MACOSX_BUNDLE_GUI_IDENTIFIER ${PROJECT_IDENTIFIER})
  set(MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_MAJOR_VERSION}.${PROJECT_MINOR_VERSION}.${PROJECT_PATCH_VERSION} rev. ${PROJECT_REVISION}")
  set(MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_MAJOR_VERSION}.${PROJECT_MINOR_VERSION}.${PROJECT_PATCH_VERSION}")
  set(MACOSX_BUNDLE_INFO_STRING "${PROJECT_NAME} version ${PROJECT_MAJOR_VERSION}.${PROJECT_MINOR_VERSION}, Copyright © 2006-${YEAR} ${PROJECT_COMPANY}.")
  set(MACOSX_BUNDLE_ICON_FILE "glmaze.icns")
  set(MACOSX_BUNDLE_COPYRIGHT ${PROJECT_COPYRIGHT})
endif()

# ---------------------------------------------------------------------------
# Targets
# ---------------------------------------------------------------------------

function(glmaze_configure_target target)
  target_include_directories(${target} PRIVATE ${STB_INCLUDE_DIR})
  target_link_libraries(${target} PRIVATE
    SDL3::SDL3
    OpenGL::GL
    GLEW::GLEW)
  if(WIN32)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  if(UNIX AND NOT APPLE)
    target_link_libraries(${target} PRIVATE m)
  endif()
endfunction()

add_executable(${PROJECT_TARGETBIN} ${GUI_TYPE} ${SRC} ${RESOURCES})
glmaze_configure_target(${PROJECT_TARGETBIN})

if(WIN32)
  add_executable(${PROJECT_TARGETBIN}_Screensaver ${GUI_TYPE} ${SRC})
  glmaze_configure_target(${PROJECT_TARGETBIN}_Screensaver)
  target_compile_definitions(${PROJECT_TARGETBIN}_Screensaver PRIVATE SCREENSAVER=1)
  set_target_properties(${PROJECT_TARGETBIN}_Screensaver PROPERTIES OUTPUT_NAME "GLMaze" SUFFIX ".scr")
endif()

if(APPLE)
  # Search for frameworks/dylibs inside the bundle
  set_target_properties(${PROJECT_TARGETBIN} PROPERTIES
    BUILD_RPATH "@executable_path/../Frameworks"
    INSTALL_RPATH "@executable_path/../Frameworks"
    XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@loader_path @loader_path/../Frameworks")
endif()

if(UNIX AND NOT APPLE)
  set_target_properties(${PROJECT_TARGETBIN} PROPERTIES RUNTIME_OUTPUT_DIRECTORY GLMaze)
endif()

if(UNIX AND NOT APPLE OR WIN32)
  add_custom_command(TARGET ${PROJECT_TARGETBIN} POST_BUILD
                   COMMAND ${CMAKE_COMMAND} -E copy_directory
                       ${PROJECT_SOURCE_DIR}/res $<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>)
endif()

if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.21)
  # Copy runtime DLLs of imported targets (e.g. glew32.dll, or SDL3.dll when
  # an installed shared SDL3 is used) next to the executable.
  set(_dlls "$<TARGET_RUNTIME_DLLS:${PROJECT_TARGETBIN}>")
  add_custom_command(TARGET ${PROJECT_TARGETBIN} POST_BUILD
    COMMAND "$<IF:$<BOOL:${_dlls}>,${CMAKE_COMMAND};-E;copy_if_different;${_dlls};$<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>,${CMAKE_COMMAND};-E;true>"
    COMMAND_EXPAND_LISTS)
endif()
