// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/modules/module_host.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

#include "../capi/mc_doc.hpp"
#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"
#include "musacad.h"
#include "musacad/command/commands.hpp"
#include "musacad/command/coordinate.hpp"
#include "musacad/core/block_resolve.hpp"
#include "musacad/core/dimension.hpp"
#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/font_engine.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/insert_clip.hpp"
#include "musacad/core/polyline_width.hpp"
#include "musacad/core/units.hpp"
#include "musacad/core/hatch_pattern.hpp"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/external_files.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/core/native_kernel_2d.hpp"
#include "musacad/core/scene_snapshot.hpp"
#include "musacad/core/text/justify.hpp"
#include "musacad/core/text/parse_double.hpp"
#include "musacad/core/text/stroke_font.hpp"
#include "prelude.lua.hpp"

namespace musacad::modules {

namespace {

using Clock = std::chrono::steady_clock;

constexpr const char* kDocType = "musacad.drawing";
/// The names scripts have for the kinds of tolerance, in the order of core::TolMode.
constexpr const char* kTolerances[] = {"none", "symmetric", "limits", "basic", "reference", "deviation", nullptr};
constexpr std::size_t kLargestScript = std::size_t{4} << 20;
constexpr std::size_t kLargestPreview = 20000; ///< points

/// What a script waits for.
struct Request {
    enum class Kind : std::uint8_t { None, Point, Number, Text, Choice, Form, Objects };
    Kind kind = Kind::None;
    std::string prompt;
    std::optional<core::Vec2> from;
    std::vector<core::Vec2> outline; ///< the preview's segments, as offsets from the cursor
    std::vector<std::string> choices;
    std::string default_text;
    std::optional<double> default_number;
    bool has_default = false;
    std::vector<command::FormField> fields; ///< Form; the prompt is its title
    int draw = LUA_NOREF;                   ///< Form: the function that draws its preview
    int remake = LUA_NOREF;                 ///< Form: the function that gives the fields for its values
    std::vector<std::string> kinds;         ///< Objects: the kinds of object wanted; all when none
};

/// What the user gave; all empty for nothing.
struct Answer {
    std::optional<core::Vec2> point;
    double reach = 0.0; ///< with a point: how far from it an object counts as picked
    std::optional<double> number;
    std::optional<std::string> text;
    std::optional<std::vector<command::FormField>> fields;
    std::optional<std::vector<core::EntityHandle>> objects;
};

/// One command of a module at work: its thread of the script, and what passes to and fro.
struct Run {
    lua_State* thread = nullptr;
    int ref = LUA_NOREF;
    command::CommandContext* ctx = nullptr;
    Request request;
    Answer answer;
    /// What the run changes. It is sent when the script has ended well, all of it or nothing.
    core::ModuleEditCommand edit;
    bool took_selection = false; ///< the objects selected before the command have been given to it
};

/// A module's scripts, once one of its commands has been started.
class Module {
public:
    explicit Module(ModuleInfo info) : info_(std::move(info)) {}
    ~Module() {
        if (state_ != nullptr) {
            lua_close(state_);
        }
    }
    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    [[nodiscard]] const ModuleInfo& info() const noexcept { return info_; }
    /// Readies the function for `command`. False, with the reason in `error`, when it cannot.
    bool begin(const std::string& command, Run& run, std::string& error);
    enum class Step : std::uint8_t { Asks, Ended, Failed };
    /// Goes on until the script asks something or ends.
    Step step(Run& run, std::string& error);
    void end(Run& run);
    /// What the form's own function draws of `values`, or what went wrong.
    command::FormPicture draw(int function, const std::vector<command::FormField>& values);
    /// The fields the form's own function gives for `values`; none when it goes wrong.
    std::vector<command::FormField> remake(int function, const std::vector<command::FormField>& values, const std::string& key);
    void forget(int& function);
    /// The script has its seconds from now.
    void start_clock(lua_State* L);

    static Module& of(lua_State* L) { return **static_cast<Module**>(lua_getextraspace(L)); }
    [[nodiscard]] Run* active() const noexcept { return active_; }

private:
    bool load(std::string& error);
    /// Runs `body` where an error in Lua, memory running out included, comes back as text.
    bool guarded(const std::function<void(lua_State*)>& body, std::string& error);
    void set_up(lua_State* L);

    static void* allocate(void* self, void* block, std::size_t was, std::size_t now);
    static void on_count(lua_State* L, lua_Debug* record);

