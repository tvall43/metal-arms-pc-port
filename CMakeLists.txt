cmake_minimum_required(VERSION 3.20)
project(ma C CXX)

# ---------------------------------------------------------------------------
# This rebuilds the original Metal Arms Windows target (App/ma/win/ma_win.vcproj)
# with mingw-w64 instead of Visual Studio .NET 2003.
#
#   . /workspaces/ma/tools/env.sh
#   cmake -S . -B ../build -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake
#   cmake --build ../build -j8
# ---------------------------------------------------------------------------

# The Windows game is /MACHINE:I386 and assumes 32-bit long and 4-byte pointers.
# A 64-bit Windows target would introduce silent type bugs, so refuse it there
# outright rather than let it look like it works. The Linux build is the fork's
# macOS architecture: 64-bit code with every 32-bit-pointer assumption made
# explicit (FPTR32/fang_Ptr in fang.h), so it is the one allowed exception.
if(UNIX AND NOT APPLE)
  if(NOT CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|amd64|aarch64|arm64)$")
    message(FATAL_ERROR "The Linux build of ma supports x86_64 and arm64; got ${CMAKE_SYSTEM_PROCESSOR}.")
  endif()
  set(MA_LINUX ON)
elseif(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
  message(FATAL_ERROR
    "ma must be built 32-bit (i686-w64-mingw32); got ${CMAKE_SIZEOF_VOID_P}-byte pointers. "
    "Configure with -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw-i686.cmake")
endif()

# _FANGDEF_WINGC selects GameCube alignment and disables the SSE paths in
# fmath_vec/fangalign. The original vcproj files were inconsistent: the
# fang2win Debug library was built WITH it while ma_win was built WITHOUT it,
# which is an ABI hazard since those macros change struct layout. Keep one
# setting across every target here; default off matches retail semantics.
option(MA_WINGC "GameCube alignment, no SSE (must match across all targets)" OFF)
if(MA_LINUX)
  # The same configuration as the Windows and macOS builds: GameCube alignment,
  # no SSE vector paths (arm64 has no SSE; x86_64 keeps one layout everywhere).
  set(MA_WINGC ON CACHE BOOL "GameCube alignment, no SSE (must match across all targets)" FORCE)
endif()

# Bink video backend.  "internal" (the shipping default since R149) compiles
# the portable decoder in Lib/Bink/internal into ma_win and removes the
# binkw32.lib import.  "external" keeps the retail/FFmpeg binkw32.dll drop-in
# as a fallback build.
set(MA_BINK_BACKEND "internal" CACHE STRING "Bink backend: internal or external")
set_property(CACHE MA_BINK_BACKEND PROPERTY STRINGS external internal)
if(NOT MA_BINK_BACKEND MATCHES "^(external|internal)$")
  message(FATAL_ERROR "MA_BINK_BACKEND must be external or internal, got '${MA_BINK_BACKEND}'")
endif()

# The MFC debug shell is excluded (see cmake/gen_sources.py). Without this the
# build still tries to link the asset browser and vidmode picker.
option(MA_BUILD_SHELL "Build the MFC debug shell (requires MSVC; mingw cannot)" OFF)

if(MA_BUILD_SHELL)
  message(FATAL_ERROR "MA_BUILD_SHELL requires MFC and is not supported by this toolchain")
endif()

# C++11 is required, not cosmetic: the engine's vector/quaternion types are
# type-punning unions whose members have non-trivial constructors (e.g.
# CFVec4A inside CFVec3A). GCC only accepts those from -std=c++11 onward
# ("unrestricted unions"); in C++98 mode every use is a hard error. The
# SmallAMX interpreter also relies on computed goto, hence the GNU extensions.
set(CMAKE_CXX_STANDARD 11)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS ON)          # gnu++11: computed gotos, anonymous structs
set(CMAKE_C_STANDARD 99)

