cmake_minimum_required(VERSION 3.20)
project(BasiliskII C CXX)

# Set C++ standard
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Set up output directories
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)

# Find SDL3. For a non-standard install pass -DCMAKE_PREFIX_PATH=/path/to/prefix
find_package(SDL3 REQUIRED)
# The sources use #include <SDL.h>, so the SDL3/ header directory itself is needed
find_path(SDL3_HEADER_DIR SDL.h PATH_SUFFIXES SDL3 REQUIRED)
include_directories(${SDL3_HEADER_DIR})

# Needs MAP_32BIT, so it is only on by default for x86-64
if(CMAKE_SYSTEM_PROCESSOR STREQUAL "x86_64")
    set(DIRECT_DEFAULT ON)
else()
    set(DIRECT_DEFAULT OFF)
endif()
option(ENABLE_DIRECT_ADDRESSING "Map Mac memory directly (much faster than memory banks)" ${DIRECT_DEFAULT})
# Feature detection (what autoconf does for the Unix build). Without these the
# sources silently skip things such as stopping threads at shutdown.
include(CheckSymbolExists)
set(CMAKE_REQUIRED_DEFINITIONS -D_GNU_SOURCE)
set(CMAKE_REQUIRED_LIBRARIES pthread)
foreach(sym_header
        pthread_cancel:pthread.h pthread_testcancel:pthread.h
        pthread_cond_init:pthread.h pthread_mutexattr_setprotocol:pthread.h
        pthread_mutexattr_settype:pthread.h pthread_mutexattr_setpshared:pthread.h
        sem_init:semaphore.h clock_gettime:time.h timer_create:time.h
        poll:poll.h inet_aton:arpa/inet.h strlcpy:string.h)
    string(REPLACE ":" ";" pair ${sym_header})
    list(GET pair 0 sym)
    list(GET pair 1 header)
    string(TOUPPER ${sym} upper)
    check_symbol_exists(${sym} ${header} HAVE_${upper})
    if(HAVE_${upper})
        add_compile_definitions(HAVE_${upper}=1)
    endif()
endforeach()
unset(CMAKE_REQUIRED_DEFINITIONS)
unset(CMAKE_REQUIRED_LIBRARIES)

option(ENABLE_VULKAN "Enable Vulkan render backend" ON)
option(ENABLE_OPENGL "Enable OpenGL render backend" ON)

# Include directories (order matters: src/include must come before src/slirp to find debug.h first)
include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/Unix
    ${CMAKE_CURRENT_SOURCE_DIR}/CrossPlatform
    ${CMAKE_CURRENT_SOURCE_DIR}/uae_cpu
)

# Define build type
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

# Generate config.h from template
configure_file(${CMAKE_CURRENT_SOURCE_DIR}/config.h.cmake ${CMAKE_BINARY_DIR}/config.h @ONLY)

# ============================================================
# Source files
# ============================================================

# Core video and audio (files in src/ directory)
set(CORE_SRCS
    video.cpp
    audio.cpp
    user_strings.cpp
    prefs.cpp
    prefs_items.cpp
    emul_op.cpp
    disk.cpp
    cdrom.cpp
    scsi.cpp
    extfs.cpp
    serial.cpp
    sony.cpp
    timer.cpp
    adb.cpp
    ether.cpp
    macos_util.cpp
    rom_patches.cpp
    rsrc_patches.cpp
    slot_rom.cpp
    xpram.cpp
)

# UAE CPU emulator sources (files in src/uae_cpu/ directory)
set(UAE_CPU_SRCS
    uae_cpu/basilisk_glue.cpp
    uae_cpu/memory.cpp
    uae_cpu/newcpu.cpp
    uae_cpu/readcpu.cpp
    uae_cpu/fpu/fpu_ieee.cpp
)

# ============================================================
# Generated CPU sources (mirrors Unix/Makefile.in rules)
#   build68k < table68k        -> cpudefs.cpp
#   gencpu                     -> cpuemu.cpp -> cpuemu1..8.cpp, cpustbl.cpp
# ============================================================

