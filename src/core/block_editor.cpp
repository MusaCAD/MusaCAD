// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Dynamic blocks in the engine: the Block Editor's parameters, actions and visibility states,
// and the values a reference has of them.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <functional>
#include <unordered_map>
#include <unordered_set>

#include "musacad/core/dynamic_block.hpp"
#include "musacad/core/entity_bounds.hpp"
#include "musacad/core/geometry_engine.hpp"
#include "musacad/core/grips.hpp"
#include "musacad/core/object_fields.hpp"

namespace musacad::core {

namespace {

/// The name of the block a set of values makes: the same block and values, the same name, so
/// drawings that are put together share it.
std::string anonymous_name(const std::string& source, const ParameterValues& values) {
    std::uint32_t hash = 2166136261u;
    const auto add = [&](std::string_view bytes) {
        for (const char ch : bytes) {
            hash = (hash ^ static_cast<unsigned char>(ch)) * 16777619u;
        }
    };
    std::string low = source;
    for (char& ch : low) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    add(low);
    for (const Vec2& v : values) {
        add("|" + std::to_string(v.x) + "," + std::to_string(v.y));
    }
    return "*U" + std::to_string(hash);
}

bool close(const ParameterValues& a, const ParameterValues& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const double room = 1e-9 * (1.0 + std::abs(a[i].x) + std::abs(a[i].y));
        if (std::abs(a[i].x - b[i].x) > room || std::abs(a[i].y - b[i].y) > room) {
            return false;
        }
    }
    return true;
}

/// The number of `made`, the object as it is now, in what was recorded of it. An object drawn
/// with the current properties has none recorded, so it takes the object's.
template <class Command>
void set_id(Command& c, const EntityProps& made) {
    const auto set = [&](std::optional<EntityProps>& p) {
        if (p) {
            p->field_id = made.field_id;
        } else {
            p = made;
        }
    };
    std::visit(
        [&](auto& x) {
            if constexpr (requires { x.props->field_id; }) {
                set(x.props);
            } else if constexpr (requires { x.text.props->field_id; }) {
                set(x.text.props);
            }
        },
        c);
}

} // namespace

std::uint32_t GeometryEngine::object_id(EntityHandle h) {
    const EntityProps* p = store_.props(h);
    if (p == nullptr) {
        return 0;
    }
    if (p->field_id != 0) {
        return p->field_id;
    }
    const std::uint16_t id = text::free_object_number(store_, all_live(), given_numbers_);
    if (id != 0) {
        give_object_id(h, id);
    }
    return id;
}

void GeometryEngine::give_object_id(EntityHandle h, std::uint16_t id) {
    const EntityProps* p = store_.props(h);
    if (p == nullptr) {
        return;
    }
    EntityProps changed = *p;
    changed.field_id = id;
    store_.set_props(h, changed);
    // Undo and redo make the object again from what was recorded of it.
    for (std::vector<Group>* groups : {&undo_, &redo_}) {
        for (Group& g : *groups) {
            for (Item& it : g.items) {
                if (it.handle == h) {
                    set_id(it.data, changed);
                }
            }
        }
    }
    geom_dirty_ = true;
}

std::vector<EntityHandle> GeometryEngine::edited_objects() const {
    std::vector<EntityHandle> out;
    for (const EntityHandle h : all_live()) {
        const EntityProps* p = store_.props(h);
        if (p == nullptr || p->space() != store_.active_space()) {
            continue;
        }
        if (!p->hidden() || std::find(refedit_.state_hidden.begin(), refedit_.state_hidden.end(), h) !=
                                refedit_.state_hidden.end()) {
            out.push_back(h);
        }
    }
    return out;
}

