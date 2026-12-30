// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// What the connection says of a drawing's objects, layers and blocks. It reads through the C
// API's functions, so a Python script on a file and a program on the open drawing see the same.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "../capi/mc_doc.hpp"
#include "musacad.h"
#include "musacad/live/service.hpp"

namespace musacad::live {

using core::EntityKind;

QString id_text(std::uint64_t id) { return QString::number(id); }

std::uint64_t id_value(const QJsonValue& value) {
    if (value.isString()) {
        bool ok = false;
        const qulonglong n = value.toString().toULongLong(&ok);
        return ok ? n : 0;
    }
    if (value.isDouble()) {
        const double d = value.toDouble();
        return d >= 1.0 && d < 9007199254740992.0 && d == std::floor(d) ? static_cast<std::uint64_t>(d) : 0;
    }
    return 0;
}

namespace {

template <class F>
QString text_of(F&& function) {
    const std::size_t size = function(nullptr, std::size_t{0});
    std::string buffer(size + 1, '\0');
    function(buffer.data(), buffer.size());
    buffer.resize(size);
    return QString::fromUtf8(buffer.data(), static_cast<qsizetype>(buffer.size()));
}

QJsonArray point_json(double x, double y) { return QJsonArray{x, y}; }

const char* kind_name(int type, EntityKind kind) {
    switch (type) {
    case MC_POINT: return "point";
    case MC_LINE: return "line";
    case MC_POLYLINE: return "polyline";
    case MC_CIRCLE: return "circle";
    case MC_ARC: return "arc";
    case MC_SPLINE: return "spline";
    case MC_ELLIPSE: return "ellipse";
    case MC_TEXT: return "text";
    case MC_MTEXT: return "mtext";
    case MC_DIMENSION: return "dimension";
    case MC_BLOCK_REFERENCE: return "block reference";
    case MC_HATCH: return "hatch";
    case MC_ATTRIBUTE_DEFINITION: return "attribute definition";
    default: break;
    }
    switch (kind) {
    case EntityKind::Xline: return "construction line";
    case EntityKind::Leader: return "leader";
    case EntityKind::MLeader: return "multileader";
    case EntityKind::Fcf: return "tolerance";
    case EntityKind::Datum: return "datum";
    case EntityKind::Table: return "table";
    case EntityKind::Image: return "image";
    case EntityKind::MLine: return "multiline";
    default: return "other";
    }
}

} // namespace

QString object_type_name(mc_doc& doc, std::uint64_t id) {
    const int type = mc_type_of(&doc, id);
    return type == MC_NONE ? QString() : QString::fromLatin1(kind_name(type, mc_handle_of(id).kind));
}

QString object_layer_name(mc_doc& doc, std::uint64_t id) {
    return text_of([&](char* b, std::size_t n) { return mc_get_layer(&doc, id, b, n); });
}

bool object_bounds(mc_doc& doc, std::uint64_t id, double box[4]) { return mc_get_bounds(&doc, id, box) == MC_OK; }

QJsonObject object_json(mc_doc& doc, std::uint64_t id) {
    QJsonObject o;
    const int type = mc_type_of(&doc, id);
    if (type == MC_NONE) {
        return o;
    }
    o["id"] = id_text(id);
    o["type"] = kind_name(type, mc_handle_of(id).kind);
    o["layer"] = text_of([&](char* b, std::size_t n) { return mc_get_layer(&doc, id, b, n); });
    const std::int32_t color = mc_get_color(&doc, id);
    if (color == MC_BY_LAYER) {
        o["color"] = "BYLAYER";
    } else if (color == MC_BY_BLOCK) {
        o["color"] = "BYBLOCK";
    } else {
        o["color"] = color;
    }
    o["linetype"] = text_of([&](char* b, std::size_t n) { return mc_get_linetype(&doc, id, b, n); });
    double box[4];
    if (mc_get_bounds(&doc, id, box) == MC_OK) {
        o["bounds"] = QJsonArray{box[0], box[1], box[2], box[3]};
    }
    if (const double length = mc_length(&doc, id); length >= 0.0) {
        o["length"] = length;
    }
    double n[7];
    switch (type) {
    case MC_POINT:
        if (mc_get_point(&doc, id, n) == MC_OK) {
            o["position"] = point_json(n[0], n[1]);
        }
        break;
    case MC_LINE:
        if (mc_get_line(&doc, id, n) == MC_OK) {
            o["start"] = point_json(n[0], n[1]);
            o["end"] = point_json(n[2], n[3]);
        }
        break;
    case MC_CIRCLE:
        if (mc_get_circle(&doc, id, n) == MC_OK) {
            o["center"] = point_json(n[0], n[1]);
            o["radius"] = n[2];
        }
        break;
    case MC_ARC:
        if (mc_get_arc(&doc, id, n) == MC_OK) {
            o["center"] = point_json(n[0], n[1]);
            o["radius"] = n[2];
            o["start_angle"] = n[3];
            o["end_angle"] = n[4];
        }
        break;
    case MC_ELLIPSE:
        if (mc_get_ellipse(&doc, id, n) == MC_OK) {
            o["center"] = point_json(n[0], n[1]);
            o["major_axis"] = point_json(n[2], n[3]);
            o["ratio"] = n[4];
            o["start_angle"] = n[5];
            o["end_angle"] = n[6];
        }
        break;
    case MC_POLYLINE: {
        const std::size_t count = mc_get_polyline(&doc, id, nullptr, nullptr, 0, nullptr);
        std::vector<double> xy(2 * count + 2);
        std::vector<double> bulges(count + 1);
        int closed = 0;
        mc_get_polyline(&doc, id, xy.data(), bulges.data(), count, &closed);
        QJsonArray points;
        QJsonArray bulge;
        for (std::size_t i = 0; i < count; ++i) {
            points.append(point_json(xy[2 * i], xy[2 * i + 1]));
            bulge.append(bulges[i]);
        }
        o["points"] = points;
        o["bulges"] = bulge;
        o["closed"] = closed != 0;
        break;
    }
    case MC_TEXT:
    case MC_MTEXT:
    case MC_ATTRIBUTE_DEFINITION:
        if (mc_get_text_place(&doc, id, n) == MC_OK) {
            o["position"] = point_json(n[0], n[1]);
            o["height"] = n[2];
            o["angle"] = n[3];
        }
        o["text"] = text_of([&](char* b, std::size_t s) { return mc_get_text(&doc, id, b, s); });
        break;
    case MC_DIMENSION:
        if (double m = 0.0; mc_get_dimension(&doc, id, &m) == MC_OK) {
            o["measurement"] = m;
        }
        break;
    case MC_BLOCK_REFERENCE: {
        if (mc_get_block_reference(&doc, id, n) == MC_OK) {
            o["position"] = point_json(n[0], n[1]);
            o["scale"] = point_json(n[2], n[3]);
            o["angle"] = n[4];
        }
        o["name"] = text_of([&](char* b, std::size_t s) { return mc_get_text(&doc, id, b, s); });
        QJsonObject attributes;
        if (const core::InsertData* in = doc.store.insert(mc_handle_of(id)); in != nullptr) {
            const std::vector<std::string> values = doc.store.insert_attribs(*in);
            const auto& defs = doc.store.block(in->block)->content.attdefs;
            for (std::size_t i = 0; i < defs.size(); ++i) {
                attributes[QString::fromStdString(defs[i].tag)] =
                    i < values.size() ? QString::fromStdString(values[i]) : QString();
            }
        }
        o["attributes"] = attributes;
        break;
    }
    default:
        break;
    }
    return o;
}

std::vector<std::uint64_t> all_objects(mc_doc& doc) {
    std::vector<std::uint64_t> all;
    const std::size_t count = mc_count(&doc);
    all.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        all.push_back(mc_entity_at(&doc, i));
    }
    return all;
}

