// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/test_host.hpp"

#include <algorithm>

namespace musacad::lisp {

namespace {

std::string upper(std::string_view s) {
    std::string out(s);
    for (char& c : out) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return out;
}

} // namespace

void TestHost::write(std::string_view text) { output += text; }

std::optional<Value> TestHost::getvar(std::string_view name) {
    const auto it = variables.find(upper(name));
    if (it == variables.end()) {
        return std::nullopt;
    }
    return it->second;
}

bool TestHost::setvar(std::string_view name, const Value& value) {
    const std::string key = upper(name);
    if (read_only_variables.contains(key)) {
        return false;
    }
    variables[key] = value;
    return true;
}

HostResult TestHost::call(std::string_view name, std::span<const Value> args) {
    calls.emplace_back(std::string(name), std::vector<Value>(args.begin(), args.end()));
    const bool asks = name == "getpoint" || name == "getcorner" || name == "getdist" || name == "getangle" ||
                      name == "getorient" || name == "getreal" || name == "getint" || name == "getstring" ||
                      name == "getkword" || name == "entsel" || name == "nentsel" || name == "nentselp";
    if (asks) {
        if (answers.empty()) {
            return HostResult::wait();
        }
        Value v = std::move(answers.front());
        answers.pop_front();
        return HostResult::done(std::move(v));
    }
    if (name == "command") {
        // The symbol PAUSE is the string "\\": the command waits there for the user.
        const bool pause = std::any_of(args.begin(), args.end(), [](const Value& v) {
            return v.is_string() && v.as_string() == "\\";
        });
        if (pause && answers.empty()) {
            return HostResult::wait();
        }
        if (pause) {
            answers.pop_front();
        }
        return HostResult::done();
    }
    return HostResult::unsupported();
}

std::optional<std::string> TestHost::find_file(std::string_view name) {
    const std::string exact(name);
    for (const std::string& candidate : {exact, exact + ".lsp"}) {
        if (files.contains(candidate)) {
            return candidate;
        }
    }
    return std::nullopt;
}

std::optional<std::string> TestHost::read_file(std::string_view path) {
    const auto it = files.find(std::string(path));
    if (it == files.end()) {
        return std::nullopt;
    }
    return it->second;
}

void TestHost::command_defined(std::string_view name) { defined_commands.emplace_back(name); }

} // namespace musacad::lisp