void GeometryEngine::show_block_state(bool everything) {
    const auto set_hidden = [&](EntityHandle h, bool on) {
        if (const EntityProps* p = store_.props(h); p != nullptr && p->hidden() != on) {
            EntityProps np = *p;
            np.set_hidden(on);
            store_.set_props(h, np);
        }
    };
    for (const EntityHandle h : refedit_.state_hidden) {
        set_hidden(h, false);
    }
    refedit_.state_hidden.clear();
    geom_dirty_ = true;
    if (everything) {
        return;
    }
    for (const BlockParameter& p : refedit_.dynamic.parameters) {
        if (p.kind != BlockParameter::Kind::Visibility || refedit_.state >= p.states.size()) {
            continue;
        }
        const std::vector<std::uint32_t>& hidden = p.states[refedit_.state].hidden;
        for (const EntityHandle h : edited_objects()) {
            const std::uint32_t id = store_.props(h)->field_id;
            if (id != 0 && std::find(hidden.begin(), hidden.end(), id) != hidden.end()) {
                set_hidden(h, true);
                refedit_.state_hidden.push_back(h);
            }
        }
    }
}

DynamicBlock GeometryEngine::edited_dynamic() const {
    std::unordered_set<std::uint32_t> live;
    for (const EntityHandle h : edited_objects()) {
        live.insert(store_.props(h)->field_id);
    }
    DynamicBlock d = refedit_.dynamic;
    const auto keep_live = [&](std::vector<std::uint32_t>& ids) {
        std::erase_if(ids, [&](std::uint32_t id) { return !live.contains(id); });
    };
    for (BlockAction& a : d.actions) {
        keep_live(a.members);
    }
    for (BlockParameter& p : d.parameters) {
        for (BlockVisibilityState& s : p.states) {
            keep_live(s.hidden);
        }
    }
    return d;
}

