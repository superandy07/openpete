# macos-arm64: native Apple Silicon build (M1/M2 and later). The renderer's
# smoke test (rhi_smoketest) runs on an M1 Max; a game build is not yet
# validated. CMAKE_OSX_ARCHITECTURES, the deployment target and
# the Homebrew prefixes stay in CMakePresets.json: they must be set before
# project() runs the compiler checks, and this file is included at the end
# of project().
include(${CMAKE_CURRENT_LIST_DIR}/_helpers.cmake)
set(CMAKE_BUILD_TYPE RelWithDebInfo)
# Dev-only diagnostic; never on in a build that may be handed out.
openpete_preset_default(OPENPETE_FUNC_TRACE OFF)
# Static: each game's recompiled code links into its own executable
# (games/<game>/openpete-<tag>). The shared arm loads <tag>-recomp.so
# (games/common/recomp_attach_shared.c); openpete_game.cmake gives macOS
# modules the .so suffix and -undefined dynamic_lookup. The macos-arm64-one
# preset builds that single-program layout.
openpete_preset_default(OPENPETE_RECOMP_LINKAGE static)
# Host unit tests off: several (spual_interp_test, spu_envelope_test, ...)
# compile sources of tyscorp's private PsyCross that the public
# SlickAmogus/PsyCross this build uses does not have.
openpete_preset_default(OPENPETE_BUILD_TESTS OFF)
# This Mac builds and never commits (commits are made elsewhere): skip the
# fences' pre-commit hook arming checks rather than fail the build.
openpete_preset_default(OPENPETE_NO_COMMITS ON)
