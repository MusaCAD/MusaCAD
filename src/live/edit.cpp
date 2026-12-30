// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// `edit`: a list of operations run on a copy of the drawing, by the functions of the C API, and the
// difference as a fragment to place in the drawing. All of it or none: the copy is thrown away
// when an operation fails.

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../capi/mc_doc.hpp"
#include "musacad.h"
#include "musacad/core/io/document.hpp"
#include "musacad/core/io/external_files.hpp"
#include "musacad/core/io/native_format.hpp"
#include "musacad/live/service.hpp"

namespace musacad::live {

RpcError rpc_error(int c, const QString& message, QJsonObject data) {
    RpcError e;
    e.code = c;
    e.message = message;
    e.data = std::move(data);
    switch (c) {
    case code::kParse: e.kind = "parse"; break;
    case code::kRequest: e.kind = "request"; break;
    case code::kMethod: e.kind = "method"; break;
    case code::kParams: e.kind = "params"; break;
    case code::kReadOnly: e.kind = "read_only"; break;
    case code::kNoDrawing: e.kind = "no_drawing"; break;
    case code::kUnavailable: e.kind = "unavailable"; break;
    case code::kNotFound: e.kind = "not_found"; break;
    case code::kRefused: e.kind = "refused"; break;
    case code::kTooLarge: e.kind = "too_large"; break;
    case code::kRateLimited: e.kind = "rate_limited"; break;
    case code::kOtherDrawing: e.kind = "other_drawing"; break;
    case code::kBusy: e.kind = "busy"; break;
    case code::kFailed: e.kind = "failed"; break;
    case code::kBadOp: e.kind = "bad_op"; break;
    default: e.kind = "internal"; break;
    }
    return e;
}

DocPtr new_doc() { return DocPtr(mc_new(), mc_close); }

DocPtr copy_doc(const mc_doc& from) {
    DocPtr d = new_doc();
    d->store = from.store;
    d->path = from.path;
    return d;
}

namespace {

struct OpError {
    QString message;
};

[[noreturn]] void bad(const QString& message) { throw OpError{message}; }

QString last_error() {
    const char* e = mc_last_error();
    return e != nullptr && *e != '\0' ? QString::fromUtf8(e) : QStringLiteral("The drawing refused it.");
}

void need(int rc) {
    if (rc != MC_OK) {
        bad(last_error());
    }
}

class Edit {
public:
    Edit(mc_doc& d, const Limits& limits) : d_(d), limits_(limits) {
        for (const std::uint64_t id : all_objects(d_)) {
            original_.insert(id);
        }
        for (const core::Layer& l : d_.store.layers()) {
            layers_.insert(l.name);
        }
    }

    EditOutcome run(const QJsonArray& ops) {
        if (ops.size() > limits_.edit_ops) {
            throw rpc_error(code::kTooLarge, QStringLiteral("An edit can have %1 operations at most.").arg(limits_.edit_ops));
        }
        EditOutcome out;
        for (int i = 0; i < ops.size(); ++i) {
            try {
                if (!ops[i].isObject()) {
                    bad("An operation is an object with an \"op\".");
                }
                QJsonObject result = one(ops[i].toObject(), i);
                result["op"] = i;
                out.results.append(result);
            } catch (const OpError& e) {
                throw rpc_error(code::kBadOp, QStringLiteral("Operation %1 failed: %2 Nothing was changed.").arg(i).arg(e.message),
                                QJsonObject{{"op", i}});
            }
        }
        const std::vector<std::uint64_t> in_order = all_objects(d_);
        for (const std::uint64_t id : in_order) {
            if (alive_.count(id) != 0) {
                out.changes.created.push_back(id);
            }
        }
        out.changes.erased.assign(erased_.begin(), erased_.end());
        out.changes.blocks = made_blocks_;
        for (const std::uint64_t id : erased_) {
            if (const auto it = locked_.find(id); it != locked_.end()) {
                out.changes.locked_layer = it->second;
                break;
            }
        }
        for (const core::Layer& l : d_.store.layers()) {
            if (layers_.count(l.name) == 0) {
                out.changes.layers.emplace_back(l.name, (static_cast<std::int32_t>(l.color.r) << 16) | (static_cast<std::int32_t>(l.color.g) << 8) | l.color.b);
            }
        }
        for (const auto& [now, was] : origin_) {
            if (alive_.count(now) != 0) {
                out.replaced.emplace_back(was, now);
            }
        }
        for (const auto& [name, id] : labels_) {
            out.labels.emplace_back(name.toStdString(), id);
        }
        return out;
    }

private:
    // --- what the ops say
    static double number(const QJsonObject& o, const char* key, std::optional<double> otherwise = std::nullopt) {
        const QJsonValue v = o.value(key);
        if (v.isDouble() && std::isfinite(v.toDouble())) {
            return v.toDouble();
        }
        if (v.isUndefined() && otherwise) {
            return *otherwise;
        }
        bad(QStringLiteral("\"%1\" is a number.").arg(key));
    }
    static std::pair<double, double> point(const QJsonObject& o, const char* key) {
        const QJsonValue v = o.value(key);
        if (v.isArray() && v.toArray().size() >= 2 && v.toArray()[0].isDouble() && v.toArray()[1].isDouble()) {
            const double x = v.toArray()[0].toDouble();
            const double y = v.toArray()[1].toDouble();
            if (std::isfinite(x) && std::isfinite(y)) {
                return {x, y};
            }
        }
        bad(QStringLiteral("\"%1\" is a point: [x, y].").arg(key));
    }
    static std::string text(const QJsonObject& o, const char* key, bool required = true) {
        const QJsonValue v = o.value(key);
        if (v.isString()) {
            return v.toString().toStdString();
        }
        if (required) {
            bad(QStringLiteral("\"%1\" is text.").arg(key));
        }
        return {};
    }

