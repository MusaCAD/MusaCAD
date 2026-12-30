// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/live/service.hpp"

#include <algorithm>
#include <map>
#include <set>

#include <QCoreApplication>
#include <QJsonDocument>

#include "../capi/mc_doc.hpp"
#include "musacad.h"

namespace musacad::live {

namespace {

[[noreturn]] void params_error(const QString& message) { throw rpc_error(code::kParams, message); }
[[noreturn]] void unavailable(const QString& what) {
    throw rpc_error(code::kUnavailable, what);
}

QByteArray line_of(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

QByteArray answer(const QJsonValue& id, const QJsonValue& result, const RpcError* error) {
    QJsonObject o;
    o["jsonrpc"] = "2.0";
    o["id"] = id.isUndefined() ? QJsonValue(QJsonValue::Null) : id;
    if (error != nullptr) {
        QJsonObject e;
        e["code"] = error->code;
        e["message"] = error->message;
        QJsonObject data = error->data;
        data["kind"] = error->kind;
        e["data"] = data;
        o["error"] = e;
    } else {
        o["result"] = result;
    }
    return line_of(o);
}

std::vector<std::uint64_t> ids_of(const QJsonValue& v, const char* what) {
    if (!v.isArray()) {
        params_error(QStringLiteral("\"%1\" is a list of object ids.").arg(what));
    }
    std::vector<std::uint64_t> ids;
    for (const QJsonValue& e : v.toArray()) {
        const std::uint64_t id = id_value(e);
        if (id == 0) {
            params_error(QStringLiteral("\"%1\" holds something that is not an object id.").arg(what));
        }
        ids.push_back(id);
    }
    return ids;
}

QJsonValue limits_json(const Limits& l) {
    return QJsonObject{{"line_bytes", static_cast<qint64>(l.line_bytes)}, {"connections", l.connections},
                       {"edit_ops", l.edit_ops}, {"list_default", l.list_default}, {"list_most", l.list_most},
                       {"command_bytes", static_cast<qint64>(l.command_bytes)},
                       {"requests_per_second", l.requests_per_second}};
}

} // namespace

// --- Backend: what a file cannot do

void Backend::run_commands(const std::string&, std::function<void(CommandReply)>) {
    unavailable("Commands need Musa CAD to be running with the drawing open.");
}
void Backend::cancel_command() { unavailable("Commands need Musa CAD to be running with the drawing open."); }
void Backend::undo(int, bool) { unavailable("Undo needs Musa CAD to be running with the drawing open."); }
std::vector<std::uint64_t> Backend::selection() {
    unavailable("The selection needs Musa CAD to be running with the drawing open.");
}
void Backend::select(const std::vector<std::uint64_t>&) {
    unavailable("The selection needs Musa CAD to be running with the drawing open.");
}
void Backend::zoom(const std::string&, const double*) { unavailable("The view needs Musa CAD to be running with the drawing open."); }
void Backend::open(const std::string&) { unavailable("Only a running Musa CAD can open a drawing for you to work on."); }
void Backend::activate(const std::string&) { unavailable("Only a running Musa CAD has more than one drawing open."); }
void Backend::save(const std::string&, const std::string&, const std::string&) {
    unavailable("This drawing cannot be saved from here.");
}

// --- FileBackend

FileBackend::FileBackend(const std::string& path) {
    doc_ = path.empty() ? new_doc() : DocPtr(mc_open(path.c_str()), mc_close);
    if (!doc_) {
        throw rpc_error(code::kNoDrawing, QStringLiteral("%1 could not be opened: %2").arg(QString::fromStdString(path), QString::fromUtf8(mc_last_error())));
    }
}

std::vector<DrawingRef> FileBackend::drawings() {
    const std::size_t slash = doc_->path.find_last_of("/\\");
    return {{"1", doc_->path.empty() ? "Drawing" : doc_->path.substr(slash == std::string::npos ? 0 : slash + 1), doc_->path, changed_, true}};
}
DocPtr FileBackend::read(const std::string&) { return doc_; }
DocPtr FileBackend::working_copy(const std::string&) { return copy_doc(*doc_); }
std::vector<std::uint64_t> FileBackend::commit(const std::string&, mc_doc& work, const Changes& changes) {
    doc_->store = std::move(work.store);
    doc_->order_known = false;
    changed_ = true;
    return changes.created; // the copy's numbers are the drawing's
}
void FileBackend::save(const std::string&, const std::string& path, const std::string& dxf_version) {
    const std::string target = path.empty() ? doc_->path : path;
    if (target.empty()) {
        throw rpc_error(code::kParams, "The drawing has no file yet: give a \"path\".");
    }
    const int rc = dxf_version.empty() ? mc_save(doc_.get(), target.c_str()) : mc_save_dxf(doc_.get(), target.c_str(), dxf_version.c_str());
    if (rc != MC_OK) {
        throw rpc_error(code::kRefused, QStringLiteral("The drawing was not saved: %1").arg(QString::fromUtf8(mc_last_error())));
    }
    doc_->path = target;
    changed_ = false;
}

// --- Service

Service::Service(Backend& backend, bool can_change, Limits limits) : backend_(backend), can_change_(can_change), limits_(limits) {}

void Service::must_change() const {
    if (!can_change_) {
        throw rpc_error(code::kReadOnly, QStringLiteral("Changes are not allowed: this connection is read only. In Musa CAD, File > Options says who may change drawings."));
    }
}

QString Service::drawing_id(const QJsonObject& params) {
    const std::vector<DrawingRef> all = backend_.drawings();
    const auto active = std::find_if(all.begin(), all.end(), [](const DrawingRef& d) { return d.active; });
    if (active == all.end()) {
        throw rpc_error(code::kNoDrawing, QStringLiteral("No drawing is open."));
    }
    const QString asked = params.value("drawing").toString();
    if (!asked.isEmpty() && asked.toStdString() != active->id) {
        const bool exists = std::any_of(all.begin(), all.end(), [&](const DrawingRef& d) { return d.id == asked.toStdString(); });
        throw rpc_error(exists ? code::kOtherDrawing : code::kNotFound,
                        exists ? QStringLiteral("That drawing is not the one in front. Use drawings.activate first.")
                               : QStringLiteral("There is no such drawing. drawings.list has them."));
    }
    return QString::fromStdString(active->id);
}

void Service::handle(const QByteArray& line, const std::function<void(QByteArray)>& reply) {
    QJsonParseError parse;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parse);
    if (parse.error != QJsonParseError::NoError) {
        const RpcError e = rpc_error(code::kParse, QStringLiteral("That is not JSON: %1.").arg(parse.errorString()));
        reply(answer(QJsonValue::Null, {}, &e));
        return;
    }
    if (!doc.isObject()) {
        const RpcError e = rpc_error(code::kRequest, QStringLiteral("A request is a JSON object, one on each line. Batches are not accepted."));
        reply(answer(QJsonValue::Null, {}, &e));
        return;
    }
    const QJsonObject request = doc.object();
    const QJsonValue id = request.value("id");
    const bool notification = !request.contains("id");
    const bool valid_id = id.isString() || id.isDouble() || id.isNull();
    if (request.value("jsonrpc").toString() != "2.0" || !request.value("method").isString() || (!notification && !valid_id)) {
        const RpcError e = rpc_error(code::kRequest, QStringLiteral("A request has \"jsonrpc\": \"2.0\", a \"method\" and an \"id\"."));
        reply(answer(id.isUndefined() ? QJsonValue(QJsonValue::Null) : id, {}, &e));
        return;
    }
    const QJsonValue params = request.value("params");
    if (!params.isUndefined() && !params.isObject()) {
        const RpcError e = rpc_error(code::kParams, QStringLiteral("\"params\" is an object with named values."));
        reply(notification ? QByteArray() : answer(id, {}, &e));
        return;
    }
    call(request.value("method").toString(), params.toObject(), [=](const QJsonValue& result, const RpcError* error) {
        reply(notification ? QByteArray() : answer(id, result, error));
    });
}

void Service::call(const QString& method, const QJsonObject& params, const Reply& reply) {
    try {
        const QJsonValue result = run(method, params, reply);
        if (!result.isUndefined()) {
            reply(result, nullptr);
        }
    } catch (const RpcError& e) {
        reply({}, &e);
    } catch (const std::exception& e) {
        const RpcError internal = rpc_error(code::kInternal, QStringLiteral("Musa CAD failed: %1").arg(QString::fromUtf8(e.what())));
        reply({}, &internal);
    }
}

QJsonValue Service::call(const QString& method, const QJsonObject& params) {
    QJsonValue out(QJsonValue::Undefined);
    std::optional<RpcError> failed;
    call(method, params, [&](const QJsonValue& result, const RpcError* error) {
        if (error != nullptr) {
            failed = *error;
        } else {
            out = result;
        }
    });
    if (failed) {
        throw *failed;
    }
    if (out.isUndefined()) {
        throw rpc_error(code::kInternal, QStringLiteral("The answer comes later: call it with a reply."));
    }
    return out;
}

QJsonValue Service::run(const QString& method, const QJsonObject& params, const Reply& reply) {
    const auto text_param = [&](const char* key, bool required) {
        const QJsonValue v = params.value(key);
        if (!v.isString() && (required || !v.isUndefined())) {
            params_error(QStringLiteral("\"%1\" is text.").arg(key));
        }
        return v.toString().toStdString();
    };

    if (method == "hello") {
        const QString asked = params.value("api").toString();
        if (!asked.isEmpty()) {
            const QStringList have = QString(kApiVersion).split('.');
            const QStringList want = asked.split('.');
            if (want.size() != 2 || want[0] != have[0] || want[1].toInt() > have[1].toInt()) {
                throw rpc_error(code::kParams, QStringLiteral("This is version %1 of the connection; %2 was asked for.").arg(kApiVersion, asked));
            }
        }
        return QJsonObject{{"name", "Musa CAD"}, {"version", QString::fromUtf8(mc_version())}, {"api", kApiVersion},
                           {"mode", QString::fromStdString(backend_.mode())}, {"can_change", can_change_},
                           {"pid", static_cast<qint64>(QCoreApplication::applicationPid())}, {"limits", limits_json(limits_)}};
    }
    if (method == "drawings.list") {
        QJsonArray list;
        for (const DrawingRef& d : backend_.drawings()) {
            list.append(QJsonObject{{"id", QString::fromStdString(d.id)}, {"name", QString::fromStdString(d.name)},
                                    {"path", QString::fromStdString(d.path)}, {"dirty", d.dirty}, {"active", d.active}});
        }
        return QJsonObject{{"drawings", list}};
    }
    if (method == "drawings.open") {
        must_change();
        backend_.open(text_param("path", true));
        return QJsonObject{};
    }
    if (method == "drawings.activate") {
        must_change();
        backend_.activate(text_param("drawing", true));
        return QJsonObject{};
    }
    if (method == "drawing.info" || method == "objects.list" || method == "objects.get" || method == "layers.list" ||
        method == "blocks.list" || method == "drawing.check") {
        const QString drawing = drawing_id(params);
        const DocPtr doc = backend_.read(drawing.toStdString());
        if (!doc) {
            throw rpc_error(code::kNoDrawing, QStringLiteral("The drawing could not be read."));
        }
        if (method == "drawing.info") {
            DrawingRef ref;
            for (const DrawingRef& d : backend_.drawings()) {
                if (d.active) {
                    ref = d;
                }
            }
            return drawing_info(*doc, ref);
        }
        if (method == "layers.list") {
            return QJsonObject{{"layers", layers_json(*doc)}};
        }
        if (method == "blocks.list") {
            return QJsonObject{{"blocks", blocks_json(*doc)}};
        }
        if (method == "drawing.check") {
            int problems = 0;
            const std::size_t size = mc_check(doc.get(), params.value("lines").toBool() ? 1 : 0, &problems, nullptr, 0);
            std::string buffer(size + 1, '\0');
            mc_check(doc.get(), params.value("lines").toBool() ? 1 : 0, &problems, buffer.data(), buffer.size());
            buffer.resize(size);
            return QJsonDocument::fromJson(QByteArray::fromStdString(buffer)).object();
        }
        if (method == "objects.get") {
            QJsonArray out;
            for (const std::uint64_t id : ids_of(params.value("ids"), "ids")) {
                const QJsonObject o = object_json(*doc, id);
                out.append(o.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(o));
            }
            return QJsonObject{{"objects", out}};
        }
        // objects.list
        std::set<QString> types;
        std::set<QString> layers;
        for (const QJsonValue& v : params.value("types").toArray()) {
            types.insert(v.toString().toLower());
        }
        for (const QJsonValue& v : params.value("layers").toArray()) {
            layers.insert(v.toString().toLower());
        }
        const QJsonArray window = params.value("window").toArray();
        const bool windowed = window.size() == 4;
        const int limit = std::clamp(params.value("limit").toInt(limits_.list_default), 1, limits_.list_most);
        const int offset = std::max(0, params.value("offset").toInt(0));
        QJsonArray out;
        int seen = 0;
        bool more = false;
        const std::vector<std::uint64_t> everything = all_objects(*doc);
        const bool filtered = !types.empty() || !layers.empty() || windowed;
        // Only the objects of the page are made into JSON; the ones before it are only counted.
        for (std::size_t i = filtered ? 0 : std::min(everything.size(), static_cast<std::size_t>(offset)); i < everything.size(); ++i) {
            const std::uint64_t id = everything[i];
            if (filtered) {
                if (!types.empty() && types.count(object_type_name(*doc, id).toLower()) == 0) {
                    continue;
                }
                if (!layers.empty() && layers.count(object_layer_name(*doc, id).toLower()) == 0) {
                    continue;
                }
                if (windowed) {
                    double b[4];
                    if (!object_bounds(*doc, id, b) || b[2] < window[0].toDouble() || b[0] > window[2].toDouble() ||
                        b[3] < window[1].toDouble() || b[1] > window[3].toDouble()) {
                        continue;
                    }
                }
                if (seen++ < offset) {
                    continue;
                }
            }
            if (out.size() >= limit) {
                more = true;
                break;
            }
            out.append(object_json(*doc, id));
        }
        QJsonObject result{{"objects", out}, {"more", more}};
        if (more) {
            result["next_offset"] = offset + out.size();
        }
        return result;
    }
    if (method == "edit") {
        must_change();
        if (backend_.busy()) {
            throw rpc_error(code::kBusy, QStringLiteral("A window is open and waits for an answer. Close it, then try again."));
        }
        if (!params.value("ops").isArray()) {
            params_error("\"ops\" is a list of operations.");
        }
        const QString drawing = drawing_id(params);
        const DocPtr work = backend_.working_copy(drawing.toStdString());
        if (!work) {
            throw rpc_error(code::kNoDrawing, QStringLiteral("The drawing could not be read."));
        }
        EditOutcome out = run_edit(*work, params.value("ops").toArray(), limits_);
        out.changes.label = params.value("label").toString().toStdString();
        std::map<std::uint64_t, std::uint64_t> final_id;
        if (!out.changes.created.empty() || !out.changes.erased.empty() || !out.changes.layers.empty() || out.changes.blocks) {
            const std::vector<std::uint64_t> now = backend_.commit(drawing.toStdString(), *work, out.changes);
            for (std::size_t i = 0; i < out.changes.created.size() && i < now.size(); ++i) {
                final_id[out.changes.created[i]] = now[i];
            }
        } else {
            for (const std::uint64_t id : out.changes.created) {
                final_id[id] = id;
            }
        }
        bool lost = false;
        const auto translate = [&](std::uint64_t id) -> QJsonValue {
            const auto it = final_id.find(id);
            const std::uint64_t now = it == final_id.end() ? id : it->second;
            if (now == 0) {
                lost = true;
                return QJsonValue(QJsonValue::Null);
            }
            return id_text(now);
        };
        const auto translate_text = [&](const QJsonValue& v) -> QJsonValue {
            const std::uint64_t id = id_value(v);
            return id == 0 ? v : translate(id);
        };
        QJsonArray results;
        for (const QJsonValue& r : out.results) {
            QJsonObject o = r.toObject();
            if (o.contains("id")) {
                o["id"] = translate_text(o.value("id"));
            }
            if (o.contains("ids")) {
                QJsonArray a;
                for (const QJsonValue& v : o.value("ids").toArray()) {
                    a.append(translate_text(v));
                }
                o["ids"] = a;
            }
            results.append(o);
        }
        QJsonArray created;
        for (const std::uint64_t id : out.changes.created) {
            created.append(translate(id));
        }
        QJsonArray erased;
        for (const std::uint64_t id : out.changes.erased) {
            if (std::none_of(out.replaced.begin(), out.replaced.end(), [&](const auto& r) { return r.first == id; })) {
                erased.append(id_text(id));
            }
        }
        QJsonObject replaced;
        for (const auto& [was, now] : out.replaced) {
            const QJsonValue to = translate(now);
            if (to.toString() != id_text(was)) {
                replaced[id_text(was)] = to;
            }
        }
        QJsonObject labels;
        for (const auto& [name, id] : out.labels) {
            labels[QString::fromStdString(name)] = translate(id);
        }
        QJsonObject result{{"results", results}, {"created", created}, {"erased", erased}, {"replaced", replaced}, {"ids", labels}};
        if (lost) {
            result["warning"] = "An object was placed, but could not be found again in the drawing, so it has no id here. List the objects to find it.";
        }
        return result;
    }
    if (method == "command.run") {
        must_change();
        const std::string text = text_param("text", true);
        if (text.size() > limits_.command_bytes) {
            throw rpc_error(code::kTooLarge, QStringLiteral("A command text can be %1 bytes at most.").arg(limits_.command_bytes));
        }
        if (backend_.busy()) {
            throw rpc_error(code::kBusy, QStringLiteral("A window is open and waits for an answer. Close it, then try again."));
        }
        const std::size_t most = limits_.output_bytes;
        backend_.run_commands(text, [reply, most](CommandReply r) {
            QJsonArray lines;
            std::size_t bytes = 0;
            bool cut = false;
            for (const std::string& l : r.output) {
                bytes += l.size() + 1;
                if (bytes > most) {
                    cut = true;
                    break;
                }
                lines.append(QString::fromStdString(l));
            }
            if (!r.ok) {
                RpcError e = rpc_error(code::kFailed, QStringLiteral("The commands stopped at line %1: %2").arg(r.line).arg(QString::fromStdString(r.error)),
                                       QJsonObject{{"line", r.line}, {"output", lines}});
                reply({}, &e);
                return;
            }
            QJsonObject result{{"output", lines}};
            if (cut) {
                result["more"] = true;
            }
            if (!r.waiting.empty()) {
                result["waiting"] = QString::fromStdString(r.waiting);
            }
            reply(result, nullptr);
        });
        return QJsonValue(QJsonValue::Undefined);
    }
    if (method == "command.cancel") {
        must_change();
        backend_.cancel_command();
        return QJsonObject{};
    }
    if (method == "undo" || method == "redo") {
        must_change();
        const int steps = std::clamp(params.value("steps").toInt(1), 1, 1000);
        backend_.undo(steps, method == "redo");
        return QJsonObject{};
    }
    if (method == "selection.get") {
        QJsonArray out;
        for (const std::uint64_t id : backend_.selection()) {
            out.append(id_text(id));
        }
        return QJsonObject{{"ids", out}};
    }
    if (method == "selection.set") {
        must_change();
        backend_.select(ids_of(params.value("ids"), "ids"));
        return QJsonObject{};
    }
    if (method == "view.zoom") {
        must_change();
        const std::string mode = text_param("mode", true);
        double window[4] = {0, 0, 0, 0};
        if (mode == "window") {
            const QJsonArray w = params.value("window").toArray();
            if (w.size() != 4) {
                params_error("\"window\" is [x1, y1, x2, y2].");
            }
            for (int i = 0; i < 4; ++i) {
                window[i] = w[i].toDouble();
            }
        } else if (mode != "extents") {
            params_error("\"mode\" is \"extents\" or \"window\".");
        }
        backend_.zoom(mode, window);
        return QJsonObject{};
    }
    if (method == "drawing.save") {
        must_change();
        const QString drawing = drawing_id(params);
        backend_.save(drawing.toStdString(), text_param("path", false), text_param("version", false));
        return QJsonObject{};
    }
    throw rpc_error(code::kMethod, QStringLiteral("There is no method %1.").arg(method));
}

} // namespace musacad::live
