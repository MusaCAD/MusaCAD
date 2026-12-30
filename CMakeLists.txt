cmake_minimum_required(VERSION 3.25)

project(MusaCAD
    VERSION 0.12.0
    DESCRIPTION "Modern cross-platform multi-threaded 2D/3D CAD engine"
    LANGUAGES CXX)

# ---------------------------------------------------------------------------
# Global language settings: C++23, strict, no compiler extensions.
# ---------------------------------------------------------------------------
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # /utf-8: the sources are UTF-8 without a BOM; MSVC otherwise reads them in the
    # system code page and the non-ASCII characters in string literals come out garbled.
    # /bigobj: the largest translation units (geometry_engine.cpp, properties_registry.cpp)
    # exceed the default object-file section limit in Debug/ASan builds (C1128).
    add_compile_options(/utf-8 /bigobj)
endif()

# Only the top-level project drives these global conveniences.
if(PROJECT_IS_TOP_LEVEL)
    set_property(GLOBAL PROPERTY USE_FOLDERS ON)
    if(NOT CMAKE_RUNTIME_OUTPUT_DIRECTORY)
        set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
    endif()
endif()

# Generate compile_commands.json for tooling (clangd, clang-tidy, IDEs).
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# ---------------------------------------------------------------------------
# Project options.
# ---------------------------------------------------------------------------
option(ENABLE_SANITIZERS "Enable ASan+UBSan (Debug builds)" OFF)
option(ENABLE_TSAN "Enable ThreadSanitizer (mutually exclusive with ENABLE_SANITIZERS)" OFF)
option(MUSACAD_BUILD_TESTS "Build unit tests" OFF)
option(MUSACAD_BUILD_LIBRARY "Build the shared library with the C API (include/musacad.h)" OFF)
option(MUSACAD_BUILD_APP "Build Musa CAD itself; the library alone does not need Qt" ON)
# The developer executables in tests/ (insertion benchmark, command demo, offscreen render and
# plot checks, the SVG->PNG branding rasterizer). None of them ships, so a packaging build
# (the Flatpak) turns them off and builds only what it installs.
option(MUSACAD_BUILD_DEV_TOOLS "Build the developer tools in tests/" ON)
# GCC/Clang always build -Werror (the project's standing discipline). MSVC /W4 is much stricter
# and the codebase predates any MSVC build, so promoting MSVC warnings to errors (/WX) is opt-in
# until the warning audit lands (tracked as a follow-up). See cmake/CompilerWarnings.cmake.
option(MUSACAD_MSVC_WERROR "Treat warnings as errors on MSVC (/WX)" OFF)

if(ENABLE_SANITIZERS AND ENABLE_TSAN)
    message(FATAL_ERROR "ENABLE_SANITIZERS (ASan+UBSan) and ENABLE_TSAN cannot be combined")
endif()

# Disk use of the debug builds. The engine's symbol names are very long (templates over the
# Command variant), and a debug build stores them in its debug info too: an unoptimised,
# sanitized build of everything took over 100 GB. These two options keep it smaller without
# changing what is built; the dev and tsan presets turn them on.
option(MUSACAD_COMPRESS_DEBUG "Compress debug info in objects and linked programs (-gz)" OFF)
option(MUSACAD_THIN_ARCHIVES "Make static libraries thin archives that point at the object files instead of copying them" OFF)
if(MUSACAD_COMPRESS_DEBUG AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" AND NOT APPLE)
    # zlib: read by gdb, addr2line, the sanitizers' symbolizer and every linker (gold included).
    add_compile_options(-gz=zlib)
    add_link_options(-gz=zlib)
endif()
if(MUSACAD_THIN_ARCHIVES AND NOT MSVC AND NOT APPLE)
    foreach(lang C CXX)
        set(CMAKE_${lang}_ARCHIVE_CREATE "<CMAKE_AR> qcT <TARGET> <LINK_FLAGS> <OBJECTS>")
        set(CMAKE_${lang}_ARCHIVE_APPEND "<CMAKE_AR> qT <TARGET> <LINK_FLAGS> <OBJECTS>")
    endforeach()
endif()

# ---------------------------------------------------------------------------
# Shared CMake modules.
# ---------------------------------------------------------------------------
list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(CompilerWarnings)
include(Sanitizers)
include(EmbedShaders)

# ---------------------------------------------------------------------------
# External dependencies.
#
# Strategy: Qt6 and Vulkan are documented system prerequisites (see
# docs/BUILD.md) -- they are the only unavoidable manual installs. Geometry
# math uses our own types (Phase 2); the Catch2 test framework is fetched via
# FetchContent and wired starting in Phase 2 when the first tests exist.
# ---------------------------------------------------------------------------
if(MUSACAD_BUILD_APP)
find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets OpenGL OpenGLWidgets PrintSupport Network)
# Vulkan headers/loader are located so the GPU-backend seam can be validated WHEN PRESENT, but
# the active backend is OpenGL 4.1 Core and Vulkan is NOT linked into the binary (see
# docs/ARCHITECTURE.md). It is therefore optional -- nothing depends on the Vulkan:: targets, so
# CI runners / platforms without a Vulkan SDK (e.g. the Windows installer build) build identically.
find_package(Vulkan)

