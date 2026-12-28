# macemu2

Basilisk II 68k Macintosh emulator with a Vulkan/OpenGL blit-scaling renderer,
plus a GTK4 preferences editor written in Rust.

## Layout

- `BasiliskII/src/` — emulator sources (C/C++, CMake), SDL3 video and audio,
  Vulkan and OpenGL render backends, and bundled `shaderc` in `shaderc/`.
- `BasiliskII/build/` — CMake build output (created by the commands below).
- `basilisk2-prefs/` — GTK4 preferences editor. Reads and writes the emulator's
  `.basilisk_ii_prefs` format with byte-identical round-trips.
- `roms/` — Mac ROM image for testing.
- `tests/smoke.sh` — boot test that checks the emulator stays up and draws.

## Requirements

Linux x86-64 (the bundled `libshaderc_shared.so.1` is x86-64 Linux):

- CMake >= 3.20, a C++17 compiler, pkg-config
- SDL3 development files
- Vulkan loader + headers (`libvulkan-dev`), OpenGL development files
- Optional: `libslirp` >= 4.1 development files for `ether slirp` networking
  (CMake detects it with pkg-config; without it the emulator builds without
  user-mode networking)
- For the GTK4 preferences editor: Rust/Cargo and GTK4 >= 4.10

`shaderc` headers and library are bundled in `BasiliskII/src/shaderc/`, so no
separate shaderc install is needed to build the Vulkan backend.

## Building the emulator

```sh
cmake -S BasiliskII/src -B BasiliskII/build -DCMAKE_BUILD_TYPE=Release
cmake --build BasiliskII/build -j"$(nproc)"
# binary: BasiliskII/build/bin/basilisk2
```

For SDL3 (or other libraries) in a non-standard prefix, add
`-DCMAKE_PREFIX_PATH=/path/to/prefix`.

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

## Testing

```sh
tests/smoke.sh BasiliskII/build/bin/basilisk2 roms/*.ROM [boot-disk.img]
```

Needs `xvfb-run` and ImageMagick. A supplied disk image is copied, never modified.

## Notes

Clipboard sharing is plain text only.
