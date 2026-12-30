# The connection to a drawing: the methods other programs call (JSON-RPC), the server in the
# window, the client the MCP server uses. It draws with the C API's functions, built into
# musacad_modules.
add_library(musacad_live STATIC
    edit.cpp
    objects.cpp
    service.cpp
    server.cpp
    client.cpp
    mcp.cpp
    # AUTOMOC reads the headers with a Q_OBJECT that are named here.
    "${CMAKE_SOURCE_DIR}/include/musacad/live/server.hpp")

add_library(musacad::live ALIAS musacad_live)

target_include_directories(musacad_live PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(musacad_live
    PUBLIC musacad::modules Qt6::Core Qt6::Network)
set_target_properties(musacad_live PROPERTIES AUTOMOC ON)
musacad_set_warnings(musacad_live AS_ERRORS)
musacad_enable_sanitizers(musacad_live)
