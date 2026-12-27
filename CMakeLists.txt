cmake_minimum_required(VERSION 3.21)
project(Moto_GP4_Recomp LANGUAGES CXX)

# MotoGP 4 (NTSC-U, SLUS-21159) on BozoEngine: the game's EE code recompiled by bozo-recomp, every library and kernel
# call answered natively by the engine's runtime. No PS2 hardware model.
# The ELF comes from the player's own disc (scripts/extract_iso.sh puts it in game/).
#
# Laid out as CoD:WaW's (Call_Of_Duty_World_At_War_Recomp: SDK 3.1, a stripped executable named by recomp/mgp4_symbols.txt,
# the game's own IOP modules compiled by BozoEngine's native IRX tools).

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(MGP4_GAME_DIR "${CMAKE_SOURCE_DIR}/game" CACHE PATH "User-owned extracted disc files")
set(MGP4_ISO "${CMAKE_SOURCE_DIR}/MotoGP 4 (USA).iso" CACHE FILEPATH "User-owned NTSC-U disc image")
if(NOT EXISTS "${MGP4_ISO}")
  message(WARNING "${MGP4_ISO}: no disc image there; the runners will need --iso FILE (or set -DMGP4_ISO=FILE)")
endif()
# BozoEngine: the release cmake/bozo_engine.json pins, fetched into BozoEngine/ (cmake/bozo_engine_fetch.cmake), unless
# BOZO_ENGINE_DIR names another tree (a BozoEngine checkout, to work on the engine and the port together).
set(BOZO_ENGINE_DIR "" CACHE PATH "BozoEngine's source tree (default: the release cmake/bozo_engine.json pins, in BozoEngine/)")
if(NOT BOZO_ENGINE_DIR OR BOZO_ENGINE_DIR STREQUAL "${CMAKE_SOURCE_DIR}/BozoEngine")
  include("${CMAKE_SOURCE_DIR}/cmake/bozo_engine_fetch.cmake")
  set(BOZO_ENGINE_DIR "${bozo_engine_tree}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/cmake/bozo_engine.json")
