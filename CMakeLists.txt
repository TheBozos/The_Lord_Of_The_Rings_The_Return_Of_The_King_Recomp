cmake_minimum_required(VERSION 3.21)
project(The_Lord_Of_The_Rings_The_Return_Of_The_King_Recomp LANGUAGES CXX)

# The Lord of the Rings: The Return of the King (NTSC-U, SLUS-20770) on BozoEngine: the game's EE code recompiled by
# bozo-recomp, every library and kernel call answered natively by the engine's runtime. No PS2 hardware model.
# The ELF comes from the player's own disc (scripts/extract_iso.sh puts it in game/).

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

set(ROTK_GAME_DIR "${CMAKE_SOURCE_DIR}/game" CACHE PATH "User-owned extracted disc files")
set(ROTK_ISO "${CMAKE_SOURCE_DIR}/Lord of the Rings, The - The Return of the King (USA).iso" CACHE FILEPATH
    "User-owned NTSC-U disc image")
# BozoEngine: the release cmake/bozo_engine.json pins, fetched into BozoEngine/ (cmake/bozo_engine_fetch.cmake), unless
# BOZO_ENGINE_DIR names another tree (development: a BozoEngine checkout).
set(BOZO_ENGINE_DIR "" CACHE PATH "BozoEngine's source tree (default: the release cmake/bozo_engine.json pins, in BozoEngine/)")
if(NOT BOZO_ENGINE_DIR OR BOZO_ENGINE_DIR STREQUAL "${CMAKE_SOURCE_DIR}/BozoEngine")
  include("${CMAKE_SOURCE_DIR}/cmake/bozo_engine_fetch.cmake")
  set(BOZO_ENGINE_DIR "${bozo_engine_tree}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/cmake/bozo_engine.json")