    ModuleInfo info_;
    lua_State* state_ = nullptr;
    int commands_ = LUA_NOREF; ///< what main.lua returned
    std::size_t used_ = 0;
    Clock::time_point deadline_{};
    Run* active_ = nullptr;
};

void* Module::allocate(void* self, void* block, std::size_t was, std::size_t now) {
    auto* m = static_cast<Module*>(self);
    if (block == nullptr) {
        was = 0; // then it is the kind of object, not a size
    }
    if (now == 0) {
        std::free(block);
        m->used_ -= was;
        return nullptr;
    }
    if (now > was && m->used_ + (now - was) > kScriptMemory) {
        return nullptr;
    }
    void* p = std::realloc(block, now);
    if (p != nullptr) {
        m->used_ = m->used_ + now - was;
    }
    return p;
}

void Module::on_count(lua_State* L, lua_Debug* /*record*/) {
    if (Clock::now() > of(L).deadline_) {
        lua_sethook(L, on_count, LUA_MASKCOUNT, 1); // a pcall in the script cannot go on after it
        luaL_error(L, "it worked for more than %d seconds", static_cast<int>(kScriptSeconds));
    }
}

void Module::start_clock(lua_State* L) {
    deadline_ = Clock::now() + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(kScriptSeconds));
    lua_sethook(L, on_count, LUA_MASKCOUNT, 10000);
}

// ---- The C API's functions for the prelude --------------------------------------------------

mc_doc* doc_at(lua_State* L, int i) { return *static_cast<mc_doc**>(luaL_checkudata(L, i, kDocType)); }

/// Owns `d` in a new userdata on the stack.
int push_doc(lua_State* L, const std::function<mc_doc*()>& make) {
    auto** slot = static_cast<mc_doc**>(lua_newuserdatauv(L, sizeof(mc_doc*), 0));
    *slot = nullptr;
    luaL_setmetatable(L, kDocType);
    *slot = make();
    if (*slot == nullptr) {
        return luaL_error(L, "%s", mc_last_error());
    }
    return 1;
}

int close_doc(lua_State* L) {
    auto** slot = static_cast<mc_doc**>(luaL_checkudata(L, 1, kDocType));
    mc_close(*slot);
    *slot = nullptr;
    return 0;
}

template <class T>
T argument(lua_State* L, int i) {
    if constexpr (std::is_same_v<T, mc_doc*>) {
        return doc_at(L, i);
    } else if constexpr (std::is_same_v<T, const char*>) {
        return luaL_checkstring(L, i);
    } else if constexpr (std::is_floating_point_v<T>) {
        return luaL_checknumber(L, i);
    } else {
        return static_cast<T>(luaL_checkinteger(L, i));
    }
}

template <class R, class... A, std::size_t... I>
int call_with(lua_State* L, R (*function)(A...), std::index_sequence<I...>) {
    const R result = function(argument<A>(L, static_cast<int>(I) + 1)...);
    if constexpr (std::is_floating_point_v<R>) {
        lua_pushnumber(L, result);
    } else {
        lua_pushinteger(L, static_cast<lua_Integer>(result));
    }
    return 1;
}
template <class R, class... A>
int call_any(lua_State* L, R (*function)(A...)) {
    return call_with(L, function, std::index_sequence_for<A...>{});
}
/// One of the C API's functions that takes numbers, names and objects and gives a number.
template <auto Function>
int call(lua_State* L) {
    return call_any(L, Function);
}

/// One that gives a text.
template <class F>
int give_text(lua_State* L, F&& read) {
    luaL_Buffer b;
    const std::size_t n = read(nullptr, 0);
    char* at = luaL_buffinitsize(L, &b, n + 1);
    (void)read(at, n + 1);
    luaL_pushresultsize(&b, n);
    return 1;
}
template <auto Function>
int text_of(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const auto e = argument<mc_entity>(L, 2);
    return give_text(L, [&](char* to, std::size_t size) { return Function(d, e, to, size); });
}

std::vector<double> numbers_at(lua_State* L, int i) {
    std::vector<double> out;
    luaL_checktype(L, i, LUA_TTABLE);
    const lua_Unsigned n = lua_rawlen(L, i);
    for (lua_Unsigned k = 1; k <= n; ++k) {
        lua_rawgeti(L, i, static_cast<lua_Integer>(k));
        out.push_back(luaL_checknumber(L, -1));
        lua_pop(L, 1);
    }
    return out;
}
std::vector<mc_entity> entities_at(lua_State* L, int i) {
    std::vector<mc_entity> out;
    luaL_checktype(L, i, LUA_TTABLE);
    const lua_Unsigned n = lua_rawlen(L, i);
    for (lua_Unsigned k = 1; k <= n; ++k) {
        lua_rawgeti(L, i, static_cast<lua_Integer>(k));
        out.push_back(static_cast<mc_entity>(luaL_checkinteger(L, -1)));
        lua_pop(L, 1);
    }
    return out;
}

int add_polyline(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const std::vector<double> xy = numbers_at(L, 2);
    std::vector<double> bulges;
    if (!lua_isnoneornil(L, 3)) {
        bulges = numbers_at(L, 3);
        bulges.resize(xy.size() / 2, 0.0);
    }
    if (!lua_isnoneornil(L, 5)) { // two for each point: the segment after it starts and ends so wide
        const std::vector<double> widths = numbers_at(L, 5);
        const auto good = [](double w) { return w >= 0.0 && std::isfinite(w); };
        const auto finite = [](double v) { return std::isfinite(v); };
        std::vector<core::Vec2> points;
        for (std::size_t i = 0; i + 1 < xy.size(); i += 2) {
            points.push_back({xy[i], xy[i + 1]});
        }
        luaL_argcheck(L, points.size() >= 2 && std::all_of(xy.begin(), xy.end(), finite) && std::all_of(bulges.begin(), bulges.end(), finite), 2,
                      "two points or more are needed");
        luaL_argcheck(L, widths.size() == 2 * points.size() && std::all_of(widths.begin(), widths.end(), good), 5,
                      "a width must be 0 or more");
        core::EntityProps props;
        props.layer = d->store.current_layer();
        const core::EntityHandle h = d->store.add_polyline(points, bulges, lua_toboolean(L, 4) != 0, props, widths, 0.0, 0.0);
        d->order_known = false;
        lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
        return 1;
    }
    lua_pushinteger(L, static_cast<lua_Integer>(mc_add_polyline(d, xy.data(), bulges.empty() ? nullptr : bulges.data(),
                                                                xy.size() / 2, lua_toboolean(L, 4))));
    return 1;
}
int get_bounds(lua_State* L) {
    double box[4] = {};
    if (mc_get_bounds(doc_at(L, 1), argument<mc_entity>(L, 2), box) != MC_OK) {
        return 0;
    }
    for (const double v : box) {
        lua_pushnumber(L, v);
    }
    return 4;
}
int define_block(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const std::vector<mc_entity> e = entities_at(L, 5);
    lua_pushinteger(L, mc_define_block(d, luaL_checkstring(L, 2), luaL_checknumber(L, 3), luaL_checknumber(L, 4), e.data(), e.size()));
    return 1;
}
int join(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const std::vector<mc_entity> e = entities_at(L, 2);
    lua_pushinteger(L, static_cast<lua_Integer>(mc_join(d, e.data(), e.size())));
    return 1;
}
int add_to_group(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const std::vector<mc_entity> e = entities_at(L, 3);
    lua_pushinteger(L, mc_add_to_group(d, luaL_checkstring(L, 2), e.data(), e.size()));
    return 1;
}
int get_attribute(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const auto e = argument<mc_entity>(L, 2);
    const char* tag = luaL_checkstring(L, 3);
    return give_text(L, [&](char* to, std::size_t size) { return mc_get_attribute(d, e, tag, to, size); });
}
int new_drawing(lua_State* L) { return push_doc(L, [] { return mc_new(); }); }
int last_error(lua_State* L) {
    lua_pushstring(L, mc_last_error());
    return 1;
}

constexpr luaL_Reg kApi[] = {
    {"new", new_drawing},
    {"last_error", last_error},
    {"add_point", call<mc_add_point>},
    {"add_line", call<mc_add_line>},
    {"add_circle", call<mc_add_circle>},
    {"add_arc", call<mc_add_arc>},
    {"add_polyline", add_polyline},
    {"add_ellipse", call<mc_add_ellipse>},
    {"add_text", call<mc_add_text>},
    {"add_linear_dimension", call<mc_add_linear_dimension>},
    {"add_aligned_dimension", call<mc_add_aligned_dimension>},
    {"add_attribute_definition", call<mc_add_attribute_definition>},
    {"add_block_reference", call<mc_add_block_reference>},
    {"add_layer", call<mc_add_layer>},
    {"set_current_layer", call<mc_set_current_layer>},
    {"define_block", define_block},
    {"add_to_group", add_to_group},
    {"count", call<mc_count>},
    {"entity_at", call<mc_entity_at>},
    {"type_of", call<mc_type_of>},
    {"get_text", text_of<mc_get_text>},
    {"get_layer", text_of<mc_get_layer>},
    {"get_linetype", text_of<mc_get_linetype>},
    {"get_color", call<mc_get_color>},
    {"get_bounds", get_bounds},
    {"get_attribute", get_attribute},
    {"length", call<mc_length>},
    {"set_layer", call<mc_set_layer>},
    {"set_color", call<mc_set_color>},
    {"set_linetype", call<mc_set_linetype>},
    {"set_attribute", call<mc_set_attribute>},
    {"delete", call<mc_delete>},
    {"copy", call<mc_copy>},
    {"move", call<mc_move>},
    {"rotate", call<mc_rotate>},
    {"scale", call<mc_scale>},
    {"reverse", call<mc_reverse>},
    {"offset", call<mc_offset>},
    {"join", join},
    {nullptr, nullptr},
};

// ---- What only the program gives ------------------------------------------------------------

Run& run_of(lua_State* L) {
    Run* run = Module::of(L).active();
    if (run == nullptr || run->thread != L) {
        luaL_error(L, "this can only be done while a command runs");
    }
    return *run;
}

int host_echo(lua_State* L) {
    run_of(L).ctx->echo(luaL_checkstring(L, 1));
    return 0;
}

void give_value(lua_State* L, const core::GeometryStore& s, const core::InsertData& in, std::size_t i) {
    const std::vector<std::string> values = s.insert_attribs(in);
    if (i < values.size()) {
        lua_pushlstring(L, values[i].data(), values[i].size());
    } else {
        lua_pushliteral(L, "");
    }
}

int host_open(lua_State* L) {
    const std::string path = file_inside(Module::of(L).info().folder, luaL_checkstring(L, 1));
    if (path.empty()) {
        return luaL_error(L, "the module has no file \"%s\"", lua_tostring(L, 1));
    }
    return push_doc(L, [&] { return mc_open(path.c_str()); });
}

/// Stops a script that does what its module.json does not say.
void must_declare(lua_State* L, bool said, const char* name) {
    if (!said) {
        luaL_error(L, "module.json does not have \"%s\" among its capabilities", name);
    }
}

int host_place(lua_State* L) {
    must_declare(L, Module::of(L).info().can.draw, "draw");
    const mc_doc* d = doc_at(L, 1);
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    Run& run = run_of(L);
    core::io::Document document = core::io::document_from_store(d->store);
    document.display_units = run.ctx->units(); // the drawing's own: nothing to convert
    core::PasteDocumentCommand paste;
    paste.native_text = core::io::serialize_native(document);
    // A path in it would be read later by the program itself, for a script that must not.
    if (!document.data_links.empty() || core::io::references_external_files(paste.native_text, false)) {
        return luaL_error(L, "the drawing refers to other files: bind or embed them first");
    }
    paste.at = at;
    paste.group = run.ctx->group_id();
    paste.base = core::Vec2{};
    paste.place = true;
    run.edit.place.push_back(std::move(paste));
    return 0;
}

/// Puts what a run has placed into a copy of the drawing, to be read: the objects at their places, on
/// the layers they will be on, in the open space. What the drawing's own sizes and scales would change
/// in them is not done, and objects inside blocks keep the layers of the module's own drawing.
void add_placed(mc_doc& to, const core::PasteDocumentCommand& paste) {
    core::io::Document document;
    if (!core::io::parse_native(paste.native_text, document).ok) {
        return;
    }
    core::GeometryStore source;
    core::io::populate_store(source, document);
    core::GeometryStore& target = to.store;
    std::map<std::uint16_t, std::uint16_t> layers;
    std::map<std::uint16_t, std::uint16_t> blocks;
    const auto layer_of = [&](std::uint16_t i) -> std::uint16_t {
        if (i == 0 || i >= source.layers().size()) {
            return target.current_layer(); // the module's layer 0 is the current one
        }
        const auto [at, added] = layers.try_emplace(i, 0);
        if (added) {
            at->second = target.add_layer(source.layers()[i]);
        }
        return at->second;
    };
    std::function<std::uint16_t(std::uint16_t, int)> block_of = [&](std::uint16_t i, int depth) -> std::uint16_t {
        const core::BlockDef* def = source.block(i);
        if (def == nullptr || depth > 16) {
            return 0;
        }
        const auto found = blocks.find(i);
        if (found != blocks.end()) {
            return found->second;
        }
        core::BlockDef copy = *def;
        for (core::BlockInsert& in : copy.content.inserts) {
            in.block = block_of(in.block, depth + 1);
        }
        return blocks[i] = target.add_block(copy);
    };
    core::EntityProps fallback;
    fallback.layer = target.current_layer();
    fallback.set_space(target.active_space());
    for (const core::EntityHandle h : core::GeometryEngine::live_objects(source)) {
        core::Command command = core::capture_entity(source, h);
        core::translate_command(command, paste.at);
        std::visit(
            [&](auto& c) {
                using T = std::decay_t<decltype(c)>;
                if constexpr (requires { c.props; }) {
                    if (c.props) {
                        c.props->layer = layer_of(c.props->layer);
                        c.props->set_space(target.active_space());
                    }
                }
                if constexpr (std::is_same_v<T, core::AddInsertCommand>) {
                    c.block = block_of(c.block, 0);
                }
                if constexpr (std::is_same_v<T, core::AddDimensionCommand>) {
                    c.style = target.current_dimstyle();
                }
            },
            command);
        const core::EntityHandle made = core::add_command_to_store(target, command, fallback);
        if (!made.is_null()) {
            to.placed.push_back(made);
        }
    }
    to.order_known = false;
}

/// The open drawing as it is now, in a copy of its own, with what the run has placed and erased.
int host_current(lua_State* L) {
    must_declare(L, Module::of(L).info().can.read, "read");
    Run& run = run_of(L);
    push_doc(L, [] { return mc_new(); });
    {
        std::uint64_t document = 0;
        const std::shared_ptr<const core::GeometryStore> copy =
            run.ctx->view() != nullptr ? run.ctx->view()->drawing_copy(document) : nullptr;
        if (copy != nullptr) {
            mc_doc& made = *doc_at(L, -1);
            made.store = *copy;
            for (const core::EntityHandle h : run.edit.erase) {
                if (made.store.is_valid(h)) {
                    made.store.remove(h);
                }
            }
            for (const core::PasteDocumentCommand& paste : run.edit.place) {
                add_placed(made, paste);
            }
            run.edit.document = document;
            Module::of(L).start_clock(L); // the wait was not the script's
            return 1;
        }
    }
    return luaL_error(L, "the drawing could not be read");
}

int host_erase(lua_State* L) {
    must_declare(L, Module::of(L).info().can.erase, "erase");
    if (lua_isnone(L, 1)) {
        return 0; // only asked whether it may
    }
    const mc_doc* d = doc_at(L, 1);
    const core::EntityHandle h = mc_handle_of(argument<mc_entity>(L, 2));
    if (h.is_null() || !d->store.is_valid(h)) {
        return luaL_error(L, "there is no such object");
    }
    if (std::find(d->placed.begin(), d->placed.end(), h) != d->placed.end()) {
        return luaL_error(L, "the object was placed by this command: it is not in the drawing yet");
    }
    run_of(L).edit.erase.push_back(h);
    return 0;
}

const core::InsertData* reference_at(lua_State* L) {
    const core::InsertData* in = doc_at(L, 1)->store.insert(mc_handle_of(argument<mc_entity>(L, 2)));
    if (in == nullptr) {
        luaL_error(L, "the object is not a block reference");
    }
    return in;
}

/// The references to the block `name`, or to those whose names begin with it when it ends in *.
int host_references(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    std::string_view name = luaL_checkstring(L, 2);
    const bool part = name.ends_with('*');
    if (part) {
        name.remove_suffix(1);
    }
    const auto lower = [](unsigned char c) { return std::tolower(c); };
    lua_newtable(L);
    lua_Integer n = 0;
    for (std::uint32_t i = 0; i < s.inserts().slot_count(); ++i) {
        if (!s.inserts().alive(i)) {
            continue;
        }
        const core::EntityHandle h{i, s.inserts().generations()[i], core::EntityKind::Insert};
        const std::string_view block = s.block(s.insert(h)->block)->name;
        if ((part ? block.size() >= name.size() : block.size() == name.size()) &&
            std::equal(name.begin(), name.end(), block.begin(), [&](char a, char b) { return lower(static_cast<unsigned char>(a)) == lower(static_cast<unsigned char>(b)); })) {
            lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
            lua_rawseti(L, -2, ++n);
        }
    }
    return 1;
}

/// A reference's attributes: tag to value.
int host_attributes(lua_State* L) {
    const core::InsertData* in = reference_at(L);
    const core::GeometryStore& s = doc_at(L, 1)->store;
    lua_newtable(L);
    std::size_t i = 0;
    for (const core::BlockAttDef& def : s.block(in->block)->content.attdefs) {
        lua_pushlstring(L, def.tag.data(), def.tag.size());
        give_value(L, s, *in, i++);
        lua_rawset(L, -3);
    }
    return 1;
}

using BlockCounts = std::map<std::string, std::size_t>;

/// The references to named blocks that one reference to block `index` stands for: itself, or what
/// an associative array repeats. A dynamic block counts under its own name whatever its values.
const BlockCounts& blocks_shown(const core::GeometryStore& s, std::uint16_t index, std::map<std::uint16_t, BlockCounts>& known) {
    const auto [it, added] = known.try_emplace(index);
    const core::BlockDef* def = added ? s.block(index) : nullptr;
    if (def == nullptr) {
        return it->second;
    }
    const std::string& name = def->dynamic_of.empty() ? def->name : def->dynamic_of;
    if (!name.starts_with('*')) {
        it->second.emplace(name, 1);
        return it->second;
    }
    const core::BlockDef* source = def;
    for (const core::BlockDef& b : s.blocks()) {
        if (b.name == name) {
            source = &b;
        }
    }
    if (source->dynamic.array.kind == core::BlockArray::Kind::None) {
        return it->second; // a dimension's, a region...: nobody's part
    }
    core::BlockDef drawn;
    if (source == def) { // not drawn out yet
        drawn = core::evaluate_dynamic(*def, core::default_values(def->dynamic));
        def = &drawn;
    }
    BlockCounts all;
    for (const core::BlockInsert& in : def->content.inserts) {
        for (const auto& [block, n] : blocks_shown(s, in.block, known)) {
            all[block] += n;
        }
    }
    return it->second = std::move(all);
}

/// The references inside a block, and inside those, by block name, multiplied through the nesting: a block of
/// four bolts and a washer each, in a plate, gives {BOLT = 4, WASHER = 4}. `inside` and `shown` keep what is found.
const BlockCounts& blocks_inside(const core::GeometryStore& s, const std::string& name, std::map<std::string, BlockCounts>& inside,
                                 std::map<std::uint16_t, BlockCounts>& shown, int depth = 0) {
    const auto [it, added] = inside.try_emplace(name);
    if (!added || depth > 16) { // seen, or a block that holds itself
        return it->second;
    }
    const core::BlockDef* def = nullptr;
    for (const core::BlockDef& b : s.blocks()) {
        if (b.name == name) {
            def = &b;
            break;
        }
    }
    if (def == nullptr) {
        return it->second;
    }
    BlockCounts all;
    for (const core::BlockInsert& in : def->content.inserts) {
        for (const auto& [block, n] : blocks_shown(s, in.block, shown)) {
            all[block] += n;
            for (const auto& [deeper, m] : blocks_inside(s, block, inside, shown, depth + 1)) {
                all[deeper] += n * m;
            }
        }
    }
    return inside[name] = std::move(all);
}

/// How many references there are to each block in a space (nil for all of them), by its name.
int host_block_counts(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const char* wanted = luaL_optstring(L, 2, nullptr);
    const bool nested = lua_toboolean(L, 3) != 0;
    std::uint8_t space = 0;
    if (wanted != nullptr && !core::same_table_name(wanted, "Model")) {
        for (const core::Layout& l : s.layouts()) {
            if (core::same_table_name(l.name, wanted)) {
                space = l.id;
            }
        }
        if (space == 0) {
            return luaL_error(L, "there is no layout \"%s\"", wanted);
        }
    }
    lua_newtable(L);
    {
        std::map<std::uint16_t, BlockCounts> known;
        BlockCounts all;
        for (std::uint32_t i = 0; i < s.inserts().slot_count(); ++i) {
            if (!s.inserts().alive(i)) {
                continue;
            }
            const core::InsertData& in = *s.insert({i, s.inserts().generations()[i], core::EntityKind::Insert});
            if (wanted != nullptr && in.props.space() != space) {
                continue;
            }
            for (const auto& [block, n] : blocks_shown(s, in.block, known)) {
                all[block] += n;
            }
        }
        if (nested) { // what the blocks hold, once for each of them
            std::map<std::string, BlockCounts> inside;
            BlockCounts top = all;
            for (const auto& [block, n] : top) {
                for (const auto& [deeper, m] : blocks_inside(s, block, inside, known)) {
                    all[deeper] += n * m;
                }
            }
        }
        for (const auto& [block, n] : all) {
            lua_pushlstring(L, block.data(), block.size());
            lua_pushinteger(L, static_cast<lua_Integer>(n));
            lua_rawset(L, -3);
        }
    }
    return 1;
}

/// The name of a reference's block, or of the one block an array repeats; "" for what has no name.
int host_block_name(lua_State* L) {
    const core::InsertData* in = reference_at(L);
    std::map<std::uint16_t, BlockCounts> known;
    const BlockCounts& shown = blocks_shown(doc_at(L, 1)->store, in->block, known);
    lua_pushstring(L, shown.size() == 1 ? shown.begin()->first.c_str() : "");
    return 1;
}

int host_reference(lua_State* L) {
    const core::InsertData* in = reference_at(L);
    for (const double v : {in->pos.x, in->pos.y, in->scale_x, in->rotation, in->scale_y}) {
        lua_pushnumber(L, v);
    }
    return 5;
}

/// An object's space, or without one the space that is open: "Model" or the layout's name.
int host_space(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    std::uint8_t space = s.active_space();
    if (!lua_isnoneornil(L, 2)) {
        const core::EntityHandle h = mc_handle_of(argument<mc_entity>(L, 2));
        const core::EntityProps* p = s.is_valid(h) ? s.props(h) : nullptr;
        if (p == nullptr) {
            return luaL_error(L, "there is no such object");
        }
        space = p->space();
    }
    const core::Layout* layout = space != 0 ? s.layout_by_id(space) : nullptr;
    lua_pushstring(L, layout != nullptr ? layout->name.c_str() : "Model");
    return 1;
}

/// An attribute with what the C API's function has no place for: hidden, and how it is aligned.
int host_add_attribute(lua_State* L) {
    static const char* const names[] = {"left", "center", "right", "middle", nullptr};
    static constexpr core::text::TextJustify kinds[] = {core::text::TextJustify::Left, core::text::TextJustify::Center,
                                                        core::text::TextJustify::Right, core::text::TextJustify::MiddleCenter};
    mc_doc* d = doc_at(L, 1);
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    const double height = luaL_checknumber(L, 4);
    std::string_view tag = luaL_checkstring(L, 5);
    luaL_argcheck(L, height > 0.0 && std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(height), 4, "a place and a height are needed");
    luaL_argcheck(L, !tag.empty() && tag.find(' ') == std::string_view::npos, 5, "a tag without spaces is needed");
    const char* prompt = luaL_checkstring(L, 6);
    const char* value = luaL_checkstring(L, 7);
    const bool hidden = lua_toboolean(L, 8) != 0;
    const auto align = kinds[luaL_checkoption(L, 9, "left", names)];
    core::EntityProps props;
    props.layer = d->store.current_layer();
    {
        std::string upper(tag);
        std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        const core::EntityHandle h = d->store.add_attdef(at, height, 0.0, static_cast<std::uint8_t>(align), upper, prompt, value,
                                                         hidden ? core::kAttInvisible : std::uint8_t{0}, props, 0, d->store.current_text_style());
        d->order_known = false;
        lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    }
    return 1;
}

void set_number(lua_State* L, const char* key, double v) {
    lua_pushnumber(L, v);
    lua_setfield(L, -2, key);
}
void push_point(lua_State* L, core::Vec2 p) {
    lua_createtable(L, 0, 2);
    set_number(L, "x", p.x);
    set_number(L, "y", p.y);
}
void set_point(lua_State* L, const char* key, core::Vec2 p) {
    push_point(L, p);
    lua_setfield(L, -2, key);
}
void set_text(lua_State* L, const char* key, std::string_view s) {
    lua_pushlstring(L, s.data(), s.size());
    lua_setfield(L, -2, key);
}

/// The loops of a boundary as a table of tables of points: the outer loop first, then the islands.
void push_loops(lua_State* L, const std::vector<std::vector<core::Vec2>>& loops) {
    lua_createtable(L, static_cast<int>(loops.size()), 0);
    lua_Integer n = 0;
    for (const auto& loop : loops) {
        lua_createtable(L, static_cast<int>(loop.size()), 0);
        lua_Integer k = 0;
        for (const core::Vec2 v : loop) {
            push_point(L, v);
            lua_rawseti(L, -2, ++k);
        }
        lua_rawseti(L, -2, ++n);
    }
}

core::EntityHandle entity_at(lua_State* L, int i) {
    const core::EntityHandle h = mc_handle_of(argument<mc_entity>(L, i));
    if (h.is_null() || !doc_at(L, 1)->store.is_valid(h)) {
        luaL_error(L, "there is no such object");
    }
    return h;
}

/// The name a script has for a kind of object; "other" for what it cannot take apart.
const char* kind_name(core::EntityKind k) {
    switch (k) {
    case core::EntityKind::Point: return "point";
    case core::EntityKind::Line: return "line";
    case core::EntityKind::Circle: return "circle";
    case core::EntityKind::Arc: return "arc";
    case core::EntityKind::Ellipse: return "ellipse";
    case core::EntityKind::Polyline: return "polyline";
    case core::EntityKind::Text:
    case core::EntityKind::MText: return "text";
    case core::EntityKind::Dimension: return "dimension";
    case core::EntityKind::Insert: return "block";
    default: return "other";
    }
}

/// The name of a kind of object for scripts, a ray and a construction line apart.
const char* kind_name_of(const core::GeometryStore& s, core::EntityHandle h) {
    if (h.kind == core::EntityKind::Xline) {
        const core::XlineData* x = s.xline(h);
        return x != nullptr && x->ray ? "ray" : "xline";
    }
    if (h.kind == core::EntityKind::Hatch) {
        return s.is_wipeout(h) ? "other" : "hatch"; // a wipeout is a hatch to the program, and its own object to the user
    }
    return kind_name(h.kind);
}

/// The names of the kinds of object a script can ask for.
constexpr const char* kKindNames[] = {"point", "line", "circle", "arc", "ellipse", "polyline", "text", "dimension", "block", "xline", "ray", "hatch", "other"};

/// The names of a justification, in the order of kAlignKinds: TEXT's own, and the nine of its
/// Top, Middle and Bottom.
constexpr const char* kAligns[] = {"left", "center", "right", "middle", "tl", "tc", "tr", "ml", "mc", "mr", "bl", "bc", "br", nullptr};
constexpr core::text::TextJustify kAlignKinds[] = {
    core::text::TextJustify::Left,      core::text::TextJustify::Center,       core::text::TextJustify::Right,
    core::text::TextJustify::Middle,    core::text::TextJustify::TopLeft,      core::text::TextJustify::TopCenter,
    core::text::TextJustify::TopRight,  core::text::TextJustify::MiddleLeft,   core::text::TextJustify::MiddleCenter,
    core::text::TextJustify::MiddleRight, core::text::TextJustify::BottomLeft, core::text::TextJustify::BottomCenter,
    core::text::TextJustify::BottomRight};

/// What an object is made of, as a table; `kind` says which of the fields there are.
int host_geometry(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::EntityHandle h = entity_at(L, 2);
    lua_newtable(L);
    set_text(L, "kind", kind_name_of(s, h));
    switch (h.kind) {
    case core::EntityKind::Xline: {
        const core::XlineData& x = *s.xline(h);
        set_point(L, "base", x.base);
        set_point(L, "direction", x.dir);
        set_number(L, "angle", std::atan2(x.dir.y, x.dir.x));
        break;
    }
    case core::EntityKind::Point: set_point(L, "position", s.point(h)->p); break;
    case core::EntityKind::Line:
        set_point(L, "a", s.line(h)->a);
        set_point(L, "b", s.line(h)->b);
        break;
    case core::EntityKind::Circle:
        set_point(L, "center", s.circle(h)->center);
        set_number(L, "radius", s.circle(h)->radius);
        break;
    case core::EntityKind::Arc: {
        const core::ArcData& a = *s.arc(h);
        set_point(L, "center", a.center);
        set_number(L, "radius", a.radius);
        set_number(L, "from", a.start_angle);
        set_number(L, "to", a.end_angle);
        break;
    }
    case core::EntityKind::Ellipse: {
        const core::EllipseData& e = *s.ellipse(h);
        set_point(L, "center", e.center);
        set_point(L, "major", e.major);
        set_number(L, "ratio", e.ratio);
        set_number(L, "from", e.start);
        set_number(L, "to", e.end);
        break;
    }
    case core::EntityKind::Polyline: {
        const core::PolylineData& p = *s.polyline(h);
        lua_Integer n = 0;
        lua_newtable(L);
        for (const core::Vec2 v : s.vertices_of(p)) {
            push_point(L, v);
            lua_rawseti(L, -2, ++n);
        }
        lua_setfield(L, -2, "points");
        const auto bulges = s.bulges_of(p);
        lua_newtable(L);
        for (lua_Integer i = 0; i < n; ++i) {
            lua_pushnumber(L, static_cast<std::size_t>(i) < bulges.size() ? bulges[static_cast<std::size_t>(i)] : 0.0);
            lua_rawseti(L, -2, i + 1);
        }
        lua_setfield(L, -2, "bulges");
        lua_pushboolean(L, p.closed ? 1 : 0);
        lua_setfield(L, -2, "closed");
        break;
    }
    case core::EntityKind::Text:
    case core::EntityKind::MText: {
        if (h.kind == core::EntityKind::Text) {
            const core::TextData& t = *s.text(h);
            set_point(L, "position", t.pos);
            set_number(L, "height", t.height);
            set_number(L, "angle", t.rotation);
            const auto* named = std::find(std::begin(kAlignKinds), std::end(kAlignKinds), static_cast<core::text::TextJustify>(t.justify));
            set_text(L, "align", named != std::end(kAlignKinds) ? kAligns[named - std::begin(kAlignKinds)] : "left");
        } else {
            const core::MTextBlock& t = s.mtext(h)->text;
            set_point(L, "position", t.pos);
            set_number(L, "height", t.height);
            set_number(L, "angle", t.rotation);
        }
        break;
    }
    case core::EntityKind::Dimension: {
        static constexpr const char* kTypes[] = {"linear", "aligned", "radius", "diameter", "angular", "ordinate", "jogged", "arc"};
        const core::DimData& d = *s.dimension(h);
        const core::DimTextParts parts = s.dim_text_parts(d);
        set_text(L, "type", kTypes[static_cast<std::size_t>(d.type)]);
        set_point(L, "a", d.a);
        set_point(L, "b", d.b);
        set_point(L, "line", d.line_pt);
        set_number(L, "measurement", core::dim_measure(d));
        set_text(L, "prefix", parts.prefix);
        set_text(L, "suffix", parts.suffix);
        set_text(L, "text", parts.text_override);
        set_text(L, "tolerance", kTolerances[static_cast<std::size_t>(d.tol.mode)]);
        set_number(L, "upper", d.tol.upper);
        set_number(L, "lower", d.tol.lower);
        if (d.type == core::DimType::Radius || d.type == core::DimType::Diameter) { // a is the centre, b a point on the arc
            set_point(L, "center", d.a);
            set_number(L, "radius", core::distance(d.a, d.b));
        }
        if (d.type == core::DimType::Angular) { // a is the vertex, b is on the first ray and line on the second
            set_point(L, "vertex", d.a);
            set_number(L, "arc_radius", d.aux > 0.0 ? d.aux : 0.0);
        }
        if (d.type == core::DimType::Ordinate) { // a is the feature and b the end of the leader
            set_text(L, "axis", d.aux < 0.5 ? "x" : "y");
            set_point(L, "origin", d.origin);
        }
        break;
    }
    case core::EntityKind::Insert: set_point(L, "position", s.insert(h)->pos); break;
    case core::EntityKind::Hatch: { // the loops are what a module can use of a hatch
        const core::HatchData& hd = *s.hatch(h);
        set_text(L, "pattern", s.string_of(hd));
        set_number(L, "scale", hd.pattern_scale);
        set_number(L, "angle", hd.pattern_angle);
        push_loops(L, s.hatch_loops(hd));
        lua_setfield(L, -2, "loops");
        break;
    }
    default: break;
    }
    return 1;
}

/// The most objects `contents` gives for one block reference.
constexpr lua_Integer kLargestContents = 20000;

/// How a block member shows: its properties as resolved, and the layer it is on.
struct Inherited {
    core::ResolvedProps props;
    std::uint16_t layer = 0;
};

/// What a block reference holds, transformed by it: a table of objects, each with its layer, colour,
/// linetype and lineweight as the reference shows them and its `geometry` in the coordinates of the drawing.
class Contents {
public:
    Contents(lua_State* L, const core::GeometryStore& s) : L_(L), s_(s) {}

