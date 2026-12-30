// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Symbols, types, system variables, errors and output.
// Reference: Autodesk "AutoLISP Reference" (Symbol and Function-Handling, Error-Handling,
// Basic Output Functions).

#include <algorithm>

#include "builtins.hpp"
#include "musacad/lisp/printer.hpp"

namespace musacad::lisp::detail {

namespace {

Symbol* symbol_arg(Interpreter&, const Value& v) {
    if (!v.is_symbol()) {
        bad_type("symbolp", v);
    }
    return v.as_symbol();
}

Value fn_type(Interpreter& I, Args a) {
    const char* name = nullptr;
    switch (a[0].kind()) {
    case Kind::Nil:
        return Value{};
    case Kind::Int:
        name = "INT";
        break;
    case Kind::Real:
        name = "REAL";
        break;
    case Kind::Sym:
        name = "SYM";
        break;
    case Kind::Subr:
        name = "SUBR";
        break;
    case Kind::Str:
        name = "STR";
        break;
    case Kind::Cons:
        name = "LIST";
        break;
    case Kind::Usubr:
        name = "USUBR";
        break;
    case Kind::Ename:
        name = "ENAME";
        break;
    case Kind::Pickset:
        name = "PICKSET";
        break;
    case Kind::File:
        name = "FILE";
        break;
    case Kind::Error:
        name = "VL-CATCH-ALL-APPLY-ERROR";
        break;
    }
    return Value::symbol(I.symbols().intern(name));
}

Value fn_boundp(Interpreter& I, Args a) { return I.truth(!symbol_arg(I, a[0])->value.is_nil()); }

Value fn_set(Interpreter& I, Args a) {
    symbol_arg(I, a[0])->value = a[1];
    return a[1];
}

Value fn_vl_symbol_name(Interpreter& I, Args a) { return Value::string(symbol_arg(I, a[0])->name); }
Value fn_vl_symbolp(Interpreter& I, Args a) { return I.truth(a[0].is_symbol()); }

Value fn_vl_symbol_value(Interpreter& I, Args a) { return symbol_arg(I, a[0])->value; }

// (atoms-family format [symlist]): the symbols that have a value; format 0 gives the symbols, 1 their names.
Value fn_atoms_family(Interpreter& I, Args a) {
    const std::int32_t format = int_arg(a[0]);
    if (format != 0 && format != 1) {
        bad_value(a[0]);
    }
    std::vector<Symbol*> syms;
    if (a.size() > 1 && !a[1].is_nil()) {
        for (const Value* p = &list_arg(a[1]); p->is_cons(); p = &p->cdr()) {
            const std::string& name = str_arg(p->car());
            Symbol* s = I.symbols().intern_ci(name);
            syms.push_back(s);
        }
        ListBuilder b;
        for (Symbol* s : syms) {
            if (s->value.is_nil()) {
                b.push(Value{});
            } else {
                b.push(format == 0 ? Value::symbol(s) : Value::string(s->name));
            }
        }
        return b.take();
    }
    for (Symbol* s : I.symbols().all()) {
        if (!s->value.is_nil() && !s->name.empty()) {
            syms.push_back(s);
        }
    }
    std::sort(syms.begin(), syms.end(), [](const Symbol* x, const Symbol* y) { return x->name < y->name; });
    ListBuilder b;
    for (Symbol* s : syms) {
        b.push(format == 0 ? Value::symbol(s) : Value::string(s->name));
    }
    return b.take();
}

Value fn_getvar(Interpreter& I, Args a) {
    const std::string& name = str_arg(a[0]);
    if (auto v = I.host().getvar(name)) {
        return std::move(*v);
    }
    return Value{};
}

Value fn_setvar(Interpreter& I, Args a) {
    const std::string& name = str_arg(a[0]);
    if (!I.host().setvar(name, a[1])) {
        throw LispError("AutoCAD variable setting rejected: " + quote_string(name) + " " + print_value(a[1], true));
    }
    return a[1];
}

Value fn_exit(Interpreter&, Args) { throw LispError("quit / exit abort"); }

Value fn_vl_exit_with_error(Interpreter&, Args a) { throw LispError(str_arg(a[0])); }

Value fn_error_p(Interpreter& I, Args a) { return I.truth(a[0].kind() == Kind::Error); }

Value fn_error_message(Interpreter&, Args a) {
    if (a[0].kind() != Kind::Error) {
        return Value{};
    }
    return Value::string(a[0].error_message());
}

Value fn_vl_load_com(Interpreter&, Args) { return Value{}; }
Value fn_gc(Interpreter&, Args) { return Value{}; }

// ---- output ----

Value fn_princ(Interpreter& I, Args a) {
    if (a.empty()) {
        return Value::symbol(I.symbols().intern(""));
    }
    if (a.size() > 1 && !a[1].is_nil()) {
        return I.forward_to_host("princ", a);
    }
    I.write(print_value(a[0], false));
    return a[0];
}

Value fn_prin1(Interpreter& I, Args a) {
    if (a.empty()) {
        return Value::symbol(I.symbols().intern(""));
    }
    if (a.size() > 1 && !a[1].is_nil()) {
        return I.forward_to_host("prin1", a);
    }
    I.write(print_value(a[0], true));
    return a[0];
}

Value fn_print(Interpreter& I, Args a) {
    if (a.empty()) {
        I.write("\n");
        return Value::symbol(I.symbols().intern(""));
    }
    if (a.size() > 1 && !a[1].is_nil()) {
        return I.forward_to_host("print", a);
    }
    I.write("\n" + print_value(a[0], true) + " ");
    return a[0];
}

Value fn_terpri(Interpreter& I, Args) {
    I.write("\n");
    return Value{};
}

Value fn_prompt(Interpreter& I, Args a) {
    I.write(str_arg(a[0]));
    return Value{};
}

Value fn_write_line(Interpreter& I, Args a) {
    if (a.size() > 1 && !a[1].is_nil()) {
        return I.forward_to_host("write-line", a);
    }
    I.write(str_arg(a[0]) + "\n");
    return a[0];
}

} // namespace

void register_symbols(Interpreter& I) {
    I.def("type", fn_type, 1, 1);
    I.def("boundp", fn_boundp, 1, 1);
    I.def("set", fn_set, 2, 2);
    I.def("vl-symbol-name", fn_vl_symbol_name, 1, 1);
    I.def("vl-symbolp", fn_vl_symbolp, 1, 1);
    I.def("vl-symbol-value", fn_vl_symbol_value, 1, 1);
    I.def("atoms-family", fn_atoms_family, 1, 2);
    I.def("getvar", fn_getvar, 1, 1);
    I.def("setvar", fn_setvar, 2, 2);
    I.def("exit", fn_exit, 0, 0);
    I.def("quit", fn_exit, 0, 0);
    I.def("vl-exit-with-error", fn_vl_exit_with_error, 1, 1);
    I.def("vl-catch-all-error-p", fn_error_p, 1, 1);
    I.def("vl-catch-all-error-message", fn_error_message, 1, 1);
    I.def("vl-load-com", fn_vl_load_com, 0, 0);
    I.def("gc", fn_gc, 0, 0);
}

void register_output(Interpreter& I) {
    I.def("princ", fn_princ, 0, 2);
    I.def("prin1", fn_prin1, 0, 2);
    I.def("print", fn_print, 0, 2);
    I.def("terpri", fn_terpri, 0, 0);
    I.def("prompt", fn_prompt, 1, 1);
    I.def("write-line", fn_write_line, 1, 2);
}

} // namespace musacad::lisp::detail
