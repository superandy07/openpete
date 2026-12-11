# macos-arm64: native Apple Silicon build (M1/M2 and later). Not yet
# validated on hardware. CMAKE_OSX_ARCHITECTURES, the deployment target and
# the Homebrew prefixes stay in CMakePresets.json: they must be set before
# project() runs the compiler checks, and this file is included at the end
# of project().
include(${CMAKE_CURRENT_LIST_DIR}/_helpers.cmake)
set(CMAKE_BUILD_TYPE RelWithDebInfo)
# Dev-only diagnostic; never on in a build that may be handed out.
openpete_preset_default(OPENPETE_FUNC_TRACE OFF)
# Static: each game's recompiled code links into its own executable
# (games/<game>/openpete-<tag>). The shared arm loads <tag>-recomp.so
# (games/common/recomp_attach_shared.c), while CMake names a macOS shared
# library .dylib, so shared linkage needs a port of its own first.
openpete_preset_default(OPENPETE_RECOMP_LINKAGE static)
