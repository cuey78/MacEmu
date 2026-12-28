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

## Dependencies

The bundled `shaderc` headers and `libshaderc_shared.so.1` in
`BasiliskII/src/shaderc/` are Linux x86-64 binaries, so no separate shaderc
install is required to build the Vulkan backend.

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
networking` and builds the emulator without user-mode networking. If you add
it after a previous configure, remove the build directory and configure again
so pkg-config is rechecked.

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

## Testing

`tests/smoke.sh` boots the emulator under `xvfb-run`, waits 15 seconds, and
checks that the process is alive and the screen is not black. It needs
`xvfb-run` (from `xorg-x11-server-Xvfb`) and ImageMagick (`import`, `convert`).
Any disk image passed to it is copied, never modified.

```sh
tests/smoke.sh BasiliskII/build/bin/basilisk2 \
  "roms/1991-10 - 420DBFF3 - Quadra 700&900 & PB140&170.ROM" \
  /path/to/boot-disk.img
```

If you are on a graphical desktop without Xvfb, you can instead run the binary
directly with `--vulkan` and check its log for `Vulkan device: ...`.

## Notes

Clipboard sharing is plain text only.
