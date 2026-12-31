# MacEmu

--- VERY MUCH TEST SOFTWARE --- 

Basilisk II 68k Macintosh emulator, trimmed to a Linux/SDL3 build with three
interchangeable video backends (Vulkan, OpenGL, SDL_Renderer fallback), plus a
GTK4 preferences editor written in Rust.

## Repository layout

- `BasiliskII/src/` — emulator sources (C/C++, CMake). The build uses only:
  - `SDL/` — SDL3 video driver, GL/Vulkan backends, SDL audio (plus
    `SDLMain.m`, a Cocoa entry point only used by the old autoconf macOS
    build; not compiled by this CMake build)
  - `Unix/` — platform layer (main, sys, timers, disk, serial, prefs, slirp net)
  - `CrossPlatform/` — blit routines, vm_alloc, sigsegv handler
  - `uae_cpu/` + `gen_cpu/` — 68k CPU emulation (generated tables)
  - `slirp/` — user-mode networking glue
  - `shaderc/` — bundled Linux x86-64 shaderc headers + `libshaderc_shared.so.1`
  - `dummy/` — prefs-editor stub
  - `include/` — shared headers
- `basilisk2-prefs/` — GTK4 preferences editor (Rust). Reads/writes the
  emulator's `.basilisk_ii_prefs` format with byte-identical round-trips.
- `roms/` — Mac ROM image for testing (Quadra 700/900).
- `tests/smoke.sh` — boot test: checks the emulator stays up and draws.

Legacy platform ports (Windows, MacOSX, BeOS, AmigaOS, powerrom_cpu,
native_cpu) were removed in commit `f462f92`; they are recoverable from git
history if a port is ever wanted back.

## Dependencies

The bundled `shaderc` in `BasiliskII/src/shaderc/` is a Linux x86-64 binary,
so no separate shaderc install is needed for the Vulkan backend.

**Fedora 45:**

```sh
# Emulator + user-mode networking
sudo dnf install cmake gcc-c++ SDL3-devel vulkan-loader-devel \
                mesa-libGL-devel libslirp-devel
# Boot smoke test (xvfb-run + ImageMagick)
sudo dnf install xorg-x11-server-Xvfb ImageMagick
# Optional GTK4 preferences editor
sudo dnf install cargo gtk4-devel
```

**Debian/Ubuntu (equivalent):**

```sh
sudo apt install cmake g++ libsdl3-dev libvulkan-dev libgl-dev libslirp-dev \
                 xvfb imagemagick cargo libgtk-4-dev
```

`libslirp-devel` / `libslirp-dev` is required for `ether slirp` networking.
Without it CMake warns `libslirp not found: building without 'ether slirp'
networking` and builds without user-mode networking. If you add it after a
previous configure, remove the build directory and reconfigure so pkg-config
is rechecked.

Optional at runtime: `mangohud` for an on-screen fps/CPU/GPU overlay.

## Building the emulator

```sh
cmake -S BasiliskII/src -B BasiliskII/build -DCMAKE_BUILD_TYPE=Release
cmake --build BasiliskII/build -j"$(nproc)"
# binary: BasiliskII/build/bin/basilisk2
```

For libraries in a non-standard prefix, add `-DCMAKE_PREFIX_PATH=/path/to/prefix`.

| Option | Default | Meaning |
|---|---|---|
| `ENABLE_DIRECT_ADDRESSING` | ON on x86-64 | Map Mac memory directly (much faster than memory banks) |
| `ENABLE_VULKAN` | ON | Vulkan blit-scaling render backend |
| `ENABLE_OPENGL` | ON | OpenGL blit-scaling render backend |
| `ENABLE_SLIRP` | auto | User-mode networking via system `libslirp` |

## Building the preferences editor

```sh
cd basilisk2-prefs
cargo build --release
# binary: basilisk2-prefs/target/release/basilisk2-prefs
```

Run with no arguments to edit `~/.basilisk_ii_prefs`, or pass a path to edit
another config file.

## Running

The emulator reads `~/.basilisk_ii_prefs` by default; use `--config FILE` to
load a specific file. Example config:

```text
rom /path/to/mac.rom
ramsize 33554432
modelid 14
cpu 4
fpu true
ether slirp
nocdrom true
screen win/640/480
window_scale 2
vulkan_backend true
gl_backend false
disk /path/to/boot-disk.img
```

Large disk images are not stored in this repository; supply your own boot disk
and a compatible ROM (`roms/` contains a Quadra 700/900 ROM).

Launch with the Vulkan renderer:

```sh
./BasiliskII/build/bin/basilisk2 --vulkan
# or with an explicit config and MangoHud overlay:
mangohud ./BasiliskII/build/bin/basilisk2 --vulkan --config /path/to/.basilisk_ii_prefs
```

`--vulkan` sets `vulkan_backend true` and `--gl` sets `gl_backend true`. Note
that `gl_backend` overrides `vulkan_backend` in the preferences file, so set
`gl_backend false` to use Vulkan.

## Command-line flags

| Flag | Effect |
|---|---|
| `--config FILE` | read/write configuration from/to FILE |
| `--display STRING` | X display to use |
| `--break ADDRESS` | set ROM breakpoint in hexadecimal |
| `--loadbreak FILE` | load breakpoint from FILE |
| `--rominfo` | dump ROM information |
| `--switch SWITCH_PATH` | vde_switch address |
| `--audiodev DEVICE` | audio device (PipeWire/ALSA/Pulse, default = system default) |
| `--gl` | use OpenGL render backend |
| `--vulkan` | use Vulkan render backend |
| `--help` | usage, plus all prefs with their defaults |

## Video scaling options

Both GPU backends share two configurable scaling prefs (independent of window
size, so resizing never silently changes the filter):

| Prefs key | Prefs app widget | Effect |
|---|---|---|
| `video_filter` | Display → Scaling filter (Nearest/Linear) | 0 = nearest (crisp pixels, default); 1 = linear (smooth upscale) |
| `video_integer_scale` | Display → Integer scaling | 0 = aspect-fit (default); 1 = whole-factor scaling with letterbox bars |

Both can be enabled at the same time. Nearest at fractional window scales
shimmers on 1-bit content (e.g. the firmware checkerboard); linear fixes that.

## Testing

`tests/smoke.sh` boots the emulator under `xvfb-run`, waits 15 seconds, and
checks that the process is alive and the screen is not black. It needs
`xvfb-run` (from `xorg-x11-server-Xvfb`) and ImageMagick (`import`,
`convert`). Any disk image passed to it is copied, never modified.

```sh
tests/smoke.sh BasiliskII/build/bin/basilisk2 \
  "roms/1991-10 - 420DBFF3 - Quadra 700&900 & PB140&170.ROM" \
  /path/to/boot-disk.img
```

On a graphical desktop you can instead run the binary directly with
`--vulkan` and check its log for `Vulkan device: ...`.

## Notes

- Clipboard sharing is plain text only.
- The render backends were hardened per an external code review: GL validates
  context/texture/FBO creation at init and activates the context before
  shutdown deletes resources; Vulkan staging copies are row-by-row memcpy with
  no per-pixel conversion (ARGB8888 host → B8G8R8A8 image is byte-identical on
  little-endian).
