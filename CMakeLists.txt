cmake_minimum_required(VERSION 3.21)
project(Moto_GP4_Recomp LANGUAGES CXX)

# MotoGP 4 (NTSC-U, SLUS-21159) on BozoEngine: the game's EE code recompiled by bozo-recomp, every library and kernel
# call answered natively by the engine's runtime. No PS2 hardware model.
# The ELF comes from the player's own disc (scripts/extract_iso.sh puts it in game/).
#
# A SKELETON: it imports the engine and checks the ELF. The rest (the prepared image, the externals list, bozo-recomp's
# translation, the port's runtime and the executables mgp4-headless and motogp4) is this port's own work: copy
# it from a finished port (Onimusha_Recomp, Shinobido_WOTN_Recomp or Amplitude_Recomp) and rename.

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(MGP4_GAME_DIR "${CMAKE_SOURCE_DIR}/game" CACHE PATH "User-owned extracted disc files")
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
set(BOZO_APP ${MGP4_WINDOW} CACHE BOOL "" FORCE)
set(BOZO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory("${BOZO_ENGINE_DIR}" BozoEngine)

set(mgp4_elf ${MGP4_GAME_DIR}/SLUS_211.59)
if(NOT EXISTS ${mgp4_elf})
  message(FATAL_ERROR "${mgp4_elf} not found: run scripts/extract_iso.sh <iso> first")
endif()
