# Monocypher 4.0.3 (BSD-2-Clause or CC0, see LICENCE.md), unchanged: checks the Ed25519 signature on
# the list of modules. Compiled as C++, like Lua, so that the project needs no C compiler.
add_library(musacad_monocypher STATIC monocypher.c monocypher-ed25519.c)
set_source_files_properties(monocypher.c monocypher-ed25519.c PROPERTIES LANGUAGE CXX)
target_include_directories(musacad_monocypher SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC)
    target_compile_options(musacad_monocypher PRIVATE /w)
else()
    target_compile_options(musacad_monocypher PRIVATE -w)
endif()