    std::uint64_t object(const QJsonValue& v) {
        std::uint64_t id = 0;
        if (v.isString() && v.toString().startsWith('@')) {
            const auto it = labels_.find(v.toString().mid(1));
            if (it == labels_.end()) {
                bad(QStringLiteral("There is no result named %1 yet.").arg(v.toString()));
            }
            id = it->second;
        } else {
            id = id_value(v);
        }
        if (id == 0 || mc_type_of(&d_, id) == MC_NONE) {
            bad(QStringLiteral("There is no object %1 (it may have been erased or changed; ids come from the last answer).")
                    .arg(v.isString() ? v.toString() : QStringLiteral("like that")));
        }
        if (original_.count(id) != 0 && alive_.count(id) == 0) { // looked at before it is changed
            const core::EntityProps* p = d_.store.props(mc_handle_of(id));
            const core::Layer* l = p != nullptr ? d_.store.layer(p->layer) : nullptr;
            if (l != nullptr && l->locked) {
                locked_[id] = l->name;
            }
        }
        return id;
    }
    std::vector<std::uint64_t> objects(const QJsonObject& o, const char* many = "ids", const char* one = "id") {
        std::vector<std::uint64_t> ids;
        if (o.value(many).isArray()) {
            for (const QJsonValue& v : o.value(many).toArray()) {
                ids.push_back(object(v));
            }
        } else if (!o.value(one).isUndefined()) {
            ids.push_back(object(o.value(one)));
        }
        if (ids.empty()) {
            bad(QStringLiteral("\"%1\" lists the objects.").arg(many));
        }
        return ids;
    }

    // --- what changed
    void made(std::uint64_t id) { alive_.insert(id); }
    void gone(std::uint64_t id) {
        if (alive_.erase(id) == 0 && original_.count(id) != 0) {
            erased_.insert(id);
        }
    }
    /// `id` is changed where it is: an object of the drawing then has to be placed again.
    void touched(std::uint64_t id) {
        if (alive_.count(id) == 0 && original_.count(id) != 0) {
            erased_.insert(id);
            alive_.insert(id);
            origin_[id] = id;
        }
    }
    void replaced(std::uint64_t was, std::uint64_t now) {
        std::uint64_t first = 0;
        if (const auto it = origin_.find(was); it != origin_.end()) {
            first = it->second;
            origin_.erase(it);
        } else if (alive_.count(was) == 0 && original_.count(was) != 0) {
            first = was;
        }
        gone(was);
        made(now);
        if (first != 0) {
            origin_[now] = first;
        }
        for (auto& [name, id] : labels_) {
            if (id == was) {
                id = now; // "@name" is the object as it is now
            }
        }
    }