add_compile_options(
  -fpermissive                        # 2003 MSVC code; downgrade what we can
  # GCC 16 at -O2 or -O3 builds an exe that crashes in fworld_CreateGameObjects
  # while the first world loads, and this flag removes the crash. The code was
  # written for MSVC and reads values through pointers of another type, such as
  # *(u32 *)&f in fmath_Fcheck. (Ported from the fork's #20.)
  -fno-strict-aliasing
  -Wno-deprecated-declarations
  -Wno-unused-variable
  -Wno-unused-but-set-variable
  -Wno-unused-function
  -Wno-unknown-pragmas
  -Wno-write-strings
  -Wno-invalid-offsetof
  -Wno-pointer-to-int-cast
  -Wno-int-to-pointer-cast
  -Wno-long-long
)
if(MA_LINUX)
  add_compile_options(
    -fms-extensions                   # __declspec, __int64 and pointer-to-u32 casts
    -fshort-wchar                     # wchar_t is 16 bits wide in the game data
    -fwrapv
    -ffp-contract=off                 # no fused multiply-add: keep the x86 float results
    -fno-delete-null-pointer-checks
    -fno-omit-frame-pointer           # the crash logger walks RIP/RBP chains
    # ma_window_Alloc() owns every allocation that a 32-bit value can point at.
    "SHELL:-include ${CMAKE_CURRENT_SOURCE_DIR}/compat/posix/ma_window.h"
  )
endif()

# Link the MinGW runtime statically. Otherwise ma_win.exe imports
# libgcc_s_dw2-1.dll and libstdc++-6.dll, which then have to be shipped next to
# it -- Wine reported exactly that as a load failure. -static-libgcc and
# -static-libstdc++ remove those two, and -static also folds in winpthread, so
# the executable is self-contained.
if (MINGW)
  # -static rather than the individual -static-lib* flags: CMake reorders the
  # libraries after them, which left libwinpthread-1.dll still imported.
  add_link_options(-static)
endif()

include(cmake/sources_smallamx.cmake)
include(cmake/sources_fang2win.cmake)
include(cmake/sources_ma_win.cmake)

# Definitions shared by every target. Kept uniform so the game and the engine
# library cannot disagree about struct layout.
if(MA_LINUX)
  add_compile_definitions(MA_LINUX _GNU_SOURCE)
endif()
add_compile_definitions(
  WIN32
  _FANGDEF_PLATFORM_WIN
  $<$<CONFIG:Debug>:_DEBUG>
  $<$<CONFIG:Release>:NDEBUG>
  _FANGDEF_ENABLE_DEV_FEATURES
)
if(MA_WINGC)
  add_compile_definitions(_FANGDEF_WINGC)
endif()

# Optional banner tag for one-off configurations, e.g. -DMA_BUILD_TAG=" (O2)".
# It only affects the "[ma] port build" line, so a test exe can be told apart
# from the ordinary build of the same round without changing the round itself.
if(MA_BUILD_TAG)
  add_compile_definitions("MA_PORT_BUILD_TAG=\"${MA_BUILD_TAG}\"")
endif()

# ---------------------------------------------------------------------------
# SmallAMX -- the scripting VM (Pawn-like) the game logic is scripted against.
# Third-party C, needs <stdint.h> types that used to arrive transitively.
# ---------------------------------------------------------------------------
add_library(smallamx STATIC ${SMALLAMX_SOURCES})
target_include_directories(smallamx PUBLIC Lib/SmallAMX)
target_compile_definitions(smallamx PRIVATE AMX_NODYNAL)
target_compile_options(smallamx PRIVATE -include stdint.h)

# ---------------------------------------------------------------------------
# Fang2 -- engine core plus the D3D8 renderer.
# ---------------------------------------------------------------------------
# compat/mfc.cpp implements the CWinThread subset fdx8loop.cpp uses. It is
# listed here rather than in cmake/sources_fang2win.cmake because that file is
# generated from the .vcproj by cmake/gen_sources.py and must stay in sync.
# compat/d3dx8_compat.cpp supplies the D3DX8 entry points mingw does not have
# (D3DXLoadSurfaceFromMemory, D3DXCreateCubeTexture).
if(MA_LINUX)
  list(REMOVE_ITEM FANG2WIN_SOURCES
    Lib/Fang2/dx/fdx8padio.cpp        # DirectInput/XInput; fmacpadio replaces it
  )
