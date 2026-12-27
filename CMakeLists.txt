cmake_minimum_required(VERSION 3.21)
project(The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp LANGUAGES CXX)

# The Lord of the Rings: The Return of the King (NTSC-U, SLUS-20770) on BozoEngine: the game's EE code recompiled by bozo-recomp, every library and kernel
# call answered natively by the engine's runtime. No PS2 hardware model.
# The ELF comes from the player's own disc (scripts/extract_iso.sh puts it in game/).
#
# A SKELETON: it imports the engine and checks the ELF. The rest (the prepared image, the externals list, bozo-recomp's
# translation, the port's runtime and the executables rotk-headless and rotk) is this port's own work: copy
# it from a finished port (Onimusha_Recomp, Shinobido_WOTN_Recomp or Amplitude_Recomp) and rename.

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(ROTK_GAME_DIR "${CMAKE_SOURCE_DIR}/game" CACHE PATH "User-owned extracted disc files")
set(BOZO_ENGINE_DIR "${CMAKE_SOURCE_DIR}/BozoEngine" CACHE PATH "Pinned native engine source")
option(ROTK_WINDOW "Build the SDL3 native game window (rotk) next to rotk-headless" ON)
set(BOZO_APP ${ROTK_WINDOW} CACHE BOOL "" FORCE)
set(BOZO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
add_subdirectory("${BOZO_ENGINE_DIR}" BozoEngine)

set(rotk_elf ${ROTK_GAME_DIR}/SLUS_207.70)
if(NOT EXISTS ${rotk_elf})
  message(FATAL_ERROR "${rotk_elf} not found: run scripts/extract_iso.sh <iso> first")
endif()