set(GEN_CPU_DIR ${CMAKE_CURRENT_BINARY_DIR}/gen_cpu)
file(MAKE_DIRECTORY ${GEN_CPU_DIR})

# cpudefs.cpp: build68k reads the instruction table on stdin
add_executable(build68k uae_cpu/build68k.c)
target_include_directories(build68k PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/uae_cpu
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR})
add_custom_command(
    OUTPUT ${GEN_CPU_DIR}/cpudefs.cpp
    COMMAND build68k < ${CMAKE_CURRENT_SOURCE_DIR}/uae_cpu/table68k > ${GEN_CPU_DIR}/cpudefs.cpp
    DEPENDS build68k ${CMAKE_CURRENT_SOURCE_DIR}/uae_cpu/table68k
    VERBATIM)

# gencpu: writes cputbl.h, cpustbl.cpp, cpuemu.cpp (and _nf variants) to CWD
add_executable(gencpu
    uae_cpu/gencpu.c
    uae_cpu/readcpu.cpp
    ${GEN_CPU_DIR}/cpudefs.cpp)
target_include_directories(gencpu PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/uae_cpu
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_BINARY_DIR})
add_custom_command(
    OUTPUT ${GEN_CPU_DIR}/cpuemu.cpp ${GEN_CPU_DIR}/cpustbl.cpp ${GEN_CPU_DIR}/cputbl.h
    COMMAND gencpu
    WORKING_DIRECTORY ${GEN_CPU_DIR}
    DEPENDS gencpu
    VERBATIM)

# Split cpuemu.cpp into 8 parts (PART_1..PART_8) via marker lines.
add_custom_command(
    OUTPUT ${GEN_CPU_DIR}/cpuemu1.cpp ${GEN_CPU_DIR}/cpuemu2.cpp
           ${GEN_CPU_DIR}/cpuemu3.cpp ${GEN_CPU_DIR}/cpuemu4.cpp
           ${GEN_CPU_DIR}/cpuemu5.cpp ${GEN_CPU_DIR}/cpuemu6.cpp
           ${GEN_CPU_DIR}/cpuemu7.cpp ${GEN_CPU_DIR}/cpuemu8.cpp
    COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/split_cpuemu.sh ${GEN_CPU_DIR}
    DEPENDS gencpu ${GEN_CPU_DIR}/cpuemu.cpp
    VERBATIM)

set(GEN_CPU_SRCS
    ${GEN_CPU_DIR}/cpudefs.cpp
    ${GEN_CPU_DIR}/cpustbl.cpp
    ${GEN_CPU_DIR}/cpuemu1.cpp
    ${GEN_CPU_DIR}/cpuemu2.cpp
    ${GEN_CPU_DIR}/cpuemu3.cpp
    ${GEN_CPU_DIR}/cpuemu4.cpp
    ${GEN_CPU_DIR}/cpuemu5.cpp
    ${GEN_CPU_DIR}/cpuemu6.cpp
    ${GEN_CPU_DIR}/cpuemu7.cpp
    ${GEN_CPU_DIR}/cpuemu8.cpp
)

# Unix-specific source files (files in src/Unix/ directory)
set(UNIX_SRCS
    Unix/main_unix.cpp
    Unix/sys_unix.cpp
    SDL/clip_sdl.cpp
    SDL/overlay.cpp
    Unix/ether_unix.cpp
    Unix/serial_unix.cpp
    Unix/timer_unix.cpp
    Unix/disk_sparsebundle.cpp
    Unix/rpc_unix.cpp
    Unix/prefs_unix.cpp
    Unix/user_strings_unix.cpp
    Unix/xpram_unix.cpp
    Unix/extfs_unix.cpp
    Unix/bincue_unix.cpp
    Unix/Linux/scsi_linux.cpp
    Unix/strlcpy.c
    Unix/sshpty.c
    Unix/tinyxml2.cpp
    dummy/prefs_editor_dummy.cpp
)

