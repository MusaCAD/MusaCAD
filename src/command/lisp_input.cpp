// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// getpoint, getcorner, getdist, getangle, getorient, getreal, getint, getstring, getkword and
// initget. A get... call puts its prompt on the command line and the routine waits as a command
// waits: what is typed or picked reaches ask_input(), through the processor's own input path, so
// object snaps, tracking, polar and the rest work as at a command's point prompt.

#include <algorithm>
#include <cctype>
#include <cmath>

#include "lisp_session_detail.hpp"
#include "musacad/command/commands.hpp"
#include "musacad/command/coordinate.hpp"
#include "musacad/lisp/printer.hpp"

namespace musacad::command {

using lisp::HostResult;
using lisp::Value;

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;

std::string trimmed(const std::string& s) {
    std::size_t a = 0;
    std::size_t b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) {
        ++a;
    }
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) {
        --b;
    }
    return s.substr(a, b - a);
}

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool is_upper(char c) { return std::isupper(static_cast<unsigned char>(c)) != 0; }
bool is_lower(char c) { return std::islower(static_cast<unsigned char>(c)) != 0; }

std::vector<std::string> words(const std::string& s) {
    std::vector<std::string> out;
    std::string w;
    for (const char c : s) {
        if (c == ' ' || c == ',' || c == '\t') {
            if (!w.empty()) {
                out.push_back(std::move(w));
                w.clear();
            }
        } else {
            w += c;
        }
    }
    if (!w.empty()) {
        out.push_back(std::move(w));
    }
    return out;
}

/// How much of a keyword the user has to type: the capitals when it has both cases ("Yes" is Y,
/// "LEngth" is LE), else one letter.
std::size_t required_length(const std::string& word) {
    const bool both = std::any_of(word.begin(), word.end(), is_upper) && std::any_of(word.begin(), word.end(), is_lower);
    if (!both) {
        return 1;
    }
    std::size_t n = 0;
    while (n < word.size() && !is_lower(word[n])) {
        ++n;
    }
    return std::max<std::size_t>(n, 1);
}

/// A point as AutoLISP gives it: (x y z).
Value point_value(core::Vec2 p) { return lisp::make_list({Value::real(p.x), Value::real(p.y), Value::real(0.0)}); }

/// A list of two or three numbers as a point.
std::optional<core::Vec2> point_of(const Value& v) {
    std::vector<Value> items;
    if (!lisp::list_to_vector(v, items) || (items.size() != 2 && items.size() != 3) ||
        !std::all_of(items.begin(), items.end(), [](const Value& n) { return n.is_number(); })) {
        return std::nullopt;
    }
    return core::Vec2{items[0].number(), items[1].number()};
}

double normalised(double a) {
    a = std::fmod(a, kTwoPi);
    return a < 0.0 ? a + kTwoPi : a;
}

/// An angle as typed, in the drawing's angle units, to radians: "45", "45d30'", "1.5r", "50g".
std::optional<double> angle_from_text(const std::string& text, const core::DrawingUnits& units) {
    const std::string t = lower(trimmed(text));
    if (t.empty()) {
        return std::nullopt;
    }
    double v = 0.0;
    const char last = t.back();
    if ((last == 'r' || last == 'g' || last == 'd') && t.size() > 1) {
        if (!parse_number(t.substr(0, t.size() - 1), v)) {
            return std::nullopt;
        }
        return last == 'r' ? v : last == 'g' ? v * 3.14159265358979323846 / 200.0 : core::to_radians(v);
    }
    if (const auto d = t.find('d'); d != std::string::npos) { // 45d30'15"
        double deg = 0.0;
        double min = 0.0;
        double sec = 0.0;
        if (!parse_number(t.substr(0, d), deg)) {
            return std::nullopt;
        }
        std::string rest = t.substr(d + 1);
        if (const auto q = rest.find('\''); q != std::string::npos) {
            if (!parse_number(rest.substr(0, q), min)) {
                return std::nullopt;
            }
            rest = rest.substr(q + 1);
        }
        if (!rest.empty()) {
            if (rest.back() == '"') {
                rest.pop_back();
            }
            if (!rest.empty() && !parse_number(rest, sec)) {
                return std::nullopt;
            }
        }
        const double sign = deg < 0.0 || t.starts_with('-') ? -1.0 : 1.0;
        return core::to_radians(sign * (std::abs(deg) + min / 60.0 + sec / 3600.0));
    }
    if (!parse_number(t, v)) {
        return std::nullopt;
    }
    switch (units.angular) {
    case core::AngleFormat::Radians: return v;
    case core::AngleFormat::Grads: return v * 3.14159265358979323846 / 200.0;
    default: return core::to_radians(v);
    }
}
} // namespace

