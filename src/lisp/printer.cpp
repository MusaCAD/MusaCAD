// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/printer.hpp"

#include <cmath>
#include <cstdio>

#include "musacad/lisp/interpreter.hpp"
#include "numfmt.hpp"

namespace musacad::lisp {

namespace {

constexpr int kMaxPrintDepth = 2000;

std::string address_text(const void* p) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "%016llx", static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(p)));
    return buf;
}

std::string hex_text(std::uint64_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v));
    return buf;
}

void print_rec(const Value& v, bool quoted, std::string& out, int depth) {
    if (depth > kMaxPrintDepth) {
        throw LispError("stack overflow");
    }
    switch (v.kind()) {
    case Kind::Nil:
        out += "nil";
        break;
    case Kind::Int:
        out += std::to_string(v.as_int());
        break;
    case Kind::Real:
        out += format_real(v.as_real());
        break;
    case Kind::Sym:
        out += v.as_symbol()->name;
        break;
    case Kind::Subr:
        out += "#<SUBR @" + address_text(v.as_subr()) + " " + std::string(v.as_subr()->name) + ">";
        break;
    case Kind::Str:
        if (quoted) {
            out += quote_string(v.as_string());
        } else {
            out += v.as_string();
        }
        break;
    case Kind::Cons: {
        out += '(';
        const Value* p = &v;
        bool first = true;
        while (p->is_cons()) {
            if (!first) {
                out += ' ';
            }
            first = false;
            print_rec(p->car(), true, out, depth + 1);
            p = &p->cdr();
        }
        if (!p->is_nil()) {
            out += " . ";
            print_rec(*p, true, out, depth + 1);
        }
        out += ')';
        break;
    }
    case Kind::Usubr: {
        const Usubr& u = v.as_usubr();
        out += "#<USUBR @" + address_text(v.object()) + (u.name != nullptr ? " " + u.name->name : std::string()) + ">";
        break;
    }
    case Kind::Ename:
        out += "<Entity name: " + hex_text(v.handle_id()) + ">";
        break;
    case Kind::Pickset:
        out += "<Selection set: " + hex_text(v.handle_id()) + ">";
        break;
    case Kind::File:
        out += "#<file " + hex_text(v.handle_id()) + ">";
        break;
    case Kind::Error:
        out += "#<%catch-all-apply-error%>";
        break;
    }
}

} // namespace

std::string format_real(double v) {
    std::string s = detail::format_general(v, 6);
    if (s.find_first_of(".en") == std::string::npos) {
        s += ".0"; // 2 is written 2.0: a real always shows it is one
    }
    return s;
}

std::string quote_string(std::string_view s) {
    std::string out = "\"";
    for (const char ch : s) {
        const auto c = static_cast<unsigned char>(ch);
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        case 27:
            out += "\\e";
            break;
        default:
            if (c < 32 || c == 127) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\%03o", static_cast<unsigned>(c));
                out += buf;
            } else {
                out += ch;
            }
        }
    }
    out += '"';
    return out;
}

std::string print_value(const Value& v, bool quoted) {
    std::string out;
    print_rec(v, quoted, out, 0);
    return out;
}

} // namespace musacad::lisp
