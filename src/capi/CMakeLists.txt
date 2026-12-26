# The Musa CAD library: the C API of include/musacad.h over the core, without Qt.
add_library(musacad_library SHARED musacad.cpp)
add_library(musacad::library ALIAS musacad_library)

target_include_directories(musacad_library PUBLIC "${CMAKE_SOURCE_DIR}/include")
target_link_libraries(musacad_library PRIVATE musacad::core)
target_compile_definitions(musacad_library PRIVATE MUSACAD_LIBRARY_BUILD)
musacad_set_warnings(musacad_library AS_ERRORS)
musacad_enable_sanitizers(musacad_library)

# libmusacad.so.0, libmusacad.0.dylib, musacad.dll. Only the functions of musacad.h are seen.
set_target_properties(musacad_library PROPERTIES
    OUTPUT_NAME musacad
    VERSION "${PROJECT_VERSION}"
    SOVERSION "${PROJECT_VERSION_MAJOR}"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
    ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib"
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
if(UNIX AND NOT APPLE)
    target_link_options(musacad_library PRIVATE "LINKER:--exclude-libs,ALL" "LINKER:--no-undefined")
endif()

# The library as a program in C uses it, and as the Python module does.
if(MUSACAD_BUILD_TESTS OR NOT MUSACAD_BUILD_APP)
    enable_language(C)
    add_executable(musacad_library_test "${CMAKE_SOURCE_DIR}/tests/capi/test_library.c")
    set_target_properties(musacad_library_test PROPERTIES
        C_STANDARD 99
        C_STANDARD_REQUIRED ON
        LINKER_LANGUAGE C
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib") # beside musacad.dll
    target_link_libraries(musacad_library_test PRIVATE musacad_library)
    if(UNIX)
        target_link_libraries(musacad_library_test PRIVATE m)
    endif()
    add_test(NAME library_c COMMAND musacad_library_test "${CMAKE_CURRENT_BINARY_DIR}")
    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_Interpreter_FOUND AND NOT ENABLE_SANITIZERS AND NOT ENABLE_TSAN)
        add_test(NAME library_python
            COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_SOURCE_DIR}/tests/capi/test_python.py")
        set_tests_properties(library_python PROPERTIES
            ENVIRONMENT "MUSACAD_LIBRARY=$<TARGET_FILE:musacad_library>")
    endif()
endif()