HostResult LispSession::init_get(std::span<const Value> args) {
    init_bits_ = 0;
    init_keywords_.clear();
    std::size_t i = 0;
    if (i < args.size() && args[i].is_int()) {
        init_bits_ = args[i].as_int();
        ++i;
    }
    if (i < args.size() && args[i].is_string()) {
        init_keywords_ = args[i].as_string();
        ++i;
    }
    if (i < args.size() && !args[i].is_nil()) {
        return HostResult::error("bad argument type: " + std::string(args[i].is_string() ? "fixnump" : "stringp") + ": " +
                                 lisp::print_value(args[i], true));
    }
    return HostResult::done();
}

HostResult LispSession::start_ask(std::string_view name, std::span<const Value> args) {
    using Kind = Ask::Kind;
    Ask a;
    a.kind = name == "getpoint"    ? Kind::Point
             : name == "getcorner" ? Kind::Corner
             : name == "getdist"   ? Kind::Dist
             : name == "getangle"  ? Kind::Angle
             : name == "getorient" ? Kind::Orient
             : name == "getreal"   ? Kind::Real
             : name == "getint"    ? Kind::Int
             : name == "getstring" ? Kind::String
                                   : Kind::Kword;
    const bool takes_point = a.kind == Kind::Point || a.kind == Kind::Corner || a.kind == Kind::Dist ||
                             a.kind == Kind::Angle || a.kind == Kind::Orient;
    std::size_t i = 0;
    if (takes_point && i < args.size() && !args[i].is_string()) {
        const auto base = point_of(args[i]);
        if (!base && !args[i].is_nil()) {
            return HostResult::error("bad argument type: point: " + lisp::print_value(args[i], true));
        }
        a.base = base;
        ++i;
    } else if (a.kind == Kind::String && args.size() >= 2) {
        a.cr = !args[0].is_nil();
        ++i;
    }
    if (a.kind == Kind::Corner && !a.base) {
        return HostResult::error("too few arguments");
    }
    if (i < args.size()) {
        if (!args[i].is_string()) {
            return HostResult::error("bad argument type: stringp: " + lisp::print_value(args[i], true));
        }
        a.prompt = args[i].as_string();
        ++i;
    }
    if (i < args.size()) {
        return HostResult::error("too many arguments");
    }
    a.bits = init_bits_;
    // Keywords: "Yes No", "Yes No _ Oui Non" (the words after the lone _ are what is returned).
    const std::vector<std::string> list = words(init_keywords_);
    const auto bar = std::find(list.begin(), list.end(), "_");
    if (bar != list.end() && bar - list.begin() == list.end() - bar - 1) {
        for (auto k = list.begin(), r = bar + 1; k != bar; ++k, ++r) {
            a.keywords.emplace_back(*k, *r);
            a.required.push_back(required_length(*k));
        }
    } else {
        for (const std::string& w : list) {
            if (w != "_") {
                a.keywords.emplace_back(w, w);
                a.required.push_back(required_length(w));
            }
        }
    }
    init_bits_ = 0;
    init_keywords_.clear();
    ask_ = std::move(a);
    return HostResult::wait();
}

