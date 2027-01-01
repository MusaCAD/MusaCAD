// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Modules: module.json, and the commands its scripts add. The demo module in tests/data.

#include "test_temp.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <QByteArray>
#include <QCryptographicHash>
#include <catch2/catch_test_macros.hpp>

#include "musacad/command/command_processor.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/io/transmit.hpp"
#include "musacad/modules/install.hpp"
#include "musacad/modules/registry.hpp"
#include "monocypher-ed25519.h"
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
            if (const auto* p = std::get_if<core::ModuleEditCommand>(&c); p != nullptr && !p->place.empty()) {
                return &p->place.front();
            }
        }
        return nullptr;
    }
};

/// A folder of its own for a module.json written by a test.
struct Written {
    fs::path root = test_temp::dir() / ("musacad_modules_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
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
    CHECK(m.commands.size() == 40);
    CHECK(m.commands[0].name == "DEMOPLATE");
    CHECK(m.commands[0].alias == "DPL");
    REQUIRE(m.panels.size() == 2);
    CHECK(m.panels[0].tab == "Demo");
    REQUIRE(m.panels[0].buttons.size() == 2);
    CHECK((m.panels[0].buttons[0].command == "DEMOPLATE" && m.panels[0].buttons[1].command == "DEMOASK"));
    CHECK((m.panels[0].buttons[1].label == "DEMOASK" && !m.panels[0].buttons[1].small && m.panels[0].buttons[1].menu.empty()));
    CHECK(modules::find_modules("no such folder").empty());
}

TEST_CASE("module.json says how the buttons look and what their menus hold", "[modules]") {
    const auto found = modules::find_modules(demo_folder());
    REQUIRE(found.size() == 1);
    const modules::ModuleInfo& m = found[0];
    REQUIRE(m.panels.size() == 2);
    const std::vector<modules::ModuleButton>& b = m.panels[1].buttons;
    REQUIRE(b.size() == 3); // DEMOTAGS is in a menu, so it has no button
    CHECK((b[0].command == "DEMOLIVE" && b[0].label == "Live Form" && !b[0].small && !b[0].more));
    CHECK((b[1].command == "DEMOFORM" && b[1].small && !b[1].more && b[1].menu.empty()));
    CHECK((b[2].command == "DEMOTAG" && b[2].small && b[2].more));
    REQUIRE(b[0].menu.size() == 2);
    CHECK((b[0].menu[0].command == "DEMOLIVE" && b[0].menu[0].answers == std::vector<std::string>{"Square"}));
    REQUIRE(b[0].menu[1].menu.size() == 2);
    CHECK((b[0].menu[1].menu[0].command == "DEMOTAGS" && b[0].menu[1].menu[0].label == "DEMOTAGS"));
    CHECK((b[0].menu[1].menu[1].command == "DEMOLIVE" && b[0].menu[1].menu[1].answers.size() == 2));
    CHECK((m.edit_command == "DEMOLIVE" && m.edit_tag == "ITEM"));

    const auto with = [](const std::string& more) {
        return Written(R"({"id":"x","name":"X","version":"1","api":"1.0","capabilities":[],"commands":[{"name":"A"}],)" + more + "}").problem();
    };
    CHECK(with(R"("ribbon":[{"commands":["A"],"menus":{"A":["B"]}}])").find("names B") != std::string::npos);
    CHECK(with(R"("ribbon":[{"commands":["A"],"menus":{"C":["A"]}}])").find("names C") != std::string::npos);
    CHECK(with(R"("edit":{"command":"B","tag":"T"})").find("\"edit\"") != std::string::npos);
    CHECK(with(R"("edit":{"command":"A"})").find("\"edit\"") != std::string::npos);
}

TEST_CASE("A module.json that cannot be used says why", "[modules]") {
    CHECK(Written("{").problem().find("module.json") != std::string::npos);
    CHECK(Written(R"({"id":"../x","name":"X","version":"1","api":"1.0","capabilities":["draw"]})").problem().find("\"id\"") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":"1.99","commands":[{"name":"A"}]})").problem().find("newer") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":"1.0","capabilities":["draw"]})").problem().find("no commands") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":"1.0","capabilities":["draw"],"commands":[{"name":"A B"}]})").problem().find("cannot be a command") != std::string::npos);
    CHECK(Written(R"({"id":"x","name":"X","version":"1","api":"1.0","capabilities":["draw"],"commands":[{"name":"A"}],"ribbon":[{"commands":["B"]}]})").problem().find("ribbon") != std::string::npos);
}

