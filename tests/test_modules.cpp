// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Modules: module.json, and the commands its scripts add. The demo module in tests/data.

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/transmit.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/modules/manifest.hpp"
#include "musacad/modules/module_host.hpp"

using namespace musacad;
namespace fs = std::filesystem;

namespace {

struct Output : command::CommandOutput {
    std::vector<std::string> lines;
    std::string prompt;
    void append_line(const std::string& l) override { lines.push_back(l); }
    void set_prompt(const std::string& p) override { prompt = p; }
    [[nodiscard]] bool said(const std::string& part) const {
        return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
    }
};

std::string demo_folder() {
    for (const char* p : {"data/modules", "tests/data/modules", MUSACAD_TEST_DATA "/modules"}) {
        if (fs::exists(fs::path(p) / "demo" / "module.json")) {
            return p;
        }
    }
    return {};
}

struct Session {
    std::vector<core::Command> sent;
    Output out;
    command::CommandProcessor proc{[this](core::Command c) { sent.push_back(std::move(c)); }, nullptr, out};
    Session() {
        const auto found = modules::find_modules(demo_folder());
        REQUIRE(found.size() == 1);
        REQUIRE(modules::add_module(proc.registry(), found[0]).empty());
    }
    [[nodiscard]] const core::PasteDocumentCommand* placed() const {
        for (const core::Command& c : sent) {
            if (const auto* p = std::get_if<core::PasteDocumentCommand>(&c)) {
                return p;
            }
        }
        return nullptr;
    }
};

/// A folder of its own for a module.json written by a test.
struct Written {
    fs::path root = fs::temp_directory_path() / ("musacad_modules_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    explicit Written(const std::string& json) {
        fs::create_directories(root / "one");
        std::ofstream(root / "one" / "module.json") << json;
    }
    ~Written() { fs::remove_all(root); }
    [[nodiscard]] std::string problem() const {
        std::vector<std::string> problems;
        const auto found = modules::find_modules(root.string(), &problems);
        return found.empty() && problems.size() == 1 ? problems[0] : std::string();
    }
};

} // namespace

TEST_CASE("A module is read from its module.json", "[modules]") {
    std::vector<std::string> problems;
    const auto found = modules::find_modules(demo_folder(), &problems);
    CHECK(problems.empty());
    REQUIRE(found.size() == 1);
    const modules::ModuleInfo& m = found[0];
    CHECK(m.id == "demo");
    CHECK(m.commands.size() == 7);
    CHECK(m.commands[0].name == "DEMOPLATE");
    CHECK(m.commands[0].alias == "DPL");
    REQUIRE(m.panels.size() == 1);
    CHECK(m.panels[0].tab == "Demo");
    CHECK(m.panels[0].commands == std::vector<std::string>{"DEMOPLATE", "DEMOASK"});
    CHECK(modules::find_modules("no such folder").empty());
}

TEST_CASE("A module.json that cannot be used says why", "[modules]") {
    CHECK(Written("{").problem().find("module.json") != std::string::npos);
    CHECK(Written(R"({"id":"../x","name":"X","version":"1","api":1})").problem().find("\"id\"") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":99,"commands":[{"name":"A"}]})").problem().find("newer") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":1})").problem().find("no commands") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":1,"commands":[{"name":"A B"}]})").problem().find("cannot be a command") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":1,"commands":[{"name":"A"}],"ribbon":[{"commands":["B"]}]})").problem().find("ribbon") != std::string::npos);
}

TEST_CASE("Only files inside the module are its own", "[modules]") {
    const std::string demo = demo_folder() + "/demo";
    CHECK_FALSE(modules::file_inside(demo, "parts/plate.lua").empty());
    CHECK(modules::file_inside(demo, "../demo/../../../CMakeLists.txt").empty());
    CHECK(modules::file_inside(demo, "/etc/hostname").empty());
    CHECK(modules::file_inside(demo, "parts").empty());
    CHECK(modules::file_inside(demo, "").empty());
}