void GeometryEngine::apply_block_parameter(const BlockParameterCommand& c) {
    using Op = BlockParameterCommand::Op;
    if (!refedit_.active || !refedit_.bedit || block_test_editor_) {
        report("The Block Editor is not open (BEDIT first).");
        return;
    }
    DynamicBlock& dyn = refedit_.dynamic;
    if (dyn.array.kind != BlockArray::Kind::None) {
        report("This is the source of an array: ARRAYEDIT changes its numbers, and it takes no parameters of its own.");
        return;
    }
    const auto parameter = [&](const std::string& name) {
        return std::find_if(dyn.parameters.begin(), dyn.parameters.end(),
                            [&](const BlockParameter& p) { return same_table_name(p.name, name); });
    };
    const auto visibility = [&] {
        return std::find_if(dyn.parameters.begin(), dyn.parameters.end(),
                            [](const BlockParameter& p) { return p.kind == BlockParameter::Kind::Visibility; });
    };
    const auto selected_ids = [&] {
        std::vector<std::uint32_t> ids;
        const std::vector<EntityHandle> mine = edited_objects();
        for (const EntityHandle h : selection_) {
            if (std::find(mine.begin(), mine.end(), h) != mine.end()) {
                ids.push_back(object_id(h));
            }
        }
        return ids;
    };
    dirty_ = true;
    geom_dirty_ = true;
    switch (c.op) {
    case Op::AddParameter: {
        BlockParameter p = c.parameter;
        if (p.kind == BlockParameter::Kind::Visibility) {
            if (visibility() != dyn.parameters.end()) {
                report("The block already has a visibility parameter.");
                return;
            }
            if (p.states.empty()) {
                p.states.push_back({"VisibilityState0", {}});
            }
        }
        if (p.name.empty() || parameter(p.name) != dyn.parameters.end()) {
            const std::string stem = p.name.empty() ? std::string(parameter_kind_name(p.kind)) : p.name;
            for (int n = 1; p.name.empty() || parameter(p.name) != dyn.parameters.end(); ++n) {
                p.name = stem + std::to_string(n);
            }
        }
        report("Parameter " + p.name + " added." +
               (p.kind == BlockParameter::Kind::Visibility ? " BVSTATE makes its states, BVHIDE hides objects in them."
                                                           : " BACTION gives it an action."));
        dyn.parameters.push_back(std::move(p));
        return;
    }
    case Op::DeleteParameter: {
        const auto it = parameter(c.name);
        if (it == dyn.parameters.end()) {
            report("No parameter named \"" + c.name + "\".");
            return;
        }
        const auto index = static_cast<std::uint32_t>(it - dyn.parameters.begin());
        if (it->kind == BlockParameter::Kind::Visibility) {
            show_block_state(true);
        }
        dyn.parameters.erase(it);
        std::erase_if(dyn.actions, [&](const BlockAction& a) { return a.parameter == index; });
        for (BlockAction& a : dyn.actions) {
            a.parameter -= a.parameter > index ? 1 : 0;
        }
        report("Parameter " + c.name + " and its actions deleted.");
        return;
    }
    case Op::AddAction: {
        const auto it = parameter(c.name);
        if (it == dyn.parameters.end()) {
            report("No parameter named \"" + c.name + "\".");
            return;
        }
        if (!action_fits(c.action.kind, it->kind)) {
            report("That parameter does not take this action.");
            return;
        }
        BlockAction a = c.action;
        a.parameter = static_cast<std::uint32_t>(it - dyn.parameters.begin());
        a.members = selected_ids();
        if (a.members.empty()) {
            report("BACTION: nothing selected.");
            return;
        }
        std::size_t visible = 0;
        for (const EntityHandle h : edited_objects()) {
            visible += store_.props(h)->hidden() ? 0U : 1U;
        }
        a.whole = a.members.size() >= visible;
        report(std::string(action_kind_name(a.kind)) + " action added to " + it->name + " for " +
               std::to_string(a.members.size()) + (a.members.size() == 1 ? " object." : " objects."));
        dyn.actions.push_back(std::move(a));
        selection_.clear();
        return;
    }
    case Op::DeleteActions: {
        const auto it = parameter(c.name);
        if (it == dyn.parameters.end()) {
            report("No parameter named \"" + c.name + "\".");
            return;
        }
        const auto index = static_cast<std::uint32_t>(it - dyn.parameters.begin());
        const std::size_t gone =
            std::erase_if(dyn.actions, [&](const BlockAction& a) { return a.parameter == index; });
        report(std::to_string(gone) + (gone == 1 ? " action" : " actions") + " of " + it->name + " deleted.");
        return;
    }
    case Op::ShowHidden:
        show_block_state(true);
        return;
    case Op::NewState:
    case Op::SetState:
    case Op::RenameState:
    case Op::DeleteState:
    case Op::MoveState:
    case Op::Hide:
    case Op::Show:
        break;
    }
    const auto it = visibility();
    if (it == dyn.parameters.end()) {
        report("The block has no visibility parameter (BPARAMETER Visibility first).");
        return;
    }
    std::vector<BlockVisibilityState>& states = it->states;
    refedit_.state = std::min(refedit_.state, states.size() - 1);
    const auto state = [&](const std::string& name) {
        return std::find_if(states.begin(), states.end(),
                            [&](const BlockVisibilityState& s) { return same_table_name(s.name, name); });
    };
    if (c.op == Op::Hide || c.op == Op::Show) {
        const std::vector<std::uint32_t> ids = selected_ids();
        for (std::size_t i = 0; i < states.size(); ++i) {
            if (!c.all_states && i != refedit_.state) {
                continue;
            }
            std::vector<std::uint32_t>& hidden = states[i].hidden;
            std::erase_if(hidden, [&](std::uint32_t id) { return std::find(ids.begin(), ids.end(), id) != ids.end(); });
            if (c.op == Op::Hide) {
                hidden.insert(hidden.end(), ids.begin(), ids.end());
            }
        }
        selection_.clear();
        show_block_state();
        report(std::to_string(ids.size()) + (ids.size() == 1 ? " object " : " objects ") +
               (c.op == Op::Hide ? "hidden in " : "shown in ") +
               (c.all_states ? std::string("every visibility state.") : states[refedit_.state].name + "."));
        return;
    }
    if (c.op == Op::NewState) {
        if (c.name.empty() || state(c.name) != states.end()) {
            report(c.name.empty() ? "A visibility state needs a name."
                                  : "There is already a visibility state named \"" + c.name + "\".");
            return;
        }
        BlockVisibilityState s{c.name, {}};
        if (c.start == BlockParameterCommand::Start::AsCurrent) {
            s.hidden = states[refedit_.state].hidden;
        } else if (c.start == BlockParameterCommand::Start::HideAll) {
            for (const EntityHandle h : edited_objects()) {
                s.hidden.push_back(object_id(h));
            }
        }
        states.push_back(std::move(s));
        refedit_.state = states.size() - 1;
        report("Visibility state \"" + c.name + "\" is current.");
    } else {
        const auto at = state(c.name);
        if (at == states.end()) {
            report("No visibility state named \"" + c.name + "\".");
            return;
        }
        const auto index = static_cast<std::size_t>(at - states.begin());
        if (c.op == Op::SetState) {
            refedit_.state = index;
            report("Visibility state \"" + at->name + "\" is current.");
        } else if (c.op == Op::RenameState) {
            if (c.new_name.empty() || (state(c.new_name) != states.end() && state(c.new_name) != at)) {
                report("That name is not free.");
                return;
            }
            at->name = c.new_name;
            report("Visibility state renamed to \"" + c.new_name + "\".");
        } else if (c.op == Op::MoveState) {
            const std::size_t to = c.up ? (index == 0 ? 0 : index - 1) : std::min(index + 1, states.size() - 1);
            const std::string current = states[refedit_.state].name;
            std::swap(states[index], states[to]);
            refedit_.state = static_cast<std::size_t>(state(current) - states.begin());
        } else {
            if (states.size() == 1) {
                report("A visibility parameter keeps at least one state.");
                return;
            }
            states.erase(at);
            if (refedit_.state >= index && refedit_.state > 0) {
                --refedit_.state;
            }
            report("Visibility state \"" + c.name + "\" deleted.");
        }
    }
    selection_.clear();
    show_block_state();
}