LispSession::Next LispSession::ask_step() {
    if (cancelling_) {
        return Answer{{}, std::nullopt, true};
    }
    mode_ = Mode::Ask;
    Ask& a = *ask_;
    // The prompt is its last line; lines before it are said first ("\nLine one\nLine two: ").
    std::string text = a.prompt;
    while (text.starts_with('\n')) {
        text.erase(0, 1);
    }
    std::string last = text;
    while (true) {
        const auto nl = last.find('\n');
        if (nl == std::string::npos) {
            break;
        }
        say(last.substr(0, nl));
        last.erase(0, nl + 1);
    }
    ctx_->clear_preview();
    const std::optional<core::Vec2> remembered = ctx_->last_point_ever();
    const std::optional<core::Vec2> anchor = a.first ? a.first : a.base;
    if (anchor) {
        ctx_->set_last_point(*anchor);
        proc_.set_lastpoint(remembered); // a rubber band's start is not a point the user gave
        PreviewSpec preview;
        preview.kind = a.kind == Ask::Kind::Corner ? PreviewKind::Rectangle : PreviewKind::Segment;
        preview.points = {*anchor};
        ctx_->set_preview(std::move(preview));
    } else {
        ctx_->clear_last_point();
    }
    ctx_->set_prompt(last);
    return std::nullopt;
}

void LispSession::ask_again(const std::string& complaint) {
    if (!complaint.empty()) {
        ctx_->echo(complaint);
    }
    // Same prompt again; a point asked second keeps its rubber band.
    Ask& a = *ask_;
    std::string last = a.prompt;
    if (const auto nl = last.rfind('\n'); nl != std::string::npos) {
        last.erase(0, nl + 1);
    }
    ctx_->set_prompt(a.first ? "Specify second point: " : last);
}

std::optional<std::string> LispSession::keyword_for(const std::string& typed) const {
    if (!ask_ || typed.empty()) {
        return std::nullopt;
    }
    const std::string t = lower(typed);
    std::optional<std::string> found;
    int hits = 0;
    for (std::size_t i = 0; i < ask_->keywords.size(); ++i) {
        const auto& [word, returned] = ask_->keywords[i];
        const std::string w = lower(word);
        const std::string r = lower(returned);
        if (t == w || t == r) {
            return returned; // the whole word
        }
        const std::size_t need = ask_->required[i];
        if (t.size() >= need && (w.starts_with(t) || r.starts_with(t))) {
            found = returned;
            ++hits;
        }
    }
    return hits == 1 ? found : std::nullopt;
}

