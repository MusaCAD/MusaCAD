# The connection to a drawing: the methods other programs call (JSON-RPC), the server in the
# window, the client the MCP server uses. It draws with the C API's functions, built into
# musacad_modules.
add_library(musacad_live STATIC
    edit.cpp
    objects.cpp
    service.cpp)

add_library(musacad::live ALIAS musacad_live)

target_include_directories(musacad_live PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(musacad_live
    PUBLIC musacad::modules Qt6::Core)
musacad_set_warnings(musacad_live AS_ERRORS)
musacad_enable_sanitizers(musacad_live)