# Qt: automatic moc/uic/rcc handling for QObject-derived types.
qt_standard_project_setup()
endif()

# ---------------------------------------------------------------------------
# Targets.
# ---------------------------------------------------------------------------
add_subdirectory(src/core)
if(MUSACAD_BUILD_APP)
    add_subdirectory(src/render)
    add_subdirectory(src/command)
    add_subdirectory(third_party/lua)
    add_subdirectory(third_party/monocypher)
    add_subdirectory(src/modules)
    add_subdirectory(src/live)
    add_subdirectory(src/ui)
    add_subdirectory(src/app)
endif()
if(MUSACAD_BUILD_LIBRARY)
    enable_testing()
    add_subdirectory(src/capi)
endif()

# tests/ holds the Catch2 unit tests (MUSACAD_BUILD_TESTS) and the developer tools
# (MUSACAD_BUILD_DEV_TOOLS, on by default so the benchmark can be timed under the release
# preset). The subdirectory gates each set internally.
if(MUSACAD_BUILD_APP AND (MUSACAD_BUILD_TESTS OR MUSACAD_BUILD_DEV_TOOLS) AND
   EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    enable_testing()
    add_subdirectory(tests)
endif()

# ---------------------------------------------------------------------------
# Install: the Linux desktop layout -- the app, its desktop entry, icon and AppStream
# metadata under CMAKE_INSTALL_PREFIX. The Flatpak builds from this (`cmake --install`);
# Windows and macOS package through packaging/ instead.
# ---------------------------------------------------------------------------
if(MUSACAD_BUILD_APP AND UNIX AND NOT APPLE)
    include(GNUInstallDirs)
    install(TARGETS musacad_app RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
    # `musacad`, the name to type in a terminal.
    install(CODE "file(CREATE_LINK musacad_app \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/musacad\" SYMBOLIC)")
    install(FILES assets/branding/org.musacad.MusaCAD.desktop
            DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
    install(FILES assets/branding/org.musacad.MusaCAD.xml
            DESTINATION "${CMAKE_INSTALL_DATADIR}/mime/packages")
    install(FILES assets/branding/musacad_logo.svg
            DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps"
            RENAME org.musacad.MusaCAD.svg)
    install(FILES packaging/flatpak/org.musacad.MusaCAD.metainfo.xml
            DESTINATION "${CMAKE_INSTALL_DATADIR}/metainfo")
endif()

# ---------------------------------------------------------------------------
# Configuration summary.
# ---------------------------------------------------------------------------
message(STATUS "------------------------------------------------------------")
message(STATUS "Musa CAD ${PROJECT_VERSION}")
message(STATUS "  Build type        : ${CMAKE_BUILD_TYPE}")
message(STATUS "  C++ standard      : ${CMAKE_CXX_STANDARD}")
message(STATUS "  Sanitizers (A+UB) : ${ENABLE_SANITIZERS}")
message(STATUS "  ThreadSanitizer   : ${ENABLE_TSAN}")
message(STATUS "  Compressed debug  : ${MUSACAD_COMPRESS_DEBUG}")
message(STATUS "  Thin archives     : ${MUSACAD_THIN_ARCHIVES}")
message(STATUS "  Build tests       : ${MUSACAD_BUILD_TESTS}")
message(STATUS "  Build dev tools   : ${MUSACAD_BUILD_DEV_TOOLS}")
message(STATUS "  Qt6 version       : ${Qt6_VERSION}")
if(Vulkan_FOUND)
    message(STATUS "  Vulkan (seam)     : ${Vulkan_VERSION}")
else()
    message(STATUS "  Vulkan (seam)     : not found (optional; OpenGL backend in use)")
endif()
message(STATUS "------------------------------------------------------------")