    // --- the ops
    std::uint64_t named(std::uint64_t id, const QJsonObject& o) {
        made(id);
        if (const std::string layer = text(o, "layer", false); !layer.empty()) {
            if (mc_set_layer(&d_, id, layer.c_str()) != MC_OK) {
                gone(id);
                (void)mc_delete(&d_, id);
                bad(QStringLiteral("There is no layer %1. Add it first with {\"op\": \"layer\", \"name\": ...}.").arg(QString::fromStdString(layer)));
            }
        }
        if (o.contains("color")) {
            need(mc_set_color(&d_, id, color(o.value("color"))));
        }
        if (const std::string lt = text(o, "linetype", false); !lt.empty()) {
            need(mc_set_linetype(&d_, id, lt.c_str()));
        }
        if (o.value("as").isString()) {
            labels_[o.value("as").toString()] = id;
        }
        return id;
    }
    static std::int32_t color(const QJsonValue& v) {
        if (v.isString()) {
            const QString s = v.toString().toUpper();
            if (s == "BYLAYER") {
                return MC_BY_LAYER;
            }
            if (s == "BYBLOCK") {
                return MC_BY_BLOCK;
            }
        }
        if (v.isDouble() && v.toDouble() >= 0 && v.toDouble() <= 0xFFFFFF) {
            return static_cast<std::int32_t>(v.toDouble());
        }
        bad("A color is a number 0xRRGGBB (as a decimal number), \"BYLAYER\" or \"BYBLOCK\".");
    }
    std::uint64_t added(std::uint64_t id, const QJsonObject& o) {
        if (id == 0) {
            bad(last_error());
        }
        return named(id, o);
    }
    QJsonObject given(std::uint64_t id) const { return QJsonObject{{"id", id_text(id)}}; }