    /// The objects of block `def` placed by `xform`; nested references are resolved.
    void walk(const core::BlockDef& def, const core::Mat3& xform, const std::vector<std::string>* values, const Inherited& from, int depth) {
        const core::BlockContent& bc = def.content;
        for (const core::LineData& l : bc.lines) {
            begin(member(l.props, from), def);
            set_point(L_, "a", xform.transform_point(l.a));
            set_point(L_, "b", xform.transform_point(l.b));
            end("line");
        }
        for (const core::CircleData& c : bc.circles) {
            curve(c.props, from, def, xform, c.center, c.radius, 0.0, core::kTwoPi, true);
        }
        for (const core::ArcData& a : bc.arcs) {
            double sweep = a.end_angle - a.start_angle;
            while (sweep < 0.0) {
                sweep += core::kTwoPi;
            }
            curve(a.props, from, def, xform, a.center, a.radius, a.start_angle, sweep > 0.0 ? sweep : core::kTwoPi, false);
        }
        for (const core::BlockPolyline& pl : bc.polylines) {
            polyline(pl, from, def, xform);
        }
        for (const core::BlockText& t : bc.texts) {
            text(member(t.props, from), def, xform, t.pos, t.height, t.rotation, t.content, {}, align_name(t.justify), false);
        }
        for (const core::BlockMText& m : bc.mtexts) {
            text(member(m.props, from), def, xform, m.block.pos, m.block.height, m.block.rotation, m.content, {}, "left", false);
        }
        for (std::size_t i = 0; i < bc.attdefs.size(); ++i) {
            const core::BlockAttDef& a = bc.attdefs[i];
            const std::string& value = values != nullptr && i < values->size() ? (*values)[i] : a.def;
            text(member(a.text.props, from), def, xform, a.text.pos, a.text.height, a.text.rotation, value, a.tag, align_name(a.text.justify),
                 (a.flags & core::kAttInvisible) != 0);
        }
        for (const core::BlockHatch& h : bc.hatches) {
            begin(member(h.props, from), def);
            std::vector<std::vector<core::Vec2>> loops = h.loops;
            for (auto& loop : loops) {
                for (core::Vec2& v : loop) {
                    v = xform.transform_point(v);
                }
            }
            push_loops(L_, loops);
            lua_setfield(L_, -2, "loops");
            set_text(L_, "pattern", h.pattern_name);
            set_number(L_, "scale", h.pattern_scale * core::length(xform.transform_vector({1.0, 0.0})));
            const core::Vec2 turned = xform.transform_vector({std::cos(h.pattern_angle), std::sin(h.pattern_angle)});
            set_number(L_, "angle", std::atan2(turned.y, turned.x));
            end("hatch");
        }
        if (depth + 1 >= core::kMaxBlockDepth) {
            return;
        }
        for (const core::BlockInsert& nested : bc.inserts) {
            const core::BlockDef* inner = s_.block(nested.block);
            if (inner == nullptr) {
                continue;
            }
            walk(*inner, xform * core::clip::placement(nested.pos, nested.scale_x, nested.scale_y, nested.rotation, inner->base), &nested.attribs,
                 member(nested.props, from), depth + 1);
        }
    }

private:
    /// As a block member shows: ByBlock, and layer 0, take the reference's.
    Inherited member(const core::EntityProps& mp, const Inherited& from) const {
        const core::Layer* layer = s_.layer(mp.layer);
        Inherited out{core::resolve(mp, layer != nullptr ? *layer : core::Layer{}), mp.layer};
        const bool zero = mp.layer == 0;
        if (zero) {
            out.layer = from.layer;
        }
        if (mp.color_by_block() || (zero && mp.color_by_layer())) {
            out.props.color = from.props.color;
        }
        if (mp.lineweight_by_block() || (zero && mp.lineweight_by_layer())) {
            out.props.lineweight = from.props.lineweight;
        }
        if (mp.linetype_by_block() || (zero && mp.linetype_by_layer())) {
            out.props.linetype = from.props.linetype;
        }
        return out;
    }
    static const char* align_name(std::uint8_t justify) {
        const auto* named = std::find(std::begin(kAlignKinds), std::end(kAlignKinds), static_cast<core::text::TextJustify>(justify));
        return named != std::end(kAlignKinds) ? kAligns[named - std::begin(kAlignKinds)] : "left";
    }
    /// Starts an object: its table and its geometry table are on the stack, the geometry on top.
    void begin(const Inherited& me, const core::BlockDef& def) {
        if (++n_ > kLargestContents) {
            luaL_error(L_, "the block holds more than %d objects", static_cast<int>(kLargestContents));
        }
        lua_createtable(L_, 0, 6);
        const core::Layer* layer = s_.layer(me.layer);
        set_text(L_, "layer", layer != nullptr ? layer->name : "0");
        set_number(L_, "color", (static_cast<double>(me.props.color.r) * 256.0 + me.props.color.g) * 256.0 + me.props.color.b);
        set_text(L_, "linetype", s_.linetype_name(me.props.linetype));
        set_number(L_, "lineweight", me.props.lineweight / 100.0);
        set_text(L_, "block", def.name);
        lua_newtable(L_);
    }
    /// Ends it: the geometry gets its kind and goes into the object, which goes into the list.
    void end(const char* kind) {
        set_text(L_, "kind", kind);
        lua_setfield(L_, -2, "geometry");
        lua_rawseti(L_, -2, n_);
    }
    /// A circle or an arc, or the polyline it becomes under a scale that is not the same both ways.
    void curve(const core::EntityProps& props, const Inherited& from, const core::BlockDef& def, const core::Mat3& xform, core::Vec2 center,
               double radius, double start, double sweep, bool whole) {
        const Inherited me = member(props, from);
        const core::Vec2 ex = xform.transform_vector({1.0, 0.0});
        const core::Vec2 ey = xform.transform_vector({0.0, 1.0});
        const double sx = core::length(ex);
        begin(me, def);
        if (!even(ex, ey)) { // an ellipse: it is given as a polyline through its points
            const int steps = std::clamp(static_cast<int>(std::ceil(sweep / 0.1)), 8, 720);
            std::vector<core::Vec2> points;
            for (int i = 0; i <= steps; ++i) {
                const double a = start + sweep * i / steps;
                points.push_back(xform.transform_point({center.x + radius * std::cos(a), center.y + radius * std::sin(a)}));
            }
            push_points(points, {}, whole);
            end("polyline");
            return;
        }
        const core::Vec2 c = xform.transform_point(center);
        set_point(L_, "center", c);
        set_number(L_, "radius", radius * sx);
        if (!whole) {
            core::Vec2 from_pt = xform.transform_point({center.x + radius * std::cos(start), center.y + radius * std::sin(start)}) - c;
            core::Vec2 to_pt = xform.transform_point({center.x + radius * std::cos(start + sweep), center.y + radius * std::sin(start + sweep)}) - c;
            if (ex.x * ey.y - ex.y * ey.x < 0.0) { // a mirror turns the arc round: it still runs counter-clockwise
                std::swap(from_pt, to_pt);
            }
            set_number(L_, "from", std::atan2(from_pt.y, from_pt.x));
            set_number(L_, "to", std::atan2(to_pt.y, to_pt.x));
        }
        end(whole ? "circle" : "arc");
    }
    /// The same size in both directions, and square: a circle stays one.
    static bool even(core::Vec2 ex, core::Vec2 ey) {
        const double sx = core::length(ex);
        const double sy = core::length(ey);
        return std::abs(sx - sy) <= 1e-9 * std::max(sx, sy) && std::abs(core::dot(ex, ey)) <= 1e-9 * sx * sy;
    }
    void push_points(const std::vector<core::Vec2>& points, const std::vector<double>& bulges, bool closed) {
        lua_createtable(L_, static_cast<int>(points.size()), 0);
        for (std::size_t i = 0; i < points.size(); ++i) {
            push_point(L_, points[i]);
            lua_rawseti(L_, -2, static_cast<lua_Integer>(i + 1));
        }
        lua_setfield(L_, -2, "points");
        lua_createtable(L_, static_cast<int>(points.size()), 0);
        for (std::size_t i = 0; i < points.size(); ++i) {
            lua_pushnumber(L_, i < bulges.size() ? bulges[i] : 0.0);
            lua_rawseti(L_, -2, static_cast<lua_Integer>(i + 1));
        }
        lua_setfield(L_, -2, "bulges");
        lua_pushboolean(L_, closed ? 1 : 0);
        lua_setfield(L_, -2, "closed");
    }
    void polyline(const core::BlockPolyline& pl, const Inherited& from, const core::BlockDef& def, const core::Mat3& xform) {
        const Inherited me = member(pl.props, from);
        const core::Vec2 ex = xform.transform_vector({1.0, 0.0});
        const core::Vec2 ey = xform.transform_vector({0.0, 1.0});
        const bool same = even(ex, ey);
        const bool mirrored = ex.x * ey.y - ex.y * ey.x < 0.0;
        std::vector<core::Vec2> points;
        std::vector<double> bulges;
        const std::size_t count = pl.verts.size();
        for (std::size_t i = 0; i < count; ++i) {
            const double bulge = i < pl.bulges.size() ? pl.bulges[i] : 0.0;
            const bool last = i + 1 == count;
            points.push_back(xform.transform_point(pl.verts[i]));
            if (same || bulge == 0.0 || (last && !pl.closed)) {
                bulges.push_back(mirrored && bulge != 0.0 ? -bulge : bulge);
                continue;
            }
            // Under a scale that is not the same both ways an arc is not an arc: its points go in instead.
            bulges.push_back(0.0);
            const core::BulgeArc arc = core::arc_from_bulge(pl.verts[i], pl.verts[last ? 0 : i + 1], bulge);
            const int steps = std::clamp(static_cast<int>(std::ceil(std::abs(arc.sweep) / 0.1)), 2, 360);
            for (int k = 1; k < steps; ++k) {
                const double a = arc.a0 + arc.sweep * k / steps;
                points.push_back(xform.transform_point({arc.center.x + arc.radius * std::cos(a), arc.center.y + arc.radius * std::sin(a)}));
                bulges.push_back(0.0);
            }
        }
        begin(me, def);
        push_points(points, bulges, pl.closed);
        end("polyline");
    }
    void text(const Inherited& me, const core::BlockDef& def, const core::Mat3& xform, core::Vec2 at, double height, double rotation,
              const std::string& content, const std::string& tag, const char* align, bool hidden) {
        begin(me, def);
        set_point(L_, "position", xform.transform_point(at));
        set_number(L_, "height", height * core::length(xform.transform_vector({0.0, 1.0})));
        const core::Vec2 along = xform.transform_vector({std::cos(rotation), std::sin(rotation)});
        set_number(L_, "angle", std::atan2(along.y, along.x));
        set_text(L_, "align", align);
        set_text(L_, "text", content);
        if (!tag.empty()) {
            set_text(L_, "tag", tag);
            lua_pushboolean(L_, hidden ? 1 : 0);
            lua_setfield(L_, -2, "hidden");
        }
        end("text");
    }