TEST_CASE("module.json names the Module API and what the module touches", "[modules]") {
    const auto with = [](const std::string& api, const std::string& can) {
        return Written(R"({"id":"x","name":"X","version":"1","api":)" + api + R"(,"capabilities":)" + can + R"(,"commands":[{"name":"A"}]})").problem();
    };
    CHECK(with("\"1.0\"", "[]").empty());
    CHECK(with("\"1.0\"", R"(["read"])").empty());
    CHECK(with("\"1.1\"", "[]").find("newer") != std::string::npos);
    CHECK(with("\"2.0\"", "[]").find("newer") != std::string::npos);
    CHECK(with("\"0.9\"", "[]").find("older") != std::string::npos);
    CHECK(with("1", "[]").find("\"api\"") != std::string::npos);
    CHECK(with("\"1\"", "[]").find("\"api\"") != std::string::npos);
    CHECK(with("\"1.0\"", R"(["network"])").find("\"network\"") != std::string::npos);
    CHECK(with("\"1.0\"", R"("draw")").find("capabilities") != std::string::npos);
    const auto demo = modules::find_modules(demo_folder());
    CHECK((demo[0].can.draw && demo[0].can.read && demo[0].can.erase));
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
            good = form.preview(form.fields).lines.size();
            auto wrong = form.fields;
            wrong[0].number = std::numeric_limits<double>::quiet_NaN();
            bad = form.preview(wrong).lines.size(); // nothing, and the script goes on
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

TEST_CASE("The prompt of a step is over when the form opens, as when a built-in command goes on", "[modules]") {
    struct Window : command::ViewControl {
        std::string prompt_in_form; ///< what the processor says is asked while the form shows
        std::string shown_in_form;  ///< ... and what the input surfaces were told last
        command::CommandProcessor* proc = nullptr;
        Output* out = nullptr;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        int form_dialog(command::Form& form) override {
            prompt_in_form = proc->current_prompt();
            shown_in_form = out->prompt;
            form.fields[0].text = "H7";
            return 1;
        }
    } window;
    Output out;
    command::CommandProcessor proc{[](core::Command) {}, &window, out};
    window.proc = &proc;
    window.out = &out;
    REQUIRE(modules::add_module(proc.registry(), modules::find_modules(demo_folder())[0]).empty());
    proc.submit_line("DEMOPICKFORM");
    CHECK(out.prompt.find("Select the next dimension") != std::string::npos);
    proc.submit_line("0,0");
    CHECK(window.prompt_in_form.find("Select the next dimension") == std::string::npos);
    CHECK(window.shown_in_form.find("Select the next dimension") == std::string::npos);
    CHECK(out.said("text H7"));
    CHECK_FALSE(proc.has_active_command());
    CHECK(proc.current_prompt() == "Command: ");
    CHECK(out.prompt == "Command: ");
}

TEST_CASE("The fields of a live form follow its values", "[modules]") {
    // One by one: the later questions are the ones the first answer leads to.
    Session s;
    s.proc.submit_line("DEMOLIVE");
    s.proc.submit_line("Square");
    CHECK(s.out.prompt.find("Side <10>") != std::string::npos);
    s.proc.submit_line("12");
    CHECK(s.out.prompt.find("Turn shape <0>") != std::string::npos);
    s.proc.submit_line("");
    CHECK(s.out.said("Square 12"));
    CHECK(s.out.said("mirrored true false"));
    s.proc.submit_line("DEMOLIVE");
    s.proc.submit_line("");
    s.proc.submit_line("");
    CHECK(s.out.said("Round 5"));
    s.proc.start_macro("DEMOLIVE", {"Round", "7"});
    CHECK(s.out.said("Round 7"));
    CHECK_FALSE(s.proc.has_active_command());

    struct Window : command::ViewControl {
        std::vector<command::FormField> shown;
        std::vector<command::FormField> remade;
        command::FormPicture good;
        command::FormPicture bad;
        void zoom_extents() override {}
        void zoom_scale(double) override {}
        int form_dialog(command::Form& form) override {
            shown = form.fields;
            good = form.preview(form.fields);
            auto wrong = form.fields;
            wrong[1].number = 0.0;
            bad = form.preview(wrong);
            auto other = form.fields;
            other[0].text = other[0].text == "Round" ? "Square" : "Round";
            remade = form.remake(other, "shape");
            return 1;
        }
    } window;
    Output out;
    command::CommandProcessor proc{[](core::Command) {}, &window, out};
    REQUIRE(modules::add_module(proc.registry(), modules::find_modules(demo_folder())[0]).empty());
    proc.submit_line("DEMOLIVE");
    REQUIRE(window.shown.size() == 2);
    CHECK(window.shown[0].remakes);
    CHECK((window.good.text == "Size 5.0" && !window.good.wrong && window.good.lines.size() > 8));
    CHECK(window.good.weights.size() == window.good.lines.size() / 2);
    CHECK((window.bad.wrong && window.bad.lines.empty() && window.bad.text.find("more than 0") != std::string::npos));
    REQUIRE(window.remade.size() == 3);
    CHECK((window.remade[1].key == "side" && window.remade[2].label == "Turn shape"));
    CHECK(out.said("Round 5"));

    // The answers of a ribbon entry are the first fields, and the window shows them.
    proc.start_macro("DEMOLIVE", {"Square"});
    REQUIRE(window.shown.size() == 3);
    CHECK((window.shown[0].text == "Square" && window.shown[1].key == "side"));
    CHECK(out.said("Square 10"));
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

namespace {
/// The program without its window: the engine, and a view that gives copies of its drawing.
struct Program : command::ViewControl {
    core::GeometryEngine engine;
    Output out;
    command::CommandProcessor proc{[this](core::Command c) { engine.submit(std::move(c)); }, this, out};
    bool gives_copies = true;
    explicit Program(modules::Capabilities can = {true, true, true}) {
        engine.start();
        auto demo = modules::find_modules(demo_folder())[0];
        demo.can = can;
        REQUIRE(modules::add_module(proc.registry(), demo).empty());
    }
    ~Program() override { engine.stop(); }
    void zoom_extents() override {}
    void zoom_scale(double) override {}
    std::shared_ptr<const core::GeometryStore> drawing_copy(std::uint64_t& document,
                                                             std::vector<core::EntityHandle>* selected = nullptr) override {
        if (!gives_copies) {
            return nullptr;
        }
        const auto v0 = engine.plot_snapshot_version();
        engine.submit(core::BuildPlotSnapshotCommand{0.01, true, selected != nullptr});
        for (int i = 0; engine.plot_snapshot_version() == v0 && i < 10000; ++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        (void)document; // one drawing only
        if (selected != nullptr) {
            *selected = engine.take_plot_selection();
        }
        return engine.take_plot_copy();
    }
    [[nodiscard]] core::GeometryStore now() {
        std::uint64_t id = 0;
        const auto copy = drawing_copy(id);
        REQUIRE(copy != nullptr);
        return *copy;
    }
    void type(std::initializer_list<const char*> lines) {
        for (const char* l : lines) {
            proc.submit_line(l);
        }
    }
};
} // namespace

TEST_CASE("A script reads the open drawing and takes objects out of it", "[modules]") {
    Program p;
    p.type({"DEMOTAG", "10,20", "DEMOTAG", "30,40"});
    CHECK(p.now().inserts().live_count() == 2);
    p.type({"DEMOTAGS"});
    CHECK(p.out.said("1 steel 10,20 Model"));
    CHECK(p.out.said("2 steel 30,40 Model"));
    CHECK(p.out.said("other 0 in Model"));
    CHECK(p.out.said("only to read"));
    CHECK(p.now().inserts().live_count() == 2); // not before the end
    p.type({"End"});
    CHECK(p.now().inserts().live_count() == 0);
    p.type({"U"});
    CHECK(p.now().inserts().live_count() == 2); // one step
    p.gives_copies = false;
    p.type({"DEMOTAGS"});
    CHECK(p.out.said("could not be read"));
}

TEST_CASE("What a module places goes into the space that is open", "[modules]") {
    Program p;
    p.type({"DEMOTAG", "1,1", "DEMOPLATE", "", "0,0"});
    p.type({"LAYOUT", "Set", "Layout1"});
    REQUIRE(p.now().active_space() != 0);
    p.type({"DEMOTAG", "30,40", "DEMOPLATE", "", "50,50"});
    const core::GeometryStore s = p.now();
    const std::uint8_t sheet = s.active_space();
    REQUIRE(s.inserts().live_count() == 2);
    REQUIRE(s.polylines().live_count() == 2);
    int in_model = 0;
    int on_sheet = 0;
    for (std::uint32_t i = 0; i < s.inserts().slot_count(); ++i) {
        if (s.inserts().alive(i)) {
            (s.inserts().data()[i].props.space() == sheet ? on_sheet : in_model)++;
        }
    }
    for (std::uint32_t i = 0; i < s.polylines().slot_count(); ++i) {
        if (s.polylines().alive(i)) {
            (s.polylines().data()[i].props.space() == sheet ? on_sheet : in_model)++;
        }
    }
    CHECK(in_model == 2);
    CHECK(on_sheet == 2);
    p.type({"DEMOTAGS"}); // reads the space of each
    CHECK(p.out.said("1 steel 1,1 Model"));
    CHECK(p.out.said("steel 30,40 Layout1"));
    CHECK(core::io::serialize_dxf(core::io::document_from_store(s)).find("\n67\n1\n") != std::string::npos);
}

TEST_CASE("A script counts the blocks, with the items of an array", "[modules]") {
    Program p;
    p.type({"CIRCLE", "0,0", "2"});
    p.engine.submit(core::SelectAllCommand{});
    p.engine.submit(core::DefineBlockCommand{"bolt", {0, 0}, 901});
    p.engine.submit(core::ClearSelectionCommand{});
    p.type({"DEMOCOUNT"});
    CHECK(p.out.said("all: bolt=1"));
    CHECK(p.out.said("Model: bolt=1"));
    CHECK(p.out.said("shows [bolt]"));
    CHECK(p.out.said("no such layout"));
    p.engine.submit(core::SelectAllCommand{});
    core::ArrayRectCommand grid;
    grid.rows = 3;
    grid.cols = 4;
    grid.dx = grid.dy = 10;
    grid.group = 902;
    grid.associative = true;
    p.engine.submit(grid);
    p.engine.submit(core::ClearSelectionCommand{});
    REQUIRE(p.now().inserts().live_count() == 1);
    p.engine.submit(core::InsertBlockCommand{.name = "bolt", .pos = {90, 0}, .group = 903});
    p.type({"DEMOTAG", "100,0"});
    p.type({"DEMOCOUNT"});
    CHECK(p.out.said("all: DEMOTAG_1=1 bolt=13"));
    CHECK_FALSE(p.out.said("shows []")); // the array shows bolts
}

TEST_CASE("A script draws filled shapes", "[modules]") {
    Program p;
    p.type({"DEMOWIDE"});
    CHECK(p.out.said("no such width"));
    const core::GeometryStore now = p.now();
    REQUIRE(now.inserts().live_count() == 1);
    const core::BlockDef* def = nullptr;
    for (const core::BlockDef& b : now.blocks()) {
        def = b.name == "DEMOWIDE" ? &b : def;
    }
    REQUIRE(def != nullptr);
    REQUIRE(def->content.polylines.size() == 2);
    CHECK(def->content.polylines[0].widths == std::vector<double>{2, 2, 2, 2});
    CHECK(def->content.polylines[1].widths == std::vector<double>{0, 2, 0, 0, 0, 0});
}

TEST_CASE("A script reads what an object is made of and changes a dimension", "[modules]") {
    Program p;
    p.proc.set_pick_radius(1.0);
    p.type({"DIMLINEAR", "0,0", "25,0", "12,10"});
    p.type({"DEMOFIT", "12,10"});
    CHECK(p.out.said("dimension linear 25 [] at 12,10"));
    CHECK(p.out.said("no circle"));
    const auto dimension = [&p]() {
        const core::GeometryStore s = p.now();
        std::pair<std::string, core::DimTolerance> found;
        for (std::uint32_t i = 0; i < s.dimensions().slot_count(); ++i) {
            if (s.dimensions().alive(i)) {
                const core::DimData& d = s.dimensions().data()[i];
                found = {std::string(s.dim_text_parts(d).text_override), d.tol};
            }
        }
        return found;
    };
    const auto [text, tol] = dimension();
    CHECK(text == "<> H7");
    CHECK(tol.mode == core::TolMode::Deviation);
    CHECK(std::abs(tol.upper - 0.021) < 1e-12);
    p.type({"U"});
    CHECK(dimension().first.empty()); // one step back
    p.type({"DEMOFIT", "500,500"});
    CHECK(p.out.said("nothing there"));
}

TEST_CASE("A script draws hatches, and dimensions with their text and tolerance", "[modules]") {
    Program p;
    p.type({"DEMOSHAPES"});
    CHECK(p.out.said("circle 20,20 r10; line 0.35"));
    CHECK(p.out.said("no such pattern"));
    CHECK(p.out.said("no such tolerance"));
    CHECK(p.out.said("a date"));
    const core::GeometryStore s = p.now();
    CHECK(s.hatches().live_count() == 1);
    REQUIRE(s.dimensions().live_count() == 1);
    for (std::uint32_t i = 0; i < s.dimensions().slot_count(); ++i) {
        if (s.dimensions().alive(i)) {
            const core::DimData& d = s.dimensions().data()[i];
            CHECK(s.dim_text_parts(d).text_override == "<> h6");
            CHECK(d.tol.mode == core::TolMode::Symmetric);
        }
    }
    bool heavy = false;
    for (std::uint32_t i = 0; i < s.lines().slot_count(); ++i) {
        if (s.lines().alive(i)) {
            const core::EntityProps& e = s.lines().data()[i].props;
            heavy = heavy || (e.lineweight == 35 && (e.flags & core::EntityProps::kLineweightByLayer) == 0);
        }
    }
    CHECK(heavy);
}

TEST_CASE("A text has the alignment a script gives it", "[modules]") {
    Program p;
    p.type({"DEMOTEXT"});
    CHECK(p.out.said("left center right middle mc left"));
    CHECK(p.out.said("no such align"));
    const core::GeometryStore s = p.now();
    std::vector<int> kinds;
    for (std::uint32_t i = 0; i < s.texts().slot_count(); ++i) {
        if (s.texts().alive(i)) {
            kinds.push_back(s.texts().data()[i].justify);
        }
    }
    std::sort(kinds.begin(), kinds.end());
    CHECK(kinds == std::vector<int>{0, 0, 1, 2, 4, 10}); // left, center, right, middle, middle center
}

TEST_CASE("A script draws and reads construction lines and rays", "[modules]") {
    Program p;
    p.type({"DEMOLINES"});
    CHECK(p.out.said("xline 10,10 0.000,1.000"));
    CHECK(p.out.said("ray 0.600,0.800 0.9273"));
    CHECK(p.out.said("needs a direction"));
    const core::GeometryStore s = p.now();
    REQUIRE(s.xlines().live_count() == 2);
    int rays = 0;
    for (std::uint32_t i = 0; i < s.xlines().slot_count(); ++i) {
        if (s.xlines().alive(i)) {
            rays += s.xlines().data()[i].ray ? 1 : 0;
        }
    }
    CHECK(rays == 1);
    p.type({"DEMOSEEN"});
    CHECK(p.out.said("xline at 110,10"));
    CHECK(p.out.said("ray at 100,0"));
    CHECK(p.out.said("nearest xline 5"));
    CHECK(p.out.said("ray not near 2")); // the ray goes up and to the right from 100,0 and 105,50 is not on it
}

TEST_CASE("A script draws and reads ordinate dimensions", "[modules]") {
    Program p;
    p.type({"DEMOORD"});
    CHECK(p.out.said("ordinate x 20 10,10")); // a leader going up measures x
    CHECK(p.out.said("ordinate y 30 10,10"));
    CHECK(p.out.said("needs a leader"));
    const core::GeometryStore s = p.now();
    int found = 0;
    for (std::uint32_t i = 0; i < s.dimensions().slot_count(); ++i) {
        if (s.dimensions().alive(i)) {
            const core::DimData& d = s.dimensions().data()[i];
            CHECK(d.type == core::DimType::Ordinate);
            CHECK((d.origin.x == 10.0 && d.origin.y == 10.0));
            CHECK(std::abs(core::dim_measure(d) - (d.aux < 0.5 ? 20.0 : 30.0)) < 1e-9);
            ++found;
        }
    }
    CHECK(found == 3);
}

TEST_CASE("A script reads the units, the dimension style and the annotation scale", "[modules]") {
    Program p;
    p.type({"DEMOUNITS"});
    CHECK(p.out.said("0 Unitless 2 4"));
    p.type({"INSUNITS", "6", "DIMTXT", "3.5", "CANNOSCALE", "1:50", "DEMOUNITS"});
    CHECK(p.out.said("6 Meters 2 4"));
    CHECK(p.out.said("Standard 3.5 2.5 1 1:50 50"));
}

TEST_CASE("A script hatches the area round a point as HATCH does", "[modules]") {
    Program p;
    p.type({"RECTANGLE", "0,0", "40,30", "CIRCLE", "20,15", "5"});
    p.type({"DEMOHATCHAT", "10,10"});
    CHECK(p.out.said("hatched"));
    core::GeometryStore s = p.now();
    REQUIRE(s.hatches().live_count() == 1);
    for (std::uint32_t i = 0; i < s.hatches().slot_count(); ++i) {
        if (s.hatches().alive(i)) {
            CHECK(s.hatches().data()[i].loop_count == 2); // the rectangle, and the circle as an island
        }
    }
    p.type({"DEMOHATCHAT", "100,100"});
    CHECK(p.out.said("no area"));
    CHECK(p.now().hatches().live_count() == 1);
    Program none({true, false, false}); // it looks at the open drawing: that is read
    none.type({"DEMOHATCHAT", "1,1"});
    CHECK(none.out.said("\"read\""));
}

TEST_CASE("A script reads the area round a point and the loops of a hatch", "[modules]") {
    Program p;
    p.type({"RECTANGLE", "0,0", "40,30", "CIRCLE", "20,15", "5"});
    p.type({"DEMOAREA", "10,10"});
    // 1200 less a circle of 5 as the program has it (a polygon within 0.01 of it), and its loops
    const std::string said = [&] {
        for (const std::string& l : p.out.lines) {
            if (l.find("area ") != std::string::npos) {
                return l;
            }
        }
        return std::string();
    }();
    REQUIRE_FALSE(said.empty());
    double area = 0.0;
    double perimeter = 0.0;
    REQUIRE(std::sscanf(said.c_str(), "area %lf perimeter %lf", &area, &perimeter) == 2);
    CHECK(std::abs(area - (1200.0 - 3.14159265358979 * 25.0)) < 0.001);
    CHECK(std::abs(perimeter - (140.0 + 2.0 * 3.14159265358979 * 5.0)) < 0.001);
    CHECK(said.find("loops 2 of 4,") != std::string::npos);
    CHECK(p.now().hatches().live_count() == 0); // nothing is drawn
    p.type({"DEMOAREA", "100,100"});
    CHECK(p.out.said("no area"));
    Program none({false, false, false});
    none.type({"DEMOAREA", "1,1"});
    CHECK(none.out.said("\"read\""));

    p.type({"DEMOHATCHAT", "10,10", "DEMOHATCHLOOPS"});
    CHECK(p.out.said("hatch ANSI31 2 loops 2 first 4"));
}

TEST_CASE("A module makes layers with a linetype, a lineweight, No plot and a description", "[modules]") {
    Program p;
    p.type({"DEMOLAYER"});
    CHECK(p.out.said("no such linetype"));
    CHECK(p.out.said("lineweight too wide"));
    const core::GeometryStore s = p.now();
    int found = 0;
    for (const core::Layer& l : s.layers()) {
        if (l.name == "NOPLOT") {
            ++found;
            CHECK((l.color.r == 255 && l.color.g == 0 && l.color.b == 0));
            CHECK(l.linetype == core::Linetype::Dashed);
            CHECK(l.lineweight == 35);
            CHECK_FALSE(l.plot);
            CHECK(l.description == "Notes for the drafter");
        } else if (l.name == "PLAIN") {
            ++found;
            CHECK(l.plot); // plotted unless it is said not
            CHECK(l.linetype == core::Linetype::Continuous);
            CHECK(l.description.empty());
        }
    }
    CHECK(found == 2);
}

TEST_CASE("A script reads the layers: on, frozen, locked, plot and the rest", "[modules]") {
    Program p;
    p.type({"-LAYER", "Make", "WALLS", "Color", "red", "", ""});
    p.type({"-LAYER", "Make", "HIDDENPARTS", "Lock", "HIDDENPARTS", "Plot", "No", "HIDDENPARTS", ""});
    p.type({"-LAYER", "Make", "GONE", ""});
    p.type({"-LAYER", "Make", "LAST", ""}); // the layer that is current cannot be frozen
    p.type({"-LAYER", "Off", "GONE", "Freeze", "GONE", ""});
    p.type({"DEMOLAYERS"});
    CHECK(p.out.said("layer 0 FFFFFF Continuous 0.25 on=true frozen=false locked=false plot=true current=false"));
    CHECK(p.out.said("layer HIDDENPARTS FFFFFF Continuous 0.25 on=true frozen=false locked=true plot=false current=false"));
    CHECK(p.out.said("on=false frozen=true locked=false plot=true"));
    CHECK(p.out.said("layer WALLS FF0000"));
    CHECK(p.out.said("layer LAST FFFFFF Continuous 0.25 on=true frozen=false locked=false plot=true current=true"));
}

TEST_CASE("Block counts take the blocks inside blocks when asked, multiplied through the nesting", "[modules]") {
    Program p;
    p.type({"DEMONEST", "DEMONESTCOUNT"});
    // The plate holds two units and a bolt; a unit two washers and a bolt; a washer a bolt.
    // Per plate: bolts 2 * (2 + 1) + 1 = 7, washers 4, units 2.
    CHECK(p.out.said("top NBOLT=1 NPLATE=2"));
    CHECK(p.out.said("nested NBOLT=15 NPLATE=2 NUNIT=4 NWASHER=8"));
    CHECK(p.out.said("model NBOLT=15 NPLATE=2 NUNIT=4 NWASHER=8"));
}

TEST_CASE("A script reads where it draws and the scale of the viewport, to size annotation for the sheet", "[modules]") {
    Program p;
    p.type({"CANNOSCALE", "1:50", "DEMOANNOT"});
    CHECK(p.out.said("annotation model nil nil 50"));
    p.engine.submit(core::SetActiveSpaceCommand{1, std::string()});
    p.engine.submit(core::CreateViewportCommand{{20, 20}, {120, 80}, false, 2});
    p.engine.submit(core::SetViewportViewCommand{{70, 50}, 1.0, -1, 0.02, std::nullopt, 3});
    p.type({"DEMOANNOT"});
    CHECK(p.out.said("annotation paper Layout1 nil 1"));
    p.engine.submit(core::EnterMspaceCommand{{70, 50}, 1.0, 4.0});
    p.type({"DEMOANNOT"});
    CHECK(p.out.said("annotation viewport Layout1 0.02 50")); // 50 drawing units for 1 mm on the sheet
    // Leave with the view at 2 pixels a unit on a sheet of 4 pixels a millimetre: 0.5 mm a unit.
    p.engine.submit(core::LeaveMspaceCommand{{0, 0}, 2.0});
    p.engine.submit(core::EnterMspaceCommand{{70, 50}, 1.0, 4.0});
    p.type({"DEMOANNOT"});
    CHECK(p.out.said("annotation viewport Layout1 0.5 2"));
}

TEST_CASE("A script draws, reads and changes radius, diameter and angular dimensions", "[modules]") {
    Program p;
    p.type({"DEMOROUND"});
    CHECK(p.out.said("dimension radius 10.000 c=0.0 r=10.0 arc=nil"));
    CHECK(p.out.said("dimension diameter 16.000 c=50.0 r=8.0 arc=nil"));
    CHECK(p.out.said("dimension angular 60.000 c=nil r=nil arc=8.54"));
    CHECK(p.out.said("dimension angular 300.000")); // the arc on the other side of the same rays
    CHECK(p.out.said("radius needs a point on the arc"));
    CHECK(p.out.said("angle needs two rays"));
    core::GeometryStore s = p.now();
    REQUIRE(s.dimensions().live_count() == 4);
    int radii = 0;
    int diameters = 0;
    int angles = 0;
    for (std::uint32_t i = 0; i < s.dimensions().slot_count(); ++i) {
        if (s.dimensions().alive(i)) {
            const core::DimData& d = s.dimensions().data()[i];
            radii += d.type == core::DimType::Radius ? 1 : 0;
            diameters += d.type == core::DimType::Diameter ? 1 : 0;
            angles += d.type == core::DimType::Angular ? 1 : 0;
            if (d.type == core::DimType::Diameter) {
                CHECK(d.tol.mode == core::TolMode::Symmetric);
                CHECK(s.dim_text_parts(d).text_override == "<> H7");
            }
        }
    }
    CHECK((radii == 1 && diameters == 1 && angles == 2));
    p.type({"DEMOROUNDSET"});
    s = p.now();
    REQUIRE(s.dimensions().live_count() == 4);
    for (std::uint32_t i = 0; i < s.dimensions().slot_count(); ++i) {
        if (s.dimensions().alive(i)) {
            CHECK(s.dim_text_parts(s.dimensions().data()[i]).text_override == "changed <>");
        }
    }
    Program drawn({true, false, false}); // drawing them needs no more than draw
    drawn.type({"DEMOROUND"});
    CHECK(drawn.now().dimensions().live_count() == 4);
}

TEST_CASE("A block reference gives what it holds, placed as the reference places it", "[modules]") {
    Program p;
    p.type({"DEMOPARTS", "DEMOCONTENTS"});
    // The first plate: at 100,50, twice the size, turned a quarter. A line in the layer PARTS is dashed green.
    CHECK(p.out.said("part1 line PARTS 00FF00 Dashed PPLATE [100,50 to 100,70]"));
    // A circle on layer 0 takes the layer and colour of the reference (red, set on it), radius 4.
    CHECK(p.out.said("part1 circle SHEET FF0000 Continuous PPLATE [90,60 r4 ]"));
    CHECK(p.out.said("part1 arc SHEET FF0000 Continuous PPLATE [100,50 r8 1.5708 3.1416]"));
    CHECK(p.out.said("part1 text SHEET FF0000 Continuous PPLATE [98,52 h2 a1.5708 HELLO]"));
    CHECK(p.out.said("part1 text SHEET FF0000 Continuous PPLATE [106,50 h2 a1.5708 7]")); // the attribute: its value
    // The block inside, resolved: its line from 10,0 to 11,0 of the plate.
    CHECK(p.out.said("part1 line SHEET FF0000 Continuous PBOLT [100,70 to 100,72]"));
    CHECK(p.out.said("part1 polyline SHEET FF0000 Continuous PPLATE [3 points false 0.0 1.0 0.0]"));
    CHECK(p.out.said("part1 hatch SHEET FF0000 Continuous PPLATE [1 loops of 4 ANSI31 4 1.5708]"));
    // The second, mirrored over its x axis: the arc runs counter-clockwise still, and the bulge turns.
    CHECK(p.out.said("part2 arc SHEET 0000FF Continuous PPLATE [100,50 r4 -1.5708 "));
    CHECK(p.out.said("part2 polyline SHEET 0000FF Continuous PPLATE [3 points false 0.0 -1.0 0.0]"));
    CHECK(p.out.said("part2 line SHEET 0000FF Continuous PBOLT [110,50 to 111,50]"));
    Program none({true, false, false});
    none.type({"DEMOCONTENTS"});
    CHECK(none.out.said("\"read\"")); // it looks at the open drawing
}

TEST_CASE("A script asks whether its text can be drawn in the font of the text style", "[modules]") {
    Program p;
    p.type({"DEMOGLYPH"});
    CHECK(p.out.said("glyphs true false true")); // the stroke font has no Chinese character
    Program none({true, false, false});
    none.type({"DEMOGLYPH"});
    CHECK(none.out.said("\"read\""));
}

TEST_CASE("A combo field takes a choice or what is typed", "[modules]") {
    Program p;
    p.type({"DEMOCOMBO", "", ""}); // Enter keeps what is there
    CHECK(p.out.said("combo [Steel] []"));
    p.type({"DEMOCOMBO", "brass", "see drawing 4"}); // a choice in any case; a text with spaces
    CHECK(p.out.said("combo [Brass] [see drawing 4]"));
    p.type({"DEMOCOMBO", "Cast iron", "."}); // a value that is not in the list; "." for none
    CHECK(p.out.said("combo [Cast iron] []"));
}

TEST_CASE("A script takes several objects with a window, a crossing or the selection", "[modules]") {
    Program p;
    p.proc.set_pick_radius(1.0);
    p.type({"DEMOTAG", "10,10", "DEMOTAG", "40,10", "CIRCLE", "10,40", "3", "LINE", "-50,-50", "-40,-50", ""});
    p.type({"DEMOPICK"});
    CHECK(p.out.prompt.find("Select blocks and circles [Window/Crossing]") != std::string::npos);
    p.type({"0,0", "30,50"}); // a box that begins on nothing and goes to the right: a window
    CHECK(p.out.said("2 found, 2 total"));
    p.type({"45,5", "5,60"}); // to the left: a crossing: catches the tag at 40,10 ... not the ones inside
    CHECK(p.out.said("1 found, 3 total"));
    p.type({"15.5,10"}); // beside the circle of a tag that was taken: the pick box takes it again, once
    CHECK(p.out.said("0 found, 3 total"));
    p.type({""});
    CHECK(p.out.said("3 block,block,circle"));
    p.type({"DEMOPICK", "W", "-60,-60", "-30,-40", ""});
    CHECK(p.out.said("0 found, 0 total")); // a window that holds the line only: not of the kinds
    p.type({"DEMOPICK", ""});
    CHECK(p.out.said("none"));

    // What is selected before the command is what it works on, once, without asking.
    p.engine.submit(core::SelectWindowCommand{{0, 0}, {50, 50}, false, false, false, false});
    p.proc.set_selection_count(3);
    p.type({"DEMOPICK"});
    CHECK(p.out.said("3 block,block,circle"));
    CHECK_FALSE(p.proc.has_active_command());
}

TEST_CASE("A block reference is picked by the pick box, and changed where it stands", "[modules]") {
    Program p;
    p.proc.set_pick_radius(1.0);
    p.type({"DEMOTAG", "10,20", "DEMOSET", "15.5,20"}); // 0.5 from the circle of the tag
    p.type({"DEMOSET", "17.5,20"});
    CHECK(p.out.said("nothing there")); // 2.5 away
    const auto live_insert = [](const core::GeometryStore& store) {
        for (std::uint32_t i = 0; i < store.inserts().slot_count(); ++i) {
            if (store.inserts().alive(i)) {
                return store.inserts().data()[i];
            }
        }
        return core::InsertData{};
    };
    core::GeometryStore s = p.now();
    REQUIRE(s.inserts().live_count() == 1);
    const core::InsertData in = live_insert(s);
    CHECK((in.pos.x == 20.0 && in.pos.y == 20.0));
    CHECK(std::abs(in.rotation - 1.5707963267948966) < 1e-9);
    CHECK(s.insert_attribs(in)[0] == "9");
    CHECK(s.insert_attribs(in)[1] == "steel"); // what was not given stays
    p.type({"U"}); // one step
    s = p.now();
    CHECK(s.inserts().live_count() == 1);
    CHECK(live_insert(s).pos.x == 10.0);

    // On a locked layer it cannot be picked: as in the drawing.
    p.type({"-LAYER", "Lock", "0", ""});
    p.type({"DEMOSET", "15.5,20"});
    CHECK(p.out.said("nothing there"));
    p.type({"-LAYER", "Unlock", "0", ""});

    // Another block: the values it has by tag stay, the layer too.
    p.type({"DEMOSWAP", "15.5,20"});
    s = p.now();
    REQUIRE(s.inserts().live_count() == 2); // the tag, and the block the run placed
    bool swapped = false;
    for (std::uint32_t i = 0; i < s.inserts().slot_count(); ++i) {
        if (s.inserts().alive(i) && s.block(s.inserts().data()[i].block)->name == "DEMOTAG_2" && s.inserts().data()[i].pos.x == 10.0) {
            swapped = s.insert_attribs(s.inserts().data()[i]).at(0) == "1";
        }
    }
    CHECK(swapped);
    p.type({"U"});
    CHECK(p.now().inserts().live_count() == 1);
}

TEST_CASE("A script sees what its own run has placed", "[modules]") {
    Program p;
    p.type({"DEMOTAG", "10,20"});
    p.type({"DEMOSEE"});
    CHECK(p.out.said("before 0"));
    CHECK(p.out.said("after 1 at 5,6"));
    CHECK(p.out.said("not in the drawing yet"));
    CHECK(p.out.said("tags 0")); // what it erased is not listed any more
    CHECK(p.now().inserts().live_count() == 1); // the new one only: the tag is gone
    p.type({"U"});
    CHECK(p.now().inserts().live_count() == 1);
}

TEST_CASE("A module cannot bring in a drawing that names other files", "[modules]") {
    Program p;
    p.type({"DEMOOUTSIDE"});
    CHECK(p.out.said("refers to other files"));
    CHECK(p.now().inserts().live_count() == 0);
}

TEST_CASE("A run that does not end well leaves the drawing as it was", "[modules]") {
    Program p;
    p.type({"DEMOTAG", "10,20"});
    p.type({"DEMOHALF", "1,1"}); // fails after it placed something
    CHECK(p.out.said("half way"));
    CHECK(p.now().polylines().live_count() == 0);
    p.type({"DEMOHALF"});
    p.proc.cancel(); // Esc
    CHECK(p.now().polylines().live_count() == 0);
    p.type({"DEMOTAGS", "Fail"}); // fails after it erased something
    CHECK(p.now().inserts().live_count() == 1);
    p.type({"U"}); // no empty step was left: this is the tag's own
    CHECK(p.now().inserts().live_count() == 0);
}

TEST_CASE("The engine does all of a module's change or none of it", "[modules]") {
    Program p;
    p.type({"DEMOTAG", "10,20"});
    const core::GeometryStore before = p.now();
    const core::EntityHandle tag{0, before.inserts().generations()[0], core::EntityKind::Insert};
    REQUIRE(before.is_valid(tag));
    Session s; // for a drawing to place
    s.proc.submit_line("DEMOPLATE");
    s.proc.submit_line("");
    s.proc.submit_line("0,0");
    REQUIRE(s.placed() != nullptr);
    core::PasteDocumentCommand good = *s.placed();
    good.group = 900;
    core::PasteDocumentCommand bad = good;
    bad.native_text = "not a drawing";

    p.engine.submit(core::ModuleEditCommand{{good, bad}, {tag}, 0, 900});
    CHECK(p.now().polylines().live_count() == 0);
    CHECK(p.now().inserts().live_count() == 1);

    core::EntityHandle gone = tag;
    ++gone.generation;
    p.engine.submit(core::ModuleEditCommand{{good}, {tag, gone}, 0, 900});
    p.engine.submit(core::ModuleEditCommand{{good}, {tag}, 987654321, 900}); // another drawing's
    CHECK(p.now().polylines().live_count() == 0);
    CHECK(p.now().inserts().live_count() == 1);

    p.type({"-LAYER", "Lock", "0", ""});
    REQUIRE(p.now().layers()[0].locked);
    p.engine.submit(core::ModuleEditCommand{{good}, {tag}, 0, 900});
    CHECK(p.now().polylines().live_count() == 0);
    CHECK(p.now().inserts().live_count() == 1);
    p.type({"-LAYER", "Unlock", "0", ""});

    p.engine.submit(core::ModuleEditCommand{{good}, {tag, tag}, 0, 901});
    CHECK(p.now().polylines().live_count() == 1);
    CHECK(p.now().inserts().live_count() == 0);
}

TEST_CASE("What module.json does not declare is not let through", "[modules]") {
    Program reads({false, true, false});
    reads.type({"DEMOPLATE", "", "0,0"});
    CHECK(reads.out.said("module.json does not have \"draw\""));
    CHECK(reads.now().polylines().live_count() == 0);
    reads.type({"DEMOTAGS"});
    CHECK(reads.out.said("\"erase\""));
    Program draws({true, false, false});
    draws.type({"DEMOTAGS"});
    CHECK(draws.out.said("\"read\""));
    draws.type({"DEMOPLATE", "", "0,0"});
    CHECK(draws.now().polylines().live_count() == 1);
}

TEST_CASE("A command from outside the program can be written in anything", "[modules]") {
    struct Native final : command::ICommand { // no script behind it
        [[nodiscard]] std::string name() const override { return "NATIVE"; }
        [[nodiscard]] bool done() const override { return true; }
        void start(command::CommandContext& ctx) override { ctx.echo("native"); }
        void input(command::CommandContext&, const std::string&) override {}
        void cancel(command::CommandContext&) override {}
    };
    Session s;
    REQUIRE(s.proc.registry().register_external_command({"NATIVE", "NTV", "", "A test."}, [] { return std::make_unique<Native>(); }));
    CHECK_FALSE(s.proc.registry().register_external_command({"NATIVE", "", "", ""}, [] { return std::make_unique<Native>(); }));
    s.proc.submit_line("ntv");
    CHECK(s.out.said("native"));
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
    const std::string next = R"({"id":"demo","name":"Demo","version":"2.0","api":"1.0","capabilities":["draw"],"commands":[{"name":"A"}]})";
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

TEST_CASE("What a module does is known before it is installed", "[modules]") {
    modules::ModuleInfo m;
    std::string error;
    REQUIRE(modules::inspect_module(demo_folder() + "/demo", m, error));
    CHECK(m.name == "Demo");
    CHECK(m.folder.empty());
    CHECK(modules::capabilities_text(m.can) == "adds objects, reads objects, erases objects");
    CHECK(modules::capabilities_text({}) == "nothing");
    CHECK_FALSE(modules::inspect_module(demo_folder() + "/nothing", m, error));
}

namespace {
/// A list of modules, signed with a key of the test's own.
struct SignedList {
    std::uint8_t secret[64] = {};
    std::string key;
    explicit SignedList(std::uint8_t first = 1) {
        std::uint8_t seed[32] = {first};
        std::uint8_t pub[32] = {};
        crypto_ed25519_key_pair(secret, pub, seed);
        key = QByteArray(reinterpret_cast<const char*>(pub), 32).toHex().toStdString();
    }
    [[nodiscard]] std::string sign(const std::string& list) const {
        std::uint8_t signature[64] = {};
        crypto_ed25519_sign(signature, secret, reinterpret_cast<const std::uint8_t*>(list.data()), list.size());
        return wrap(list, QByteArray(reinterpret_cast<const char*>(signature), 64));
    }
    static std::string wrap(const std::string& list, const QByteArray& signature) {
        return R"({"list":")" + QByteArray::fromStdString(list).toBase64().toStdString() + R"(","signature":")" +
               signature.toBase64().toStdString() + "\"}";
    }
};
std::string module_json(const std::string& version, const std::string& can, const std::string& api = "1.0") {
    return R"({"id":"plates","name":"Plates","version":")" + version + R"(","api":")" + api + R"(","capabilities":[)" + can +
           R"(],"commands":[{"name":"PLATE"}]})";
}
std::string list_of(const std::string& zip, const std::string& json, const std::string& file = "packages/plates-1.0.zip",
                    const std::string& more = "") {
    return R"({"kind":"musacad-modules","format":1,"serial":7,"modules":[{)" + more + R"("file":")" + file + R"(","size":)" + std::to_string(zip.size()) +
           R"(,"sha256":")" + QCryptographicHash::hash(QByteArray::fromStdString(zip), QCryptographicHash::Sha256).toHex().toStdString() +
           R"(","module":)" + json + "}]}";
}
} // namespace

