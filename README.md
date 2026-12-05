# GLMaze

[![Build](https://github.com/ultitech/GLMaze/actions/workflows/build.yml/badge.svg)](https://github.com/ultitech/GLMaze/actions/workflows/build.yml)
[![Release](https://img.shields.io/badge/release-v1.1-blue.svg)](https://github.com/ultitech/GLMaze/releases/latest)
[![License: zlib](https://img.shields.io/badge/license-zlib-blue.svg)](http://www.zlib.net/zlib_license.html)

GLMaze is a cross-platform clone of the classic Windows 95 3D maze screensaver.

Be mesmerized as you walk through the seemingly endless maze, trying to find the exit. Pass a pyramid to turn your world upside down, but watch out for the puddles of water on the ground. You can even enter night vision to make you feel like a real spy.

<p align="center">
  <img src="docs/images/glmaze_nightvision.jpg" width="32%" alt="GLMaze with the night vision effect">
  <img src="docs/images/glmaze_corridor.jpg" width="32%" alt="GLMaze corridor with textured walls">
  <img src="docs/images/glmaze_pyramid.jpg" width="32%" alt="GLMaze with the spinning pyramid">
</p>

## Getting Started

This project was created as a graphic demo to test the OpenGL 2.0 pipeline using SDL2 on Linux, Mac, and Windows. It now renders with Vulkan 1.3 using SDL3. We included several shaders, such as motion blur, night vision as well as a 3D side-by-side mode.

The latest binary releases can be found [here](https://github.com/ultitech/GLMaze/releases/latest) or you can build the project yourself.

### Requirements to run

A graphics driver with Vulkan 1.3 support.

+ **Windows / Linux:** current GPU drivers include Vulkan. On Linux, Mesa provides it for Intel and AMD GPUs.
+ **macOS (Apple Silicon):** the app bundle ships [KosmicKrisp](https://docs.mesa3d.org/drivers/kosmickrisp.html), a conformant Vulkan driver on Metal, used on macOS 26 and later. Older macOS versions use the bundled MoltenVK.
+ **macOS (Intel):** the bundled MoltenVK is used (KosmicKrisp is Apple Silicon only).

### Prerequisites to build

GLMaze requires [CMake](https://cmake.org) 3.16 or newer and depends on:

+ [Vulkan SDK](https://vulkan.lunarg.com) (loader, headers, glslc and shaderc)
+ [SDL3](https://www.libsdl.org) (downloaded and built automatically if not installed)
+ [stb_image](https://github.com/nothings/stb) (included in `third_party/stb`)

### Compiling

#### Linux

Install the build tools and the Vulkan development packages, e.g. on Ubuntu 24.04:
```Bash
sudo apt-get install build-essential cmake libvulkan-dev glslc libshaderc-dev \
  libx11-dev libxext-dev libxrandr-dev libxcursor-dev libxi-dev libxss-dev \
  libxkbcommon-dev libwayland-dev libdecor-0-dev
```

Then configure and build:
```Bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

The game and its resources end up in `build/GLMaze`.

#### Mac

Install Xcode, CMake and the [Vulkan SDK for macOS](https://vulkan.lunarg.com/sdk/home#mac), and make sure `VULKAN_SDK` is set (e.g. `source ~/VulkanSDK/<version>/setup-env.sh`).

```Bash
cmake -S . -B build -G Xcode
cmake --build build --config Release
```

CMake copies the Vulkan loader, KosmicKrisp and MoltenVK from the SDK into `GLMaze.app`, so the app runs on machines without the SDK. Set `-DGLMAZE_BUNDLE_VULKAN=OFF` to skip this. The app is built as a universal binary for Apple Silicon and Intel Macs; to build for one architecture only, add `-DCMAKE_OSX_ARCHITECTURES=arm64` or `x86_64`.

To create the disk image (`pip install dmgbuild` first), run from the repository root:

```Bash
dmgbuild -s Xcode/dmg_settings.py -D app=build/Release/GLMaze.app GLMaze GLMaze.dmg
```

To force a specific driver while testing, set `VK_DRIVER_FILES` to the driver's ICD JSON, e.g. `GLMaze.app/Contents/Resources/vulkan/icd.d/MoltenVK_icd.json`.

#### Windows

Install Visual Studio, CMake and the [Vulkan SDK for Windows](https://vulkan.lunarg.com/sdk/home#windows).

```Bash
cmake -S . -B build -A x64
cmake --build build --config Release
```

This builds `GLMaze.exe` and the screensaver `GLMaze.scr` in `build/Release`.

#### Debugging

Set `GLMAZE_VULKAN_VALIDATION=1` to enable the Khronos validation layer (installed with the Vulkan SDK). `ctest --test-dir build` checks that every shader compiles.

### Configuration

You can change the resolution, turn on fullscreen and vsync using the [config.txt](res/config.txt) file.

To load your own post-process shaders, place them in the Shader subdirectory and add them to `pp_pipeline` separated by `;` like so `Filename;Hotkey`. Shaders are written in Vulkan GLSL and compiled when GLMaze starts; start them with `#version 450` and `#include "glmaze.glsl"`, which documents the available inputs. See [pp_nightvision.frag](res/Shader/pp_nightvision.frag) for an example. Shaders written for the old OpenGL version need to be updated: replace `texture2DRect(Image, p)` with `ImageAt(p)`, `texture2D` with `texture` and `gl_FragColor` with an `out vec4`.

## Authors

Copyright © 2018-2026 by [ultitech](https://www.ulti.tech)

* **Lukas Feller** - *Lead Programmer* - [luckyxxl](https://github.com/luckyxxl)
* **David Greiner** - *Programmer* - [davidgreiner](https://github.com/davidgreiner)

## License

This project is licensed under the zlib License - see the [LICENSE.txt](LICENSE.txt) file for details.

## Acknowledgments

Thanks to Microsoft for allowing us to spend countless hours being mesmerized by a screensaver when we were kids.