# Cross-platform source files (files in src/CrossPlatform/ directory)
set(CROSS_PLATFORM_SRCS
    CrossPlatform/video_blit.cpp
    CrossPlatform/vm_alloc.cpp
    CrossPlatform/sigsegv.cpp
)

# User-mode networking ("ether slirp") uses the system libslirp. The old copy
# in src/slirp/ is no longer built here.
find_package(PkgConfig)
if(PkgConfig_FOUND)
    pkg_check_modules(SLIRP IMPORTED_TARGET slirp>=4.1)
endif()
option(ENABLE_SLIRP "User-mode networking through libslirp" ${SLIRP_FOUND})
if(ENABLE_SLIRP AND NOT SLIRP_FOUND)
    message(FATAL_ERROR "ENABLE_SLIRP needs libslirp development files and pkg-config")
endif()
if(ENABLE_SLIRP)
    set(SLIRP_SRCS Unix/net_slirp.cpp)
else()
    message(WARNING "libslirp not found: building without 'ether slirp' networking")
endif()

# Video backends. Each backend defines VideoInit(), so exactly one is
# selected per build via VIDEO_BACKEND. Render backends (GL/Vulkan) are
# additive on top of the chosen video backend.
set(VIDEO_BACKEND "SDL" CACHE STRING "Video backend to build (SDL)")
set_property(CACHE VIDEO_BACKEND PROPERTY STRINGS SDL)

set(VIDEO_SRCS)
if(VIDEO_BACKEND STREQUAL "SDL")
    list(APPEND VIDEO_SRCS SDL/video_sdl2.cpp)
else()
    message(FATAL_ERROR "Unknown VIDEO_BACKEND '${VIDEO_BACKEND}' (use SDL)")
endif()

# OpenGL render backend (FSR 1 upscaling)
if(ENABLE_OPENGL)
    list(APPEND VIDEO_SRCS SDL/video_gl.cpp)
endif()

# Vulkan render backend (FSR 1 upscaling). Detect shaderc here so the source
# can be appended before add_executable; the later block links/defines it.
set(VULKAN_ENABLED OFF)
if(ENABLE_VULKAN)
    find_library(SHADERC_LIBRARY NAMES shaderc_shared shaderc
                 HINTS ${CMAKE_CURRENT_SOURCE_DIR}/shaderc/lib
                       ${CMAKE_CURRENT_SOURCE_DIR}/../../../BasiliskII/src/shaderc/lib)
    find_path(SHADERC_INCLUDE_DIR shaderc/shaderc.hpp
              HINTS ${CMAKE_CURRENT_SOURCE_DIR}/shaderc/include
                    ${CMAKE_CURRENT_SOURCE_DIR}/../../../BasiliskII/src/shaderc/include)
    if(SHADERC_LIBRARY AND SHADERC_INCLUDE_DIR)
        set(VULKAN_ENABLED ON)
        list(APPEND VIDEO_SRCS SDL/video_vk.cpp)
    else()
        message(STATUS "shaderc not found, Vulkan backend disabled")
        set(ENABLE_VULKAN OFF)
    endif()
endif()

# Platform-specific backends that only compile on their own OS. They are
# built when the host matches, so a cross/other-OS build still includes them.
if(CMAKE_SYSTEM_NAME STREQUAL "BeOS" OR BEOS)
    list(APPEND VIDEO_SRCS BeOS/video_beos.cpp)
elseif(CMAKE_SYSTEM_NAME STREQUAL "AmigaOS" OR AMIGA)
    list(APPEND VIDEO_SRCS AmigaOS/video_amiga.cpp)
endif()

# SDL3 audio source files (files in src/SDL/ directory)
set(SDL3_AUDIO_SRCS
    SDL/audio_sdl.cpp
)

# Monitor descriptions and video drivers
set(VIDEO_DRIVER_SRCS
)

# Main entry point
set(MIN_SRCS
    main.cpp
)

# ============================================================
# Executable configuration
# ============================================================