TEST_CASE("A module's command asks and draws", "[modules]") {
    Session s;
    CHECK(s.proc.registry().contains("DEMOPLATE"));
    const auto offered = s.proc.registry().suggest("DEMOPL");
    REQUIRE_FALSE(offered.empty());
    CHECK(offered[0].description == "Draws a plate with a hole.");

    s.proc.submit_line("DPL");
    CHECK(s.out.prompt.find("Width <40>") != std::string::npos);
    s.proc.submit_line("wide");
    CHECK(s.out.said("Requires a number"));
    s.proc.submit_line("60");
    CHECK(s.out.prompt.find("Specify corner") != std::string::npos);
    CHECK(s.placed() == nullptr);
    s.proc.submit_line("100,50");
    CHECK_FALSE(s.proc.has_active_command());
    CHECK(s.out.said("placed"));
    const auto* paste = s.placed();
    REQUIRE(paste != nullptr);
    CHECK(paste->place);
    CHECK(paste->group != 0);
    CHECK((paste->at.x == 100.0 && paste->at.y == 50.0));
    core::io::Document doc;
    REQUIRE(core::io::parse_native(paste->native_text, doc).ok);
    core::GeometryStore store;
    core::io::populate_store(store, doc);
    CHECK(store.polylines().live_count() == 1);
    CHECK(store.circles().live_count() == 1);
}

TEST_CASE("Points, choices and texts reach the script", "[modules]") {
    Session s;
    s.proc.submit_line("DEMOASK");
    s.proc.submit_line("1,2");
    s.proc.submit_line("@10,0");
    CHECK(s.out.prompt.find("Kind [Round/Rectangular/None] <Round>") != std::string::npos);
    s.proc.submit_line("R");
    CHECK(s.out.said("Ambiguous"));
    s.proc.submit_line("rec");
    s.proc.submit_line("two words");
    CHECK(s.out.said("1,2 11,2 Rectangular two words"));
    CHECK_FALSE(s.proc.has_active_command());

    // Escape in the middle, and again from the start.
    s.proc.submit_line("DEMOASK");
    s.proc.submit_line("1,2");
    s.proc.cancel();
    CHECK_FALSE(s.proc.has_active_command());
    s.proc.submit_line("DEMOASK");
    CHECK(s.out.prompt.find("first point") != std::string::npos);
}

TEST_CASE("A form is a window, or its fields one by one", "[modules]") {
    Session s;
    s.proc.submit_line("DEMOFORM");
    CHECK(s.out.prompt.find("Width <40>") != std::string::npos);
    s.proc.submit_line("50");
    s.proc.submit_line("");
    CHECK(s.out.prompt.find("Hole [Round/Square] <Round>") != std::string::npos);
    s.proc.submit_line("x");
    CHECK(s.out.said("Invalid option"));
    s.proc.submit_line("sq");
    s.proc.submit_line("N");
    CHECK(s.out.said("50 steel Square false"));

    struct Window : command::ViewControl {
        int answer = 1;
        std::size_t good = 0;
        std::size_t bad = 1;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        int form_dialog(command::Form& form) override {
            good = form.preview(form.fields).size();
            auto wrong = form.fields;
            wrong[0].number = std::numeric_limits<double>::quiet_NaN();
            bad = form.preview(wrong).size(); // nothing, and the script goes on
            form.fields[1].text = "brass";
            return answer;
        }
    } window;
    Output out;
    command::CommandProcessor proc{[](core::Command) {}, &window, out};
    REQUIRE(modules::add_module(proc.registry(), modules::find_modules(demo_folder())[0]).empty());
    proc.submit_line("DEMOFORM");
    CHECK(window.good > 8);
    CHECK(window.bad == 0);
    CHECK(out.said("40 brass Round true"));
    window.answer = 0;
    proc.submit_line("DEMOFORM");
    CHECK(out.said("cancelled"));
    CHECK_FALSE(proc.has_active_command());
}

