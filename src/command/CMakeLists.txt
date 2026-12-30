add_library(musacad_command STATIC
    command_module.cpp
    coordinate.cpp
    commands.cpp
    dyn_fields.cpp
    snap_keywords.cpp
    tracking.cpp
    command_registry.cpp
    command_processor.cpp
    script.cpp
    script_commands.cpp
    block_commands.cpp
    compare_commands.cpp
    constraint_commands.cpp
    calc.cpp
    lisp_session.cpp
    lisp_commands.cpp
    lisp_input.cpp
    lisp_variables.cpp
    lisp_files.cpp)

add_library(musacad::command ALIAS musacad_command)

target_include_directories(musacad_command PUBLIC
    "${CMAKE_SOURCE_DIR}/include")

target_link_libraries(musacad_command
    PUBLIC
        musacad::core
        musacad_lisp)

# Baseline warnings (-Wall -Wextra -Wpedantic) per the phase spec.
musacad_set_warnings(musacad_command BASELINE)
musacad_enable_sanitizers(musacad_command)
