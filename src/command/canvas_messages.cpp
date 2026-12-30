// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/command/canvas_messages.hpp"

#include <algorithm>
#include <cctype>

namespace musacad::command {

namespace {
constexpr double kSameAnswer = 0.4;       // lines this close in time are one answer
constexpr double kSecondsPerChar = 0.03;  // a longer text stays a little longer
constexpr std::size_t kKept = 300;        // the most lines held

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}
} // namespace

int& clipromptlines() noexcept {
    static int value = 3;
    return value;
}

int& cliprompttime() noexcept {
    static int value = 5;
    return value;
}

bool looks_like_error(std::string_view line) {
    static constexpr std::string_view kStarts[] = {"Invalid",  "Unknown",  "Error",    "Cannot",   "Can't",
                                                   "Failed",   "Unable",   "Not ",     "No ",      "Nothing",
                                                   "Requires", "Ambiguous", "Too ",     "Bad "};
    for (const std::string_view p : kStarts) {
        if (starts_with(line, p)) {
            return true;
        }
    }
    return line.find("not found") != std::string_view::npos || line.find("failed") != std::string_view::npos ||
           line.find("not allowed") != std::string_view::npos;
}

void CanvasMessages::add(std::string_view text, double now) {
    bool fresh = now - last_add_ > kSameAnswer;
    std::size_t at = 0;
    while (at <= text.size()) {
        std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string_view line = text.substr(at, end - at);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) {
            line.remove_suffix(1);
        }
        at = end + 1;
        // "Command: ..." is the prompt, and "  = x, y" the reading of a point just typed.
        if (line.empty() || starts_with(line, "Command: ") || line == "Command:" || starts_with(line, "  = ")) {
            continue;
        }
        if (fresh) {
            ++answer_;
            fresh = false;
        }
        lines_.push_back({std::string(line), looks_like_error(line), now, answer_});
        last_add_ = now;
    }
    if (lines_.size() > kKept) {
        lines_.erase(lines_.begin(), lines_.begin() + static_cast<std::ptrdiff_t>(lines_.size() - kKept));
    }
}

double CanvasMessages::stays(const std::string& text, int seconds) {
    return static_cast<double>(std::clamp(seconds, 1, 60)) + static_cast<double>(std::min<std::size_t>(text.size(), 200)) * kSecondsPerChar;
}

// An answer goes all at once, when its longest-staying line does.
double CanvasMessages::gone_at(std::size_t i, int seconds) const {
    double gone = 0.0;
    for (const Entry& e : lines_) {
        if (e.answer == lines_[i].answer) {
            gone = std::max(gone, e.added + stays(e.text, seconds));
        }
    }
    return gone;
}

std::vector<CanvasMessageLine> CanvasMessages::visible(double now, int max_lines, int seconds, double fade) const {
    std::vector<CanvasMessageLine> out;
    if (max_lines <= 0 || lines_.empty()) {
        return out;
    }
    fade = std::max(fade, 0.01);
    const auto opacity = [&](std::size_t i) { return std::clamp((gone_at(i, seconds) - now) / fade, 0.0, 1.0); };
    // The lines still alive, with the answer that came last.
    std::vector<std::size_t> alive;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        if (gone_at(i, seconds) > now) {
            alive.push_back(i);
        }
    }
    if (alive.empty()) {
        return out;
    }
    const int newest = lines_[alive.back()].answer;
    std::vector<std::size_t> of_newest;
    for (const std::size_t i : alive) {
        if (lines_[i].answer == newest) {
            of_newest.push_back(i);
        }
    }
    const auto line = [&](std::size_t i) {
        return CanvasMessageLine{lines_[i].text, lines_[i].error, false, opacity(i)};
    };
    const auto limit = static_cast<std::size_t>(max_lines);
    if (of_newest.size() > limit) {
        // A long answer: its first lines, and where to read the rest.
        const std::size_t head = limit >= 2 ? limit - 1 : limit;
        for (std::size_t k = 0; k < head; ++k) {
            out.push_back(line(of_newest[k]));
        }
        if (limit >= 2) {
            out.push_back({"F2 shows all the lines.", false, true, opacity(of_newest.back())});
        }
        return out;
    }
    const std::size_t first = alive.size() > limit ? alive.size() - limit : 0;
    for (std::size_t k = first; k < alive.size(); ++k) {
        out.push_back(line(alive[k]));
    }
    return out;
}

double CanvasMessages::next_change(double now, int seconds, double fade) const {
    double next = -1.0;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        const double gone = gone_at(i, seconds);
        if (gone <= now) {
            continue;
        }
        const double t = gone - fade > now ? gone - fade : now + 0.05; // fading: every frame or so
        next = next < 0.0 ? t : std::min(next, t);
    }
    return next;
}

} // namespace musacad::command