TEST_CASE("A script that goes wrong ends its command and no more", "[modules]") {
    Session s;
    s.proc.submit_line("DEMOBAD");
    CHECK_FALSE(s.proc.has_active_command());
    CHECK(s.out.said("Demo: main.lua:"));
    CHECK(s.out.said("a point is needed"));
    CHECK(s.placed() == nullptr);

    const auto began = std::chrono::steady_clock::now();
    s.proc.submit_line("DEMOLOOP");
    CHECK_FALSE(s.proc.has_active_command());
    CHECK(s.out.said("seconds"));
    CHECK(std::chrono::steady_clock::now() - began < std::chrono::seconds(30));

    s.proc.submit_line("DEMOFULL");
    CHECK_FALSE(s.proc.has_active_command());
    CHECK(s.out.said("not enough memory"));

    s.proc.submit_line("DEMOPLATE"); // the module still works
    CHECK(s.out.prompt.find("Width") != std::string::npos);
}

TEST_CASE("A script has no files, programs or compiled code", "[modules]") {
    Session s;
    s.proc.submit_line("DEMOSAFE");
    REQUIRE(s.out.said("found: "));
    CHECK(std::find(s.out.lines.begin(), s.out.lines.end(), "found: ") != s.out.lines.end());
}

TEST_CASE("A module does not take a command that is there", "[modules]") {
    command::CommandRegistry registry = command::CommandRegistry::make_default();
    modules::ModuleInfo m;
    m.id = "x";
    m.name = "X";
    m.commands = {{"XFINE", "", "", ""}, {"XLINE2", "L", "", ""}};
    CHECK(modules::add_module(registry, m).find("L already") != std::string::npos);
    CHECK_FALSE(registry.contains("XFINE"));
    CHECK(registry.find("L")->name == "LINE");
}

TEST_CASE("A module is installed, replaced and removed", "[modules]") {
    Written place("{}"); // a folder of its own
    fs::remove_all(place.root / "one");
    const std::string folder = place.root.string();
    modules::ModuleInfo m;
    std::string before;
    std::string error;
    REQUIRE(modules::install_module(demo_folder() + "/demo", folder, m, before, error));
    CHECK(before.empty());
    CHECK(fs::exists(place.root / "demo" / "parts" / "plate.lua"));

    const auto zip = [&](const char* name, std::vector<std::pair<std::string, std::string>> files) {
        const fs::path p = place.root / name;
        std::ofstream(p, std::ios::binary) << core::io::zip_archive(files);
        return p.string();
    };
    const std::string next = R"({"id":"demo","name":"Demo","version":"2.0","api":1,"commands":[{"name":"A"}]})";
    // As GitHub makes them, in a folder.
    REQUIRE(modules::install_module(zip("a.zip", {{"demo-2.0/module.json", next}, {"demo-2.0/main.lua", "return {}"}}),
                                    folder, m, before, error));
    CHECK(before == "1.0");
    CHECK(m.version == "2.0");
    CHECK_FALSE(fs::exists(place.root / "demo" / "parts")); // nothing of the old one is left

    // What must not be installed changes nothing.
    CHECK_FALSE(modules::install_module(zip("b.zip", {{"module.json", next}, {"main.lua", ""}, {"../out.lua", "x"}}), folder, m, before, error));
    CHECK(error.find("../out.lua") != std::string::npos);
    CHECK_FALSE(modules::install_module(zip("c.zip", {{"module.json", next}}), folder, m, before, error));
    CHECK(error.find("main.lua") != std::string::npos);
    CHECK_FALSE(modules::install_module(zip("d.zip", {{"module.json", "{"}, {"main.lua", ""}}), folder, m, before, error));
    std::ofstream(place.root / "e.zip") << "not a zip";
    CHECK_FALSE(modules::install_module((place.root / "e.zip").string(), folder, m, before, error));
    CHECK_FALSE(fs::exists(place.root.parent_path() / "out.lua"));
    auto found = modules::find_modules(folder);
    REQUIRE(found.size() == 1);
    CHECK(found[0].version == "2.0");

    CHECK_FALSE(modules::remove_module("other", folder, error));
    CHECK_FALSE(modules::remove_module("../demo", folder, error));
    REQUIRE(modules::remove_module("demo", folder, error));
    CHECK(modules::find_modules(folder).empty());
    CHECK(fs::exists(place.root / "a.zip"));
}
