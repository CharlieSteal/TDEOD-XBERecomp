# Flows

Repeatable ways to find things in this port. Addresses are for the USA `assets\default.xbe`.

## Build and run

From the repo root, `cmd /c .local\build_game.cmd`. That opens the VS 2026 developer prompt, then Ninja. The link fails while `TDEOD.exe` is running, so stop that process first.

The first launch of a new exe shows the compiler window and waits for Enter even when it says `compiling 0 files`. The game window is the process that appears after that. A release log (`out\build\release\logs\tdeod.log`) keeps only `LOGR` and `LOGE`. `LOGI` and `LOGW` are dropped, so a trace that has to survive a release run uses `LOGR`.

## Disassemble a guest function

`.local\dis_at.py` uses Capstone on the XBE. A section's bytes are not at `VA - 0x10000` once you leave `.text`. The script reads the section table (header `+0x11C` count, `+0x120` the VA of the headers, 0x38 bytes each) and disassembles by virtual address:

```
python .local\dis_at.py 13E910:40
```

The argument is `start:instruction_count`, hex start. `int3` padding is the usual gap between functions. A `call dword ptr [imm]` in `.rdata` is a kernel import, not a guest function.

## A string to the code that uses it

Scan the XBE for the C string. Convert that file offset to a VA with the section table (`raw <= offset < raw + raw_size`, VA = `section_va + (offset - raw)`). Search `.text` for the little-endian VA. The hit is often a `push` or `mov eax` of the string, a few instructions above the call that consumes it.

That is how the save warning, `shadow: shadow volumes failed!`, and `shadow pgram` / `shadow arc` / `shadow ellipse` were tied to code.

## Kernel import ordinals

A pointer in `.rdata` of the form `0x80000000 | ordinal` is an Xbox kernel import. The low bits are the ordinal the host implements as `KERNEL_EXPORT`. `0x800000BE` is 190, `NtCreateFile`. `0x800000D2` is 210, `NtQueryFullAttributesFile`. The same slot is what `call dword ptr [0x1E1xxx]` reaches after boot patches the image.

## Render-state methods

`D3D_SimpleRenderStateEncode` (`0x1F82C8`) is a table of hardware methods, one dword per `D3DRS` index. The game's own `SetRenderState` (`0x13D320`) handles indexes below `0x5C` by pushing `method | 0x40000` and the value through `0x1CB0B0`. Bit 18 is a push-buffer count of one, so the host's walk sees method `0x364` and the following dword as the value.

Indexes at `0x5C` and above are the deferred and complex states. The named calls in `config\game.toml` match them: `0x8F` is `ZEnable`, `0x90` is `StencilEnable`, `0x91` is `StencilFail`, `0x93` is `CullMode`, `0x94` is `TextureFactor`.

GL enums are the values, not small D3D9 indexes. Compare functions are `0x200` through `0x207` (`NEVER` through `ALWAYS`). Stencil ops include `0x1E00` KEEP, `0` ZERO, `0x8507` INCR, `0x8508` DECR. Blend factors include `0x302` `SRC_ALPHA`. Cull `0x900` is clockwise and `0x901` is the other winding.

## Movies

The title calls `0x10B470`, which calls XMV `0x1A0F87` with the movie and two zero rects. That function enables the overlay, decodes into a `YUY2` surface (`format 0x24`), and updates it through `0x1D6CE0` (`ret 0x14`: surface, source rect, destination rect). The original update writes NV2A registers at device `+0x934`. The host copies the surface onto the frame buffer and presents it. Setting bit 0 of movie `+0x18` and returning skips the movie.

## DirectSound setters

Buffer calls in this image are thin wrappers in the DSOUND section. `SetVolume` at `0x17ED21` stores one millibel at voice `+0x1C`. `SetMixBinVolumes` at `0x17ED3D` walks a `DSMIXBINS` (`count`, then pairs of bin and millibels) and writes voice `+0x30 + bin*4`. The title's 3D pass (`0x15B490`, command 3) fills bins 0, 1, 4 and 5 that way, after `0x15B6F0` turns a linear gain into millibels (`log2(gain) * 602`, or `-10000` when silent). A host buffer has no voice at `+0x10`, so that wrapper has to be the host function.

## Vehicle shadow volumes

`0x111DC0` runs once a frame unless the byte at `0x2BEFC8` is set. It draws each caster from the list at `0x296878` through `0x135CF0`: color and z writes off, two windings, stencil z-fail `DECR` then `INCR`. `0x13E910` then draws a 4-vertex `XYZRHW` quad (`DrawVerticesUP`, primitive 8). The darkening is texture factor `0x7F000000` (half-alpha black) with blend `ZERO` / `SRC_ALPHA`. That factor is render-state 148 at `0x1DAEF8`. `SetRenderState_TextureFactor` is not hooked, so the host copies the table before the draw. Track shadows (`trkshad`, parallelogram / arc / ellipse) are a separate path.