GeometryStore GeometryEngine::with_parameters_drawn() const {
    // Each parameter as lines and its name, over the block being edited.
    GeometryStore drawn = store_;
    Vec2 lo{};
    Vec2 hi{};
    bool any = false;
    for (const EntityHandle h : edited_objects()) {
        Vec2 a;
        Vec2 b;
        if (entity_aabb(store_, h, a, b)) {
            lo = any ? Vec2{std::min(lo.x, a.x), std::min(lo.y, a.y)} : a;
            hi = any ? Vec2{std::max(hi.x, b.x), std::max(hi.y, b.y)} : b;
            any = true;
        }
    }
    const double size = any && distance(lo, hi) > 0.0 ? distance(lo, hi) * 0.03 : 1.0;
    EntityProps props{};
    props.set_color_by_layer(false);
    props.color = Rgb{90, 150, 230};
    props.set_linetype_by_layer(false);
    props.set_space(store_.active_space());
    const auto line = [&](Vec2 a, Vec2 b) {
        if (distance(a, b) > 1e-12) {
            drawn.add_line(a, b, props);
        }
    };
    const auto name = [&](const std::string& words, Vec2 at) {
        AddTextCommand t;
        t.pos = at;
        t.height = size;
        t.content = words;
        t.props = props;
        add_command_to_store(drawn, t, props);
    };
    const auto cross = [&](Vec2 at) {
        const double r = size * 0.5;
        line(at - Vec2{r, 0.0}, at + Vec2{r, 0.0});
        line(at - Vec2{0.0, r}, at + Vec2{0.0, r});
    };
    for (const BlockParameter& p : refedit_.dynamic.parameters) {
        const Vec2 dir = distance(p.a, p.b) > 1e-12 ? normalized(p.b - p.a) : Vec2{1.0, 0.0};
        const Vec2 side{-dir.y, dir.x};
        const Vec2 middle = (p.a + p.b) * 0.5;
        switch (p.kind) {
        case BlockParameter::Kind::Point:
            cross(p.a);
            name(p.name, p.a + Vec2{size, size});
            break;
        case BlockParameter::Kind::Visibility:
            cross(p.a);
            name(p.name + (refedit_.state < p.states.size() ? ": " + p.states[refedit_.state].name : std::string()),
                 p.a + Vec2{size, size});
            break;
        case BlockParameter::Kind::Linear: {
            line(p.a, p.b);
            for (const auto& [tip, to] : {std::pair{p.a, dir}, std::pair{p.b, dir * -1.0}}) {
                line(tip, tip + to * size + side * (size * 0.35));
                line(tip, tip + to * size - side * (size * 0.35));
            }
            name(p.name, middle + side * (size * 0.5));
            break;
        }
        case BlockParameter::Kind::Rotation: {
            const double r = distance(p.a, p.b);
            const double at = std::atan2(p.b.y - p.a.y, p.b.x - p.a.x);
            cross(p.a);
            line(p.a, p.b);
            if (r > 1e-12) {
                drawn.add_arc(p.a, r, at, at + kHalfPi, props);
            }
            name(p.name, p.b + Vec2{size * 0.5, size * 0.5});
            break;
        }
        case BlockParameter::Kind::Flip: {
            const double len = distance(p.a, p.b);
            for (double t = 0.0; t < len && size > 0.0; t += size * 1.5) { // dashed, a line of symmetry
                line(p.a + dir * t, p.a + dir * std::min(len, t + size));
            }
            line(middle, middle + side * (size * 1.5));
            line(middle, middle - side * (size * 1.5));
            name(p.name, p.b + Vec2{size * 0.5, size * 0.5});
            break;
        }
        case BlockParameter::Kind::Count: // an array's have no place in its source
        case BlockParameter::Kind::Spacing:
        case BlockParameter::Kind::Sweep:
        case BlockParameter::Kind::Switch:
            break;
        }
    }
    return drawn;
}

