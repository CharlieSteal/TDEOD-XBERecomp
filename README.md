# Test Drive: Eve of Destruction - XBE Recomp

An unofficial native PC port of the original Xbox version of Test Drive: Eve of Destruction.

Only supported on Windows for now.

This port offers a vanilla+ experience that is fully playable from start to finish, rendered at desktop resolution and 60 fps, with basic controller support through SDL3. Most controllers should have sensible default layouts. Controls are not currently remappable beyond the in-game layouts (yet). An F10 settings overlay covers display, audio output, and optional enhancements.

This port was created using the [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp) framework.

I use Grok 4.7 and Sonnet 5.5 to make this port and test every change myself. I will add features and fix bugs for as long as I am interested in this game, but I cannot guarantee support. Feel free to fork.

> [!NOTE]
> This project does not include any game assets. You must provide the files from your own legally acquired copy of the game to install or build.

## Installation

- Put your USA game files in the `assets` folder. This can be a disc image (`.iso`), or the extracted `default.xbe` with the game's `data` folder beside it.
- Run `TDEOD.exe`. The first start compiles the game's code for your PC. This only happens once or after an update.

An extracted `default.xbe` is used instead of any disc image in that folder. When you extract, the `data` folder beside that XBE has to be the full game partition. This disc has one executable, `default.xbe`.

To extract an XISO into `assets`:

```
extract-xiso -x -d assets "your-game.iso"
```

## Features

### Input

- **Controller** — Xbox, PlayStation, and Switch controllers through SDL3, one pad per port, with rumble. Controllers tested: Xbox One, Hyperkin Xenon, and DualShock 4. Controllers can be hot-plugged in menus. During a race or pause, only the controller that took control keeps driving, and a disconnect while driving does not hand over to another pad until it reconnects or a menu is entered. Leaving each pad on its own port keeps split-screen multiplayer working.
- **Keyboard** — Keys are read only while the game window is in front. They are added to a controller on port 1. The sticks have no keys. W is the right trigger and also d-pad up. S is the left trigger and also d-pad down.

| Xbox | Key |
|---|---|
| Right trigger | W |
| Left trigger | S |
| Black | Q |
| White | E |
| A | Space |
| B | Backspace |
| X | Left Shift |
| Y | C |
| D-pad up | Up arrow or W |
| D-pad down | Down arrow or S |
| D-pad left | Left arrow or A |
| D-pad right | Right arrow or D |
| Start | Enter or Escape |
| Select | Right Shift |

### Settings overlay

Press **F10** to open or close the settings panel. It has four tabs: **General**, **Display**, **Controls**, and **Enhancements**. Hover a setting for about a second to see a short tip, including the default. The Controls tab is empty for now. The status line shows the live frame rate.

## Enhancements

These are optional unless noted. Most default to off so the vanilla game stays the default path.

Window mode, resolution, render scale, VSync, and audio output are also in the overlay.

- **Apply saved volume at startup** (on by default) — Vanilla bug fix. Applies the saved volume levels for music, announcer, effects, and sound mode when the game starts. Vanilla did not load volume levels correctly and always applied default values.
- **Feats in career races** — Allows feats (unlockable gameplay modifiers) in career races. Turn feats on from the main menu. Try a Hardcore career run! Feats do not apply during "Drive Around" in career mode; just the races (TJ's, Troy's, Out of Town).
- **Remember equipped feats** — Restores your last used feat loadout when the game starts and whenever your profile loads. 
- **Skip intro movies** — Skips the logo reel and the random clip after it. Goes straight to "Press Start".
- **Custom camera** — Off by default. Replaces the Far camera with a camera you can position and aim anywhere relative to the player car. Enable it under F10 → Enhancements, then use Camera X/Y/Z, Pan, Tilt, Rotate, Field of view, and Near clip. Lock camera to car keeps the forward view fixed to the car (off uses the Far camera's default acceleration and rotation; look behind stays locked either way). Show driver and Show driver when looking behind control whether the player driver is drawn. The default camera values give the driver's point of view in the 'Top' vehicle's real interior.
- **Anti-aliasing** — Off, SMAA, or FXAA. SMAA usually looks best.
- **Ambient occlusion** — Off, Low (SSAO), or High (GTAO), with an intensity slider.
- **Aspect ratio** — 4:3 or 16:9, with Stretch and FMV aspect options. Picture fit updates right away; menus need a game restart.
- **Pause when the overlay opens** — Can pause a live race when you open this panel.
- **Max vehicle detail** — Force highest quality car models.
- **Shadow distance** — Extends how far player and opponent car shadows stay visible (1x-4x). Track and prop shadows are unchanged.
- **Anisotropic filtering** — Game default, or force 2x-16x.
- **Frame cap (experimental)** — Default 60. Anything other than 60 is untested and may be unstable.
- **Renderer** — Direct3D 11, Direct3D 12, or Vulkan. Default on Windows is Direct3D 12 with fallback to Direct3D 11, Vulkan on Wine/Proton.

## Known bugs and limitations

- Aspect ratio choices are 4:3 and 16:9 only.
- Frame cap values other than 60 are untested and may be unstable.
- Shadow distance does not scale track or prop shadows.
- With ambient occlusion enabled, the shading bleeds through effects such as dust and tire smoke.
- The first intro clip may drop frames and rarely may freeze. Press A or use the **Skip intro movies** enhancement.

## Planned

- Remappable controls.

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
  - Space for your disc image, the compiled game code, saves, and the shader cache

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

`sdk` is the TDEOD branch of [my Xbox XBE Recomp fork](https://github.com/CharlieSteal/XboxXBERecomp/tree/tdeod).

### 2. Add the Required Game Files

Place your extracted game data files in the `assets` folder. `default.xbe` from the USA release must be there, with the game's `data` folder beside it.

> [!NOTE]
> Building does not support the ISO format, so the files must be extracted. ISOs only work for playing. An extracted `default.xbe` is preferred over a disc image, so the folders beside that XBE have to be the full game partition.

### 3. Install Dependencies

Install [Visual Studio 2022](https://visualstudio.microsoft.com/downloads/) or later with the **Desktop development with C++** workload. That install provides the Windows SDK and the libraries the game links.

Clang, CMake, and Ninja are also required. `build.bat` uses copies in the gitignored `.deps` folder when they are there, and otherwise the Visual Studio components **C++ Clang tools for Windows** and **C++ CMake tools for Windows**. Git has to be on `PATH`.

The first configure downloads Zydis, toml++, Dear ImGui, SDL3, the Vulkan headers, and the DirectX Shader Compiler. That step needs a network connection.

[extract-xiso](https://github.com/XboxDev/extract-xiso) unpacks the disc for a build. Playing a finished build can use the `.iso` directly.

### 4. Build the Project

- Run `build.bat`. The first build recompiles the entire game and can take 30 to 90 minutes on weaker systems.
- When it finishes, run `out\build\release\TDEOD.exe`.

## Credits

- [Xbox XBE Recomp](https://github.com/TGP482/XboxXBERecomp), the recompiler and runtime this is built on.
- [XenonRecomp](https://github.com/hedge-dev/XenonRecomp) for the overridable function layout and instruction hooks.
- [Zydis](https://github.com/zyantific/zydis) for decoding x86 instructions, [toml++](https://github.com/marzer/tomlplusplus) for the configs, and [SDL](https://github.com/libsdl-org/SDL) for controllers.
- [Dear ImGui](https://github.com/ocornut/imgui) for the settings overlay.
