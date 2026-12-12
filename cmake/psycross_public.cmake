# psycross_public.cmake: build the public PsyCross (SlickAmogus/PsyCross)
# against openpete's SDL3, in place of its own CMakeLists.txt.
#
# openpete's own PsyCross fork (tyscorp/PsyCross) is private. The public one
# is written against SDL2 (its CMakeLists.txt calls find_package(SDL2)), and
# SDL2 and SDL3 export colliding names, so it is compiled here against the
# SDL3::SDL3-static target with cmake/psycross_sdl2_compat/ standing in for
# SDL2's headers. The source list and per-file settings follow PsyCross's
# CMakeLists.txt. openpete_psycross_shim.cpp supplies the functions and
# headers openpete expects from the private fork that the public one lacks.
set(_pc ${CMAKE_SOURCE_DIR}/third_party/PsyCross)

file(GLOB_RECURSE _pc_c   ${_pc}/src/*.c)
file(GLOB_RECURSE _pc_cpp ${_pc}/src/*.cpp)
# PsyX_SPUAL.cpp is #included by PsyX_SPULegacy.cpp, not compiled on its own.
list(REMOVE_ITEM _pc_cpp ${_pc}/src/audio/PsyX_SPUAL.cpp)
# Windows-only audio backends.
list(FILTER _pc_cpp EXCLUDE REGEX "/src/audio/win/")
list(FILTER _pc_c   EXCLUDE REGEX "/src/audio/win/")

# Overlay: a file under cmake/psycross_shim/third_party/PsyCross/ at the same relative path
# as one under third_party/PsyCross/ is compiled in its place. The overlay
# copies carry the SDL3 port of PsyCross's SDL2 calls, so the submodule stays
# as published. Each one says at its top what it changes.
set(_ov ${CMAKE_SOURCE_DIR}/cmake/psycross_shim/third_party/PsyCross)
# Re-run configure when an overlay is added or removed: the substitution
# below is decided here, at configure time.
file(GLOB_RECURSE _ov_all CONFIGURE_DEPENDS ${_ov}/*)
foreach(_list _pc_c _pc_cpp)
    set(_out "")
    foreach(_f IN LISTS ${_list})
        file(RELATIVE_PATH _rel ${_pc} ${_f})
        if(EXISTS ${_ov}/${_rel})
            list(APPEND _out ${_ov}/${_rel})
        else()
            list(APPEND _out ${_f})
        endif()
    endforeach()
    set(${_list} ${_out})
endforeach()

set_source_files_properties(${_pc_c} PROPERTIES
    LANGUAGE C
    COMPILE_DEFINITIONS "static_assert=_Static_assert")
if(APPLE)
    set_source_files_properties(${_pc_c} PROPERTIES COMPILE_FLAGS "-x c")
endif()

add_library(psycross_static STATIC ${_pc_c} ${_pc_cpp}
    ${CMAKE_SOURCE_DIR}/cmake/psycross_shim/openpete_psycross_shim.cpp)
set_target_properties(psycross_static PROPERTIES OUTPUT_NAME "psycross")
target_include_directories(psycross_static
    # The shim's include comes first: its PsyX/PsyX_public.h overlays the
    # original. feed_root/a/b resolves openpete's relative include of the
    # private PsyX_SPUFeed.h (see the README there).
    PUBLIC  ${CMAKE_SOURCE_DIR}/cmake/psycross_shim/include ${_pc}/include
            ${CMAKE_SOURCE_DIR}/cmake/psycross_shim/feed_root/a/b
    PRIVATE ${CMAKE_SOURCE_DIR}/cmake/psycross_sdl2_compat ${_pc}/src
            # An overlay file's relative includes ("../platform.h") resolve
            # against these when the overlay holds no copy of the header.
            ${_pc}/src/audio ${_pc}/src/gpu ${_pc}/src/gte ${_pc}/src/pad
            ${_pc}/src/psx ${_pc}/src/render ${_pc}/src/util)
target_compile_definitions(psycross_static PRIVATE SDL_ENABLE_OLD_NAMES)
# Load the SDL2-compat header ahead of every PsyCross source, so SDL2 names
# mean the same thing in a file that forward-declares an SDL type before
# including SDL (PsyX_SPUSpatial.h's struct SDL_mutex) as in one that does not.
target_compile_options(psycross_static PRIVATE
    "SHELL:-include ${CMAKE_SOURCE_DIR}/cmake/psycross_sdl2_compat/SDL.h")
target_link_libraries(psycross_static PUBLIC SDL3::SDL3-static)

if(NOT WIN32)
    set_source_files_properties(
        ${_pc}/src/psx/libapi.c
        ${_pc}/src/audio/PsyX_SPULegacy.cpp
        ${_pc}/src/audio/PsyX_SPUSoftware.cpp
        PROPERTIES COMPILE_OPTIONS "-fvisibility=hidden")
endif()

# libapi.c defines the PSYQ SDK's open/read/write/close/lseek/ioctl/rename.
# In a statically linked executable those replace the C library's, so the
# first write(2, ...) openpete's logger makes lands in the PSYQ stub and
# hangs. openpete never calls the PSYQ versions by these names: rename them
# within libapi.c (its own header's declarations are renamed with them).
set_property(SOURCE ${_pc}/src/psx/libapi.c APPEND PROPERTY COMPILE_DEFINITIONS
    open=psyx_psyq_open read=psyx_psyq_read write=psyx_psyq_write
    close=psyx_psyq_close lseek=psyx_psyq_lseek ioctl=psyx_psyq_ioctl
    rename=psyx_psyq_rename)

# PsyCross's SPU includes <AL/alext.h> and <AL/efx.h>: OpenAL Soft's
# headers, which Apple's OpenAL.framework does not have. On macOS look past
# the framework to Homebrew's openal-soft (keg-only; the macos-arm64 preset
# puts its prefix on CMAKE_PREFIX_PATH). This runs before core/ looks, so
# core's find_package(OpenAL) reuses the same answer from the cache.
if(APPLE)
    set(_op_find_framework ${CMAKE_FIND_FRAMEWORK})
    set(CMAKE_FIND_FRAMEWORK LAST)
endif()
find_package(OpenAL REQUIRED)
if(APPLE)
    set(CMAKE_FIND_FRAMEWORK ${_op_find_framework})
endif()
# FindOpenAL returns the folder holding al.h (.../include/AL); <AL/al.h>
# needs its parent, which only Linux has on the default path.
get_filename_component(_op_openal_parent ${OPENAL_INCLUDE_DIR} DIRECTORY)
if(NOT EXISTS ${_op_openal_parent}/AL/alext.h)
    message(FATAL_ERROR
        "PsyCross needs OpenAL Soft (AL/alext.h, AL/efx.h); found OpenAL at "
        "${OPENAL_INCLUDE_DIR}, which lacks them. macOS: `brew install openal-soft`, "
        "then reconfigure with -UOPENAL_INCLUDE_DIR -UOPENAL_LIBRARY.")
endif()
target_link_libraries(psycross_static PUBLIC ${OPENAL_LIBRARY})
target_include_directories(psycross_static PRIVATE ${OPENAL_INCLUDE_DIR} ${_op_openal_parent})

# openpete_core adds PsyCross's include folder itself; it puts this one
# ahead of it (core/CMakeLists.txt).
set(OPENPETE_PSYCROSS_SHIM_INCLUDE ${CMAKE_SOURCE_DIR}/cmake/psycross_shim/include
    CACHE INTERNAL "psycross-shim headers that overlay PsyCross's")