endif()
if(NOT EXISTS "${BOZO_ENGINE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "No BozoEngine at ${BOZO_ENGINE_DIR}")
endif()
option(MGP4_WINDOW "Build the SDL3 native game window (motogp4) next to mgp4-headless" ON)
option(MGP4_GUI_SUBSYSTEM "motogp4.exe without a console window (the release's build, tools/mgp4_build.py)" OFF)
set(BOZO_APP ${MGP4_WINDOW} CACHE BOOL "" FORCE)
set(BOZO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
# No online play here: without this the engine downloads the library of its invite codes as it is configured, and the
# player's build (the kit) is an offline one.
set(BOZO_INVITES OFF CACHE BOOL "" FORCE)
# The movies' decoder (BozoEngine's libmpeg: FFmpeg's MPEG-2 video, runtime/mgp4_movie.cpp): a minimal static FFmpeg in
# MGP4_FFMPEG_ROOT when there is one (the release's build kit), handed to BozoEngine as BOZO_FFMPEG_ROOT. Without it the
# system's FFmpeg through pkg-config (MSYS2's: its DLLs beside the game); without any, the movies are skipped. The
# release's build requires it (tools/mgp4_build.py: -DBOZO_REQUIRE_FFMPEG=ON).
set(BOZO_REQUIRE_FFMPEG OFF CACHE BOOL "Fail configuration without native movie decoding")
set(MGP4_FFMPEG_ROOT "" CACHE PATH "Minimal static FFmpeg (include/, lib/: the build kit's)")
if(MGP4_FFMPEG_ROOT AND EXISTS "${MGP4_FFMPEG_ROOT}/lib/libavcodec.a")
  set(BOZO_FFMPEG_ROOT "${MGP4_FFMPEG_ROOT}" CACHE PATH "FFmpeg folder (include/, lib/) for libmpeg's decoder" FORCE)
  message(STATUS "MotoGP 4: the movies' FFmpeg from ${MGP4_FFMPEG_ROOT} (static, MPEG-2 only)")
endif()
add_subdirectory("${BOZO_ENGINE_DIR}" BozoEngine)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(mgp4_elf ${MGP4_GAME_DIR}/SLUS_211.59)
set(mgp4_symbols ${CMAKE_SOURCE_DIR}/recomp/mgp4_symbols.txt)
# mgp4_prep: the lists made before translation; mgp4_gen: bozo-recomp's output only (it removes any other mgp4_* file).
set(mgp4_prep ${CMAKE_BINARY_DIR}/mgp4_prep)
set(mgp4_gen ${CMAKE_BINARY_DIR}/mgp4_gen)
file(MAKE_DIRECTORY ${mgp4_prep} ${mgp4_gen})
if(NOT EXISTS ${mgp4_elf})
  message(FATAL_ERROR "${mgp4_elf} not found: run scripts/extract_iso.sh <iso> first")
endif()
file(GLOB mgp4_port_sources CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/mgp4_*.cpp)

# The image bozo-recomp translates and the runner loads (tools/mgp4_prepare.py: the SHA-1 checked, .vutext not code).
set(mgp4_image ${mgp4_prep}/mgp4.elf)
add_custom_command(OUTPUT ${mgp4_image}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_prepare.py ${mgp4_elf} ${mgp4_image}
  DEPENDS ${mgp4_elf} ${CMAKE_SOURCE_DIR}/tools/mgp4_prepare.py
  COMMENT "Preparing SLUS_211.59")

# Explicit entries: the vtables' slots (found through the kept RTTI) and the code pointers in data (tools/mgp4_entries.py).
set(mgp4_entries ${mgp4_prep}/mgp4.entries)
add_custom_command(OUTPUT ${mgp4_entries}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_entries.py ${mgp4_elf} ${mgp4_entries} --report ${mgp4_prep}/mgp4_vtables.txt
  DEPENDS ${mgp4_elf} ${CMAKE_SOURCE_DIR}/tools/mgp4_entries.py
  COMMENT "Listing the vtables and code pointers of SLUS_211.59")

# The externals: library and kernel functions named by the symbol map become stubs the runtime answers; every address
# the port registers (tools/mgp4_overrides_list.py scans runtime/) becomes an override or a native site. The names the
# game's own code keeps (recomp/mgp4_guest_names.txt) are left out of the map it reads.
set(mgp4_externals ${mgp4_prep}/mgp4_externals.txt)
set(mgp4_guest_names ${CMAKE_SOURCE_DIR}/recomp/mgp4_guest_names.txt)
set(mgp4_symbols_native ${mgp4_prep}/mgp4_symbols_native.txt)
add_custom_command(OUTPUT ${mgp4_externals}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_overrides_list.py ${CMAKE_SOURCE_DIR}/runtime ${mgp4_prep}/mgp4_overrides.txt
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_symbols_native.py ${mgp4_symbols} ${mgp4_guest_names} ${mgp4_symbols_native}
  COMMAND bozo-externals ${mgp4_image} ${mgp4_externals} --symbols ${mgp4_symbols_native} --overrides ${mgp4_prep}/mgp4_overrides.txt
  DEPENDS bozo-externals ${mgp4_image} ${mgp4_symbols} ${mgp4_guest_names} ${CMAKE_SOURCE_DIR}/tools/mgp4_symbols_native.py
          ${CMAKE_SOURCE_DIR}/tools/mgp4_overrides_list.py ${mgp4_port_sources}
  COMMENT "Listing the externals of SLUS_211.59")

set(mgp4_chunks 32)
set(mgp4_sources ${mgp4_gen}/mgp4_functions.h ${mgp4_gen}/mgp4_table.cpp)
math(EXPR mgp4_last "${mgp4_chunks} - 1")
foreach(i RANGE ${mgp4_last})
  if(i LESS 10)
    list(APPEND mgp4_sources ${mgp4_gen}/mgp4_00${i}.cpp)
  else()
    list(APPEND mgp4_sources ${mgp4_gen}/mgp4_0${i}.cpp)
  endif()
endforeach()
add_custom_command(OUTPUT ${mgp4_sources}
  COMMAND bozo-recomp ${mgp4_image} ${mgp4_gen} --prefix mgp4 --files ${mgp4_chunks} --no-comments
          --externals ${mgp4_externals} --symbols ${mgp4_symbols} --entries ${mgp4_entries} --report ${mgp4_prep}/mgp4_report.txt
  DEPENDS bozo-recomp ${mgp4_image} ${mgp4_externals} ${mgp4_symbols} ${mgp4_entries}
  COMMENT "Recompiling SLUS_211.59")
add_custom_target(mgp4_generate DEPENDS ${mgp4_sources})

add_library(mgp4_game STATIC ${mgp4_sources})
target_link_libraries(mgp4_game PUBLIC bozo_runtime_headers)
target_include_directories(mgp4_game PUBLIC ${mgp4_gen} PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_compile_options(mgp4_game PRIVATE -O1 -w -ffp-contract=off)

# The game's own IOP modules, statically compiled from the player's disc (tools/mgp4_bozo_audio.py, docs/native-irx.md in
# BozoEngine): NUFILE, NUSOUND, NUSNDSTR.
set(mgp4_audio_gen ${CMAKE_BINARY_DIR}/mgp4_audio_gen)
set(mgp4_audio_names NUFILE NUSOUND NUSNDSTR)
set(mgp4_audio_outputs ${mgp4_audio_gen}/mgp4_audio_modules.h)
set(mgp4_audio_inputs)
set(mgp4_audio_code)
foreach(module ${mgp4_audio_names})
  string(TOLOWER "${module}" lower)
  list(APPEND mgp4_audio_outputs ${mgp4_audio_gen}/${lower}_iop.cpp)
  list(APPEND mgp4_audio_code ${mgp4_audio_gen}/${lower}_iop.cpp)
  list(APPEND mgp4_audio_inputs ${MGP4_GAME_DIR}/MODULES/${module}.IRX)
endforeach()
add_custom_command(OUTPUT ${mgp4_audio_outputs}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_bozo_audio.py ${MGP4_GAME_DIR} ${mgp4_audio_gen} ${BOZO_ENGINE_DIR}
  DEPENDS ${mgp4_audio_inputs} ${CMAKE_SOURCE_DIR}/tools/mgp4_bozo_audio.py
          ${BOZO_ENGINE_DIR}/tools/native_irx/relocate.py ${BOZO_ENGINE_DIR}/tools/native_irx/recompile.py
  COMMENT "Statically recompiling the IOP modules")
add_custom_target(mgp4_native_audio DEPENDS ${mgp4_audio_outputs})
add_library(mgp4_audio_code OBJECT ${mgp4_audio_code})
target_link_libraries(mgp4_audio_code PRIVATE bozo_runtime_headers)
target_compile_options(mgp4_audio_code PRIVATE -O1 -w)

# The VU0 microprogram (the images the game sends through VIF0, 3 entries) as C++ (tools/mgp4_vu0_gen.py):
# Registry::vu0Program.
set(mgp4_vu0_cpp ${CMAKE_BINARY_DIR}/mgp4_vu0_gen/mgp4_vu0.cpp)
add_custom_command(OUTPUT ${mgp4_vu0_cpp}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/mgp4_vu0_gen
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_vu0_gen.py ${mgp4_elf} ${mgp4_vu0_cpp}
  DEPENDS ${mgp4_elf} ${CMAKE_SOURCE_DIR}/tools/mgp4_vu0_gen.py ${CMAKE_SOURCE_DIR}/tools/mgp4_vu0_pairs.py
  COMMENT "Translating the VU0 microprogram")
add_library(mgp4_vu0_code OBJECT ${mgp4_vu0_cpp})
target_link_libraries(mgp4_vu0_code PRIVATE bozo_runtime_headers)
target_compile_options(mgp4_vu0_code PRIVATE -O1 -march=x86-64-v2 -w -ffp-contract=off)

# The VU1 microprograms of .vutext (the race's 3D) as C++ (tools/mgp4_vu1_gen.py; runtime/mgp4_vu1.cpp runs them).
set(mgp4_vu1_cpp ${CMAKE_BINARY_DIR}/mgp4_vu1_gen/mgp4_vu1_programs.cpp)
add_custom_command(OUTPUT ${mgp4_vu1_cpp}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/mgp4_vu1_gen
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/mgp4_vu1_gen.py ${mgp4_elf} ${mgp4_vu1_cpp}
  DEPENDS ${mgp4_elf} ${CMAKE_SOURCE_DIR}/tools/mgp4_vu1_gen.py ${CMAKE_SOURCE_DIR}/tools/mgp4_vu0_pairs.py
  COMMENT "Translating the VU1 microprograms")
add_library(mgp4_vu1_code OBJECT ${mgp4_vu1_cpp})
target_link_libraries(mgp4_vu1_code PRIVATE bozo_runtime_headers)
target_include_directories(mgp4_vu1_code PRIVATE ${CMAKE_SOURCE_DIR}/runtime)
target_compile_options(mgp4_vu1_code PRIVATE -O2 -march=x86-64-v2 -w -ffp-contract=off)

set(mgp4_runtime_sources ${mgp4_port_sources} $<TARGET_OBJECTS:mgp4_audio_code> $<TARGET_OBJECTS:mgp4_vu0_code>
  $<TARGET_OBJECTS:mgp4_vu1_code>)
list(FILTER mgp4_runtime_sources EXCLUDE REGEX "mgp4_main\\.cpp$")
set(mgp4_defs MGP4_DEFAULT_ELF="${mgp4_image}" MGP4_DEFAULT_ISO="${MGP4_ISO}" MGP4_SYMBOL_MAP="${mgp4_symbols}")

add_executable(mgp4-headless runtime/mgp4_main.cpp ${mgp4_runtime_sources})
target_link_libraries(mgp4-headless PRIVATE mgp4_game bozo_host $<$<PLATFORM_ID:Windows>:winmm>)
target_include_directories(mgp4-headless PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${mgp4_audio_gen})
add_dependencies(mgp4-headless mgp4_native_audio)
target_compile_definitions(mgp4-headless PRIVATE ${mgp4_defs})
if(MINGW)
  target_link_options(mgp4-headless PRIVATE -static)
endif()

# The game in a window (SDL3, OpenGL 3.3): the same port, the PC's pads and sound.
if(MGP4_WINDOW)
  add_executable(motogp4 runtime/mgp4_main.cpp runtime/app/mgp4_settings_ui.cpp runtime/app/mgp4_triggers.cpp
                 ${mgp4_runtime_sources})
  target_link_libraries(motogp4 PRIVATE mgp4_game bozo_host bozo_app $<$<PLATFORM_ID:Windows>:winmm>)
  target_include_directories(motogp4 PRIVATE ${CMAKE_SOURCE_DIR}/runtime ${mgp4_audio_gen})
  add_dependencies(motogp4 mgp4_native_audio)
  target_compile_definitions(motogp4 PRIVATE MGP4_WITH_WINDOW ${mgp4_defs})
  if(MGP4_GUI_SUBSYSTEM)
    # The release's build (tools/mgp4_build.py): no console window (the launcher starts it).
    set_target_properties(motogp4 PROPERTIES WIN32_EXECUTABLE TRUE)
  endif()
  if(WIN32)
    # The window's icon (docs/branding/make_logo.py), the UTF-8 manifest and the version information.
    enable_language(RC)
    set_source_files_properties(runtime/app/motogp4.rc PROPERTIES OBJECT_DEPENDS
      "${CMAKE_SOURCE_DIR}/runtime/app/motogp4.ico;${CMAKE_SOURCE_DIR}/runtime/app/motogp4.manifest")
    target_sources(motogp4 PRIVATE runtime/app/motogp4.rc)
  endif()
  if(MINGW)
    target_link_options(motogp4 PRIVATE -static)
    get_filename_component(mgp4_toolchain_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
    add_custom_command(TARGET motogp4 POST_BUILD
      COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:motogp4> -DSEARCH=${mgp4_toolchain_bin}
              -P ${CMAKE_SOURCE_DIR}/cmake/copy_runtime_dlls.cmake)
  endif()
endif()
