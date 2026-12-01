# Test Drive: Eve of Destruction - XBE Recomp

An unofficial native PC port of the original Xbox version of Test Drive: Eve of Destruction.

This port was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) tool.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation

- Put your game files in the `assets` folder. This can be an ISO, or the extracted data files, of the USA release.
- Run `TDEOD.exe`. The first start compiles the game's code for your PC, this only happens once.
- Recomp settings are read from `settings.toml` beside the exe.

## Features

The runtime linked from the SDK provides the settings below. Each one is a key in `settings.toml`. The game still renders at its original resolution until a later change hooks the backbuffer.

### Display

- **Display Mode** - `display_mode`: `fullscreen`, `borderless`, or `windowed`.
- **Resolution** - `width` and `height`. `0` uses the desktop mode.
- **Render Resolution** - `render_percent`, from 20 to 200, scales the output height.
- **Max Frame Rate** - `fps_cap`. `0` is unlimited, `1` follows the monitor refresh rate.
- **V-Sync** - `vsync`.

### Graphics

- **Renderer** - `renderer`: `d3d12`, `d3d11`, or `vulkan`. One that fails to start falls back to the others. The default is Direct3D 12 where it runs, otherwise Direct3D 11.
- **Anisotropic Filtering** - `anisotropic_filtering`. `0` leaves the filtering the game asked for.

### Textures

- **Texture Replacement** - `custom_textures`. Images in `textures\replacement` beside the exe replace the game's.
- **Texture Dumping** - `dump_textures` writes each texture once into `textures\dumps` beside the exe.
- **Dump Format** - `texture_dump_format`: `0` is PNG, `1` is DDS.

### Input

- **Controller** - Xbox, PlayStation, and Switch controllers through SDL3, with hot plugging and rumble. Xbox pads are read through XInput.

### General

- **Audio Output** - `audio_output`: `0` automatic, then stereo, 5.1 surround, and mono.

### Miscellaneous

- **Boot Splash** - Place a `splash.png` (or `.bmp`) beside the exe to display a splash screen at launch.

## System Requirements

### Minimum

- **OS**
  - Windows 10 64-bit
- **CPU** with 2 cores and support for SSE4.2 and POPCNT
  - Intel Nehalem (Intel Core 1st Generation)
  - AMD Bulldozer (AMD FX series)
- **GPU** with support for Direct3D 12, Direct3D 11, or Vulkan 1.3
  - NVIDIA GeForce GT 630 (Kepler)
  - AMD Radeon HD 7750
  - Intel HD Graphics 510 (Skylake)
- **Memory**
  - 4 GB
- **Storage**
  - 12 GB for a full disc image, the compiled game code, saves, and shader cache

## Building

### 1. Clone the Repository

Clone this repository with its SDK submodule:

```
git clone --recurse-submodules <this repository>
```

If the clone was made without submodules:

```
git submodule update --init sdk
```

`sdk` is [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) pinned to commit `4a07436b53b8b7ce2a9b06b0f06f6f14fdf48294`.

### 2. Add the Required Game Files

Place your extracted game data files in the `assets` folder. `default.xbe` from the USA release must be there, with the game's folders beside it. That disc has one executable, `default.xbe`, and the rest of the game under `data`.

> [!NOTE]
> Building does not support the ISO format, so the files must be extracted. ISOs only work for playing. An extracted `default.xbe` is preferred over a disc image, so the folders beside that XBE have to be the full game partition.

### 3. Install Dependencies

Install [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) with the **Desktop development with C++** workload. That install provides the Windows SDK and the libraries the game links. It is the one dependency that has to be installed on the system.

Clang, CMake, Ninja, and extract-xiso are portable. They live in the gitignored `.deps` folder, and `build.bat` prefers those copies. The Visual Studio components "C++ Clang tools for Windows" and "C++ CMake tools for Windows" are optional when `.deps` is present.

`extract-xiso.exe` is at `.deps\extract-xiso\extract-xiso.exe`. Building needs the extracted game tree. An ISO is only enough to play.

The first configure downloads Zydis, toml++, Dear ImGui, SDL3, the Vulkan headers, and the DirectX Shader Compiler. That step needs a network connection. `release.bat` also needs [7-Zip](https://www.7-zip.org/) on `PATH` when packing a zip.

### 4. Build the Project

- Run `build.bat`. The first build recompiles the entire game and can take 30 to 90 minutes on weaker systems.
- When it finishes, run `out\build\release\TDEOD.exe`.

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp), the recompiler and runtime this is built on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay, and [SDL](https://github.com/libsdl-org/SDL) for the window, input, and controllers.