endif()
add_library(fang2win STATIC ${FANG2WIN_SOURCES}
  compat/mfc.cpp
  compat/d3dx8_compat.cpp
  Lib/Fang2/pc_mods.cpp
)
if(MA_LINUX)
  target_sources(fang2win PRIVATE
    Lib/Fang2/posix/fmacpadio.cpp
    compat/posix/win32_shim.cpp
    compat/posix/user32_sdl.cpp
    compat/posix/dlgctrl.cpp
    compat/posix/wide_shim.cpp
    compat/posix/dsound_sdl.cpp
  )
  set(MA_DXVK_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/build/deps/dxvk-install" CACHE PATH
    "Install folder of DXVK native (tools/linux_dxvk.sh)")
  # Pick the DXVK build matching the target, so a tree with both an x86_64 and
  # an aarch64 install never links the other architecture's shared library.
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)$")
    set(MA_DXVK_LIB_DIR "${MA_DXVK_ROOT}/lib/aarch64-linux-gnu")
  else()
    set(MA_DXVK_LIB_DIR "${MA_DXVK_ROOT}/lib/x86_64-linux-gnu")
  endif()
  find_library(MA_DXVK_D3D8 dxvk_d3d8
    PATHS "${MA_DXVK_LIB_DIR}" "${MA_DXVK_ROOT}/lib"
    NO_DEFAULT_PATH REQUIRED)
  # d3d8 links d3d9. It is linked directly as well: the executable's $ORIGIN
  # run path finds its own direct dependencies only (a RUNPATH is not
  # transitive), and the release zip keeps both libraries beside it.
  find_library(MA_DXVK_D3D9 dxvk_d3d9
    PATHS "${MA_DXVK_LIB_DIR}" "${MA_DXVK_ROOT}/lib"
    NO_DEFAULT_PATH REQUIRED)
  find_package(SDL3 REQUIRED CONFIG)
  # compat/posix comes first: its windows.h adds to the DXVK one with #include_next.
  target_include_directories(fang2win PUBLIC compat/posix "${MA_DXVK_ROOT}/include/dxvk")
  # --no-as-needed around d3d9: the executable calls no d3d9 symbol itself,
  # so the default would drop the library from the NEEDED list.
  target_link_libraries(fang2win PUBLIC smallamx SDL3::SDL3 "${MA_DXVK_D3D8}"
    "-Wl,--no-as-needed" "${MA_DXVK_D3D9}" "-Wl,--as-needed")
endif()
target_include_directories(fang2win PUBLIC
  Lib/Fang2
  Lib/Fang2/dx
  Lib/SmallAMX
  Lib/Bink
  compat
)
if(NOT MA_LINUX)
  target_include_directories(fang2win PUBLIC third_party/SDL3/include)
