# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
#
# The languages of the interface: translations/musacad_<code>.ts becomes :/i18n/musacad_<code>.qm in
# the program, with Qt's own texts (OK, Cancel, the file window) in the same language when this
# Qt has them. A new language needs only its .ts file.
#
# MUSACAD_TRANSLATIONS  AUTO  when lrelease is there, else an English-only program and a warning
#                       ON    required: what the packages build with
#                       OFF   English only

set(MUSACAD_TRANSLATIONS AUTO CACHE STRING "Languages of the interface: AUTO, ON (required) or OFF")
set_property(CACHE MUSACAD_TRANSLATIONS PROPERTY STRINGS AUTO ON OFF)

function(musacad_add_translations target)
    if(NOT MUSACAD_TRANSLATIONS)
        return()
    endif()
    find_package(Qt6LinguistTools QUIET)
    if(NOT TARGET Qt6::lrelease)
        set(hint "Qt's lrelease was not found (Debian and Ubuntu: qt6-tools-dev and qt6-l10n-tools)")
        if(MUSACAD_TRANSLATIONS STREQUAL "AUTO")
            message(WARNING "${hint}: Musa CAD will be in English only.")
            return()
        endif()
        message(FATAL_ERROR "${hint}.")
    endif()

    set(out "${CMAKE_BINARY_DIR}/i18n")
    file(MAKE_DIRECTORY "${out}")
    file(GLOB sources CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/translations/musacad_*.ts")
    set(files "")
    set(codes "")
    foreach(ts IN LISTS sources)
        get_filename_component(name "${ts}" NAME_WE)
        string(REPLACE "musacad_" "" code "${name}")
        list(APPEND codes "${code}")
        add_custom_command(
            OUTPUT "${out}/${name}.qm"
            COMMAND Qt6::lrelease -silent "${ts}" -qm "${out}/${name}.qm"
            DEPENDS "${ts}"
            COMMENT "Translation ${code}"
            VERBATIM)
        list(APPEND files "${out}/${name}.qm")
        set(qt "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_TRANSLATIONS}/qtbase_${code}.qm")
        if(EXISTS "${qt}")
            configure_file("${qt}" "${out}/qtbase_${code}.qm" COPYONLY)
            list(APPEND files "${out}/qtbase_${code}.qm")
        else()
            message(STATUS "Qt has no ${code} texts of its own at ${qt}")
        endif()
    endforeach()
    qt_add_resources(${target} musacad_translations PREFIX "/i18n" BASE "${out}" FILES ${files})
    list(JOIN codes " " codes)
    message(STATUS "Translations: ${codes}")
endfunction()
