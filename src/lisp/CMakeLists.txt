# The AutoLISP interpreter. No Qt and no drawing: it reaches the world only through the Host
# interface (include/musacad/lisp/host.hpp). See docs/AUTOLISP.md.
add_library(musacad_lisp STATIC
    value.cpp
    numfmt.cpp
    printer.cpp
    reader.cpp
    host.cpp
    interpreter.cpp
    builtins_common.cpp
    builtins_math.cpp
    builtins_lists.cpp
    builtins_strings.cpp
    builtins_symbols.cpp
    builtins_geometry.cpp
    builtins_units.cpp
    test_host.cpp)

add_library(musacad::lisp ALIAS musacad_lisp)

# Only the header-only number parser of the core is used, so the library needs no link to it.
target_include_directories(musacad_lisp PUBLIC "${CMAKE_SOURCE_DIR}/include")
musacad_set_warnings(musacad_lisp AS_ERRORS)
musacad_enable_sanitizers(musacad_lisp)