add_executable(basilisk2
    ${MIN_SRCS}
    ${CORE_SRCS}
    ${UNIX_SRCS}
    ${CROSS_PLATFORM_SRCS}
    ${UAE_CPU_SRCS}
    ${GEN_CPU_SRCS}
    ${SLIRP_SRCS}
    ${VIDEO_SRCS}
    ${SDL3_AUDIO_SRCS}
    ${VIDEO_DRIVER_SRCS}
)

# ============================================================
# Compiler flags
# ============================================================

target_compile_features(basilisk2 PRIVATE cxx_std_17)

# Add compiler optimizations
if(CMAKE_COMPILER_IS_GNUCXX OR CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(basilisk2 PRIVATE
        -O3
        -march=native
        -fomit-frame-pointer
        -fno-strict-aliasing
        -ftree-vectorize
    )
endif()

# ============================================================
# SDL3 linking
find_package(Threads REQUIRED)
target_link_libraries(basilisk2 PRIVATE SDL3::SDL3 Threads::Threads)
if(ENABLE_SLIRP)
    target_compile_definitions(basilisk2 PRIVATE HAVE_SLIRP=1)
    target_link_libraries(basilisk2 PRIVATE PkgConfig::SLIRP)
endif()

# ============================================================
# Include directories for SDL3 and system headers
# ============================================================

target_include_directories(basilisk2
    PRIVATE
        ${CMAKE_BINARY_DIR}
)

# ============================================================
# Define preprocessor options based on build configuration
# ============================================================

target_compile_definitions(basilisk2
    PRIVATE
        OS_LINUX
        USE_SDL3
        USE_SDL_VIDEO
        USE_SDL_AUDIO
        HAVE_SIGINFO_T
        HAVE_SIGACTION=1
        HAVE_MMAP_VM=1
        HAVE_MMAP_ANONYMOUS=1
        HAVE_SYS_MMAN_H=1
        $<$<BOOL:${ENABLE_DIRECT_ADDRESSING}>:DIRECT_ADDRESSING=1>
        DATADIR="/usr/share/basilisk2"
)

# ============================================================
# FSR (FidelityFX Super Resolution) support
# ============================================================

# FSR will be enabled if the library is found; user can download FSR manually
# and point FSR_ROOT to the installed location
set(FSR_ROOT "")
mark_as_advanced(FSR_ROOT)

if(FSR_ROOT AND EXISTS "${FSR_ROOT}/include")
    set(HAVE_FSR ON)
    include_directories(${FSR_ROOT}/include)
    target_compile_definitions(basilisk2 PRIVATE HAVE_FSR)
    # Try to find FSR library
    find_library(FSR_LIBRARY NAMES fsr HINTS ${FSR_ROOT}/lib)
    if(FSR_LIBRARY)
        target_link_libraries(basilisk2 PRIVATE ${FSR_LIBRARY})
    else()
        message(STATUS "FSR library not found, FSR support disabled")
    endif()
else()
    set(HAVE_FSR OFF)
    message(STATUS "FSR support disabled (install FSR to enable)")
endif()

# ============================================================
# OpenGL / Vulkan rendering support
# ============================================================

# Find OpenGL
find_package(OpenGL REQUIRED)
include_directories(${OPENGL_INCLUDE_DIR})

# Find Vulkan
find_package(Vulkan REQUIRED)
include_directories(${VULKAN_HEADERS_INCLUDE_DIR})

if(VULKAN_ENABLED)
    include_directories(${SHADERC_INCLUDE_DIR})
    target_compile_definitions(basilisk2 PRIVATE ENABLE_VULKAN)
    target_link_libraries(basilisk2 PRIVATE Vulkan::Vulkan ${SHADERC_LIBRARY})
    message(STATUS "Vulkan render backend enabled (shaderc: ${SHADERC_LIBRARY})")
endif()

if(ENABLE_OPENGL)
    target_compile_definitions(basilisk2 PRIVATE ENABLE_OPENGL)
    find_package(OpenGL REQUIRED)
    target_link_libraries(basilisk2 PRIVATE OpenGL::GL)
    message(STATUS "OpenGL render backend enabled")
endif()

# ============================================================
# End of CMakeLists.txt
# ============================================================