TEST_CASE("The list of modules is believed only with MusaCAD's signature", "[modules]") {
    const SignedList ours;
    const SignedList other(2);
    const std::vector<std::string_view> keys{ours.key};
    const std::string list = list_of("zip", module_json("1.0", "\"draw\""));
    modules::Registry r;
    std::string error;
    REQUIRE(modules::read_registry(ours.sign(list), keys, r, error));
    CHECK(r.serial == 7);
    REQUIRE(r.modules.size() == 1);
    CHECK(r.modules[0].info.id == "plates");
    CHECK((r.modules[0].info.can.draw && !r.modules[0].info.can.erase));
    CHECK(r.modules[0].problem.empty());

    const auto refused = [&](const std::string& text, std::string_view why) {
        const bool read = modules::read_registry(text, keys, r, error);
        return !read && r.modules.empty() && error.find(why) != std::string::npos;
    };
    CHECK(refused(other.sign(list), "not signed"));
    CHECK(refused(SignedList::wrap(list, QByteArray(64, '\0')), "not signed"));
    CHECK(refused(SignedList::wrap(list, {}), "not signed"));
    CHECK(refused(list, "not signed"));
    CHECK(refused("", "not signed"));
    std::string changed = ours.sign(list); // the text changed, the signature kept
    const std::string good_signature = changed.substr(changed.find("\"signature\""));
    std::string more = list;
    more.replace(more.find("\"draw\""), 6, "\"read\"");
    CHECK(refused(R"({"list":")" + QByteArray::fromStdString(more).toBase64().toStdString() + "\"," + good_signature, "not signed"));
    CHECK(refused(ours.sign(R"({"kind":"something","format":1,"serial":1})"), "not a list"));
    CHECK(refused(ours.sign(R"({"kind":"musacad-modules","format":2,"serial":1})"), "newer"));
    CHECK(refused(ours.sign(R"({"kind":"musacad-modules","format":1})"), "serial"));

    // The program's own key is a whole one, and signed none of these.
    REQUIRE(modules::registry_keys().size() == 1);
    CHECK(modules::registry_keys()[0].size() == 64);
    CHECK_FALSE(modules::read_registry(ours.sign(list), modules::registry_keys(), r, error));

    // One for a later API is listed with the reason; one whose file is elsewhere is not listed.
    REQUIRE(modules::read_registry(ours.sign(list_of("zip", module_json("1.0", "", "1.9"))), keys, r, error));
    REQUIRE(r.modules.size() == 1);
    CHECK(r.modules[0].problem.find("newer Musa CAD") != std::string::npos);
    for (const char* file : {"https://example.org/a.zip", "packages/../a.zip", "a.zip", "packages/a.exe"}) {
        REQUIRE(modules::read_registry(ours.sign(list_of("zip", module_json("1.0", ""), file)), keys, r, error));
        CHECK(r.modules.empty());
    }
}