    QJsonObject one(const QJsonObject& o, int index) {
        (void)index;
        const QString op = o.value("op").toString();
        if (op == "point") {
            const auto p = point(o, "position");
            return given(added(mc_add_point(&d_, p.first, p.second), o));
        }
        if (op == "line") {
            const auto a = point(o, "start");
            const auto b = point(o, "end");
            return given(added(mc_add_line(&d_, a.first, a.second, b.first, b.second), o));
        }
        if (op == "circle") {
            const auto c = point(o, "center");
            return given(added(mc_add_circle(&d_, c.first, c.second, number(o, "radius")), o));
        }
        if (op == "arc") {
            const auto c = point(o, "center");
            return given(added(mc_add_arc(&d_, c.first, c.second, number(o, "radius"), number(o, "start_angle"), number(o, "end_angle")), o));
        }
        if (op == "polyline") {
            if (!o.value("points").isArray() || o.value("points").toArray().size() < 2) {
                bad("\"points\" is a list of at least two points.");
            }
            std::vector<double> xy;
            std::vector<double> bulges;
            const QJsonArray points = o.value("points").toArray();
            for (const QJsonValue& v : points) {
                const QJsonObject wrap{{"p", v}};
                const auto p = point(wrap, "p");
                xy.push_back(p.first);
                xy.push_back(p.second);
            }
            if (o.value("bulges").isArray()) {
                for (const QJsonValue& v : o.value("bulges").toArray()) {
                    bulges.push_back(v.isDouble() && std::isfinite(v.toDouble()) ? v.toDouble() : 0.0);
                }
                bulges.resize(static_cast<std::size_t>(points.size()), 0.0);
            }
            return given(added(mc_add_polyline(&d_, xy.data(), bulges.empty() ? nullptr : bulges.data(),
                                               static_cast<std::size_t>(points.size()), o.value("closed").toBool() ? 1 : 0), o));
        }
        if (op == "ellipse") {
            const auto c = point(o, "center");
            const auto m = point(o, "major_axis");
            const double start = number(o, "start_angle", 0.0);
            const double end = number(o, "end_angle", 6.283185307179586);
            if (o.contains("tolerance")) {
                return given(added(mc_add_ellipse_arcs(&d_, c.first, c.second, m.first, m.second, number(o, "ratio"), start, end, number(o, "tolerance")), o));
            }
            return given(added(mc_add_ellipse(&d_, c.first, c.second, m.first, m.second, number(o, "ratio"), start, end), o));
        }
        if (op == "text") {
            const auto p = point(o, "position");
            return given(added(mc_add_text(&d_, p.first, p.second, number(o, "height", 2.5), number(o, "angle", 0.0), text(o, "text").c_str()), o));
        }
        if (op == "linear_dimension" || op == "aligned_dimension") {
            const auto a = point(o, "first");
            const auto b = point(o, "second");
            const auto l = point(o, "line");
            const bool linear = op == "linear_dimension";
            return given(added((linear ? mc_add_linear_dimension : mc_add_aligned_dimension)(&d_, a.first, a.second, b.first, b.second, l.first, l.second), o));
        }
        if (op == "attribute_definition") {
            const auto p = point(o, "position");
            return given(added(mc_add_attribute_definition(&d_, p.first, p.second, number(o, "height", 2.5), text(o, "tag").c_str(),
                                                           text(o, "prompt", false).c_str(), text(o, "value", false).c_str()), o));
        }
        if (op == "insert") {
            const auto p = point(o, "position");
            double sx = 1.0;
            double sy = 1.0;
            if (o.value("scale").isArray()) {
                const auto s = point(o, "scale");
                sx = s.first;
                sy = s.second;
            } else if (o.value("scale").isDouble()) {
                sx = sy = o.value("scale").toDouble();
            }
            const std::uint64_t id = added(mc_add_block_reference(&d_, text(o, "name").c_str(), p.first, p.second, sx, sy, number(o, "angle", 0.0)), o);
            if (o.value("attributes").isObject()) {
                const QJsonObject a = o.value("attributes").toObject();
                for (auto it = a.begin(); it != a.end(); ++it) {
                    need(mc_set_attribute(&d_, id, it.key().toUtf8().constData(), it.value().toString().toUtf8().constData()));
                }
            }
            return given(id);
        }
        if (op == "layer") {
            const std::string name = text(o, "name");
            const std::int32_t c = o.contains("color") ? color(o.value("color")) : 0xFFFFFF;
            if (c < 0) {
                bad("A layer has a color 0xRRGGBB.");
            }
            need(mc_add_layer(&d_, name.c_str(), c));
            return {};
        }
        if (op == "block") {
            const std::vector<std::uint64_t> ids = objects(o);
            const auto base = o.contains("base") ? point(o, "base") : std::pair<double, double>{0.0, 0.0};
            need(mc_define_block(&d_, text(o, "name").c_str(), base.first, base.second, ids.data(), ids.size()));
            for (const std::uint64_t id : ids) {
                gone(id);
            }
            made_blocks_ = true;
            return {};
        }
        if (op == "set") {
            QJsonObject result;
            for (const std::uint64_t id : objects(o)) {
                touched(id);
                if (const std::string layer = text(o, "layer", false); !layer.empty()) {
                    if (mc_set_layer(&d_, id, layer.c_str()) != MC_OK) {
                        bad(QStringLiteral("There is no layer %1. Add it first with {\"op\": \"layer\", \"name\": ...}.").arg(QString::fromStdString(layer)));
                    }
                }
                if (o.contains("color")) {
                    need(mc_set_color(&d_, id, color(o.value("color"))));
                }
                if (const std::string lt = text(o, "linetype", false); !lt.empty()) {
                    need(mc_set_linetype(&d_, id, lt.c_str()));
                }
                if (o.value("attributes").isObject()) {
                    const QJsonObject a = o.value("attributes").toObject();
                    for (auto it = a.begin(); it != a.end(); ++it) {
                        need(mc_set_attribute(&d_, id, it.key().toUtf8().constData(), it.value().toString().toUtf8().constData()));
                    }
                }
            }
            return result;
        }
        if (op == "move" || op == "rotate" || op == "scale" || op == "reverse") {
            QJsonArray now;
            for (const std::uint64_t id : objects(o)) {
                std::uint64_t made_id = 0;
                if (op == "move") {
                    const auto d = point(o, "delta");
                    made_id = mc_move(&d_, id, d.first, d.second);
                } else if (op == "rotate") {
                    const auto about = o.contains("about") ? point(o, "about") : std::pair<double, double>{0.0, 0.0};
                    made_id = mc_rotate(&d_, id, about.first, about.second, number(o, "angle"));
                } else if (op == "scale") {
                    const auto about = o.contains("about") ? point(o, "about") : std::pair<double, double>{0.0, 0.0};
                    made_id = mc_scale(&d_, id, about.first, about.second, number(o, "factor"));
                } else {
                    made_id = mc_reverse(&d_, id);
                }
                if (made_id == 0) {
                    bad(last_error());
                }
                replaced(id, made_id);
                now.append(id_text(made_id));
            }
            return QJsonObject{{"ids", now}};
        }
        if (op == "copy" || op == "offset") {
            QJsonArray now;
            std::uint64_t last = 0;
            for (const std::uint64_t id : objects(o)) {
                const std::uint64_t n = op == "copy" ? mc_copy(&d_, id, o.contains("delta") ? point(o, "delta").first : 0.0, o.contains("delta") ? point(o, "delta").second : 0.0)
                                                     : mc_offset(&d_, id, number(o, "distance"));
                if (n == 0) {
                    bad(last_error());
                }
                made(n);
                last = n;
                now.append(id_text(n));
            }
            if (o.value("as").isString() && last != 0) {
                labels_[o.value("as").toString()] = last;
            }
            return QJsonObject{{"ids", now}};
        }
        if (op == "join") {
            const std::vector<std::uint64_t> ids = objects(o);
            const std::uint64_t n = mc_join(&d_, ids.data(), ids.size());
            if (n == 0) {
                bad(last_error());
            }
            for (const std::uint64_t id : ids) {
                gone(id);
            }
            return given(named(n, o));
        }
        if (op == "trim") {
            const std::uint64_t id = object(o.value("id"));
            const auto at = point(o, "at");
            std::vector<std::uint64_t> edges;
            if (o.value("edges").isArray()) {
                for (const QJsonValue& v : o.value("edges").toArray()) {
                    edges.push_back(object(v));
                }
            }
            std::uint64_t left[2] = {0, 0};
            need(mc_trim(&d_, id, at.first, at.second, edges.data(), edges.size(), left));
            gone(id);
            QJsonArray now;
            for (const std::uint64_t n : left) {
                if (n != 0) {
                    made(n);
                    now.append(id_text(n));
                }
            }
            return QJsonObject{{"ids", now}};
        }
        if (op == "erase") {
            for (const std::uint64_t id : objects(o)) {
                need(mc_delete(&d_, id));
                gone(id);
            }
            return {};
        }
        bad(QStringLiteral("There is no operation \"%1\".").arg(op));
    }

