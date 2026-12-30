// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// getvar and setvar. The variables the program has as commands (PICKBOX, OSMODE, TRIMMODE ...: the
// ones SETVAR names) are read and set through those commands, so what a routine does is what
// SETVAR does, with the same checks. The rest are kept here: CMDECHO, LASTPOINT, the units
// variables the interpreter reads to write numbers, the USER variables.

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>

#include "musacad/command/commands.hpp"
#include "musacad/command/coordinate.hpp"
#include "musacad/command/lisp_session.hpp"
#include "musacad/command/script.hpp"
#include "musacad/command/sysvars.hpp"
#include "musacad/core/command.hpp"
#include "musacad/core/text/parse_double.hpp"

namespace musacad::command {

using lisp::Value;

namespace {
std::string upper(std::string_view s) {
    std::string r(s);
    for (char& c : r) {
        c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return r;
}

/// "USERI3" with `prefix` "USERI": the number 1 to 5, or 0.
int user_index(const std::string& name, const char* prefix) {
    const std::string p(prefix);
    if (name.size() == p.size() + 1 && name.starts_with(p) && name.back() >= '1' && name.back() <= '5') {
        return name.back() - '0';
    }
    return 0;
}

bool is_system_variable(const std::string& name) {
    const auto names = system_variable_names();
    return std::any_of(names.begin(), names.end(), [&](const char* n) { return name == n; });
}

/// The value inside the <...> of the prompt a variable's command shows: a whole number, a real or text.
std::optional<Value> value_of_prompt(const std::string& prompt) {
    const auto open = prompt.rfind('<');
    const auto close = open == std::string::npos ? std::string::npos : prompt.find('>', open);
    if (close == std::string::npos) {
        return std::nullopt;
    }
    std::string text = prompt.substr(open + 1, close - open - 1);
    if (text.size() >= 2 && text.front() == '"' && text.back() == '"') {
        return Value::string(text.substr(1, text.size() - 2)); // a name shown in quotes
    }
    double v = 0.0;
    if (parse_number(text, v)) {
        const bool whole = text.find_first_of(".eE") == std::string::npos && std::abs(v) <= 2147483647.0;
        return whole ? Value::integer(static_cast<std::int32_t>(v)) : Value::real(v);
    }
    return Value::string(std::move(text));
}

Value point_value(core::Vec2 p) { return lisp::make_list({Value::real(p.x), Value::real(p.y), Value::real(0.0)}); }

/// Days since the Julian day count began, for DATE.
double julian_now() {
    using namespace std::chrono;
    const double seconds = duration<double>(system_clock::now().time_since_epoch()).count();
    return seconds / 86400.0 + 2440587.5;
}
} // namespace

std::optional<Value> LispSession::units_getvar(const std::string& name) const {
    const core::DrawingUnits u = proc_.units();
    if (name == "LUNITS") return Value::integer(static_cast<std::int32_t>(u.linear));
    if (name == "LUPREC") return Value::integer(u.linear_precision);
    if (name == "AUNITS") return Value::integer(static_cast<std::int32_t>(u.angular));
    if (name == "AUPREC") return Value::integer(u.angular_precision);
    if (name == "ANGBASE") return Value::real(u.base_angle);
    if (name == "ANGDIR") return Value::integer(u.clockwise ? 1 : 0);
    return std::nullopt;
}

bool LispSession::units_setvar(const std::string& name, const Value& value) {
    if (!value.is_number()) {
        return false;
    }
    core::DrawingUnits u = proc_.units();
    const double v = value.number();
    const bool whole = v == std::floor(v);
    if (name == "LUNITS" && whole && v >= 1 && v <= 5) {
        u.linear = static_cast<core::LinearFormat>(static_cast<int>(v));
    } else if (name == "LUPREC" && whole && v >= 0 && v <= 8) {
        u.linear_precision = static_cast<std::uint8_t>(v);
    } else if (name == "AUNITS" && whole && v >= 0 && v <= 4) {
        u.angular = static_cast<core::AngleFormat>(static_cast<int>(v));
    } else if (name == "AUPREC" && whole && v >= 0 && v <= 8) {
        u.angular_precision = static_cast<std::uint8_t>(v);
    } else if (name == "ANGBASE") {
        u.base_angle = v;
    } else if (name == "ANGDIR" && whole && (v == 0 || v == 1)) {
        u.clockwise = v == 1;
    } else {
        return false;
    }
    proc_.set_units(u); // the routine reads it back at once; the drawing takes it in on its own time
    proc_.submit(core::SetUnitsCommand{u});
    return true;
}

std::optional<Value> LispSession::getvar(std::string_view name_in) {
    const std::string name = upper(name_in);
    if (name == "CMDECHO") {
        return Value::integer(cmdecho());
    }
    if (name == "LASTPOINT") {
        return point_value(proc_.last_point_ever().value_or(core::Vec2{0.0, 0.0}));
    }
    if (const auto v = units_getvar(name)) {
        return v;
    }
    if (user_index(name, "USERI") != 0 || user_index(name, "USERR") != 0 || user_index(name, "USERS") != 0) {
        const auto it = user_vars_.find(name);
        if (it != user_vars_.end()) {
            return it->second;
        }
        return name.starts_with("USERI") ? Value::integer(0) : name.starts_with("USERR") ? Value::real(0.0) : Value::string({});
    }
    if (name == "PROGRAM") return Value::string("musacad");
    if (name == "ACADVER") return Value::string("24.0s (Musa CAD)");
    if (name == "PLATFORM") {
#if defined(_WIN32)
        return Value::string("Windows");
#elif defined(__APPLE__)
        return Value::string("macOS");
#else
        return Value::string("Linux");
#endif
    }
    if (name == "MILLISECS") {
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - started_);
        return Value::integer(static_cast<std::int32_t>(ms.count() & 0x7FFFFFFF));
    }
    if (name == "DATE") return Value::real(julian_now());
    if (name == "CDATE") {
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#if defined(_WIN32)
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        const double day = (local.tm_year + 1900) * 10000.0 + (local.tm_mon + 1) * 100.0 + local.tm_mday;
        return Value::real(day + (local.tm_hour * 10000.0 + local.tm_min * 100.0 + local.tm_sec) / 1000000.0);
    }
    if (is_system_variable(name)) {
        return generic_getvar(name);
    }
    return std::nullopt;
}

bool LispSession::setvar(std::string_view name_in, const Value& value) {
    const std::string name = upper(name_in);
    if (name == "CMDECHO") {
        if (!value.is_number()) {
            return false;
        }
        cmdecho() = value.number() != 0.0 ? 1 : 0;
        return true;
    }
    if (name == "LASTPOINT") {
        std::vector<Value> items;
        if (!lisp::list_to_vector(value, items) || items.size() < 2 || !items[0].is_number() || !items[1].is_number()) {
            return false;
        }
        proc_.set_lastpoint(core::Vec2{items[0].number(), items[1].number()});
        return true;
    }
    if (name == "LUNITS" || name == "LUPREC" || name == "AUNITS" || name == "AUPREC" || name == "ANGBASE" ||
        name == "ANGDIR") {
        return ctx_ != nullptr && units_setvar(name, value);
    }
    const bool integer = user_index(name, "USERI") != 0;
    const bool real = user_index(name, "USERR") != 0;
    if (integer || real || user_index(name, "USERS") != 0) {
        if ((integer && !value.is_int()) || (real && !value.is_number()) || (!integer && !real && !value.is_string())) {
            return false;
        }
        user_vars_[name] = real ? Value::real(value.number()) : value;
        return true;
    }
    if (is_system_variable(name)) {
        return generic_setvar(name, value);
    }
    return false;
}

std::optional<Value> LispSession::generic_getvar(const std::string& name) {
    if (ctx_ == nullptr) {
        return std::nullopt;
    }
    if (name == "DIMSTYLE") {
        // The DIMSTYLE command opens its window: the current style's name is what the variable is.
        const std::vector<core::DimStyle> styles = proc_.dim_styles();
        const std::size_t at = proc_.current_dim_style();
        return at < styles.size() ? std::optional<Value>(Value::string(styles[at].name)) : std::nullopt;
    }
    if (name == "WSCURRENT") {
        return Value::string(ctx_->view() != nullptr ? ctx_->view()->current_workspace() : std::string());
    }
    std::unique_ptr<ICommand> cmd = ctx_->make_command(name);
    if (!cmd) {
        return std::nullopt;
    }
    CommandProcessor::Capture seen;
    proc_.set_capture(&seen);
    cmd->start(*ctx_);
    if (!cmd->done()) {
        cmd->cancel(*ctx_);
    }
    proc_.set_capture(nullptr);
    return value_of_prompt(seen.prompt);
}

bool LispSession::generic_setvar(const std::string& name, const Value& value) {
    if (ctx_ == nullptr || name == "DIMSTYLE" || name == "WSCURRENT") {
        return false; // their commands open windows or take other words than a value
    }
    std::string text;
    if (value.is_int()) {
        text = std::to_string(value.as_int());
    } else if (value.is_real()) {
        text = core::format_double_g(value.as_real(), 15);
    } else if (value.is_string()) {
        text = value.as_string();
    } else {
        return false;
    }
    std::unique_ptr<ICommand> cmd = ctx_->make_command(name);
    if (!cmd) {
        return false;
    }
    CommandProcessor::Capture seen;
    proc_.set_capture(&seen);
    cmd->start(*ctx_);
    if (!cmd->done()) {
        cmd->input(*ctx_, text);
    }
    const bool taken = cmd->done() && std::none_of(seen.lines.begin(), seen.lines.end(), [](const std::string& l) {
                           return is_rejection(l);
                       });
    if (!cmd->done()) {
        cmd->cancel(*ctx_);
    }
    proc_.set_capture(nullptr);
    return taken;
}

} // namespace musacad::command
