# macemu2

Basilisk II 68k Macintosh emulator with a Vulkan/OpenGL blit-scaling
renderer, plus a modern GTK4 preferences editor.

## Layout

- `BasiliskII/` — the emulator (C++, CMake build, SDL3 video, Vulkan +
  OpenGL render backends).
- `basilisk2-prefs/` — GTK4 preferences editor (Rust). Reads and writes
  the emulator's `.basilisk_ii_prefs` file format with byte-identical
  round-trips.

## Building

### Emulator

```sh
cd BasiliskII/src
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j$(nproc)
# binary: BasiliskII/src/build/bin/basilisk2
```

Requires SDL3, Vulkan loader, shaderc, and OpenGL.

### Preferences editor

```sh
cd basilisk2-prefs
cargo build --release
# binary: basilisk2-prefs/target/release/basilisk2-prefs
```

Requires GTK4 (>= 4.10). Run with no arguments to edit
`~/.basilisk_ii_prefs`, or pass a path to edit another file.