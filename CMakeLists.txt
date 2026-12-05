cmake_minimum_required(VERSION 3.16 FATAL_ERROR)

# CMakeModules holds MacOSXBundleInfo.plist.in, the template for the macOS Info.plist
set(CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} "${CMAKE_CURRENT_SOURCE_DIR}/CMakeModules")

# Mac: macOS 12 is the oldest target current Xcode (27) accepts; it also
#      covers SDL3 and MoltenVK. KosmicKrisp itself needs macOS 26 at runtime.
#      Has to be set before project is declared.
set(CMAKE_OSX_DEPLOYMENT_TARGET 12.0 CACHE STRING "Minimum macOS version")
# Mac: build one universal binary for Apple Silicon and Intel Macs.
#      The Vulkan SDK's loader, MoltenVK and shaderc are universal too.
if(APPLE)
  set(CMAKE_OSX_ARCHITECTURES "arm64;x86_64" CACHE STRING "macOS architectures to build")
endif()

# Binary name
set(PROJECT_TARGETBIN "GLMaze")
# Human-readable project name
set(PROJECT_NAME "GLMaze")
set(PROJECT_DESCRIPTION "GLMaze is a Windows 95 Maze screensaver clone.")
# Identifier of project
set(PROJECT_IDENTIFIER "tech.ulti.glmaze")
# Versioning format: http://semver.org
set(PROJECT_MAJOR_VERSION 1)
set(PROJECT_MINOR_VERSION 1)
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
# C for GLMaze itself; CXX only to link the shaderc runtime shader compiler
project(${PROJECT_TARGETBIN} C CXX)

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
# On macOS SDL3 is always built from source by default: an installed copy
# (e.g. Homebrew) usually lacks one of the universal binary's architectures.
if(APPLE)
  set(_glmaze_fetch_sdl3_default ON)
else()
  set(_glmaze_fetch_sdl3_default OFF)
endif()
option(GLMAZE_FETCH_SDL3 "Always download and build SDL3 instead of using an installed copy" ${_glmaze_fetch_sdl3_default})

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

# Vulkan SDK: loader and headers (the renderer links the loader directly), glslc for build-time shader compilation
# and shaderc for compiling user post-process shaders at runtime.
find_package(Vulkan REQUIRED COMPONENTS glslc)

# shaderc: the LunarG SDK's static shaderc_combined on Windows/macOS (nothing
# to ship). On Linux the shared libshaderc is used, because distro packages
# (e.g. Ubuntu's libshaderc-dev) ship a shaderc_combined.a without SPIRV-Tools.
if(UNIX AND NOT APPLE)
  find_library(SHADERC_LIBRARY NAMES shaderc_shared shaderc
               HINTS "$ENV{VULKAN_SDK}/lib" REQUIRED)
  find_path(SHADERC_INCLUDE_DIR shaderc/shaderc.h
            HINTS "$ENV{VULKAN_SDK}/include" REQUIRED)
  add_library(glmaze_shaderc INTERFACE)
  target_link_libraries(glmaze_shaderc INTERFACE ${SHADERC_LIBRARY})
  target_include_directories(glmaze_shaderc INTERFACE ${SHADERC_INCLUDE_DIR})
else()
  find_package(Vulkan REQUIRED COMPONENTS glslc shaderc_combined)
  add_library(glmaze_shaderc INTERFACE)
  target_link_libraries(glmaze_shaderc INTERFACE Vulkan::shaderc_combined)
endif()

# stb_image / stb_image_write (vendored, replaces FreeImage)
set(STB_INCLUDE_DIR "${PROJECT_SOURCE_DIR}/third_party/stb")

# ---------------------------------------------------------------------------
# Shaders: compile built-in GLSL to SPIR-V at build time
# ---------------------------------------------------------------------------

