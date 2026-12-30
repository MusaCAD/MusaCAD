// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/host.hpp"

#include <array>

#include "builtins.hpp"

namespace musacad::lisp {

std::optional<Value> Host::getvar(std::string_view) { return std::nullopt; }
bool Host::setvar(std::string_view, const Value&) { return false; }
HostResult Host::call(std::string_view, std::span<const Value>) { return HostResult::unsupported(); }
std::optional<std::string> Host::find_file(std::string_view) { return std::nullopt; }
std::optional<std::string> Host::read_file(std::string_view) { return std::nullopt; }
bool Host::allow_file(std::string_view, FileMode) { return false; }
void Host::command_defined(std::string_view) {}

namespace {

// The functions of the AutoLISP reference that need the drawing, the user, the files or the
// system. Every one is a name in the interpreter today; none is implemented by the interpreter
// itself. `getvar` and `setvar` are not here: the interpreter calls Host::getvar and
// Host::setvar for them.
constexpr HostFunction kFunctions[] = {
    // Commands
    {"command", HostGroup::Command, "(command [arguments] ...)"},
    {"command-s", HostGroup::Command, "(command-s [arguments] ...)"},
    {"vl-cmdf", HostGroup::Command, "(vl-cmdf [arguments] ...)"},
    // Objects
    {"entget", HostGroup::Objects, "(entget ename [applist])"},
    {"entmod", HostGroup::Objects, "(entmod elist)"},
    {"entmake", HostGroup::Objects, "(entmake [elist])"},
    {"entmakex", HostGroup::Objects, "(entmakex [elist])"},
    {"entdel", HostGroup::Objects, "(entdel ename)"},
    {"entnext", HostGroup::Objects, "(entnext [ename])"},
    {"entlast", HostGroup::Objects, "(entlast)"},
    {"entupd", HostGroup::Objects, "(entupd ename)"},
    {"handent", HostGroup::Objects, "(handent handle)"},
    {"getpropertyvalue", HostGroup::Objects, "(getpropertyvalue ename propertyname)"},
    {"setpropertyvalue", HostGroup::Objects, "(setpropertyvalue ename propertyname value)"},
    // Selection sets
    {"ssget", HostGroup::Selection, "(ssget [mode] [pt1 [pt2]] [pt-list] [filter-list])"},
    {"ssadd", HostGroup::Selection, "(ssadd [ename [ss]])"},
    {"ssdel", HostGroup::Selection, "(ssdel ename ss)"},
    {"ssname", HostGroup::Selection, "(ssname ss index)"},
    {"sslength", HostGroup::Selection, "(sslength ss)"},
    {"ssmemb", HostGroup::Selection, "(ssmemb ename ss)"},
    {"ssnamex", HostGroup::Selection, "(ssnamex ss [index])"},
    {"sssetfirst", HostGroup::Selection, "(sssetfirst gripset [pickset])"},
    {"ssgetfirst", HostGroup::Selection, "(ssgetfirst)"},
    // Asking the user
    {"getpoint", HostGroup::Input, "(getpoint [pt] [msg])"},
    {"getcorner", HostGroup::Input, "(getcorner pt [msg])"},
    {"getdist", HostGroup::Input, "(getdist [pt] [msg])"},
    {"getangle", HostGroup::Input, "(getangle [pt] [msg])"},
    {"getorient", HostGroup::Input, "(getorient [pt] [msg])"},
    {"getreal", HostGroup::Input, "(getreal [msg])"},
    {"getint", HostGroup::Input, "(getint [msg])"},
    {"getstring", HostGroup::Input, "(getstring [cr] [msg])"},
    {"getkword", HostGroup::Input, "(getkword [msg])"},
    {"initget", HostGroup::Input, "(initget [bits] [string])"},
    {"entsel", HostGroup::Input, "(entsel [msg])"},
    {"nentsel", HostGroup::Input, "(nentsel [msg])"},
    {"nentselp", HostGroup::Input, "(nentselp [msg] [pt])"},
    {"grread", HostGroup::Input, "(grread [track] [allkeys [curtype]])"},
    {"getfiled", HostGroup::Input, "(getfiled title default ext flags)"},
    {"alert", HostGroup::Input, "(alert string)"},
    // Tables and coordinates
    {"tblsearch", HostGroup::Tables, "(tblsearch table-name symbol [setnext])"},
    {"tblnext", HostGroup::Tables, "(tblnext table-name [rewind])"},
    {"tblobjname", HostGroup::Tables, "(tblobjname table-name symbol)"},
    {"trans", HostGroup::Tables, "(trans pt from to [disp])"},
    {"osnap", HostGroup::Tables, "(osnap pt mode-string)"},
    // Files
    {"findfile", HostGroup::Files, "(findfile filename)"},
    {"open", HostGroup::Files, "(open filename mode)"},
    {"close", HostGroup::Files, "(close file-desc)"},
    {"read-line", HostGroup::Files, "(read-line [file-desc])"},
    {"read-char", HostGroup::Files, "(read-char [file-desc])"},
    {"write-char", HostGroup::Files, "(write-char num [file-desc])"},
    {"vl-file-delete", HostGroup::Files, "(vl-file-delete filename)"},
    {"vl-file-rename", HostGroup::Files, "(vl-file-rename old-name new-name)"},
    {"vl-file-copy", HostGroup::Files, "(vl-file-copy source-filename destination-filename [append])"},
    {"vl-file-size", HostGroup::Files, "(vl-file-size filename)"},
    {"vl-file-directory-p", HostGroup::Files, "(vl-file-directory-p filename)"},
    {"vl-directory-files", HostGroup::Files, "(vl-directory-files [directory pattern directories])"},
    {"vl-mkdir", HostGroup::Files, "(vl-mkdir directory)"},
    // System
    {"getenv", HostGroup::System, "(getenv variable-name)"},
    {"setenv", HostGroup::System, "(setenv varname value)"},
    {"startapp", HostGroup::System, "(startapp appname [file])"},
    {"textscr", HostGroup::System, "(textscr)"},
    {"graphscr", HostGroup::System, "(graphscr)"},
    {"redraw", HostGroup::System, "(redraw [ename [mode]])"},
    {"getcname", HostGroup::System, "(getcname cname)"},
    {"setfunhelp", HostGroup::System, "(setfunhelp c:fname [helpfile] [topic] [command])"},
};

} // namespace

std::span<const HostFunction> host_functions() { return std::span<const HostFunction>(kFunctions); }

namespace detail {

namespace {

Value forward(Interpreter& I, Args args) { return I.forward_to_host(I.current_subr()->name, args); }

} // namespace

void register_host_functions(Interpreter& interp) {
    for (const HostFunction& f : host_functions()) {
        // The name must stay valid: the table is static.
        interp.def(f.name.data(), forward, 0, -1);
    }
}

} // namespace detail

} // namespace musacad::lisp
