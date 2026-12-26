// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/data_extract.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <optional>
#include <utility>

#include "musacad/core/geometry_kernel.hpp"
#include "musacad/core/geometry_store.hpp"
#include "musacad/core/io/dxf.hpp"
#include "musacad/core/object_fields.hpp"
#include "musacad/core/properties_registry.hpp"
#include "musacad/core/text/mtext.hpp"

namespace musacad::core {

namespace {

constexpr std::array<std::string_view, 17> kProperties = {
    "Layer",      "Color",      "Linetype", "Lineweight", "Length", "Area",  "Radius",  "Diameter", "Position X",
    "Position Y", "Rotation",   "Scale X",  "Scale Y",    "Text",   "Style", "Height",  "Pattern"};

// A column of one object: words, or a number that can be added to another's.
struct Value {
    std::string words;
    std::optional<text::ObjectProperty> sum; ///< a length or an area
};

const text::ObjectProperty* named(const std::vector<text::ObjectProperty>& all, std::initializer_list<std::string_view> names) {
    for (const std::string_view n : names) {
        const auto it = std::find_if(all.begin(), all.end(), [n](const text::ObjectProperty& p) { return p.name == n; });
        if (it != all.end()) {
            return &*it;
        }
    }
    return nullptr;
}

std::string color_of(const EntityProps& p) {
    if (p.color_by_block()) {
        return "ByBlock";
    }
    if (p.color_by_layer()) {
        return "ByLayer";
    }
    for (long i = 1; i <= 255; ++i) {
        if (io::dxf_aci_to_rgb(i) == p.color) {
            return std::to_string(i);
        }
    }
    return std::to_string(p.color.r) + "," + std::to_string(p.color.g) + "," + std::to_string(p.color.b);
}

Value value_of(std::string_view property, const std::vector<text::ObjectProperty>& all, const EntityProps* props,
               const DrawingUnits& units) {
    const auto shown = [&](const text::ObjectProperty* p) {
        return Value{p == nullptr ? std::string() : text::format_property(*p, "", units), std::nullopt};
    };
    const auto added = [&](const text::ObjectProperty* p) {
        Value v = shown(p);
        if (p != nullptr) {
            v.sum = *p;
        }
        return v;
    };
    if (property == "Color") {
        return {props != nullptr ? color_of(*props) : std::string(), std::nullopt};
    }
    if (property == "Length") {
        return added(named(all, {"Length", "ArcLength", "Circumference"}));
    }
    if (property == "Area") {
        return added(named(all, {"Area"}));
    }
    if (property == "Diameter") {
        return shown(named(all, {"Diameter"}));
    }
    if (property == "Position X" || property == "Position Y") {
        const text::ObjectProperty* p = named(all, {"InsertionPoint", "Center", "Coordinates", "StartPoint"});
        return {p == nullptr ? std::string() : text::format_property(*p, property.back() == 'X' ? "%pt1" : "%pt2", units), std::nullopt};
    }
    if (property == "Text") {
        const text::ObjectProperty* p = named(all, {"TextString"});
        return {p == nullptr ? std::string() : text::mtext_plain(p->text), std::nullopt};
    }
    const std::string_view key = property == "Scale X"   ? "XScaleFactor"
                                 : property == "Scale Y" ? "YScaleFactor"
                                 : property == "Style"   ? "StyleName"
                                 : property == "Pattern" ? "PatternName"
                                                         : property;
    return shown(named(all, {key}));
}

} // namespace

std::span<const std::string_view> extract_properties() {
    return kProperties;
}

std::string_view extract_property_named(std::string_view typed) {
    // "position x" and "positionx" are the same.
    const auto plain = [](std::string_view s) {
        std::string out;
        for (const char c : s) {
            if (c != ' ' && c != '\t') {
                out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            }
        }
        return out;
    };
    const auto it = std::find_if(kProperties.begin(), kProperties.end(),
                                 [&](std::string_view p) { return plain(p) == plain(typed); });
    return it == kProperties.end() ? std::string_view{} : *it;
}

std::vector<std::vector<std::string>> extract_data(const GeometryStore& store, const IGeometryKernel& kernel,
                                                   std::span<const EntityHandle> objects, const ExtractOptions& options) {
    struct Row {
        int count = 0;
        std::string name;
        std::vector<Value> values;                                ///< the properties
        std::vector<std::pair<std::string, std::string>> attribs; ///< tag and value
    };
    std::vector<std::string> tags;
    std::vector<Row> rows;
    std::map<std::pair<std::vector<std::string>, std::vector<std::pair<std::string, std::string>>>, std::size_t> index;
    const DrawingUnits units = store.units();
    for (const EntityHandle h : objects) {
        const InsertData* in = h.kind == EntityKind::Insert ? store.insert(h) : nullptr;
        if (in == nullptr && !options.all_objects) {
            continue;
        }
        Row row;
        row.count = 1;
        if (in != nullptr) {
            const BlockDef* def = store.block(in->block);
            if (def == nullptr) {
                continue;
            }
            // A reference with values of its own is still one of the dynamic block's.
            row.name = def->dynamic_of.empty() ? store.block_name(in->block) : def->dynamic_of;
            if (def->region && options.all_objects) {
                row.name = "Region";
            } else if (row.name.starts_with("*")) {
                continue;
            }
            if (options.attributes) {
                const std::vector<std::string> given = store.insert_attribs(*in);
                for (std::size_t i = 0; i < def->content.attdefs.size(); ++i) {
                    const std::string& tag = def->content.attdefs[i].tag;
                    row.attribs.emplace_back(tag, i < given.size() ? given[i] : def->content.attdefs[i].def);
                    if (std::find(tags.begin(), tags.end(), tag) == tags.end()) {
                        tags.push_back(tag);
                    }
                }
            }
        } else {
            row.name = kind_name(h.kind);
        }
        if (!options.properties.empty()) {
            const std::vector<text::ObjectProperty> all = text::object_properties(store, kernel, h);
            for (const std::string& p : options.properties) {
                row.values.push_back(value_of(p, all, store.props(h), units));
            }
        }
        if (options.combine) {
            std::vector<std::string> key{row.name};
            for (const Value& v : row.values) {
                key.push_back(v.sum ? std::string("+") : v.words); // added up, so not told apart
            }
            const auto [it, first] = index.try_emplace({std::move(key), row.attribs}, rows.size());
            if (!first) {
                Row& into = rows[it->second];
                ++into.count;
                for (std::size_t i = 0; i < row.values.size(); ++i) {
                    if (into.values[i].sum && row.values[i].sum) {
                        into.values[i].sum->number += row.values[i].sum->number;
                    }
                }
                continue;
            }
        }
        rows.push_back(std::move(row));
    }

    std::vector<std::vector<std::string>> grid;
    std::vector<std::string> head;
    if (options.combine) {
        head.emplace_back("Count");
    }
    head.emplace_back("Name");
    head.insert(head.end(), options.properties.begin(), options.properties.end());
    head.insert(head.end(), tags.begin(), tags.end());
    grid.push_back(std::move(head));
    if (options.all_objects) { // objects lie in the drawing in no order worth keeping
        std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.name < b.name; });
    }
    for (const Row& r : rows) {
        std::vector<std::string> line;
        if (options.combine) {
            line.push_back(std::to_string(r.count));
        }
        line.push_back(r.name);
        for (const Value& v : r.values) {
            line.push_back(v.sum ? text::format_property(*v.sum, "", units) : v.words);
        }
        for (const std::string& tag : tags) {
            const auto it = std::find_if(r.attribs.begin(), r.attribs.end(), [&](const auto& a) { return a.first == tag; });
            line.push_back(it == r.attribs.end() ? std::string() : it->second);
        }
        grid.push_back(std::move(line));
    }
    return grid;
}

} // namespace musacad::core
