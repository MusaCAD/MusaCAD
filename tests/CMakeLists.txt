# ---------------------------------------------------------------------------
# Developer tools (MUSACAD_BUILD_DEV_TOOLS, on by default). Insertion benchmark first.
# ---------------------------------------------------------------------------
if(MUSACAD_BUILD_DEV_TOOLS)
add_executable(musacad_bench_insert bench_insert.cpp)
target_link_libraries(musacad_bench_insert PRIVATE musacad::core)
musacad_enable_sanitizers(musacad_bench_insert)
set_target_properties(musacad_bench_insert PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Command-line demo: drives scripted commands through the processor + engine and
# prints transcripts. Built in every config.
add_executable(musacad_command_demo command_demo.cpp)
target_link_libraries(musacad_command_demo PRIVATE musacad::core musacad::command)
musacad_enable_sanitizers(musacad_command_demo)
set_target_properties(musacad_command_demo PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Offscreen GL render verification + benchmark (real GPU). Built in every config.
add_executable(musacad_render_offscreen render_offscreen.cpp)
target_link_libraries(musacad_render_offscreen PRIVATE
    musacad::core
    musacad::render
    Qt6::Gui
    Qt6::OpenGL)
musacad_enable_sanitizers(musacad_render_offscreen)
set_target_properties(musacad_render_offscreen PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Small pixel-level GPU contract check, including the macOS-compatible GL 4.1 path.
add_executable(musacad_gl_compat gl_compat.cpp)
target_link_libraries(musacad_gl_compat PRIVATE musacad::render Qt6::Gui Qt6::OpenGL)
musacad_enable_sanitizers(musacad_gl_compat)
set_target_properties(musacad_gl_compat PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Headless plot verification harness (manual): plots a known circle to a PDF.
add_executable(musacad_plot_check ${CMAKE_CURRENT_SOURCE_DIR}/../tools/plot_check.cpp)
target_link_libraries(musacad_plot_check PRIVATE
    musacad::core
    musacad::render
    musacad::ui
    Qt6::Gui
    Qt6::Widgets)
musacad_enable_sanitizers(musacad_plot_check)
set_target_properties(musacad_plot_check PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Visual MTEXT editing / lossless source and font-face regression checks.
add_executable(musacad_text_editor_check text_editor_check.cpp)
target_link_libraries(musacad_text_editor_check PRIVATE musacad::ui)
musacad_enable_sanitizers(musacad_text_editor_check)
set_target_properties(musacad_text_editor_check PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# Branding raster generator: SVG -> PNGs via Qt (assets/branding/regen_icons.sh drives it).
add_executable(musacad_svg2png ${CMAKE_CURRENT_SOURCE_DIR}/../tools/svg2png.cpp)
target_link_libraries(musacad_svg2png PRIVATE Qt6::Gui)
musacad_enable_sanitizers(musacad_svg2png)
set_target_properties(musacad_svg2png PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
endif()

# ---------------------------------------------------------------------------
# Unit tests (Catch2 via FetchContent). Only when MUSACAD_BUILD_TESTS is ON.
# ---------------------------------------------------------------------------
if(NOT MUSACAD_BUILD_TESTS)
    return()
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
    add_test(NAME release_version
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test_release_version.py")
    # The texts of the engine and the commands, as the translators get them.
    add_test(NAME message_catalog
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tools/messages.py" --check)
endif()

include(FetchContent)
FetchContent_Declare(
    Catch2
    GIT_REPOSITORY https://github.com/catchorg/Catch2.git
    GIT_TAG        v3.5.4
    GIT_SHALLOW    TRUE)
FetchContent_MakeAvailable(Catch2)
if(MSVC)
    # MSVC's STL records per object whether its container annotations were compiled in
    # (/fsanitize=address) and refuses to link objects that disagree (LNK2038
    # annotate_string / annotate_vector). Catch2 is built from source here, so under the
    # sanitizer presets it simply gets the same flags as the test binary that links it.
    musacad_enable_sanitizers(Catch2)
    musacad_enable_sanitizers(Catch2WithMain)
endif()

# The unit tests, linked into several binaries. Under the dev preset (ASan and UBSan,
# debug) each test file carries UBSan's records for the inline code it instantiates -- the
# command variant's above all -- and their relocations, which the linker cannot merge
# across files, so a binary grows by up to some 50 MB a file; past the 2 GB that 32-bit
# relative relocations reach, its link fails. The list is cut in turn into binaries of
# _musacad_files_per_binary files (musacad_tests, musacad_tests_2, ...), each near 1.3 GB.
# A new test file goes at the end, so that only the last binary changes.
set(_musacad_files_per_binary 18)
set(_musacad_test_files
    test_math.cpp
    test_handles.cpp
    test_geometry_store.cpp
    test_kernel.cpp
    test_triple_buffer.cpp
    test_geometry_engine.cpp
    test_scene_snapshot.cpp
    test_camera.cpp
    test_grid.cpp
    test_frame_stats.cpp
    test_coordinate.cpp
    test_command_processor.cpp
    test_command_macros.cpp
    test_command_roundtrip.cpp
    test_measurements.cpp
    test_dyn_fields.cpp
    test_command_suggest.cpp
    test_spatial_grid.cpp
    test_osnap.cpp
    test_erase_pick.cpp
    test_redo.cpp
    test_ortho.cpp
    test_preview_no_mutation.cpp
    test_page_setup_history.cpp
    test_plot_frames.cpp
    test_selection.cpp
    test_select_objects.cpp
    test_selection_ops.cpp
    test_inquiry_ops.cpp
    test_modify.cpp
    test_stretch.cpp
    test_array.cpp
    test_region.cpp
    test_constraints.cpp
    test_ucs.cpp
    test_plot_style.cpp
    test_annotation.cpp
    test_data_extract.cpp
    test_divide.cpp
    test_polygon.cpp
    test_polyline_ops.cpp
    test_rectangle.cpp
    test_revcloud.cpp
    test_explode.cpp
    test_xline.cpp
    test_ellipse.cpp
    test_spline.cpp
    test_modify_curves.cpp
    test_dim_types.cpp
    test_dim_linear.cpp
    test_text_check.cpp
    test_dimstyle.cpp
    test_dim_angular.cpp
    test_dim_text_place.cpp
    test_views_groups.cpp
    test_units.cpp
    test_text_style.cpp
    test_undo_remap.cpp
    test_break.cpp
    test_align_lengthen.cpp
    test_inquiry.cpp
    test_multidoc.cpp
    test_dims_more.cpp
    test_dim_edit.cpp
    test_modify_tools.cpp
    test_pedit_fit.cpp
    test_layer_removal.cpp
    test_layer_command.cpp
    test_qdim.cpp
    test_command_undo_scope.cpp
    test_trim_curves.cpp
    test_lengthen_more.cpp
    test_trim_paths_clipboard.cpp
    test_trim_modes.cpp
    test_layer_tools.cpp
    test_crash_report.cpp
    test_kernel_offset.cpp
    test_osnap_types.cpp
    test_delete_selection.cpp
    test_hover.cpp
    test_transform.cpp
    test_kernel_intersect.cpp
    test_modify_corner.cpp
    test_modify_commands.cpp
    test_circle_modes.cpp
    test_arc_methods.cpp
    test_pline_arcs.cpp
    test_offset_curves.cpp
    test_polyline_width.cpp
    test_snap_overrides.cpp
    test_text_justify.cpp
    test_tracking.cpp
    test_modify_polyline.cpp
    test_csv.cpp
    test_file_io.cpp
    test_drawing_kind.cpp
    test_drawing_lock.cpp
    test_autosave.cpp
    test_native_roundtrip.cpp
    test_persistence_engine.cpp
    test_dxf.cpp
    test_dxf_r12.cpp
    test_dxf_versions.cpp
    test_transmit.cpp
    test_spell_fields.cpp
    test_dynamic_blocks.cpp
    test_dxf_table.cpp
    test_layers.cpp
    test_layer_render.cpp
    test_layer_persistence.cpp
    test_text_font.cpp
    test_text_entity.cpp
    test_dimension.cpp
    test_dim_fit.cpp
    test_dim_chain.cpp
    test_dim_text_edit.cpp
    test_annotation_persistence.cpp
    test_lineweight.cpp
    test_plot_text_weight.cpp
    test_plot_texts.cpp
    test_adaptive_tess.cpp
    test_grips.cpp
    test_bulge.cpp
    test_mtext.cpp
    test_text_codes.cpp
    test_text_edit.cpp
    test_hatch.cpp
    test_gdt.cpp
    test_table.cpp
    test_image.cpp
    test_blocks.cpp
    test_block_authoring.cpp
    test_dxf_tolerance.cpp
    test_pedit.cpp
    test_snaps_input.cpp
    test_wipeout_field.cpp
    test_dxf_legacy_polyline.cpp
    test_attributes.cpp
    test_refedit.cpp
    test_polyline_grips.cpp
    test_image_commands.cpp
    test_layouts.cpp
    test_viewports.cpp
    test_viewport_shapes.cpp
    test_vplayer.cpp
    test_eattedit.cpp
    test_vports.cpp
    test_mspace.cpp
    test_xref.cpp
    test_xclip.cpp
    test_compare.cpp
    test_image_polyclip.cpp
    test_dxf_image.cpp
    test_dxf_dimensions.cpp
    test_block_hatches.cpp
    test_block_mlines.cpp
    test_dxf_dimassoc.cpp
    test_dxf_r2000.cpp
    test_hatch_gradients.cpp
    test_mleader_blocks.cpp
    test_express_layout.cpp
    test_style_previews.cpp
    test_external_files.cpp
    test_update_channel.cpp
    test_fonts.cpp
    test_properties.cpp
    test_linetype.cpp
    test_cli.cpp
    test_script.cpp
    test_header_hygiene.cpp
    test_batch_r.cpp
    test_change_mocoro.cpp
    test_point_limits_units.cpp
    test_layer_plot_followups.cpp
    test_layer_states_grid.cpp
    test_dim_units.cpp
    test_mleader.cpp
    test_zoom.cpp
    test_find_text.cpp
    test_pedit_vertex.cpp
    test_dwgunits.cpp
    test_measurement_vars.cpp
    test_linetype_text.cpp
    test_locale_numbers.cpp
    test_attach_scale.cpp
    test_dimtext_grips_dyn.cpp
    test_mline.cpp
    test_pedit_spline.cpp
    test_wipeout_attsync.cpp
    test_mleader_restyle.cpp
    test_spline_fit_points.cpp
    test_draw_order.cpp
    test_command_pages.cpp
    test_dyn_layout.cpp
    test_modules.cpp
    test_live_service.cpp
    test_live_server.cpp
    test_live_mcp.cpp)

set(_musacad_test_binaries "")
list(LENGTH _musacad_test_files _musacad_n)
set(_first 0)
while(_first LESS _musacad_n)
    list(SUBLIST _musacad_test_files ${_first} ${_musacad_files_per_binary} _part)
    list(LENGTH _musacad_test_binaries _k)
    if(_k EQUAL 0)
        set(_t musacad_tests)
    else()
        math(EXPR _num "${_k} + 1")
        set(_t musacad_tests_${_num})
    endif()
    add_executable(${_t} ${_part})
    list(APPEND _musacad_test_binaries ${_t})
    math(EXPR _first "${_first} + ${_musacad_files_per_binary}")
endwhile()

# Sanitizers (ASan/UBSan or TSan) follow the active preset; warnings are not
# promoted to errors for the test targets (Catch2 macros are noisy under the
# strict set), but musacad_core is still built warnings-as-errors.
foreach(_t IN LISTS _musacad_test_binaries)
    target_link_libraries(${_t} PRIVATE
        musacad::core
        musacad::cli
        musacad::render
        musacad::command
        musacad::modules
        musacad::live
        musacad_monocypher
        Qt6::Core
        Catch2::Catch2WithMain)
    target_compile_definitions(${_t} PRIVATE MUSACAD_TEST_DATA="${CMAKE_CURRENT_SOURCE_DIR}/data")
    musacad_enable_sanitizers(${_t})
endforeach()

list(APPEND CMAKE_MODULE_PATH "${Catch2_SOURCE_DIR}/extras")
include(Catch)
if(WIN32)
    # The test binary links Qt (through musacad_render) and, under the dev preset, the
    # AddressSanitizer runtime and the debug CRT. None of those is on PATH by itself, and
    # Catch2 3.5's DL_PATHS REPLACES PATH while it lists the test cases right after the link
    # (it prepends at test time), so the list has to be complete: the Qt this build was
    # configured with, the compiler's own directory (clang_rt.asan_dynamic, msvcp140d and
    # friends live next to cl.exe), and the SDK's ucrt folder (ucrtbased.dll; a full Visual
    # Studio install also copies it to System32, a bare toolset does not).
    set(_musacad_dl_paths "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}")
    get_filename_component(_musacad_cxx_dir "${CMAKE_CXX_COMPILER}" DIRECTORY)
    list(APPEND _musacad_dl_paths "${_musacad_cxx_dir}")
    if(CMAKE_MT)
        get_filename_component(_musacad_sdk_bin "${CMAKE_MT}" DIRECTORY)
        if(EXISTS "${_musacad_sdk_bin}/ucrt")
            list(APPEND _musacad_dl_paths "${_musacad_sdk_bin}/ucrt")
        endif()
    endif()
    foreach(_t IN LISTS _musacad_test_binaries)
        catch_discover_tests(${_t} DL_PATHS ${_musacad_dl_paths})
    endforeach()
    # The same directories, as CTest environment edits, for the tests below that run the
    # application binary.
    set(_musacad_path_mods "")
    foreach(_dir IN LISTS _musacad_dl_paths)
        list(APPEND _musacad_path_mods "PATH=path_list_prepend:${_dir}")
    endforeach()
else()
    foreach(_t IN LISTS _musacad_test_binaries)
        catch_discover_tests(${_t})
    endforeach()
endif()

# A server over a drawing file, and the tests of the programs that connect to it: the Python
# module and `musacad --mcp`.
add_executable(musacad_live_test_server live_test_server.cpp)
target_link_libraries(musacad_live_test_server PRIVATE musacad::live Qt6::Core)
musacad_enable_sanitizers(musacad_live_test_server)
if(Python3_Interpreter_FOUND AND UNIX AND NOT ENABLE_SANITIZERS AND NOT ENABLE_TSAN)
    add_test(NAME live_python
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/capi/test_live.py")
    add_test(NAME live_mcp
        COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/capi/test_mcp.py")
    set_tests_properties(live_python live_mcp PROPERTIES
        ENVIRONMENT "MUSACAD_LIVE_TEST_SERVER=$<TARGET_FILE:musacad_live_test_server>;MUSACAD_APP=$<TARGET_FILE:musacad_app>")
endif()

# The portable fallbacks (parse_double without floating-point from_chars, the jthread /
# stop_token shim) are what Apple's libc++ builds. On Linux they are otherwise never
# compiled, so this second binary forces them on and runs them under the same sanitizers.
add_executable(musacad_shim_tests test_portable_shims.cpp)
target_compile_definitions(musacad_shim_tests PRIVATE MUSACAD_FORCE_PORTABLE_SHIMS)
target_link_libraries(musacad_shim_tests PRIVATE musacad::core Catch2::Catch2WithMain)
musacad_enable_sanitizers(musacad_shim_tests)
if(WIN32)
    catch_discover_tests(musacad_shim_tests DL_PATHS ${_musacad_dl_paths})
else()
    catch_discover_tests(musacad_shim_tests)
endif()

# ---------------------------------------------------------------------------
# Header-hygiene scan: no external / non-native geometry types may leak through
# the public core headers. Cross-platform via `cmake -P`.
# ---------------------------------------------------------------------------
add_test(
    NAME header_hygiene_scan
    COMMAND ${CMAKE_COMMAND}
            -DINCLUDE_DIR=${CMAKE_SOURCE_DIR}/include/musacad/core
            -P ${CMAKE_CURRENT_SOURCE_DIR}/header_scan.cmake)

# ---------------------------------------------------------------------------
# CLI end-to-end: run the SHIPPED binary and assert its exit codes with no
# display available (issue #11). Cross-platform via `cmake -P`, like the scan above.
# ---------------------------------------------------------------------------
add_test(
    NAME cli_check
    COMMAND ${CMAKE_COMMAND}
            -DAPP=$<TARGET_FILE:musacad_app>
            -DWORK=${CMAKE_CURRENT_BINARY_DIR}/cli_work
            -P ${CMAKE_CURRENT_SOURCE_DIR}/cli_check.cmake)

# This is the only test that EXECUTES the Qt application binary, so it is the only one
# that meets Qt/glib's own sanitizer noise: QGuiApplication starts a QDBusConnection
# thread that races with glib's event loop inside libglib/libQt6DBus (no Musa CAD frame
# in either stack, and it happens with every platform plugin). Point TSan at the
# third-party suppression file for THIS test only -- the concurrency tests keep running
# with no suppressions at all. Same shape as the LSan suppression the GUI smoke run uses.
if(ENABLE_TSAN)
    set_tests_properties(cli_check PROPERTIES
        ENVIRONMENT "TSAN_OPTIONS=suppressions=${CMAKE_SOURCE_DIR}/tools/tsan.supp")
endif()
# Windows: the application binary needs the Qt DLLs (and, under the dev preset, the ASan
# runtime) on PATH to start -- the same directories as for the unit-test binary above.
if(WIN32)
    set_tests_properties(cli_check PROPERTIES ENVIRONMENT_MODIFICATION "${_musacad_path_mods}")
endif()
