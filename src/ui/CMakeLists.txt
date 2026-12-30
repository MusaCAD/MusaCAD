add_library(musacad_ui STATIC
    mtext_editor.cpp
    main_window.cpp
    viewport_window.cpp
    command_line_widget.cpp
    parameter_dialog.cpp
    dimstyle_dialog.cpp
    layer_dialog.cpp
    properties_panel.cpp
    dyn_input.cpp
    dwg_converter.cpp
    dwg_installer.cpp
    update_checker.cpp
    update_installer.cpp
    qt_font_engine.cpp
    qt_image_decoder.cpp
    plot.cpp
    image_export.cpp
    export_picture.cpp
    transmit_dialog.cpp
    open_requests.cpp
    open_tests.cpp
    about_dialog.cpp
    file_types.cpp
    terminal_command.cpp
    translate.cpp
    message_catalog.cpp
    translate_tests.cpp
    script_host.cpp
    live_host.cpp
    spell_dialog.cpp
    block_states_dialog.cpp
    plot_dialog.cpp
    plot_styles.cpp
    batch_plot.cpp
    batch_plot_dialog.cpp
    batch_plot_tests.cpp
    module_window_tests.cpp
    module_registry.cpp
    module_windows.cpp
    plotters.cpp
    parameters_dialog.cpp
    data_extraction_dialog.cpp
    ribbon_bar.cpp
    ribbon_layout.cpp
    qat_customization.cpp
    tool_palette_customization.cpp
    ribbon_order_tests.cpp
    workspace_ribbon_tests.cpp
    command_icons.cpp
    theme.cpp
    wiki_data.cpp
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/properties_panel.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/dyn_input.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/main_window.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/viewport_window.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/command_line_widget.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/parameter_dialog.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/layer_dialog.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/plot_dialog.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/batch_plot_dialog.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/ribbon_bar.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/viewport_modes.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/dwg_installer.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/update_checker.hpp"
    "${CMAKE_SOURCE_DIR}/include/musacad/ui/update_installer.hpp")

add_library(musacad::ui ALIAS musacad_ui)

# QObject-derived headers in this target need moc.
set_target_properties(musacad_ui PROPERTIES AUTOMOC ON)

target_include_directories(musacad_ui PUBLIC
    "${CMAKE_SOURCE_DIR}/include")

target_link_libraries(musacad_ui
    PUBLIC
        musacad::core
        musacad::render
        musacad::command
        musacad::modules
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::PrintSupport
    PRIVATE
        musacad::live
        musacad_monocypher
        Qt6::OpenGL
        Qt6::Network)

# Windows: the in-place updater reads the downloaded installer's version resource
# (version.lib), checks its Authenticode signature (wintrust.lib) and starts it elevated
# (shell32.lib).
if(WIN32)
    target_link_libraries(musacad_ui PRIVATE version wintrust shell32)
endif()

musacad_set_warnings(musacad_ui BASELINE)
musacad_enable_sanitizers(musacad_ui)

if(MSVC)
    # main_window.cpp sends hundreds of commands to the engine, and MSVC inlines the whole
    # clean-up of the command variant at each of them: ten minutes and more memory than a 16 GB
    # machine has. It is windows and dialogs, nothing that needs inlining.
    set_source_files_properties(main_window.cpp PROPERTIES COMPILE_OPTIONS "/Ob0")
endif()
