# Lua 5.4.9 (MIT, see LICENSE), unchanged, for the modules' scripts. Left out: the standalone
# programs, and the libraries that read files, start programs or load native code.
# Compiled as C++, so that an error in a script unwinds through the C++ functions it called.
file(GLOB _lua_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.c")
set_source_files_properties(${_lua_sources} PROPERTIES LANGUAGE CXX)
add_library(musacad_lua STATIC ${_lua_sources})
target_include_directories(musacad_lua SYSTEM PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
if(MSVC)
    target_compile_options(musacad_lua PRIVATE /w)
else()
    target_compile_options(musacad_lua PRIVATE -w)
endif()
musacad_enable_sanitizers(musacad_lua)