TEST_CASE("A module has a picture, in its folder and in the list", "[modules]") {
    Written place(R"({"id":"x","name":"X","version":"1","api":"1.0","icon":"x.svg","capabilities":[],"commands":[{"name":"A"}]})");
    const auto icon_of = [&] {
        const auto found = modules::find_modules(place.root.string());
        REQUIRE(found.size() == 1);
        return found[0].icon;
    };
    CHECK(icon_of().empty()); // named, but not there
    std::ofstream(place.root / "one" / "x.svg") << "<svg/>";
    CHECK(fs::path(icon_of()).filename() == "x.svg");

    const SignedList ours;
    const std::vector<std::string_view> keys{ours.key};
    const auto listed = [&](const std::string& icon) {
        modules::Registry r;
        std::string error;
        const std::string list = list_of("zip", module_json("1.0", ""), "packages/plates-1.0.zip", "\"icon\":\"" + icon + "\",");
        REQUIRE(modules::read_registry(ours.sign(list), keys, r, error));
        REQUIRE(r.modules.size() == 1); // a picture that is no good does not take the module away
        return r.modules[0].icon;
    };
    CHECK(listed("<svg/>") == "<svg/>");
    CHECK(listed("https://example.org/x.svg").empty());
    CHECK(listed("<svg>" + std::string(modules::kLargestIcon, ' ') + "</svg>").empty());
}