endif()
target_include_directories(fang2win PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
if(NOT MA_LINUX)
  target_link_libraries(fang2win PUBLIC
    smallamx
    d3d8                # renderer device
    dinput8             # pad
    dsound              # sound
    winmm               # timers
    dxguid
    uuid
    gdi32
    ole32
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL3/lib/libSDL3.dll.a
  )
endif()

# ---------------------------------------------------------------------------
# In-tree Bink backend (optional).
# ---------------------------------------------------------------------------
# The decoder and the 14-function ABI are built into a static library.  The
# game and fang2win must see __RADINEXE__ so bink.h declares the functions as
# plain static symbols instead of dllimport; the internal library defines it
# for its own translation unit as well.
if(MA_BINK_BACKEND STREQUAL "internal")
  add_library(bink_internal STATIC
    Lib/Bink/internal/bink_audio.cpp
    Lib/Bink/internal/bink_dct.cpp
    Lib/Bink/internal/bink_decoder.cpp
    Lib/Bink/internal/bink_idct.cpp
    Lib/Bink/internal/bink_tables.cpp
    Lib/Bink/internal/bink_video.cpp
    Lib/Bink/internal/bink_internal_abi.cpp
  )
  target_include_directories(bink_internal PUBLIC
    Lib/Bink
    Lib/Bink/internal
  )
  target_compile_definitions(bink_internal PRIVATE __RADINEXE__)
  # Malformed/mod movie bitstreams can push the integer IDCT outside the
  # mathematical range.  Signed wrap keeps that defined; retail files are
  # unaffected and validation against FFmpeg is unchanged.
  target_compile_options(bink_internal PRIVATE -fwrapv)
  if(NOT MA_LINUX)
    target_link_libraries(bink_internal PUBLIC d3d8 dsound)
  else()
    target_link_libraries(bink_internal PUBLIC fang2win)
  endif()
  target_compile_definitions(fang2win PUBLIC __RADINEXE__)
endif()

# ---------------------------------------------------------------------------
# ma_win -- the game.
# ---------------------------------------------------------------------------
# App/ma/win/main_win.cpp is not in the original .vcproj: the retail PC build
# got its entry point from MFC (CMa_winApp in App/ma/win/ma_win.cpp, excluded
# below as it needs real MFC). main_win.cpp supplies a plain WinMain that runs
# the same fang_Init/Fang_ConfigDefs/fang_Startup/gameloop_Start sequence.
if(MA_LINUX)
  # "metalarms" runs main_win.cpp without the launch dialog and the disc
  # extraction. compat/posix/ma_window.cpp is part of the executable because it
  # replaces operator new and delete for the program (the shims, SDL3 and DXVK
  # keep the system ones).
  set(MA_EXE metalarms)
  add_executable(metalarms
    ${MA_WIN_SOURCES}
    App/ma/win/main_win.cpp
    compat/posix/ma_window.cpp
  )
  # The program links at its low non-PIE base, so every 32-bit value of the
  # game can address the image; the heap is reserved at 1 GB (ma_window.cpp).
  # The static C++ runtime keeps the replaced operators inside the program.
  target_link_options(metalarms PRIVATE
    -no-pie -static-libstdc++ -static-libgcc
  )
  target_sources(metalarms PRIVATE App/ma/win/xiso_extract.cpp)
  # The release zip holds metalarms next to the DXVK libraries it links,
  # so its run path is the executable's own folder (no build machine path).
  set_target_properties(metalarms PROPERTIES
    BUILD_WITH_INSTALL_RPATH TRUE
    INSTALL_RPATH "$ORIGIN"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
else()
  set(MA_EXE ma_win)
  add_executable(ma_win
    ${MA_WIN_SOURCES}
    App/ma/win/main_win.cpp
    App/ma/win/xiso_extract.cpp
  )
endif()
target_include_directories(${MA_EXE} PRIVATE
  App/ma
  App/ma/win
  App/ma/Ai
  Lib/Fang2
  Lib/Fang2/dx
  Lib/SmallAMX
  Lib/Bink
  compat
)
# Keep SDL3.dll beside the locally built exe so Wine/native test runs have the
# same runtime the release package ships.
add_custom_command(TARGET ${MA_EXE} POST_BUILD
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
          ${CMAKE_CURRENT_SOURCE_DIR}/third_party/SDL3/bin/SDL3.dll
          $<TARGET_FILE_DIR:${MA_EXE}>
)
if(MA_BINK_BACKEND STREQUAL "internal")
  target_compile_definitions(${MA_EXE} PRIVATE __RADINEXE__)
  target_link_libraries(${MA_EXE} PRIVATE
    fang2win
    bink_internal
  )
else()
  target_link_libraries(${MA_EXE} PRIVATE
    fang2win
    ${CMAKE_CURRENT_SOURCE_DIR}/Lib/Bink/binkw32.lib   # Bink video (App/ma/win/binkw32.dll)
  )
endif()