std::optional<GeometryEngine::DynamicReference> GeometryEngine::dynamic_reference(EntityHandle h) const {
    const InsertData* in = h.kind == EntityKind::Insert && store_.is_valid(h) ? store_.insert(h) : nullptr;
    if (in == nullptr) {
        return std::nullopt;
    }
    const std::uint16_t source = store_.dynamic_source(in->block);
    const BlockDef* def = store_.block(source);
    if (def == nullptr || def->dynamic.empty()) {
        return std::nullopt;
    }
    return DynamicReference{source, store_.dynamic_values_of(in->block)};
}

std::uint16_t GeometryEngine::dynamic_instance(std::uint16_t source, ParameterValues values) {
    const BlockDef def = *store_.block(source); // the table can move as it grows
    values.resize(def.dynamic.parameters.size());
    for (std::size_t i = 0; i < values.size(); ++i) {
        values[i] = allowed_value(def.dynamic.parameters[i], values[i]);
    }
    // The block as defined holds every object: it stands for the defaults only when no
    // visibility state hides objects and no array makes items.
    const bool shows_all =
        def.dynamic.array.kind == BlockArray::Kind::None &&
        std::none_of(def.dynamic.parameters.begin(), def.dynamic.parameters.end(),
                     [](const BlockParameter& p) { return p.kind == BlockParameter::Kind::Visibility; });
    if (shows_all && close(values, default_values(def.dynamic))) {
        return source;
    }
    const auto count = static_cast<std::uint16_t>(store_.block_count());
    for (std::uint16_t i = 0; i < count; ++i) {
        const BlockDef* b = store_.block(i);
        if (!b->dynamic_of.empty() && same_table_name(b->dynamic_of, def.name) && close(b->dynamic_values, values)) {
            return i;
        }
    }
    BlockDef made = evaluate_dynamic(def, values);
    made.name = anonymous_name(def.name, values);
    const auto taken = [&](const std::string& n) {
        for (std::uint16_t i = 0; i < count; ++i) {
            if (same_table_name(store_.block(i)->name, n)) {
                return true;
            }
        }
        return false;
    };
    while (taken(made.name)) {
        made.name += "1";
    }
    made.dynamic_of = def.name;
    made.dynamic_values = std::move(values);
    return store_.add_block(made);
}