set(SHADER_SRC_DIR "${PROJECT_SOURCE_DIR}/res/Shader")
set(SHADER_OUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/Shader")
file(GLOB SHADER_SOURCES "${SHADER_SRC_DIR}/*.vert" "${SHADER_SRC_DIR}/*.frag")
set(SHADER_SPIRV "")
foreach(shader ${SHADER_SOURCES})
  get_filename_component(name ${shader} NAME)
  set(spv "${SHADER_OUT_DIR}/${name}.spv")
  set(dep "${CMAKE_CURRENT_BINARY_DIR}/shader_deps/${name}.d")
  add_custom_command(
    OUTPUT ${spv}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${SHADER_OUT_DIR} ${CMAKE_CURRENT_BINARY_DIR}/shader_deps
    COMMAND Vulkan::glslc --target-env=vulkan1.1 -O -I ${SHADER_SRC_DIR}
            -MD -MF ${dep} -o ${spv} ${shader}
    DEPENDS ${shader}
    DEPFILE ${dep}
    COMMENT "Compiling shader ${name}"
    VERBATIM)
  list(APPEND SHADER_SPIRV ${spv})
endforeach()
add_custom_target(shaders DEPENDS ${SHADER_SPIRV})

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
                ${PROJECT_SOURCE_DIR}/Xcode/de.lproj)

  set_source_files_properties(${RESOURCES} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
  set_source_files_properties(${SHADER_SPIRV} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/Shader GENERATED TRUE)
  list(APPEND RESOURCES ${SHADER_SPIRV})

  # Bundle the Vulkan loader and drivers so the app runs without a
  # system-wide Vulkan install:
  #  - KosmicKrisp: conformant Vulkan on Apple Silicon with macOS 26+
  #                 (arm64 only; the loader skips it on Intel Macs)
  #  - MoltenVK:    Intel Macs and Apple Silicon on older macOS
  # The loader finds the drivers through Contents/Resources/vulkan/icd.d.
  option(GLMAZE_BUNDLE_VULKAN "Copy the Vulkan loader, KosmicKrisp and MoltenVK into the app bundle" ON)
  if(GLMAZE_BUNDLE_VULKAN)
    get_filename_component(_vk_lib_dir "${Vulkan_LIBRARY}" DIRECTORY)
    get_filename_component(_vk_root "${_vk_lib_dir}" DIRECTORY)
    set(_vk_stage "${CMAKE_CURRENT_BINARY_DIR}/vulkan_bundle")
    file(MAKE_DIRECTORY "${_vk_stage}/Frameworks" "${_vk_stage}/icd.d")

    # Loader, under the name it is linked as (@rpath/libvulkan.1.dylib)
    get_filename_component(_vk_loader "${Vulkan_LIBRARY}" REALPATH)
    configure_file("${_vk_loader}" "${_vk_stage}/Frameworks/libvulkan.1.dylib" COPYONLY)
    set(VULKAN_BUNDLE_FRAMEWORKS "${_vk_stage}/Frameworks/libvulkan.1.dylib")
    set(VULKAN_BUNDLE_ICDS "")

    foreach(_icd libkosmickrisp_icd MoltenVK_icd)
      set(_json "${_vk_root}/share/vulkan/icd.d/${_icd}.json")
      if(NOT EXISTS "${_json}")
        message(WARNING "Vulkan driver manifest ${_json} not found, not bundling it")
        continue()
      endif()
      file(READ "${_json}" _manifest)
      string(REGEX MATCH "\"library_path\"[ \t]*:[ \t]*\"([^\"]+)\"" _match "${_manifest}")
      get_filename_component(_driver_name "${CMAKE_MATCH_1}" NAME)
      get_filename_component(_driver "${_json}" DIRECTORY)
      get_filename_component(_driver "${_driver}/${CMAKE_MATCH_1}" ABSOLUTE)
      if(NOT EXISTS "${_driver}")
        find_file(_driver_found NAMES ${_driver_name} PATHS "${_vk_lib_dir}" NO_DEFAULT_PATH NO_CACHE)
        set(_driver "${_driver_found}")
      endif()
      if(NOT _driver OR NOT EXISTS "${_driver}")
        message(WARNING "Vulkan driver ${_driver_name} not found, not bundling ${_icd}")
        continue()
      endif()
      get_filename_component(_driver "${_driver}" REALPATH)
      configure_file("${_driver}" "${_vk_stage}/Frameworks/${_driver_name}" COPYONLY)
      # Manifest lives in Contents/Resources/vulkan/icd.d
      string(REPLACE "${CMAKE_MATCH_1}" "../../../Frameworks/${_driver_name}" _manifest "${_manifest}")
      file(WRITE "${_vk_stage}/icd.d/${_icd}.json" "${_manifest}")
      list(APPEND VULKAN_BUNDLE_FRAMEWORKS "${_vk_stage}/Frameworks/${_driver_name}")
      list(APPEND VULKAN_BUNDLE_ICDS "${_vk_stage}/icd.d/${_icd}.json")
      message(STATUS "Bundling Vulkan driver ${_driver_name}")
    endforeach()

    set_source_files_properties(${VULKAN_BUNDLE_FRAMEWORKS} PROPERTIES MACOSX_PACKAGE_LOCATION Frameworks)
    set_source_files_properties(${VULKAN_BUNDLE_ICDS} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/vulkan/icd.d)
    list(APPEND RESOURCES ${VULKAN_BUNDLE_FRAMEWORKS} ${VULKAN_BUNDLE_ICDS})
  endif()

  # Set Info.plist values
  set(MACOSX_BUNDLE_EXECUTABLE_NAME ${PROJECT_TARGETBIN})
  set(MACOSX_BUNDLE_BUNDLE_NAME ${PROJECT_NAME})
  set(MACOSX_BUNDLE_GUI_IDENTIFIER ${PROJECT_IDENTIFIER})
  set(MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_MAJOR_VERSION}.${PROJECT_MINOR_VERSION}.${PROJECT_PATCH_VERSION}")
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
  add_dependencies(${target} shaders)
  set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
  target_link_libraries(${target} PRIVATE
    SDL3::SDL3
    glmaze_shaderc
    Vulkan::Vulkan)
  if(WIN32)
    target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    # vulkan-1.dll comes with the graphics driver: delay-load it so main()
    # can show an error instead of Windows refusing to start the program
    if(MSVC)
      target_link_options(${target} PRIVATE /DELAYLOAD:vulkan-1.dll)
      target_link_libraries(${target} PRIVATE delayimp)
    endif()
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
    XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@loader_path @loader_path/../Frameworks"
    XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER ${PROJECT_IDENTIFIER})