    mc_doc& d_;
    const Limits& limits_;
    std::set<std::uint64_t> original_;
    std::set<std::uint64_t> alive_;  ///< what to place in the drawing
    std::set<std::uint64_t> erased_; ///< what to take out of it
    bool made_blocks_ = false;       ///< a block was defined
    std::map<std::uint64_t, std::uint64_t> origin_; ///< an object of `work` -> the object of the drawing it replaces
    std::map<QString, std::uint64_t> labels_;
    std::set<std::string> layers_; ///< the names the drawing had
    std::map<std::uint64_t, std::string> locked_; ///< objects of the drawing on a locked layer: its name
};

} // namespace

EditOutcome run_edit(mc_doc& work, const QJsonArray& ops, const Limits& limits) {
    Edit edit(work, limits);
    return edit.run(ops);
}

void keep_only_created(mc_doc& work, const Changes& changes) {
    const std::set<std::uint64_t> keep(changes.created.begin(), changes.created.end());
    for (const std::uint64_t id : all_objects(work)) {
        if (keep.count(id) == 0) {
            (void)mc_delete(&work, id);
        }
    }
}

std::string fragment_text(mc_doc& work) {
    core::io::Document document = core::io::document_from_store(work.store);
    document.data_links.clear(); // the drawing's own; what is placed is not tied to them
    std::string text = core::io::serialize_native(document);
    if (core::io::references_external_files(text, false)) {
        throw rpc_error(code::kRefused, QStringLiteral("An object refers to another file (an image, a reference). "
                                                       "It cannot be changed through the connection: bind or embed the file first."));
    }
    return text;
}

std::string object_signature(mc_doc& doc, std::uint64_t id) {
    std::string s = std::to_string(static_cast<int>(mc_handle_of(id).kind));
    double box[4] = {0, 0, 0, 0};
    (void)mc_get_bounds(&doc, id, box);
    for (const double v : box) {
        s += ',' + std::to_string(std::llround(v * 1e6));
    }
    char name[256] = {};
    (void)mc_get_layer(&doc, id, name, sizeof name);
    s += '|';
    s += name;
    s += '|' + std::to_string(mc_get_color(&doc, id)) + '|';
    char t[256] = {};
    (void)mc_get_text(&doc, id, t, sizeof t);
    s += t;
    return s;
}

} // namespace musacad::live
