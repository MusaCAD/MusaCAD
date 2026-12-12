// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include <string>
#include <vector>
#include <catch2/catch_test_macros.hpp>
#include "musacad/command/command_processor.hpp"

using namespace musacad::core;
using namespace musacad::command;

namespace {
struct Output : CommandOutput {
    std::string prompt;
    void append_line(const std::string&) override {}
    void set_prompt(const std::string& value) override { prompt = value; }
};
struct MacroHarness {
    std::vector<Command> commands;
    Output output;
    CommandProcessor processor{[this](Command c) { commands.push_back(std::move(c)); }, nullptr, output};
    std::vector<AddLineCommand> lines() const {
        std::vector<AddLineCommand> result;
        for (const auto& c : commands) if (const auto* line = std::get_if<AddLineCommand>(&c)) result.push_back(*line);
        return result;
    }
};
}

TEST_CASE("Command macros feed FROM points through the point filter", "[macro]") {
    MacroHarness h;
    h.processor.start_macro("LINE", {"FROM", "0,0", "@5,5", "10,5", ""});
    REQUIRE_FALSE(h.processor.has_active_command());
    const auto lines = h.lines();
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].a == Vec2{5, 5});
    REQUIRE(lines[0].b == Vec2{10, 5});
}

TEST_CASE("Command macros use global M2P coordinates before resuming the command", "[macro][prefix]") {
    MacroHarness h;
    h.processor.start_macro("._LINE", {"_M2P", "0,0", "10,10", "20,5", ""});
    REQUIRE_FALSE(h.processor.has_active_command());
    const auto lines = h.lines();
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].a == Vec2{5, 5});
    REQUIRE(lines[0].b == Vec2{20, 5});
}

TEST_CASE("A paused macro waits for both point-filter inputs", "[macro]") {
    MacroHarness h;
    h.processor.start_macro("LINE", {"FROM", "\\", "10,5", ""});
    h.processor.submit_line("0,0");
    REQUIRE(h.processor.has_active_command());
    REQUIRE(h.lines().empty());
    REQUIRE((h.output.prompt.find("Offset") != std::string::npos || h.output.prompt.find("offset") != std::string::npos));
    h.processor.submit_line("@5,5");
    const auto lines = h.lines();
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].a == Vec2{5, 5});
    REQUIRE(lines[0].b == Vec2{10, 5});
    REQUIRE_FALSE(h.processor.has_active_command());
}

TEST_CASE("A point modifier entered at a macro pause keeps the macro waiting", "[macro][prefix]") {
    MacroHarness h;
    h.processor.start_macro("._LINE", {"\\", "10,5", ""});
    h.processor.submit_line("_FROM");
    REQUIRE(h.processor.has_active_command());
    REQUIRE(h.output.prompt.find("Base point") != std::string::npos);
    REQUIRE(h.lines().empty());
    h.processor.submit_line("0,0");
    REQUIRE(h.lines().empty());
    h.processor.submit_line("@5,5");
    const auto lines = h.lines();
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].a == Vec2{5, 5});
    REQUIRE(lines[0].b == Vec2{10, 5});
    REQUIRE_FALSE(h.processor.has_active_command());
}

TEST_CASE("A one-time snap entered at a macro pause waits for the pick", "[macro][prefix]") {
    MacroHarness h;
    h.processor.start_macro("._LINE", {"\\", "10,5", ""});
    h.processor.submit_line("_ENDP");
    REQUIRE(h.processor.has_active_command());
    REQUIRE(h.processor.snap_override().has_value());
    REQUIRE(h.lines().empty());
    h.processor.pick_point({0, 0}, Vec2{5, 5});
    const auto lines = h.lines();
    REQUIRE(lines.size() == 1);
    REQUIRE(lines[0].a == Vec2{5, 5});
    REQUIRE(lines[0].b == Vec2{10, 5});
    REQUIRE_FALSE(h.processor.has_active_command());
}