    lua_State* L_;
    const core::GeometryStore& s_;
    lua_Integer n_ = 0;
};

/// What a block reference holds, with its own place, size, angle and mirror applied.
int host_contents(lua_State* L) {
    const core::InsertData* in = reference_at(L);
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::BlockDef* def = s.block(in->block);
    if (def == nullptr) {
        return luaL_error(L, "the block of the reference is not there");
    }
    const core::Layer* layer = s.layer(in->props.layer);
    const Inherited top{core::resolve(in->props, layer != nullptr ? *layer : core::Layer{}), in->props.layer};
    const std::vector<std::string> values = s.insert_attribs(*in);
    lua_newtable(L);
    Contents(L, s).walk(*def, core::clip::placement(in->pos, in->scale_x, in->scale_y, in->rotation, def->base), &values, top, 0);
    return 1;
}

/// The names of kinds at `i`, checked; none for nothing given.
std::vector<std::string> kinds_at(lua_State* L, int i) {
    std::vector<std::string> wanted;
    if (lua_isnoneornil(L, i)) {
        return wanted;
    }
    luaL_checktype(L, i, LUA_TTABLE);
    const lua_Unsigned n = lua_rawlen(L, i);
    for (lua_Unsigned k = 1; k <= n; ++k) {
        lua_rawgeti(L, i, static_cast<lua_Integer>(k));
        std::string name = luaL_checkstring(L, -1);
        if (name == "insert") {
            name = "block"; // as the program calls it
        }
        luaL_argcheck(L, std::find(std::begin(kKindNames), std::end(kKindNames), name) != std::end(kKindNames), i,
                      "there is no such kind of object");
        wanted.push_back(std::move(name));
        lua_pop(L, 1);
    }
    return wanted;
}

/// The object nearest to `at` in the open space, of the `wanted` kinds when there are any, and how
/// far it is. With a `reach` it is the pick box's: only an object within it, on a layer that is
/// not locked, and a wide polyline picked by its band, as a click in the drawing picks.
std::optional<std::pair<core::EntityHandle, double>> nearest_to(const core::GeometryStore& s, core::Vec2 at,
                                                                const std::vector<std::string>& wanted,
                                                                std::optional<double> reach) {
    const core::NativeKernel2D kernel;
    core::EntityHandle best = core::EntityHandle::null();
    double nearest = 0.0;
    for (const core::EntityHandle h : core::GeometryEngine::live_objects(s)) {
        if (!wanted.empty() && std::find(wanted.begin(), wanted.end(), kind_name_of(s, h)) == wanted.end()) {
            continue;
        }
        const core::EntityProps* p = s.props(h);
        const core::Layer* layer = p != nullptr ? s.layer(p->layer) : nullptr;
        core::Vec2 on;
        if (layer == nullptr || !layer->on || layer->frozen || p->hidden() || p->space() != s.active_space() ||
            (reach && layer->locked) || !kernel.closest_point(s, h, at, on)) {
            continue;
        }
        double d = core::length(on - at);
        if (reach && h.kind == core::EntityKind::Polyline) {
            const core::PolylineData* line = s.polyline(h);
            d = std::max(0.0, d - core::pline::max_width(s.widths_of(*line)) * 0.5);
        }
        if (reach && d > *reach) {
            continue;
        }
        if (best.is_null() || d < nearest) {
            best = h;
            nearest = d;
        }
    }
    if (best.is_null()) {
        return std::nullopt;
    }
    return std::pair{best, nearest};
}

/// The object nearest to a point in the open space, of the kinds in the table at 4 when there is
/// one, and how far it is; with a reach at 5, only one within it, as the pick box has it. Nothing
/// when there is none.
int host_nearest(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    const std::vector<std::string> wanted = kinds_at(L, 4);
    std::optional<double> reach;
    if (!lua_isnoneornil(L, 5)) {
        reach = luaL_checknumber(L, 5);
    }
    const auto found = nearest_to(s, at, wanted, reach);
    if (!found) {
        return 0;
    }
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(found->first)));
    lua_pushnumber(L, found->second);
    return 2;
}