void LispSession::ask_input(const std::string& typed) {
    using Kind = Ask::Kind;
    Ask& a = *ask_;
    const std::string t = trimmed(typed);
    const auto give = [&](Value v) {
        ctx_->clear_preview();
        ask_.reset();
        mode_ = Mode::Run;
        proceed(Answer{std::move(v), std::nullopt, false});
    };
    const auto give_point = [&](core::Vec2 p) {
        ctx_->set_last_point(p); // LASTPOINT, and what "@" is measured from
        give(point_value(p));
    };

    if (t.empty()) {
        if ((a.bits & 1) != 0) {
            ask_again({}); // null input is not allowed: asked again, nothing said
            return;
        }
        give(a.kind == Kind::String ? Value::string(typed) : Value{});
        return;
    }
    if (a.kind != Kind::String) {
        if (const auto k = keyword_for(t)) {
            give(Value::string(*k));
            return;
        }
    }
    const bool arbitrary = (a.bits & 128) != 0;
    const auto fail = [&](const char* message) {
        if (arbitrary) {
            give(Value::string(typed));
        } else {
            ask_again(message);
        }
    };

    switch (a.kind) {
    case Kind::String: give(Value::string(a.cr ? typed : t)); return;
    case Kind::Kword:
        if (arbitrary) {
            give(Value::string(typed));
        } else {
            ask_again("Invalid option keyword.");
        }
        return;
    case Kind::Int: {
        double v = 0.0;
        if (!parse_number(t, v) || v != std::floor(v) || std::abs(v) > 2147483647.0) {
            fail("Requires an integer value.");
            return;
        }
        if ((a.bits & 2) != 0 && v == 0.0) {
            ask_again("Value must be nonzero.");
        } else if ((a.bits & 4) != 0 && v < 0.0) {
            ask_again("Value must be positive.");
        } else {
            give(Value::integer(static_cast<std::int32_t>(v)));
        }
        return;
    }
    case Kind::Real: {
        double v = 0.0;
        if (!parse_number(t, v)) {
            fail("Requires numeric value.");
            return;
        }
        if ((a.bits & 2) != 0 && v == 0.0) {
            ask_again("Value must be nonzero.");
        } else if ((a.bits & 4) != 0 && v < 0.0) {
            ask_again("Value must be positive.");
        } else {
            give(Value::real(v));
        }
        return;
    }
    case Kind::Point:
    case Kind::Corner: {
        const std::uint64_t refused = proc_.refusals();
        if (const auto p = read_point_input(*ctx_, t)) {
            give_point(*p);
        } else if (arbitrary && proc_.refusals() != refused) {
            give(Value::string(typed)); // not a point, and the routine takes any text
        }
        return;
    }
    case Kind::Dist: {
        double v = 0.0;
        const auto finish = [&](double d) {
            if ((a.bits & 2) != 0 && d == 0.0) {
                ask_again("Value must be nonzero.");
            } else if ((a.bits & 4) != 0 && d < 0.0) {
                ask_again("Value must be positive.");
            } else {
                give(Value::real(d));
            }
        };
        if (parse_number(t, v) && !a.first) {
            finish(v);
            return;
        }
        const std::uint64_t refused = proc_.refusals();
        const auto p = read_point_input(*ctx_, t);
        if (!p) {
            if (arbitrary && proc_.refusals() != refused) {
                give(Value::string(typed));
            }
            return;
        }
        ctx_->set_last_point(*p);
        const std::optional<core::Vec2> from = a.first ? a.first : a.base;
        if (!from) {
            a.first = *p;
            PreviewSpec preview;
            preview.kind = PreviewKind::Segment;
            preview.points = {*p};
            ctx_->set_preview(std::move(preview));
            ctx_->set_prompt("Specify second point: ");
            return;
        }
        finish(core::distance(*from, *p));
        return;
    }
    case Kind::Angle:
    case Kind::Orient: {
        const core::DrawingUnits units = ctx_->units();
        const double sign = units.clockwise ? -1.0 : 1.0;
        // getangle counts from ANGBASE (and in ANGDIR's sense), getorient from East.
        const auto from_world = [&](double world) {
            return a.kind == Kind::Orient ? normalised(world) : normalised(sign * (world - units.base_angle));
        };
        if (!a.first) {
            if (const auto v = angle_from_text(t, units)) {
                give(Value::real(a.kind == Kind::Orient ? normalised(units.base_angle + sign * *v) : *v));
                return;
            }
        }
        const std::uint64_t refused = proc_.refusals();
        const auto p = read_point_input(*ctx_, t);
        if (!p) {
            if (arbitrary && proc_.refusals() != refused) {
                give(Value::string(typed));
            }
            return;
        }
        ctx_->set_last_point(*p);
        const std::optional<core::Vec2> from = a.first ? a.first : a.base;
        if (!from) {
            a.first = *p;
            PreviewSpec preview;
            preview.kind = PreviewKind::Segment;
            preview.points = {*p};
            ctx_->set_preview(std::move(preview));
            ctx_->set_prompt("Specify second point: ");
            return;
        }
        give(Value::real(from_world(std::atan2(p->y - from->y, p->x - from->x))));
        return;
    }
    }
}

} // namespace musacad::command