endif()

if(UNIX AND NOT APPLE)
  set_target_properties(${PROJECT_TARGETBIN} PROPERTIES RUNTIME_OUTPUT_DIRECTORY GLMaze)
endif()

if(UNIX AND NOT APPLE OR WIN32)
  add_custom_command(TARGET ${PROJECT_TARGETBIN} POST_BUILD
                   COMMAND ${CMAKE_COMMAND} -E copy_directory
                       ${PROJECT_SOURCE_DIR}/res $<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>
                   COMMAND ${CMAKE_COMMAND} -E copy_directory
                       ${SHADER_OUT_DIR} $<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>/Shader)
endif()

if(MSVC)
  # Ship the Visual C++ runtime DLLs (vcruntime140.dll, msvcp140.dll, ...)
  # next to the executable ("app-local"), so users don't need to install the
  # redistributable. The runtime can't be linked statically (/MT) because the
  # Vulkan SDK's shaderc_combined.lib is built against the DLL runtime (/MD).
  # The Universal CRT is part of Windows 10 and later and is not copied.
  set(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS_SKIP TRUE)
  include(InstallRequiredSystemLibraries)
  if(CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
    add_custom_command(TARGET ${PROJECT_TARGETBIN} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS} $<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>)
  else()
    message(WARNING "Visual C++ runtime DLLs not found, they will not be copied next to GLMaze.exe")
  endif()
endif()

if(WIN32 AND CMAKE_VERSION VERSION_GREATER_EQUAL 3.21)
  # Copy runtime DLLs of imported targets (e.g. SDL3.dll when an installed
  # shared SDL3 is used) next to the executable.
  set(_dlls "$<TARGET_RUNTIME_DLLS:${PROJECT_TARGETBIN}>")
  add_custom_command(TARGET ${PROJECT_TARGETBIN} POST_BUILD
    COMMAND "$<IF:$<BOOL:${_dlls}>,${CMAKE_COMMAND};-E;copy_if_different;${_dlls};$<TARGET_FILE_DIR:${PROJECT_TARGETBIN}>,${CMAKE_COMMAND};-E;true>"
    COMMAND_EXPAND_LISTS)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

include(CTest)
if(BUILD_TESTING)
  # Compiles every shader in res/Shader at runtime with shaderc, the same
  # path used for post-process shaders added through config.txt
  add_executable(shader_compile_test tests/shader_compile_test.c src/shader_compiler.c src/file.c)
  target_include_directories(shader_compile_test PRIVATE src)
  target_link_libraries(shader_compile_test PRIVATE glmaze_shaderc)
  set_target_properties(shader_compile_test PROPERTIES LINKER_LANGUAGE CXX)
  add_test(NAME shader_compile COMMAND shader_compile_test ${SHADER_SRC_DIR})
endif()
