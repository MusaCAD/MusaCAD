# Modules: what module.json says, and the scripts behind the commands it adds. The scripts draw
# with the C API's functions, built in here.
add_library(musacad_modules STATIC
    install.cpp
    manifest.cpp
    module_host.cpp
    registry.cpp
    "${CMAKE_SOURCE_DIR}/src/capi/musacad.cpp")

add_library(musacad::modules ALIAS musacad_modules)

target_include_directories(musacad_modules PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_compile_definitions(musacad_modules PRIVATE MUSACAD_STATIC)
target_link_libraries(musacad_modules
    PUBLIC musacad::core musacad::command
    PRIVATE musacad_lua musacad_monocypher Qt6::Core)
musacad_set_warnings(musacad_modules AS_ERRORS)
musacad_enable_sanitizers(musacad_modules)