QJsonArray layers_json(mc_doc& doc) {
    QJsonArray out;
    const auto& layers = doc.store.layers();
    for (std::size_t i = 0; i < layers.size(); ++i) {
        const core::Layer& l = layers[i];
        QJsonObject o;
        o["name"] = QString::fromStdString(l.name);
        o["color"] = (static_cast<int>(l.color.r) << 16) | (static_cast<int>(l.color.g) << 8) | static_cast<int>(l.color.b);
        o["on"] = l.on;
        o["frozen"] = l.frozen;
        o["locked"] = l.locked;
        o["plot"] = l.plot;
        o["current"] = i == doc.store.current_layer();
        if (!l.description.empty()) {
            o["description"] = QString::fromStdString(l.description);
        }
        out.append(o);
    }
    return out;
}

QJsonArray blocks_json(mc_doc& doc) {
    QJsonArray out;
    const std::size_t count = mc_block_count(&doc);
    for (std::size_t i = 0; i < count; ++i) {
        QJsonObject o;
        const QString name = text_of([&](char* b, std::size_t n) { return mc_block_name(&doc, i, b, n); });
        o["name"] = name;
        QJsonArray tags;
        int references = 0;
        for (const core::BlockDef& b : doc.store.blocks()) {
            if (QString::fromStdString(b.name).compare(name, Qt::CaseInsensitive) == 0) {
                for (const auto& a : b.content.attdefs) {
                    tags.append(QString::fromStdString(a.tag));
                }
            }
        }
        const auto& inserts = doc.store.inserts();
        for (std::uint32_t k = 0; k < inserts.slot_count(); ++k) {
            if (inserts.alive(k)) {
                const core::EntityHandle h{k, inserts.generations()[k], EntityKind::Insert};
                const core::InsertData* in = doc.store.insert(h);
                if (in != nullptr && QString::fromStdString(doc.store.block(in->block)->name).compare(name, Qt::CaseInsensitive) == 0) {
                    ++references;
                }
            }
        }
        o["attributes"] = tags;
        o["references"] = references;
        out.append(o);
    }
    return out;
}

QJsonObject drawing_info(mc_doc& doc, const DrawingRef& ref) {
    QJsonObject o;
    o["id"] = QString::fromStdString(ref.id);
    o["name"] = QString::fromStdString(ref.name);
    o["path"] = QString::fromStdString(ref.path);
    o["dirty"] = ref.dirty;
    o["active"] = ref.active;
    o["objects"] = static_cast<qint64>(mc_count(&doc));
    o["layers"] = static_cast<qint64>(mc_layer_count(&doc));
    o["blocks"] = static_cast<qint64>(mc_block_count(&doc));
    const auto& layers = doc.store.layers();
    if (doc.store.current_layer() < layers.size()) {
        o["current_layer"] = QString::fromStdString(layers[doc.store.current_layer()].name);
    }
    double box[4];
    if (mc_get_bounds(&doc, 0, box) == MC_OK) {
        o["extents"] = QJsonArray{box[0], box[1], box[2], box[3]};
    }
    o["insunits"] = static_cast<int>(doc.store.units().insunits); // DXF $INSUNITS: 0 none, 1 inches, 4 millimetres ...
    return o;
}

} // namespace musacad::live