void GeometryEngine::redraw_dynamic(std::uint16_t source, const DynamicBlock& before) {
    // The references that have values of their own follow what the block now is.
    const BlockDef def = *store_.block(source);
    for (std::uint16_t i = 0; i < static_cast<std::uint16_t>(store_.block_count()); ++i) {
        const BlockDef* b = store_.block(i);
        if (b->dynamic_of.empty() || !same_table_name(b->dynamic_of, def.name)) {
            continue;
        }
        const ParameterValues values = values_by_name(before, b->dynamic_values, def.dynamic);
        BlockDef made = evaluate_dynamic(def, values);
        made.name = b->name;
        made.dynamic_of = def.name;
        made.dynamic_values = values;
        redefine_block_by_tags(i, made);
    }
}

void GeometryEngine::apply_dynamic_value(const DynamicValueCommand& c) {
    std::vector<EntityHandle> which = c.handle.is_null() ? selection_ : std::vector<EntityHandle>{c.handle};
    int changed = 0;
    for (const EntityHandle h : which) {
        if (!store_.is_valid(h) || !selectable(h)) {
            continue;
        }
        std::optional<DynamicReference> ref = dynamic_reference(h);
        if (!ref) {
            continue;
        }
        const DynamicBlock& dyn = store_.block(ref->source)->dynamic;
        if (c.reset) {
            if (dyn.array.kind != BlockArray::Kind::None) {
                continue; // an array's own values are its count and spacing: there is no default to go back to
            }
            ref->values = default_values(dyn);
        } else if (c.parameter < dyn.parameters.size() && c.parameter < ref->values.size()) {
            const BlockParameter& p = dyn.parameters[c.parameter];
            ref->values[c.parameter] =
                c.toggle ? Vec2{ref->values[c.parameter].x != 0.0 ? 0.0 : 1.0, 0.0} : allowed_value(p, c.value);
        } else {
            continue;
        }
        if (dyn.array.kind != BlockArray::Kind::None && !array_items_fit(*store_.block(ref->source), ref->values)) {
            report("The array would have more than " + std::to_string(kArrayItemLimit) + " objects.");
            continue;
        }
        const Command original = capture_entity(h);
        AddInsertCommand edited = std::get<AddInsertCommand>(original);
        const std::uint16_t block = dynamic_instance(ref->source, ref->values);
        if (block == edited.block) {
            continue;
        }
        edited.block = block;
        remove_indexed(h);
        push_erase_item(c.group, h, original);
        const EntityHandle nh = create_indexed(edited);
        push_create_item(c.group, nh, edited);
        std::replace(selection_.begin(), selection_.end(), h, nh);
        ++changed;
    }
    if (c.reset) {
        report(changed == 0 ? std::string("No dynamic block changed from its own values was selected.")
                            : std::to_string(changed) + (changed == 1 ? " block reset." : " blocks reset."));
    }
    if (changed > 0) {
        redo_.clear();
        geom_dirty_ = true;
        dirty_ = true;
    }
}

std::optional<GeometryEngine::DynamicReference> GeometryEngine::dragged_dynamic() const {
    if (!grip_active_ || grip_handle_.kind != EntityKind::Insert || grip_index_ == 0) {
        return std::nullopt;
    }
    std::optional<DynamicReference> ref = dynamic_reference(grip_handle_);
    if (!ref) {
        return std::nullopt;
    }
    const BlockDef& def = *store_.block(ref->source);
    const std::size_t i = grip_index_ - 1;
    if (i >= def.dynamic.parameters.size()) {
        return std::nullopt;
    }
    const std::optional<Vec2> local = store_.into_block(*store_.insert(grip_handle_), grip_pos_);
    if (local) {
        ref->values[i] = value_at(def.dynamic.parameters[i], placed_parameters(def.dynamic, ref->values)[i],
                                  ref->values[i], *local);
    }
    return ref;
}