/// A hatch inside closed objects: polylines, circles and full ellipses.
int host_add_hatch(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const std::vector<mc_entity> outline = entities_at(L, 2);
    std::string pattern = luaL_checkstring(L, 3);
    std::transform(pattern.begin(), pattern.end(), pattern.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const double scale = luaL_checknumber(L, 4);
    const double angle = luaL_checknumber(L, 5);
    const auto& known = core::hatch::builtin_pattern_names();
    luaL_argcheck(L, pattern == "SOLID" || std::find(known.begin(), known.end(), pattern) != known.end(), 3, "there is no such pattern");
    luaL_argcheck(L, scale > 0.0 && std::isfinite(scale) && std::isfinite(angle), 4, "the scale must be more than 0");
    luaL_argcheck(L, !outline.empty(), 2, "a hatch needs an outline");
    const core::NativeKernel2D kernel;
    std::vector<std::vector<core::Vec2>> loops;
    for (const mc_entity e : outline) {
        const core::EntityHandle h = mc_handle_of(e);
        std::vector<core::Vec2> loop;
        if (mc_is_closed(d, e) == 1) {
            kernel.tessellate(d->store, h, core::kDefaultTessTolerance, loop);
        }
        if (loop.size() > 1 && core::length(loop.front() - loop.back()) < 1e-9) {
            loop.pop_back();
        }
        if (loop.size() < 3) {
            return luaL_error(L, "a hatch needs closed outlines");
        }
        loops.push_back(std::move(loop));
    }
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_hatch(loops, pattern, scale, angle, {}, props);
    (void)d->store.set_hatch_iso(h, true); // patterns in millimetres
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// The tolerance at `i`: its kind, the upper and the lower deviation.
core::DimTolerance tolerance_at(lua_State* L, int i) {
    core::DimTolerance t;
    t.mode = static_cast<core::TolMode>(luaL_checkoption(L, i, nullptr, kTolerances));
    t.upper = luaL_optnumber(L, i + 1, 0.0);
    t.lower = luaL_optnumber(L, i + 2, 0.0);
    luaL_argcheck(L, std::isfinite(t.upper) && std::isfinite(t.lower), i + 1, "a deviation must be a number");
    return t;
}

int host_add_dimension(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    static const char* const kinds[] = {"linear", "aligned", "radius", "diameter", nullptr};
    const int kind = luaL_checkoption(L, 2, nullptr, kinds);
    const bool linear = kind == 0;
    double n[6];
    for (int i = 0; i < 6; ++i) {
        n[i] = luaL_checknumber(L, 3 + i);
        luaL_argcheck(L, std::isfinite(n[i]), 3 + i, "a point is needed");
    }
    const core::Vec2 a{n[0], n[1]};
    const core::Vec2 b{n[2], n[3]};
    const core::Vec2 line{n[4], n[5]};
    luaL_argcheck(L, core::length(b - a) > 0.0, 5, kind >= 2 ? "the point on the arc is the centre" : "a dimension needs two points");
    const char* text = luaL_checkstring(L, 9);
    const core::DimTolerance tolerance = tolerance_at(L, 10);
    core::EntityProps props;
    props.layer = d->store.current_layer();
    static constexpr core::DimType types[] = {core::DimType::Linear, core::DimType::Aligned, core::DimType::Radius, core::DimType::Diameter};
    const core::EntityHandle h = d->store.add_dimension(types[kind], a, b, line,
                                                        d->store.current_dimstyle(), props, {}, {}, {}, tolerance, text);
    if (linear) {
        (void)d->store.set_dim_aux(h, core::linear_dim_aux(core::linear_dim_auto_angle(a, b, line)));
    }
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// An angular dimension: the angle at a vertex between the rays through two points, the one the arc point
/// is in. Its arc passes through the arc point. From 3: vertex, first point, second point, arc point (x, y
/// each), the text and the tolerance.
int host_add_angular(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    double n[8];
    for (int i = 0; i < 8; ++i) {
        n[i] = luaL_checknumber(L, 2 + i);
        luaL_argcheck(L, std::isfinite(n[i]), 2 + i, "a point is needed");
    }
    const core::Vec2 vertex{n[0], n[1]};
    core::Vec2 first{n[2], n[3]};
    core::Vec2 second{n[4], n[5]};
    const core::Vec2 arc{n[6], n[7]};
    luaL_argcheck(L, core::length(first - vertex) > 0.0 && core::length(second - vertex) > 0.0, 3, "the rays need a point away from the vertex");
    const double radius = core::length(arc - vertex);
    luaL_argcheck(L, radius > 0.0, 8, "the arc needs to pass away from the vertex");
    // The dimension is counter-clockwise from ray 1 to ray 2, so the rays go in the order that has the arc between them.
    const double across = core::ccw_sweep(first - vertex, second - vertex);
    luaL_argcheck(L, across > 1e-9 && across < core::kTwoPi - 1e-9, 4, "the two rays are on one line");
    if (core::ccw_sweep(first - vertex, arc - vertex) > across) {
        std::swap(first, second);
    }
    const char* text = luaL_checkstring(L, 10);
    const core::DimTolerance tolerance = tolerance_at(L, 11);
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_dimension(core::DimType::Angular, vertex, first, second, d->store.current_dimstyle(), props, {}, {}, {},
                                                        tolerance, text);
    (void)d->store.set_dim_aux(h, radius); // the arc where it was placed
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// A dimension of the open drawing gets another text or tolerance when the run has ended.
int host_set_dimension(lua_State* L) {
    must_declare(L, Module::of(L).info().can.draw, "draw");
    must_declare(L, Module::of(L).info().can.erase, "erase"); // it takes the place of what was there
    const core::EntityHandle h = entity_at(L, 2);
    if (h.kind != core::EntityKind::Dimension) {
        return luaL_error(L, "the object is not a dimension");
    }
    if (std::find(doc_at(L, 1)->placed.begin(), doc_at(L, 1)->placed.end(), h) != doc_at(L, 1)->placed.end()) {
        return luaL_error(L, "the object was placed by this command: it is not in the drawing yet");
    }
    core::ModuleEditCommand::Dimension change;
    change.handle = h;
    if (!lua_isnoneornil(L, 3)) {
        change.text = luaL_checkstring(L, 3);
    }
    if (!lua_isnoneornil(L, 4)) {
        change.tolerance = tolerance_at(L, 4);
    }
    run_of(L).edit.dimensions.push_back(std::move(change));
    return 0;
}

/// An object's own lineweight in millimetres, or "ByLayer".
int host_lineweight(lua_State* L) {
    const core::EntityProps& p = *doc_at(L, 1)->store.props(entity_at(L, 2));
    if (p.lineweight_by_layer()) {
        lua_pushliteral(L, "ByLayer");
    } else {
        lua_pushnumber(L, p.lineweight / 100.0);
    }
    return 1;
}

/// An object's own lineweight in millimetres.
int host_set_lineweight(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const core::EntityHandle h = entity_at(L, 2);
    const double mm = luaL_checknumber(L, 3);
    luaL_argcheck(L, mm >= 0.0 && mm <= 2.11, 3, "a lineweight is 0 to 2.11 mm");
    core::EntityProps p = *d->store.props(h);
    p.set_lineweight_by_layer(false);
    p.lineweight = static_cast<std::uint8_t>(std::lround(mm * 100.0));
    d->store.set_props(h, p);
    return 0;
}

/// A text, with how it is justified: TEXT's own left, center, right and middle, and its nine of top,
/// middle and bottom (tl, tc, tr, ml, mc, mr, bl, bc, br).
int host_add_text(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    const double height = luaL_checknumber(L, 4);
    const double angle = luaL_checknumber(L, 5);
    const char* text = luaL_checkstring(L, 6);
    const auto align = kAlignKinds[luaL_checkoption(L, 7, "left", kAligns)];
    luaL_argcheck(L, std::isfinite(at.x) && std::isfinite(at.y) && std::isfinite(angle), 2, "a point is needed");
    luaL_argcheck(L, height > 0.0 && std::isfinite(height), 4, "a text needs a height");
    luaL_argcheck(L, *text != '\0', 6, "a text needs characters");
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_text(at, height, angle, static_cast<std::uint8_t>(align), text, props, 0, d->store.current_text_style());
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// A construction line (both ways) or a ray (one way), from a point along a direction.
int host_add_xline(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    const bool ray = lua_toboolean(L, 2) != 0;
    const core::Vec2 base{luaL_checknumber(L, 3), luaL_checknumber(L, 4)};
    core::Vec2 dir{luaL_checknumber(L, 5), luaL_checknumber(L, 6)};
    const double n = core::length(dir);
    luaL_argcheck(L, std::isfinite(base.x) && std::isfinite(base.y) && std::isfinite(n), 3, "a point is needed");
    luaL_argcheck(L, n > 0.0, 5, "the second point is the first again: there is no direction");
    dir = dir * (1.0 / n);
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_xline(base, dir, ray, props);
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// An ordinate dimension: the feature's x or y from an origin, on a leader to a point.
int host_add_ordinate(lua_State* L) {
    mc_doc* d = doc_at(L, 1);
    double n[6];
    for (int i = 0; i < 6; ++i) {
        n[i] = luaL_checknumber(L, 2 + i); // feature, end of the leader, origin
        luaL_argcheck(L, std::isfinite(n[i]), 2 + i, "a point is needed");
    }
    static const char* const axes[] = {"x", "y", "auto", nullptr};
    const int axis = luaL_checkoption(L, 8, "auto", axes);
    const char* text = luaL_checkstring(L, 9);
    const core::DimTolerance tolerance = tolerance_at(L, 10);
    const core::Vec2 feature{n[0], n[1]};
    const core::Vec2 end{n[2], n[3]};
    luaL_argcheck(L, core::length(end - feature) > 0.0, 4, "the leader needs to end away from the feature");
    // As DIMORDINATE chooses: a leader that goes more up than across measures x.
    const double datum = axis == 2 ? (std::abs(end.y - feature.y) >= std::abs(end.x - feature.x) ? 0.0 : 1.0) : static_cast<double>(axis);
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_dimension(core::DimType::Ordinate, feature, end, end, d->store.current_dimstyle(), props, {}, {}, {}, tolerance, text);
    (void)d->store.set_dim_aux(h, datum);
    (void)d->store.set_dim_origin(h, {n[4], n[5]});
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// The index of the layer of that name, any case.
std::optional<std::uint16_t> layer_index(const core::GeometryStore& s, std::string_view name) {
    for (std::size_t i = 0; i < s.layers().size(); ++i) {
        if (core::same_table_name(s.layers()[i].name, name)) {
            return static_cast<std::uint16_t>(i);
        }
    }
    return std::nullopt;
}

/// A layer of the module's own drawing gets its linetype, lineweight (mm), plot flag and description,
/// those that are given. From 3: name, linetype, lineweight, plot, description (nil for what stays).
int host_set_layer(lua_State* L) {
    core::GeometryStore& s = doc_at(L, 1)->store;
    const char* name = luaL_checkstring(L, 2);
    const auto at = layer_index(s, name);
    if (!at) {
        return luaL_error(L, "there is no layer \"%s\"", name);
    }
    core::Layer layer = *s.layer(*at);
    if (!lua_isnoneornil(L, 3)) {
        const char* linetype = luaL_checkstring(L, 3);
        const auto lt = s.linetype_by_name(linetype);
        if (!lt) {
            return luaL_error(L, "the drawing has no linetype \"%s\"", linetype);
        }
        layer.linetype = *lt;
    }
    if (!lua_isnoneornil(L, 4)) {
        const double mm = luaL_checknumber(L, 4);
        luaL_argcheck(L, mm >= 0.0 && mm <= 2.11, 4, "a lineweight is 0 to 2.11 mm");
        layer.lineweight = static_cast<std::uint8_t>(std::lround(mm * 100.0));
    }
    if (!lua_isnoneornil(L, 5)) {
        luaL_checktype(L, 5, LUA_TBOOLEAN);
        layer.plot = lua_toboolean(L, 5) != 0;
    }
    if (!lua_isnoneornil(L, 6)) {
        layer.description = luaL_checkstring(L, 6);
    }
    s.set_layer(*at, layer);
    return 0;
}

/// The layers of the drawing, in the order of its list: name, color (0xRRGGBB), linetype, lineweight (mm),
/// on, frozen, locked, plot, description, and which one is current.
int host_layers(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    lua_createtable(L, static_cast<int>(s.layers().size()), 0);
    lua_Integer n = 0;
    for (std::size_t i = 0; i < s.layers().size(); ++i) {
        const core::Layer& l = s.layers()[i];
        lua_createtable(L, 0, 10);
        set_text(L, "name", l.name);
        set_number(L, "color", (static_cast<double>(l.color.r) * 256.0 + l.color.g) * 256.0 + l.color.b);
        set_text(L, "linetype", s.linetype_name(l.linetype));
        set_number(L, "lineweight", l.lineweight / 100.0);
        for (const auto& [key, value] : {std::pair{"on", l.on}, {"frozen", l.frozen}, {"locked", l.locked}, {"plot", l.plot},
                                         {"current", i == s.current_layer()}}) {
            lua_pushboolean(L, value ? 1 : 0);
            lua_setfield(L, -2, key);
        }
        set_text(L, "description", l.description);
        lua_rawseti(L, -2, ++n);
    }
    return 1;
}

/// A copy of the open drawing as it is now, or an error in the script.
std::shared_ptr<const core::GeometryStore> open_copy(lua_State* L, Run& run) {
    std::uint64_t document = 0;
    std::shared_ptr<const core::GeometryStore> copy = run.ctx->view() != nullptr ? run.ctx->view()->drawing_copy(document) : nullptr;
    if (copy == nullptr) {
        luaL_error(L, "the drawing could not be read");
    }
    run.edit.document = document;
    Module::of(L).start_clock(L); // the wait was not the script's
    return copy;
}

/// A hatch of the area round a point, found as HATCH's pick point finds it in the open drawing.
/// Nothing when no closed area is round the point.
int host_add_hatch_at(lua_State* L) {
    must_declare(L, Module::of(L).info().can.read, "read"); // it looks at the open drawing
    mc_doc* d = doc_at(L, 1);
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    std::string pattern = luaL_checkstring(L, 4);
    std::transform(pattern.begin(), pattern.end(), pattern.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    const double scale = luaL_checknumber(L, 5);
    const double angle = luaL_checknumber(L, 6);
    const double gap = luaL_checknumber(L, 7);
    const auto& known = core::hatch::builtin_pattern_names();
    luaL_argcheck(L, std::isfinite(at.x) && std::isfinite(at.y), 2, "a point is needed");
    luaL_argcheck(L, pattern == "SOLID" || std::find(known.begin(), known.end(), pattern) != known.end(), 4, "there is no such pattern");
    luaL_argcheck(L, scale > 0.0 && std::isfinite(scale) && std::isfinite(angle), 5, "the scale must be more than 0");
    luaL_argcheck(L, gap >= 0.0 && std::isfinite(gap), 7, "the gap cannot be less than 0");
    const std::shared_ptr<const core::GeometryStore> copy = open_copy(L, run_of(L));
    const auto loops = core::GeometryEngine::hatch_boundary(*copy, at, gap);
    if (!loops) {
        return 0;
    }
    core::EntityProps props;
    props.layer = d->store.current_layer();
    const core::EntityHandle h = d->store.add_hatch(*loops, pattern, scale, angle, {}, props);
    (void)d->store.set_hatch_iso(h, true); // patterns in millimetres
    d->order_known = false;
    lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
    return 1;
}

/// The area of a loop (not signed) and its length.
double loop_area(const std::vector<core::Vec2>& loop) {
    double twice = 0.0;
    for (std::size_t i = 0; i < loop.size(); ++i) {
        const core::Vec2 a = loop[i] - loop[0]; // from the first vertex: far from 0, 0 the sums stay exact
        const core::Vec2 b = loop[(i + 1) % loop.size()] - loop[0];
        twice += a.x * b.y - a.y * b.x;
    }
    return std::abs(twice) / 2.0;
}
double loop_length(const std::vector<core::Vec2>& loop) {
    double sum = 0.0;
    for (std::size_t i = 0; i < loop.size(); ++i) {
        sum += core::length(loop[(i + 1) % loop.size()] - loop[i]);
    }
    return sum;
}

/// The area HATCH would find round a point in this drawing: `area` (the outer loop less the islands),
/// `perimeter` (all the loops) and `loops`. Nothing when no closed area is round the point.
int host_area_at(lua_State* L) {
    must_declare(L, Module::of(L).info().can.read, "read");
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::Vec2 at{luaL_checknumber(L, 2), luaL_checknumber(L, 3)};
    const double gap = luaL_checknumber(L, 4);
    luaL_argcheck(L, std::isfinite(at.x) && std::isfinite(at.y), 2, "a point is needed");
    luaL_argcheck(L, gap >= 0.0 && std::isfinite(gap), 4, "the gap cannot be less than 0");
    const auto loops = core::GeometryEngine::hatch_boundary(s, at, gap, 1e-5); // fine: an area should be right to 6 places
    if (!loops) {
        return 0;
    }
    double area = 0.0;
    double perimeter = 0.0;
    for (std::size_t i = 0; i < loops->size(); ++i) {
        area += i == 0 ? loop_area((*loops)[i]) : -loop_area((*loops)[i]);
        perimeter += loop_length((*loops)[i]);
    }
    lua_newtable(L);
    set_number(L, "area", area);
    set_number(L, "perimeter", perimeter);
    push_loops(L, *loops);
    lua_setfield(L, -2, "loops");
    return 1;
}

/// Whether every character of a text has a glyph in the font of the current text style of the open drawing.
int host_can_draw(lua_State* L) {
    must_declare(L, Module::of(L).info().can.read, "read"); // it looks at the open drawing's text style
    const std::string_view text = luaL_checkstring(L, 1);
    const std::shared_ptr<const core::GeometryStore> copy = open_copy(L, run_of(L));
    const core::GeometryStore& s = *copy;
    const std::uint16_t style = s.current_text_style();
    const std::string font = style < s.text_styles().size() ? s.text_styles()[style].font : std::string();
    const core::IFontEngine* engine = s.font_engine();
    std::string upper = font;
    std::transform(upper.begin(), upper.end(), upper.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
    // The stroke font draws a style with no font, Standard and the shape files; with a font engine it draws what is no outline font.
    const bool stroke = engine != nullptr ? !engine->is_outline_font(font)
                                          : (upper.empty() || upper == "STANDARD" || (upper.size() > 4 && upper.ends_with(".SHX")));
    for (std::size_t i = 0; i < text.size();) { // UTF-8
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t len = lead < 0x80 ? 1 : lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
        char32_t cp = len == 1 ? lead : static_cast<char32_t>(lead & (0xFFu >> (len + 1)));
        for (std::size_t k = 1; k < len && i + k < text.size(); ++k) {
            cp = (cp << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3Fu);
        }
        std::string one(text.substr(i, len));
        i += len;
        if (cp == U' ' || cp == U'\t') {
            continue;
        }
        if (stroke) {
            if (!core::text::has_glyph(cp)) {
                lua_pushboolean(L, 0);
                return 1;
            }
        } else if (engine != nullptr) { // an outline font that draws nothing for it does not have it
            std::vector<core::Vec2> drawn;
            engine->glyph_fills(font, one, {0.0, 0.0}, 1.0, 0.0, drawn);
            if (drawn.empty()) {
                lua_pushboolean(L, 0);
                return 1;
            }
        }
    }
    lua_pushboolean(L, 1);
    return 1;
}

/// How the drawing measures: its units.
int host_units(lua_State* L) {
    const core::DrawingUnits& u = doc_at(L, 1)->store.units();
    lua_newtable(L);
    set_number(L, "insunits", u.insunits);
    set_text(L, "unit", core::units::insunits_name(u.insunits));
    set_number(L, "lunits", static_cast<double>(u.linear));
    set_number(L, "luprec", u.linear_precision);
    set_number(L, "aunits", static_cast<double>(u.angular));
    set_number(L, "auprec", u.angular_precision);
    lua_pushboolean(L, u.measurement == 1 ? 1 : 0);
    lua_setfield(L, -2, "metric");
    return 1;
}

/// Where the drawing is drawn, for sizing annotation: Model, a layout's paper, or Model through a viewport.
/// `factor` is the drawing units for one millimetre on the sheet.
int host_annotation(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::ViewportData* through = s.viewport(s.mspace_viewport());
    const core::Layout* layout = s.layout_by_id(through != nullptr ? s.mspace_layout() : s.active_space());
    lua_newtable(L);
    if (through != nullptr && through->scale > 0.0) {
        set_text(L, "mode", "viewport");
        set_number(L, "viewport_scale", through->scale);
        set_number(L, "factor", 1.0 / through->scale);
    } else if (layout != nullptr) {
        set_text(L, "mode", "paper");
        set_number(L, "factor", 1.0);
    } else {
        set_text(L, "mode", "model");
        set_number(L, "factor", s.annotation_factor());
    }
    if (layout != nullptr) {
        set_text(L, "layout", layout->name);
    }
    return 1;
}

/// What the current dimension style gives a dimension, and the annotation scale.
int host_dimension_style(lua_State* L) {
    const core::GeometryStore& s = doc_at(L, 1)->store;
    const core::DimStyle* style = s.dimstyle(s.current_dimstyle());
    if (style == nullptr) {
        return luaL_error(L, "the drawing has no dimension style");
    }
    lua_newtable(L);
    set_text(L, "name", style->name);
    set_number(L, "text_height", style->text_height);
    set_number(L, "arrow_size", style->arrow_size);
    set_number(L, "precision", style->precision);
    set_number(L, "scale", 1.0); // the sizes are in drawing units already: there is no DIMSCALE on top of them
    set_text(L, "annotation_scale", s.annotation_scale());
    set_number(L, "annotation_factor", s.annotation_factor());
    return 1;
}

/// A block reference of the open drawing gets another place, size, block or attribute values
/// when the run has ended. From 3: x, y, angle, scale x, scale y, block, attribute values.
int host_set_reference(lua_State* L) {
    must_declare(L, Module::of(L).info().can.draw, "draw");
    must_declare(L, Module::of(L).info().can.erase, "erase"); // it takes the place of what was there
    const core::EntityHandle h = entity_at(L, 2);
    if (h.kind != core::EntityKind::Insert) {
        return luaL_error(L, "the object is not a block reference");
    }
    if (std::find(doc_at(L, 1)->placed.begin(), doc_at(L, 1)->placed.end(), h) != doc_at(L, 1)->placed.end()) {
        return luaL_error(L, "the object was placed by this command: it is not in the drawing yet");
    }
    core::ModuleEditCommand::Reference r;
    r.handle = h;
    const auto number = [&](int i, const char* what) -> std::optional<double> {
        if (lua_isnoneornil(L, i)) {
            return std::nullopt;
        }
        const double v = luaL_checknumber(L, i);
        luaL_argcheck(L, std::isfinite(v), i, what);
        return v;
    };
    const std::optional<double> x = number(3, "a point is needed");
    const std::optional<double> y = number(4, "a point is needed");
    if (x && y) {
        r.position = core::Vec2{*x, *y};
    }
    r.rotation = number(5, "an angle is needed");
    r.scale_x = number(6, "a scale is needed");
    r.scale_y = number(7, "a scale is needed");
    luaL_argcheck(L, (!r.scale_x || *r.scale_x != 0.0) && (!r.scale_y || *r.scale_y != 0.0), 6, "a scale cannot be 0");
    if (!lua_isnoneornil(L, 8)) {
        r.block = luaL_checkstring(L, 8);
    }
    if (!lua_isnoneornil(L, 9)) {
        luaL_checktype(L, 9, LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L, 9) != 0) {
            if (lua_type(L, -2) != LUA_TSTRING) {
                return luaL_error(L, "the attributes are given by their tags, as {TAG = \"value\"}");
            }
            r.attributes.emplace_back(luaL_checkstring(L, -2), luaL_checkstring(L, -1));
            lua_pop(L, 1);
        }
    }
    run_of(L).edit.references.push_back(std::move(r));
    return 0;
}

std::string number_text(double v) { return core::format_double_g(v, 15); }

/// What a drawing shows.
command::FormPicture picture_of(const mc_doc& d) {
    core::RenderSnapshot snap;
    core::build_render_snapshot(d.store, core::NativeKernel2D{}, snap, core::kDefaultTessTolerance, d.store.ltscale());
    command::FormPicture out;
    out.weights.assign(snap.line_vertices.size() / 2, 0);
    for (const core::ColorBatch& b : snap.line_batches) {
        for (std::size_t s = b.first; s < std::size_t{b.first} + b.count && s < out.weights.size(); ++s) {
            out.weights[s] = b.lineweight;
        }
    }
    out.lines = std::move(snap.line_vertices);
    out.fills = std::move(snap.fill_vertices);
    out.lines.resize(std::min(out.lines.size(), kLargestPreview));
    out.weights.resize(out.lines.size() / 2);
    out.fills.resize(std::min(out.fills.size(), kLargestPreview - kLargestPreview % 3));
    return out;
}

/// The lines a drawing shows, as pairs of points.
std::vector<core::Vec2> outline_of(const mc_doc& d) { return picture_of(d).lines; }

/// A form's values, by their keys.
void push_values(lua_State* L, const std::vector<command::FormField>& fields) {
    using Kind = command::FormField::Kind;
    lua_createtable(L, 0, static_cast<int>(fields.size()));
    for (const command::FormField& f : fields) {
        switch (f.kind) {
        case Kind::Text:
        case Kind::Combo:
        case Kind::Choice: lua_pushlstring(L, f.text.data(), f.text.size()); break;
        case Kind::Number: lua_pushnumber(L, f.number); break;
        case Kind::Check: lua_pushboolean(L, f.checked ? 1 : 0); break;
        }
        lua_setfield(L, -2, f.key.c_str());
    }
}

/// The text of the field `key` of the table on top; `other` when there is none.
std::string text_field(lua_State* L, const char* key, const char* other) {
    lua_getfield(L, -1, key);
    std::string s = luaL_optstring(L, -1, other);
    lua_pop(L, 1);
    return s;
}

std::vector<command::FormField> fields_at(lua_State* L, int i) {
    static const char* const kinds[] = {"text", "number", "choice", "check", "combo"};
    std::vector<command::FormField> out;
    luaL_checktype(L, i, LUA_TTABLE);
    const lua_Unsigned n = lua_rawlen(L, i);
    luaL_argcheck(L, n > 0 && n <= 50, i, "a form has 1 to 50 fields");
    for (lua_Unsigned k = 1; k <= n; ++k) {
        lua_rawgeti(L, i, static_cast<lua_Integer>(k));
        luaL_checktype(L, -1, LUA_TTABLE);
        command::FormField f;
        f.key = text_field(L, "key", "");
        f.label = text_field(L, "label", f.key.c_str());
        const std::string type = text_field(L, "type", "text");
        const auto kind = std::find(std::begin(kinds), std::end(kinds), type);
        if (f.key.empty() || kind == std::end(kinds)) {
            luaL_error(L, "field %d of the form needs a key, and a type: text, number, choice, check or combo", static_cast<int>(k));
        }
        f.kind = static_cast<command::FormField::Kind>(kind - std::begin(kinds));
        if (f.kind == command::FormField::Kind::Choice || f.kind == command::FormField::Kind::Combo) {
            lua_getfield(L, -1, "choices");
            if (f.kind == command::FormField::Kind::Combo && lua_isnil(L, -1)) {
                lua_pop(L, 1);
                lua_newtable(L); // a list is not needed: it is a text then
            }
            luaL_checktype(L, -1, LUA_TTABLE);
            const lua_Unsigned c = lua_rawlen(L, -1);
            for (lua_Unsigned j = 1; j <= c; ++j) {
                lua_rawgeti(L, -1, static_cast<lua_Integer>(j));
                f.choices.emplace_back(luaL_checkstring(L, -1));
                lua_pop(L, 1);
            }
            lua_pop(L, 1);
            if (f.choices.empty() && f.kind == command::FormField::Kind::Choice) {
                luaL_error(L, "field %s of the form has no choices", f.key.c_str());
            }
        }
        lua_getfield(L, -1, "default");
        if (f.kind == command::FormField::Kind::Check) {
            f.checked = lua_toboolean(L, -1) != 0;
        } else if (f.kind == command::FormField::Kind::Number) {
            f.number = luaL_optnumber(L, -1, 0.0);
        } else {
            f.text = luaL_optstring(L, -1, f.choices.empty() || f.kind == command::FormField::Kind::Combo ? "" : f.choices.front().c_str());
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "remakes");
        f.remakes = lua_toboolean(L, -1) != 0;
        lua_pop(L, 2);
        out.push_back(std::move(f));
    }
    return out;
}

/// Today's date on this computer, as 2026-12-31.
int host_today(lua_State* L) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[16] = {};
    const std::size_t n = std::strftime(text, sizeof text, "%Y-%m-%d", &local);
    lua_pushlstring(L, text, n);
    return 1;
}

int host_text_width(lua_State* L) {
    lua_pushnumber(L, core::text::text_width(luaL_checkstring(L, 1), luaL_checknumber(L, 2)));
    return 1;
}

/// Gives the script what the user answered; in the script's thread, where an error is caught.
int answered(lua_State* L, int /*status*/, lua_KContext /*context*/) {
    const Answer& a = run_of(L).answer;
    if (a.point) {
        lua_pushnumber(L, a.point->x);
        lua_pushnumber(L, a.point->y);
        lua_pushnumber(L, a.reach);
        return 3;
    }
    if (a.number) {
        lua_pushnumber(L, *a.number);
        return 1;
    }
    if (a.text) {
        lua_pushlstring(L, a.text->data(), a.text->size());
        return 1;
    }
    if (a.fields) {
        push_values(L, *a.fields);
        return 1;
    }
    if (a.objects) {
        lua_createtable(L, static_cast<int>(a.objects->size()), 0);
        lua_Integer n = 0;
        for (const core::EntityHandle h : *a.objects) {
            lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
            lua_rawseti(L, -2, ++n);
        }
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int host_ask(lua_State* L) {
    static const char* const kinds[] = {"point", "number", "text", "choice", "form", "objects", nullptr};
    const int kind = luaL_checkoption(L, 1, nullptr, kinds);
    Request r;
    r.kind = static_cast<Request::Kind>(kind + 1);
    r.prompt = luaL_checkstring(L, 2);
    std::replace_if(r.prompt.begin(), r.prompt.end(), [](unsigned char c) { return c < 0x20; }, ' ');
    while (!r.prompt.empty() && (r.prompt.back() == ' ' || r.prompt.back() == ':')) {
        r.prompt.pop_back();
    }
    switch (r.kind) {
    case Request::Kind::Point:
        if (!lua_isnoneornil(L, 3)) {
            r.from = core::Vec2{luaL_checknumber(L, 3), luaL_checknumber(L, 4)};
        }
        if (!lua_isnoneornil(L, 5)) {
            r.outline = outline_of(*doc_at(L, 5));
        }
        break;
    case Request::Kind::Number:
        if (!lua_isnoneornil(L, 3)) {
            r.default_number = luaL_checknumber(L, 3);
            r.default_text = number_text(*r.default_number);
            r.has_default = true;
        }
        break;
    case Request::Kind::Text:
        if (!lua_isnoneornil(L, 3)) {
            r.default_text = luaL_checkstring(L, 3);
            r.has_default = true;
        }
        break;
    case Request::Kind::Choice: {
        luaL_checktype(L, 3, LUA_TTABLE);
        const lua_Unsigned n = lua_rawlen(L, 3);
        for (lua_Unsigned k = 1; k <= n; ++k) {
            lua_rawgeti(L, 3, static_cast<lua_Integer>(k));
            r.choices.emplace_back(luaL_checkstring(L, -1));
            lua_pop(L, 1);
        }
        luaL_argcheck(L, !r.choices.empty(), 3, "no choices");
        if (!lua_isnoneornil(L, 4)) {
            r.default_text = luaL_checkstring(L, 4);
            r.has_default = true;
        }
        break;
    }
    case Request::Kind::Form:
        r.fields = fields_at(L, 3);
        if (!lua_isnoneornil(L, 4)) {
            luaL_checktype(L, 4, LUA_TFUNCTION);
            lua_pushvalue(L, 4);
            r.draw = luaL_ref(L, LUA_REGISTRYINDEX);
        }
        if (!lua_isnoneornil(L, 5)) {
            luaL_checktype(L, 5, LUA_TFUNCTION);
            lua_pushvalue(L, 5);
            r.remake = luaL_ref(L, LUA_REGISTRYINDEX);
        }
        break;
    case Request::Kind::Objects: {
        r.kinds = kinds_at(L, 3);
        Run& run = run_of(L);
        must_declare(L, Module::of(L).info().can.read, "read");
        // What was selected before the command is what it works on, and asks nothing, once.
        if (!run.took_selection && run.ctx->has_selection() && run.ctx->view() != nullptr) {
            run.took_selection = true;
            std::uint64_t document = 0;
            std::vector<core::EntityHandle> selected;
            const std::shared_ptr<const core::GeometryStore> copy = run.ctx->view()->drawing_copy(document, &selected);
            if (copy != nullptr) {
                std::erase_if(selected, [&](core::EntityHandle h) {
                    return !copy->is_valid(h) ||
                           (!r.kinds.empty() && std::find(r.kinds.begin(), r.kinds.end(), kind_name_of(*copy, h)) == r.kinds.end());
                });
                if (!selected.empty()) {
                    run.edit.document = document;
                    Module::of(L).start_clock(L); // the wait was not the script's
                    lua_createtable(L, static_cast<int>(selected.size()), 0);
                    lua_Integer n = 0;
                    for (const core::EntityHandle h : selected) {
                        lua_pushinteger(L, static_cast<lua_Integer>(mc_entity_of(h)));
                        lua_rawseti(L, -2, ++n);
                    }
                    return 1;
                }
            }
        }
        break;
    }
    case Request::Kind::None: break;
    }
    run_of(L).request = std::move(r);
    return lua_yieldk(L, 0, 0, answered);
}

constexpr luaL_Reg kHost[] = {
    {"echo", host_echo}, {"open", host_open}, {"place", host_place}, {"ask", host_ask}, {"text_width", host_text_width}, {"can_draw", host_can_draw}, {"today", host_today},
    {"current", host_current}, {"erase", host_erase}, {"references", host_references}, {"attributes", host_attributes},
    {"reference", host_reference}, {"block_counts", host_block_counts}, {"block_name", host_block_name}, {"space", host_space}, {"add_attribute", host_add_attribute},
    {"geometry", host_geometry}, {"contents", host_contents}, {"nearest", host_nearest}, {"add_hatch", host_add_hatch}, {"add_dimension", host_add_dimension}, {"add_angular", host_add_angular},
    {"set_dimension", host_set_dimension}, {"set_lineweight", host_set_lineweight}, {"lineweight", host_lineweight},
    {"add_text", host_add_text}, {"add_xline", host_add_xline}, {"add_ordinate", host_add_ordinate}, {"add_hatch_at", host_add_hatch_at}, {"set_layer_options", host_set_layer}, {"layers", host_layers}, {"area_at", host_area_at}, {"annotation", host_annotation},
    {"units", host_units}, {"dimension_style", host_dimension_style}, {"set_reference", host_set_reference},
    {nullptr, nullptr},
};

/// Leaves the script `path` as a function on the stack; its text only, never compiled code.
void load_script(lua_State* L, const std::string& path, const std::string& name) {
    std::string text;
    {
        std::ifstream in(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = in ? static_cast<std::streamoff>(in.tellg()) : -1;
        const bool fits = size >= 0 && static_cast<std::uint64_t>(size) <= kLargestScript;
        if (fits) {
            text.resize(static_cast<std::size_t>(size));
            in.seekg(0);
            in.read(text.data(), size);
        }
        if (!fits || !in) {
            luaL_error(L, "%s could not be read", name.c_str());
        }
    }
    if (luaL_loadbufferx(L, text.data(), text.size(), ("=" + name).c_str(), "t") != LUA_OK) {
        lua_error(L);
    }
}

/// require "parts.list": the module's own parts/list.lua, run once.
int host_require(lua_State* L) {
    std::string name = luaL_checkstring(L, 1);
    lua_settop(L, 1);
    luaL_getsubtable(L, LUA_REGISTRYINDEX, LUA_LOADED_TABLE);
    if (lua_getfield(L, 2, name.c_str()) != LUA_TNIL) {
        return 1;
    }
    lua_pop(L, 1);
    std::string file = name;
    std::replace(file.begin(), file.end(), '.', '/');
    file += ".lua";
    const std::string path = file_inside(Module::of(L).info().folder, file);
    if (path.empty()) {
        return luaL_error(L, "the module has no file \"%s\"", file.c_str());
    }
    load_script(L, path, file);
    lua_pushvalue(L, 1);
    lua_call(L, 1, 1);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, 2, name.c_str());
    return 1;
}

bool Module::guarded(const std::function<void(lua_State*)>& body, std::string& error) {
    lua_State* L = state_;
    const int top = lua_gettop(L);
    lua_pushcfunction(L, [](lua_State* s) {
        (*static_cast<const std::function<void(lua_State*)>*>(lua_touserdata(s, 1)))(s);
        return 0;
    });
    lua_pushlightuserdata(L, const_cast<void*>(static_cast<const void*>(&body)));
    const bool good = lua_pcall(L, 1, 0, 0) == LUA_OK;
    if (!good) {
        error = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "an error without a message";
    }
    lua_settop(L, top);
    return good;
}

void Module::set_up(lua_State* L) {
    luaL_checkstack(L, 20, nullptr);
    for (const luaL_Reg& lib : {luaL_Reg{LUA_GNAME, luaopen_base}, luaL_Reg{LUA_TABLIBNAME, luaopen_table},
                                luaL_Reg{LUA_STRLIBNAME, luaopen_string}, luaL_Reg{LUA_MATHLIBNAME, luaopen_math},
                                luaL_Reg{LUA_UTF8LIBNAME, luaopen_utf8}}) {
        luaL_requiref(L, lib.name, lib.func, 1);
        lua_pop(L, 1);
    }
    // Nothing that reads a file of its own choosing or runs code that was not checked.
    for (const char* name : {"dofile", "loadfile", "load"}) {
        lua_pushnil(L);
        lua_setglobal(L, name);
    }
    // A module is written for a version of the Module API, never for one of Lua.
    lua_pushnil(L);
    lua_setglobal(L, "_VERSION");
    lua_getglobal(L, LUA_STRLIBNAME);
    lua_pushnil(L);
    lua_setfield(L, -2, "dump");
    lua_pop(L, 1);
    lua_pushcfunction(L, host_require);
    lua_setglobal(L, "require");

    luaL_newmetatable(L, kDocType);
    lua_pushcfunction(L, close_doc);
    lua_setfield(L, -2, "__gc");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);

    if (luaL_loadbufferx(L, kPrelude, sizeof kPrelude - 1, "=musacad", "t") != LUA_OK) {
        lua_error(L);
    }
    luaL_newlib(L, kApi);
    luaL_newlib(L, kHost);
    lua_call(L, 2, 2);
    lua_setglobal(L, "ask");
    lua_getfield(L, -1, "echo");
    lua_setglobal(L, "print");
    lua_pushstring(L, api_version().c_str());
    lua_setfield(L, -2, "api");
    lua_setglobal(L, "cad");

    const std::string main = file_inside(info_.folder, "main.lua");
    if (main.empty()) {
        luaL_error(L, "there is no main.lua");
    }
    load_script(L, main, "main.lua");
    lua_call(L, 0, 1);
    if (!lua_istable(L, -1)) {
        luaL_error(L, "main.lua does not return its commands");
    }
    commands_ = luaL_ref(L, LUA_REGISTRYINDEX);
}

bool Module::load(std::string& error) {
    if (state_ != nullptr) {
        return true;
    }
    used_ = 0;
    state_ = lua_newstate(allocate, this);
    if (state_ == nullptr) {
        error = "not enough memory";
        return false;
    }
    *static_cast<Module**>(lua_getextraspace(state_)) = this;
    start_clock(state_);
    if (!guarded([this](lua_State* L) { set_up(L); }, error)) {
        lua_close(state_); // the next start reads the scripts again, mended perhaps
        state_ = nullptr;
        return false;
    }
    return true;
}

bool Module::begin(const std::string& command, Run& run, std::string& error) {
    if (!load(error)) {
        return false;
    }
    start_clock(state_);
    return guarded(
        [&](lua_State* L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, commands_);
            if (lua_getfield(L, -1, command.c_str()) != LUA_TFUNCTION) {
                luaL_error(L, "main.lua has no function %s", command.c_str());
            }
            run.thread = lua_newthread(L);
            run.ref = luaL_ref(L, LUA_REGISTRYINDEX);
            lua_xmove(L, run.thread, 1);
        },
        error);
}

Module::Step Module::step(Run& run, std::string& error) {
    Run* const before = std::exchange(active_, &run);
    forget(run.request.draw);
    forget(run.request.remake);
    run.request = Request{};
    start_clock(run.thread);
    int results = 0;
    const int status = lua_resume(run.thread, state_, 0, &results);
    active_ = before;
    if (status == LUA_YIELD) {
        return Step::Asks;
    }
    if (status == LUA_OK) {
        return Step::Ended;
    }
    error = lua_type(run.thread, -1) == LUA_TSTRING ? lua_tostring(run.thread, -1) : "an error without a message";
    return Step::Failed;
}

void Module::forget(int& function) {
    if (state_ != nullptr && function != LUA_NOREF) {
        luaL_unref(state_, LUA_REGISTRYINDEX, function);
    }
    function = LUA_NOREF;
}

command::FormPicture Module::draw(int function, const std::vector<command::FormField>& values) {
    command::FormPicture out;
    std::string error; // a value half typed can be one the script cannot draw
    start_clock(state_);
    const bool good = guarded(
        [&](lua_State* L) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, function);
            push_values(L, values);
            lua_call(L, 1, 2);
            if (!lua_isnoneornil(L, -2)) {
                out = picture_of(*doc_at(L, -2));
            }
            if (lua_type(L, -1) == LUA_TSTRING) {
                out.text = lua_tostring(L, -1);
            }
        },
        error);
    if (!good) {
        out = {};
        out.text = std::move(error);
        out.wrong = true;
    }
    return out;
}

std::vector<command::FormField> Module::remake(int function, const std::vector<command::FormField>& values, const std::string& key) {
    std::vector<command::FormField> out;
    std::string ignored; // the fields stay, and the picture says what is wrong
    start_clock(state_);
    if (!guarded(
            [&](lua_State* L) {
                lua_rawgeti(L, LUA_REGISTRYINDEX, function);
                push_values(L, values);
                lua_pushlstring(L, key.data(), key.size());
                lua_call(L, 2, 1);
                out = fields_at(L, lua_gettop(L));
            },
            ignored)) {
        out.clear();
    }
    return out;
}

void Module::end(Run& run) {
    forget(run.request.draw);
    forget(run.request.remake);
    if (run.thread == nullptr) {
        return;
    }
    start_clock(run.thread);
    lua_closethread(run.thread, state_);
    luaL_unref(state_, LUA_REGISTRYINDEX, run.ref);
    run.thread = nullptr;
}

// ---- The command ----------------------------------------------------------------------------

std::string trim(const std::string& s) {
    const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    const auto a = std::find_if_not(s.begin(), s.end(), space);
    const auto b = std::find_if_not(s.rbegin(), std::make_reverse_iterator(a), space).base();
    return {a, b};
}

bool starts_with_no_case(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && std::equal(prefix.begin(), prefix.end(), s.begin(), [](unsigned char a, unsigned char b) {
               return std::tolower(a) == std::tolower(b);
           });
}

class ModuleCommand final : public command::ICommand {
public:
    ModuleCommand(std::shared_ptr<Module> module, std::string name) : module_(std::move(module)), name_(std::move(name)) {}
    ~ModuleCommand() override { module_->end(run_); }
    ModuleCommand(const ModuleCommand&) = delete;
    ModuleCommand& operator=(const ModuleCommand&) = delete;

    [[nodiscard]] std::string name() const override { return name_; }
    [[nodiscard]] bool done() const override { return done_; }
    [[nodiscard]] bool free_text() const override {
        const Request& r = run_.request;
        return !done_ && (r.kind == Request::Kind::Text ||
                          (r.kind == Request::Kind::Form && (r.fields[field_].kind == command::FormField::Kind::Text ||
                                                              r.fields[field_].kind == command::FormField::Kind::Combo)));
    }

    void start(command::CommandContext& ctx) override {
        ctx.clear_last_point();
        std::string error;
        if (!module_->begin(name_, run_, error)) {
            fail(ctx, error);
            return;
        }
        go_on(ctx, {});
    }
    void cancel(command::CommandContext& ctx) override {
        ctx.clear_preview();
        module_->end(run_);
        done_ = true;
    }
    void input(command::CommandContext& ctx, const std::string& text) override;

private:
    void fail(command::CommandContext& ctx, const std::string& error) {
        ctx.echo(module_->info().name + ": " + error);
        ctx.clear_preview();
        done_ = true;
    }
    /// The form in its window, or its first field at the command line.
    void ask_form(command::CommandContext& ctx) {
        const Request& r = run_.request;
        field_ = 0;
        // What a ribbon button gave with the command is in the form when it opens.
        while (field_ < r.fields.size()) {
            const std::optional<std::string> given = ctx.next_answer();
            if (!given || !take_field(ctx, *given)) {
                break;
            }
            next_field();
        }
        if (field_ == r.fields.size()) {
            Answer a;
            a.fields = r.fields;
            go_on(ctx, std::move(a));
            return;
        }
        ctx.set_prompt(r.prompt + ": "); // the prompt of the step before is over
        command::Form form{r.prompt, r.fields, {}, {}};
        if (r.draw != LUA_NOREF) {
            form.preview = [this](const std::vector<command::FormField>& v) { return module_->draw(run_.request.draw, v); };
        }
        if (r.remake != LUA_NOREF) {
            form.remake = [this](const std::vector<command::FormField>& v, const std::string& key) {
                return module_->remake(run_.request.remake, v, key);
            };
        }
        const int answer = ctx.view() != nullptr ? ctx.view()->form_dialog(form) : -1;
        if (answer < 0) {
            ask_field(ctx);
            return;
        }
        Answer a;
        if (answer == 1) {
            a.fields = std::move(form.fields);
        }
        go_on(ctx, std::move(a));
    }
    /// Goes to the field after this one, in the fields that belong to its value.
    void next_field() {
        Request& r = run_.request;
        const std::string key = r.fields[field_].key;
        if (r.fields[field_].remakes && r.remake != LUA_NOREF) {
            std::vector<command::FormField> now = module_->remake(r.remake, r.fields, key);
            const auto same = std::find_if(now.begin(), now.end(), [&](const command::FormField& f) { return f.key == key; });
            if (same != now.end()) {
                field_ = static_cast<std::size_t>(same - now.begin());
                r.fields = std::move(now);
            }
        }
        ++field_;
    }
    void ask_field(command::CommandContext& ctx) {
        const command::FormField& f = run_.request.fields[field_];
        std::string line = f.label;
        std::string now = f.text;
        if (f.kind == command::FormField::Kind::Number) {
            now = number_text(f.number);
        } else if (f.kind == command::FormField::Kind::Check) {
            line += " [Yes/No]";
            now = f.checked ? "Yes" : "No";
        }
        for (std::size_t i = 0; i < f.choices.size(); ++i) {
            line += (i == 0 ? " [" : "/") + f.choices[i];
        }
        ctx.set_prompt(line + (f.choices.empty() ? "" : "]") + " <" + now + ">: ");
    }
    /// One field typed; false when it is asked again.
    bool take_field(command::CommandContext& ctx, const std::string& text);

    void go_on(command::CommandContext& ctx, Answer answer) {
        run_.ctx = &ctx;
        run_.answer = std::move(answer);
        ctx.clear_preview();
        std::string error;
        const Module::Step step = module_->step(run_, error);
        run_.ctx = nullptr;
        if (step == Module::Step::Failed) {
            fail(ctx, error);
        } else if (step == Module::Step::Ended) {
            done_ = true;
            if (!run_.edit.place.empty() || !run_.edit.erase.empty() || !run_.edit.dimensions.empty() || !run_.edit.references.empty()) {
                run_.edit.group = ctx.group_id();
                ctx.submit(std::move(run_.edit));
            }
        } else {
            prompt(ctx);
        }
    }
    /// Selecting objects: a click on one takes it, and two corners take what a window (to the right)
    /// or a crossing (to the left) catches. W and C choose; Enter ends.
    void ask_objects(command::CommandContext& ctx) {
        const char* what = selecting_ == Selecting::Corner ? (crossing_ ? " crossing: specify first corner" : " window: specify first corner")
                           : selecting_ == Selecting::Opposite ? ": specify opposite corner"
                                                               : " [Window/Crossing]";
        ctx.set_prompt(run_.request.prompt + what + ": ");
        if (selecting_ == Selecting::Opposite) {
            ctx.set_preview({command::PreviewKind::Rectangle, {corner_}});
        } else {
            ctx.clear_preview();
        }
    }
    /// A copy of the open drawing, or none with why said.
    std::shared_ptr<const core::GeometryStore> open_copy(command::CommandContext& ctx) {
        std::uint64_t document = 0;
        std::shared_ptr<const core::GeometryStore> copy = ctx.view() != nullptr ? ctx.view()->drawing_copy(document) : nullptr;
        if (copy == nullptr) {
            ctx.echo("The drawing could not be read.");
        } else {
            run_.edit.document = document;
        }
        return copy;
    }
    void take(command::CommandContext& ctx, const core::GeometryStore& drawing, const std::vector<core::EntityHandle>& found) {
        const std::vector<std::string>& kinds = run_.request.kinds;
        std::size_t added = 0;
        for (const core::EntityHandle h : found) {
            if ((!kinds.empty() && std::find(kinds.begin(), kinds.end(), kind_name_of(drawing, h)) == kinds.end()) ||
                std::find(picked_.begin(), picked_.end(), h) != picked_.end()) {
                continue;
            }
            picked_.push_back(h);
            ++added;
        }
        ctx.echo(std::to_string(added) + " found, " + std::to_string(picked_.size()) + " total.");
    }
    void prompt(command::CommandContext& ctx) {
        const Request& r = run_.request;
        if (r.kind == Request::Kind::Form) {
            ask_form(ctx);
            return;
        }
        if (r.kind == Request::Kind::Objects) {
            selecting_ = Selecting::Objects;
            picked_.clear();
            ask_objects(ctx);
            return;
        }
        std::string line = r.prompt;
        for (std::size_t i = 0; i < r.choices.size(); ++i) {
            line += (i == 0 ? " [" : "/") + r.choices[i];
        }
        if (!r.choices.empty()) {
            line += "]";
        }
        if (r.has_default) {
            line += " <" + r.default_text + ">";
        }
        if (r.from) {
            ctx.set_last_point(*r.from);
        }
        command::PreviewSpec preview;
        if (!r.outline.empty()) {
            preview.kind = command::PreviewKind::Outline;
            preview.points = r.outline;
        } else if (r.from) {
            preview.kind = command::PreviewKind::Segment;
            preview.points = {*r.from};
        }
        if (preview.kind != command::PreviewKind::None) {
            ctx.set_preview(std::move(preview));
        }
        ctx.set_prompt(line + ": ");
    }

    std::shared_ptr<Module> module_;
    std::string name_;
    Run run_;
    std::size_t field_ = 0; ///< of a form asked at the command line
    enum class Selecting : std::uint8_t { Objects, Corner, Opposite };
    Selecting selecting_ = Selecting::Objects;
    bool crossing_ = false;  ///< the box is a crossing one: by W or C, or by going to the left
    bool automatic_ = false; ///< ... and which it is depends on the way the second corner lies
    core::Vec2 corner_{};
    std::vector<core::EntityHandle> picked_;
    bool done_ = false;
};

/// The whole word, or a beginning only one of them has; empty, with why said, when neither.
std::string choice_of(command::CommandContext& ctx, const std::vector<std::string>& choices, const std::string& typed) {
    std::vector<std::string> found;
    for (const std::string& c : choices) {
        if (starts_with_no_case(c, typed)) {
            if (c.size() == typed.size()) {
                return c;
            }
            found.push_back(c);
        }
    }
    if (found.size() != 1) {
        ctx.echo(found.empty() ? "Invalid option keyword." : "Ambiguous response, please clarify...");
        return {};
    }
    return found.front();
}

bool ModuleCommand::take_field(command::CommandContext& ctx, const std::string& text) {
    using Kind = command::FormField::Kind;
    command::FormField& f = run_.request.fields[field_];
    const std::string typed = trim(text);
    if (typed.empty()) {
        return true; // as it is
    }
    switch (f.kind) {
    case Kind::Text: f.text = typed == "." ? std::string() : text; return true; // "." for none
    case Kind::Combo: { // a choice by its name, in any case; anything else as typed
        const auto same = std::find_if(f.choices.begin(), f.choices.end(), [&](const std::string& c) { return core::same_table_name(c, typed); });
        f.text = typed == "." ? std::string() : same != f.choices.end() ? *same : text;
        return true;
    }
    case Kind::Number:
        if (!command::parse_number(typed, f.number)) {
            ctx.echo("Requires a number.");
            return false;
        }
        return true;
    case Kind::Choice:
    case Kind::Check: {
        const std::string c = choice_of(ctx, f.kind == Kind::Check ? std::vector<std::string>{"Yes", "No"} : f.choices, typed);
        if (c.empty()) {
            return false;
        }
        (f.kind == Kind::Check ? void(f.checked = c == "Yes") : void(f.text = c));
        return true;
    }
    }
    return true;
}

void ModuleCommand::input(command::CommandContext& ctx, const std::string& text) {
    const Request& r = run_.request;
    const std::string typed = trim(text);
    Answer answer;
    switch (r.kind) {
    case Request::Kind::Point:
        if (!typed.empty()) {
            answer.point = command::read_point_input(ctx, text);
            if (!answer.point) {
                return; // asked again
            }
            ctx.set_last_point(*answer.point);
            answer.reach = ctx.pick_radius();
        }
        break;
    case Request::Kind::Number: {
        double value = 0.0;
        if (typed.empty()) {
            answer.number = r.default_number;
        } else if (command::parse_number(typed, value)) {
            answer.number = value;
        } else {
            ctx.echo("Requires a number.");
            return;
        }
        break;
    }
    case Request::Kind::Text:
        if (!typed.empty()) {
            answer.text = text;
        } else if (r.has_default) {
            answer.text = r.default_text;
        }
        break;
    case Request::Kind::Choice: {
        if (typed.empty()) {
            if (r.has_default) {
                answer.text = r.default_text;
            }
            break;
        }
        const std::string c = choice_of(ctx, r.choices, typed);
        if (c.empty()) {
            return;
        }
        answer.text = c;
        break;
    }
    case Request::Kind::Form:
        if (take_field(ctx, text)) {
            next_field();
            if (field_ == r.fields.size()) {
                answer.fields = r.fields;
                break;
            }
        }
        ask_field(ctx);
        return;
    case Request::Kind::Objects: {
        if (typed.empty()) { // Enter ends: what was taken, or nothing
            ctx.clear_preview();
            if (!picked_.empty()) {
                answer.objects = picked_;
            }
            break;
        }
        const std::string word = [&] {
            std::string u = typed;
            std::transform(u.begin(), u.end(), u.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
            return u;
        }();
        if (selecting_ == Selecting::Objects && (word == "W" || word == "WINDOW" || word == "C" || word == "CROSSING")) {
            selecting_ = Selecting::Corner;
            crossing_ = word[0] == 'C';
            automatic_ = false;
            ask_objects(ctx);
            return;
        }
        const std::optional<core::Vec2> p = command::read_point_input(ctx, text);
        if (!p) {
            return; // asked again
        }
        ctx.set_last_point(*p);
        const std::shared_ptr<const core::GeometryStore> copy = open_copy(ctx);
        if (copy == nullptr) {
            return;
        }
        if (selecting_ == Selecting::Objects) {
            const double reach = ctx.pick_radius();
            if (reach > 0.0) {
                if (const auto hit = nearest_to(*copy, *p, run_.request.kinds, reach)) {
                    take(ctx, *copy, {hit->first});
                    ask_objects(ctx);
                    return;
                }
            }
            selecting_ = Selecting::Opposite; // nothing there: a box begins
            automatic_ = true;
            corner_ = *p;
        } else if (selecting_ == Selecting::Corner) {
            selecting_ = Selecting::Opposite;
            corner_ = *p;
        } else {
            take(ctx, *copy, core::GeometryEngine::select_in_box(*copy, corner_, *p, automatic_ ? p->x < corner_.x : crossing_));
            selecting_ = Selecting::Objects;
        }
        ask_objects(ctx);
        return;
    }
    case Request::Kind::None: return;
    }
    go_on(ctx, std::move(answer));
}

} // namespace

std::string add_module(command::CommandRegistry& registry, const ModuleInfo& info) {
    for (const ModuleCommandInfo& c : info.commands) {
        for (const std::string& key : {c.name, c.alias}) {
            if (!key.empty() && registry.contains(key)) {
                return info.name + ": there is a command " + key + " already";
            }
        }
    }
    const auto module = std::make_shared<Module>(info);
    for (const ModuleCommandInfo& c : info.commands) {
        const std::string name = c.name;
        (void)registry.register_external_command(
            command::CommandInfo{name, c.alias.empty() ? name : c.alias, c.icon, c.description},
            [module, name] { return std::make_unique<ModuleCommand>(module, name); });
    }
    return {};
}

} // namespace musacad::modules
