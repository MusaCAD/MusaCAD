add_library(musacad_core STATIC
    version.cpp
    crash_report.cpp
    geometry_store.cpp
    native_kernel_2d.cpp
    spatial_grid.cpp
    entity_bounds.cpp
    osnap.cpp
    scene_snapshot.cpp
    tiled_viewport.cpp
    geometry_engine.cpp
    geometry_engine_submit.cpp
    command.cpp
    command_make_1.cpp
    command_make_2.cpp
    command_make_3.cpp
    command_make_4.cpp
    io/document.cpp
    io/csv.cpp
    io/file_writer.cpp
    io/drawing_kind.cpp
    io/drawing_lock.cpp
    io/recovery.cpp
    io/native_format.cpp
    io/dxf.cpp
    io/sheet_place.cpp
    io/dxf_r12.cpp
    io/dxf_encoding.cpp
    io/font_files.cpp
    io/transmit.cpp
    io/xlsx.cpp
    annotation.cpp
    io/inflate.cpp
    io/plot_style.cpp
    data_extract.cpp
    io/external_files.cpp
    text/stroke_font.cpp
    text/mtext.cpp
    text/text_codes.cpp
    text/text_edit.cpp
    text/spell.cpp
    object_fields.cpp
    dynamic_block.cpp
    center_objects.cpp
    constraints.cpp
    constraint_engine.cpp
    region.cpp
    region_objects.cpp
    block_editor.cpp
    measurements.cpp
    name_match.cpp
    paper.cpp
    plot_frames.cpp
    compare.cpp
    insert_clip.cpp
    viewport_shape.cpp
    text/text_frame.cpp
    text/text_run.cpp
    text_check.cpp
    hatch.cpp
    hatch_pattern.cpp
    dimension.cpp
    gdt.cpp
    image.cpp
    table.cpp
    block_resolve.cpp
    block_boundary.cpp
    grips.cpp
    properties_registry.cpp
    linetype.cpp
    mline.cpp
    mleader_blocks.cpp)

add_library(musacad::core ALIAS musacad_core)

target_include_directories(musacad_core PUBLIC
    "${CMAKE_SOURCE_DIR}/include")

target_compile_definitions(musacad_core PRIVATE
    MUSACAD_VERSION="${PROJECT_VERSION}")

if(MUSACAD_BUILD_LIBRARY) # it goes into a shared library too
    set_target_properties(musacad_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
endif()

# std::jthread / std::condition_variable_any need the platform thread library.
find_package(Threads REQUIRED)
target_link_libraries(musacad_core PUBLIC Threads::Threads)

# The engine with GCC: its variable tracking (where each variable lives in optimised code,
# for the debugger) is most of what geometry_engine.cpp takes to compile with -O2 -g --
# 16.5 GB with it, 8.6 GB without, more than a packaging builder has. Line tables, and the
# call stacks of a crash report, are not affected; it is off for this file only.
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    set_source_files_properties(geometry_engine.cpp PROPERTIES COMPILE_OPTIONS "-fno-var-tracking")
endif()

# musacad_core builds with warnings promoted to errors.
musacad_set_warnings(musacad_core AS_ERRORS)
musacad_enable_sanitizers(musacad_core)

# Refresh provenance even when HEAD changes without a CMake reconfigure. The script
# updates the header only when its contents change, so idle builds do not recompile.
add_custom_target(musacad_build_info
    COMMAND "${CMAKE_COMMAND}" "-DSOURCE_DIR=${CMAKE_SOURCE_DIR}"
            "-DOUTPUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/generated"
            -P "${CMAKE_SOURCE_DIR}/cmake/BuildInfo.cmake"
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/generated/build_info.hpp"
    VERBATIM)
add_dependencies(musacad_core musacad_build_info)
target_include_directories(musacad_core PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

# std::variant builds these through hundreds of nested constructors. Written down as debug
# information, that takes GCC many gigabytes of memory for functions nobody steps through.
set_source_files_properties(
    command_make_1.cpp command_make_2.cpp command_make_3.cpp command_make_4.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU>:-g0>")