void GeometryEngine::append_dynamic_fields(SelectionSummary& summary) const {
    if (selection_.size() != 1) {
        return;
    }
    if (region_of(selection_.front())) {
        summary.type_label = object_name(selection_.front());
        return;
    }
    if (const std::optional<CenterObject> center = center_object_of(selection_.front())) {
        summary.type_label = object_name(selection_.front());
        PropertyField f;
        f.id = dynamic_property(0, 0);
        f.group = "Geometry";
        f.label = "Associative";
        f.value.text = center->follows ? "Yes" : "No";
        summary.fields.push_back(std::move(f));
        return;
    }
    const std::optional<DynamicReference> ref = dynamic_reference(selection_.front());
    if (!ref) {
        return;
    }
    const DynamicBlock& dyn = store_.block(ref->source)->dynamic;
    if (dyn.array.kind != BlockArray::Kind::None) {
        summary.type_label = object_name(selection_.front());
    }
    for (std::size_t i = 0; i < dyn.parameters.size() && i < ref->values.size(); ++i) {
        const BlockParameter& p = dyn.parameters[i];
        const auto field = [&](std::size_t part, const std::string& label) -> PropertyField& {
            PropertyField f;
            f.id = dynamic_property(i, part);
            f.group = dyn.array.kind != BlockArray::Kind::None ? "Array" : "Custom";
            f.label = label;
            f.editor = PropEditor::Number;
            summary.fields.push_back(std::move(f));
            return summary.fields.back();
        };
        switch (p.kind) {
        case BlockParameter::Kind::Point:
            field(0, p.name + " X").value.num = ref->values[i].x;
            field(1, p.name + " Y").value.num = ref->values[i].y;
            break;
        case BlockParameter::Kind::Linear:
        case BlockParameter::Kind::Count:
        case BlockParameter::Kind::Spacing:
            field(0, p.name).value.num = ref->values[i].x;
            break;
        case BlockParameter::Kind::Switch: {
            PropertyField& f = field(0, p.name);
            f.editor = PropEditor::List;
            f.choices = {"No", "Yes"};
            f.value.choice = ref->values[i].x != 0.0 ? 1 : 0;
            break;
        }
        case BlockParameter::Kind::Rotation:
        case BlockParameter::Kind::Sweep:
            field(0, p.name).value.num = ref->values[i].x * 180.0 / kPi;
            break;
        case BlockParameter::Kind::Flip: {
            PropertyField& f = field(0, p.name);
            f.editor = PropEditor::List;
            f.choices = {"Not flipped", "Flipped"};
            f.value.choice = ref->values[i].x != 0.0 ? 1 : 0;
            break;
        }
        case BlockParameter::Kind::Visibility: {
            PropertyField& f = field(0, p.name);
            f.editor = PropEditor::List;
            for (const BlockVisibilityState& s : p.states) {
                f.choices.push_back(s.name);
            }
            f.value.choice = static_cast<int>(ref->values[i].x);
            break;
        }
        }
    }
}

bool GeometryEngine::set_dynamic_property(PropertyId id, const PropertyValue& value, std::uint64_t group) {
    std::size_t parameter = 0;
    std::size_t part = 0;
    if (!dynamic_property_of(id, parameter, part)) {
        return false;
    }
    if (selection_.size() != 1) {
        return true;
    }
    const std::optional<DynamicReference> ref = dynamic_reference(selection_.front());
    if (!ref || parameter >= ref->values.size()) {
        return true;
    }
    DynamicValueCommand c;
    c.handle = selection_.front();
    c.parameter = static_cast<std::uint32_t>(parameter);
    c.group = group;
    c.value = ref->values[parameter];
    switch (store_.block(ref->source)->dynamic.parameters[parameter].kind) {
    case BlockParameter::Kind::Point:
        (part == 0 ? c.value.x : c.value.y) = value.num;
        break;
    case BlockParameter::Kind::Linear:
    case BlockParameter::Kind::Count:
    case BlockParameter::Kind::Spacing:
        c.value.x = value.num;
        break;
    case BlockParameter::Kind::Rotation:
    case BlockParameter::Kind::Sweep:
        c.value.x = value.num * kPi / 180.0;
        break;
    case BlockParameter::Kind::Flip:
    case BlockParameter::Kind::Visibility:
    case BlockParameter::Kind::Switch:
        c.value.x = value.choice;
        break;
    }
    apply_dynamic_value(c);
    return true;
}

} // namespace musacad::core
