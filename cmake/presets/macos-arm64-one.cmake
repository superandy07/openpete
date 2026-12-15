# macos-arm64-one: the single `openpete` program for Apple Silicon. One
# executable (build/macos-arm64-one/openpete) with the launcher, plus one
# <tag>-recomp.so module per game that it loads with dlopen. The per-game
# macos-arm64 preset (static linkage, one executable per game) is unchanged.
# The base preset is included first: its knobs are applied unconditionally,
# so the overrides below must come after it.
include(${CMAKE_CURRENT_LIST_DIR}/macos-arm64.cmake)
openpete_preset_default(OPENPETE_RECOMP_LINKAGE shared)