TEST_CASE("A module from the list is installed only as the list has it", "[modules]") {
    Written place("{}");
    fs::remove_all(place.root / "one");
    const std::string folder = place.root.string();
    const SignedList ours;
    const std::vector<std::string_view> keys{ours.key};
    const std::string json = module_json("1.0", "\"draw\"");
    const auto zip_of = [](const std::string& manifest) {
        return core::io::zip_archive({{"plates/module.json", manifest}, {"plates/main.lua", "return {}"}});
    };
    const auto entry = [&](const std::string& zip, const std::string& listed) {
        modules::Registry r;
        std::string error;
        REQUIRE(modules::read_registry(ours.sign(list_of(zip, listed)), keys, r, error));
        REQUIRE(r.modules.size() == 1);
        return r.modules[0];
    };
    modules::ModuleInfo m;
    std::string before;
    std::string error;
    const std::string zip = zip_of(json);
    std::string bad = zip;
    bad[bad.size() / 2] = static_cast<char>(bad[bad.size() / 2] ^ 1);
    CHECK_FALSE(modules::install_package(entry(zip, json), bad, folder, m, before, error));
    CHECK(error.find("not the file") != std::string::npos);
    CHECK_FALSE(modules::install_package(entry(zip, json), zip + "x", folder, m, before, error));
    // It does more than the list says.
    const std::string more = zip_of(module_json("1.0", "\"draw\",\"erase\""));
    CHECK_FALSE(modules::install_package(entry(more, json), more, folder, m, before, error));
    CHECK(error.find("not as the list describes") != std::string::npos);
    CHECK_FALSE(modules::install_package(entry(zip, module_json("1.0", "", "1.9")), zip, folder, m, before, error));
    CHECK(modules::find_modules(folder).empty());

    REQUIRE(modules::install_package(entry(zip, json), zip, folder, m, before, error));
    CHECK(m.name == "Plates");
    CHECK(modules::find_modules(folder).size() == 1);
}