endif()
option(ROTK_WINDOW "Build the SDL3 native game window (rotk) next to rotk-headless" ON)
option(ROTK_GUI_SUBSYSTEM "rotk.exe without a console window (the release's build, tools/rotk_build.py)" OFF)
set(BOZO_APP ${ROTK_WINDOW} CACHE BOOL "" FORCE)
set(BOZO_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(BOZO_REQUIRE_FFMPEG ON CACHE BOOL "The movies need native decoding" FORCE)
# The movies' decoder: the minimal static FFmpeg of scripts/build_ffmpeg.sh (MPEG-2 video only; build_runtime.sh
# builds it when missing), handed to BozoEngine as BOZO_FFMPEG_ROOT. Empty, or not built: the system's FFmpeg through
# pkg-config (on Windows MSYS2's, whose ~80 DLLs the post-link step below then copies next to the executables).
set(ROTK_FFMPEG_ROOT "${CMAKE_SOURCE_DIR}/build/ffmpeg" CACHE PATH "Minimal static FFmpeg (scripts/build_ffmpeg.sh)")
if(ROTK_FFMPEG_ROOT AND EXISTS "${ROTK_FFMPEG_ROOT}/lib/libavcodec.a")
  set(BOZO_FFMPEG_ROOT "${ROTK_FFMPEG_ROOT}" CACHE PATH "FFmpeg folder (include/, lib/) for libmpeg's decoder" FORCE)
  message(STATUS "ROTK: the movies' FFmpeg from ${ROTK_FFMPEG_ROOT} (static, MPEG-2 only)")
else()
  set(BOZO_FFMPEG_ROOT "" CACHE PATH "FFmpeg folder (include/, lib/) for libmpeg's decoder" FORCE)
endif()
add_subdirectory("${BOZO_ENGINE_DIR}" BozoEngine)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(rotk_elf ${ROTK_GAME_DIR}/SLUS_207.70)
# The same image with its code and its data as two segments, for the recompiler only (tools/rotk_prepare.py).
set(rotk_split ${CMAKE_BINARY_DIR}/rotk_split.elf)
add_custom_command(OUTPUT ${rotk_split}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_prepare.py ${rotk_elf} ${rotk_split}
  DEPENDS ${rotk_elf} ${CMAKE_SOURCE_DIR}/tools/rotk_prepare.py
  COMMENT "Splitting SLUS_207.70 into code and data")
set(rotk_symbols ${CMAKE_SOURCE_DIR}/recomp/rotk_symbols.txt)
set(rotk_gen ${CMAKE_BINARY_DIR}/rotk_gen)
file(MAKE_DIRECTORY ${rotk_gen})
file(GLOB rotk_port_sources CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/runtime/rotk_*.cpp)

# The externals list: library and kernel functions named by the symbol map become stubs the runtime answers; every
# address the port registers (tools/rotk_overrides_list.py scans runtime/) becomes an override.
set(rotk_externals ${rotk_gen}/rotk_externals.txt)
add_custom_command(OUTPUT ${rotk_externals}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_overrides_list.py ${CMAKE_SOURCE_DIR}/runtime ${rotk_gen}/rotk_overrides.txt
  COMMAND bozo-externals ${rotk_split} ${rotk_externals} --symbols ${rotk_symbols} --overrides ${rotk_gen}/rotk_overrides.txt
  DEPENDS bozo-externals ${rotk_split} ${rotk_symbols} ${CMAKE_SOURCE_DIR}/tools/rotk_overrides_list.py ${rotk_port_sources}
  COMMENT "Listing the externals of SLUS_207.70")

set(rotk_chunks 32)
set(rotk_sources ${rotk_gen}/rotk_functions.h ${rotk_gen}/rotk_table.cpp)
math(EXPR rotk_last "${rotk_chunks} - 1")
foreach(i RANGE ${rotk_last})
  if(i LESS 10)
    list(APPEND rotk_sources ${rotk_gen}/rotk_00${i}.cpp)
  else()
    list(APPEND rotk_sources ${rotk_gen}/rotk_0${i}.cpp)
  endif()
endforeach()
add_custom_command(OUTPUT ${rotk_sources}
  COMMAND bozo-recomp ${rotk_split} ${rotk_gen} --prefix rotk --files ${rotk_chunks} --no-comments --externals ${rotk_externals}
          --symbols ${rotk_symbols} --report ${rotk_gen}/rotk_report.txt
  DEPENDS bozo-recomp ${rotk_split} ${rotk_externals} ${rotk_symbols}
  COMMENT "Recompiling SLUS_207.70")
add_custom_target(rotk_generate DEPENDS ${rotk_sources})

add_library(rotk_game STATIC ${rotk_sources})
target_link_libraries(rotk_game PUBLIC bozo_runtime_headers)
target_include_directories(rotk_game PUBLIC ${rotk_gen})
target_compile_options(rotk_game PRIVATE -O1 -w -ffp-contract=off)

# EA's sound driver and LIBSD, statically compiled from the player's disc (docs/native-irx.md in BozoEngine).
set(rotk_audio_gen ${CMAKE_BINARY_DIR}/rotk_audio_gen)
set(rotk_audio_outputs ${rotk_audio_gen}/rotk_audio_modules.h ${rotk_audio_gen}/libsd_iop.cpp ${rotk_audio_gen}/audiopf_iop.cpp)
add_custom_command(OUTPUT ${rotk_audio_outputs}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_bozo_audio.py ${ROTK_GAME_DIR} ${rotk_audio_gen} ${BOZO_ENGINE_DIR}
  DEPENDS ${ROTK_GAME_DIR}/MODULES/LIBSD.IRX ${ROTK_GAME_DIR}/MODULES/AUDIOPF.IRX ${CMAKE_SOURCE_DIR}/tools/rotk_bozo_audio.py
          ${BOZO_ENGINE_DIR}/tools/native_irx/relocate.py ${BOZO_ENGINE_DIR}/tools/native_irx/recompile.py
  COMMENT "Statically compiling EA's sound driver and LIBSD (strict mode)")
add_library(rotk_audio_code OBJECT ${rotk_audio_gen}/libsd_iop.cpp ${rotk_audio_gen}/audiopf_iop.cpp)
target_link_libraries(rotk_audio_code PRIVATE bozo_runtime_headers)
target_compile_options(rotk_audio_code PRIVATE -O1 -w)

# ROTK's VU0 microprograms as native C++, from the microcode in the player's ELF.
set(rotk_vu0_gen ${CMAKE_BINARY_DIR}/rotk_vu0_gen)
file(MAKE_DIRECTORY ${rotk_vu0_gen})
set(rotk_vu0_programs ${rotk_vu0_gen}/rotk_vu0_programs.cpp) # bozo-recomp clears rotk_gen when it runs
add_custom_command(OUTPUT ${rotk_vu0_programs}
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_vu0_gen.py ${rotk_elf} ${rotk_vu0_programs}
  DEPENDS ${rotk_elf} ${CMAKE_SOURCE_DIR}/tools/rotk_vu0_gen.py
  COMMENT "Translating the VU0 microprograms")
add_custom_target(rotk_vu0_generate DEPENDS ${rotk_vu0_programs})

# The textures, converted once from the player's disc (tools/rotk_textures.py), read by runtime/rotk_2d.cpp. Never
# committed.
set(rotk_textures ${CMAKE_BINARY_DIR}/textures)
add_custom_command(OUTPUT ${rotk_textures}/index.txt
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_textures.py ${ROTK_GAME_DIR} ${rotk_textures}
  DEPENDS ${rotk_elf} ${CMAKE_SOURCE_DIR}/tools/rotk_textures.py ${CMAKE_SOURCE_DIR}/tools/rotk_scp.py
  COMMENT "Converting the disc's textures (once, under a minute)")
add_custom_target(rotk_textures_generate DEPENDS ${rotk_textures}/index.txt)

# The meshes, likewise (tools/rotk_meshes.py), read by runtime/rotk_3d.cpp. Never committed.
set(rotk_meshes ${CMAKE_BINARY_DIR}/meshes)
add_custom_command(OUTPUT ${rotk_meshes}/meshes.idx
  COMMAND ${Python3_EXECUTABLE} -I ${CMAKE_SOURCE_DIR}/tools/rotk_meshes.py ${ROTK_GAME_DIR} ${rotk_meshes}
  DEPENDS ${rotk_elf} ${CMAKE_SOURCE_DIR}/tools/rotk_meshes.py ${CMAKE_SOURCE_DIR}/tools/rotk_scp.py
  COMMENT "Converting the disc's meshes (once, under a minute)")
add_custom_target(rotk_meshes_generate DEPENDS ${rotk_meshes}/meshes.idx)

add_executable(rotk-headless ${rotk_port_sources} ${rotk_vu0_programs} $<TARGET_OBJECTS:rotk_audio_code>)
set_source_files_properties(${rotk_vu0_programs} PROPERTIES COMPILE_OPTIONS "-O2;-ffp-contract=off;-frounding-math")
add_dependencies(rotk-headless rotk_vu0_generate rotk_textures_generate rotk_meshes_generate)
target_link_libraries(rotk-headless PRIVATE rotk_game bozo_host)
target_include_directories(rotk-headless PRIVATE ${rotk_audio_gen})
set_source_files_properties(${CMAKE_SOURCE_DIR}/runtime/rotk_audio.cpp PROPERTIES OBJECT_DEPENDS ${rotk_audio_gen}/rotk_audio_modules.h)
target_compile_definitions(rotk-headless PRIVATE ROTK_DEFAULT_ELF="${rotk_elf}" ROTK_DEFAULT_ISO="${ROTK_ISO}"
                                                ROTK_SYMBOL_MAP="${rotk_symbols}" ROTK_TEXTURE_DIR="${rotk_textures}" ROTK_MESH_DIR="${rotk_meshes}")
if(MINGW)
  target_link_options(rotk-headless PRIVATE -static)
endif()

# The game in a window (SDL3, OpenGL 3.3): the same port, the PC's pads and sound.
if(ROTK_WINDOW)
  add_executable(rotk ${rotk_port_sources} ${rotk_vu0_programs} $<TARGET_OBJECTS:rotk_audio_code>)
  target_link_libraries(rotk PRIVATE rotk_game bozo_host bozo_app)
  add_dependencies(rotk rotk_vu0_generate rotk_textures_generate rotk_meshes_generate)
  if(WIN32)
    # The window's icon (docs/branding/make_logo.py rotk), the UTF-8 manifest and the version information.
    enable_language(RC)
    set_source_files_properties(runtime/app/rotk.rc PROPERTIES OBJECT_DEPENDS
      "${CMAKE_SOURCE_DIR}/runtime/app/rotk.ico;${CMAKE_SOURCE_DIR}/runtime/app/rotk.manifest")
    target_sources(rotk PRIVATE runtime/app/rotk.rc)
    if(ROTK_GUI_SUBSYSTEM)
      set_target_properties(rotk PROPERTIES WIN32_EXECUTABLE TRUE)
    endif()
  endif()
  target_include_directories(rotk PRIVATE ${rotk_audio_gen})
  target_compile_definitions(rotk PRIVATE ROTK_WITH_WINDOW ROTK_DEFAULT_ELF="${rotk_elf}" ROTK_DEFAULT_ISO="${ROTK_ISO}"
                                         ROTK_SYMBOL_MAP="${rotk_symbols}" ROTK_TEXTURE_DIR="${rotk_textures}" ROTK_MESH_DIR="${rotk_meshes}")
  if(MINGW)
    target_link_options(rotk PRIVATE -static)
  endif()
endif()

# MinGW with the system's FFmpeg (ROTK_SYSTEM_FFMPEG=1, MSYS2's: everything else is linked static): its DLLs copied next
# to the executables after each link, so rotk.exe starts from Explorer without MSYS2 on the PATH. With the minimal FFmpeg
# (build/ffmpeg) nothing is left to copy.
if(MINGW)
  get_filename_component(rotk_toolchain_bin "${CMAKE_CXX_COMPILER}" DIRECTORY)
  foreach(exe rotk-headless rotk)
    if(TARGET ${exe})
      add_custom_command(TARGET ${exe} POST_BUILD
        COMMAND ${CMAKE_COMMAND} -DEXE=$<TARGET_FILE:${exe}> -DSEARCH=${rotk_toolchain_bin}
                -P ${CMAKE_SOURCE_DIR}/cmake/copy_runtime_dlls.cmake
        VERBATIM)
    endif()
  endforeach()
endif()
