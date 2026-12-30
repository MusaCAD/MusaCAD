// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

// The connection to a drawing, as other programs see it: JSON-RPC 2.0 methods over a Backend.
// The Service knows nothing about sockets and windows, so the same methods answer from the
// window that is open and from a drawing file read without one. docs/LIVE.md says what each
// method does.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

struct mc_doc;

namespace musacad::live {

/// The version of the methods. A new method or field raises the minor number; a method that is
/// removed or changed raises the major one.
inline constexpr const char* kApiVersion = "1.0";

struct Limits {
    std::size_t line_bytes = std::size_t{8} << 20; ///< one message
    int connections = 8;
    int edit_ops = 50000;
    int list_default = 1000;
    int list_most = 5000;
    std::size_t command_bytes = std::size_t{64} << 10;
    std::size_t output_bytes = std::size_t{256} << 10;
    int requests_per_second = 200; ///< for each connection
};

/// A failed request. `code` is a JSON-RPC code; `kind` repeats it as a word.
struct RpcError {
    int code = -32603;
    QString kind = QStringLiteral("internal");
    QString message;
    QJsonObject data;
};
namespace code {
inline constexpr int kParse = -32700, kRequest = -32600, kMethod = -32601, kParams = -32602, kInternal = -32603;
inline constexpr int kReadOnly = -32001, kNoDrawing = -32002, kUnavailable = -32003, kNotFound = -32004,
                     kRefused = -32005, kTooLarge = -32006, kRateLimited = -32007, kOtherDrawing = -32010,
                     kBusy = -32011, kFailed = -32012, kBadOp = -32013;
}
[[nodiscard]] RpcError rpc_error(int code, const QString& message, QJsonObject data = {});

/// A copy of a drawing's contents to read, or to change and give back.
using DocPtr = std::shared_ptr<mc_doc>;
[[nodiscard]] DocPtr new_doc();
/// `from`'s contents in a drawing of its own.
[[nodiscard]] DocPtr copy_doc(const mc_doc& from);

struct DrawingRef {
    std::string id;
    std::string name;
    std::string path;
    bool dirty = false;
    bool active = false;
};

/// What a request changed, in the numbers of the copy it worked on.
struct Changes {
    std::vector<std::uint64_t> created; ///< objects to put in the drawing, in draw order
    std::vector<std::uint64_t> erased;  ///< objects of the drawing to take out
    bool blocks = false;                ///< blocks were defined (they go in the drawing even with no object that uses them)
    std::vector<std::pair<std::string, std::int32_t>> layers; ///< layers to add: name, 0xRRGGBB
    /// The name of a locked layer that one of `erased` was on (the drawing refuses to change those); else "".
    std::string locked_layer;
    std::string label;
};

struct CommandReply {
    bool ok = true;
    std::string error;                ///< what stopped it
    int line = 0;                     ///< the line of the text that stopped it
    std::vector<std::string> output;  ///< what the command line said
    std::string waiting;              ///< the prompt of a command that waits for an answer
};

/// What a Service works on. The window implements it for the drawing that is open; FileBackend
/// for a file. What a backend cannot do, it leaves as it is: the method answers "unavailable".
class Backend {
public:
    virtual ~Backend() = default;
    /// "live" for a window, "file" for a drawing read without one.
    [[nodiscard]] virtual std::string mode() const = 0;
    [[nodiscard]] virtual std::vector<DrawingRef> drawings() = 0;
    /// The drawing, to read. May be the drawing itself, so it must not be changed.
    [[nodiscard]] virtual DocPtr read(const std::string& drawing) = 0;
    /// The drawing in a copy to change; `commit` gives the change back.
    [[nodiscard]] virtual DocPtr working_copy(const std::string& drawing) = 0;
    /// Puts `changes` of `work` in the drawing as one undo step. For each of `changes.created`,
    /// the number the object has in the drawing now (0 when it could not be found again).
    virtual std::vector<std::uint64_t> commit(const std::string& drawing, mc_doc& work, const Changes& changes) = 0;

    /// What the window can do and a file cannot. These throw RpcError when they cannot.
    virtual void run_commands(const std::string& text, std::function<void(CommandReply)> done);
    virtual void cancel_command();
    virtual void undo(int steps, bool redo);
    [[nodiscard]] virtual std::vector<std::uint64_t> selection();
    virtual void select(const std::vector<std::uint64_t>& ids);
    virtual void zoom(const std::string& mode, const double* window);
    virtual void open(const std::string& path);
    virtual void activate(const std::string& drawing);
    virtual void save(const std::string& drawing, const std::string& path, const std::string& dxf_version);
    /// A window is open that waits for an answer: nothing may be changed now.
    [[nodiscard]] virtual bool busy() { return false; }
};

class Service {
public:
    /// `can_change` false: reading only.
    Service(Backend& backend, bool can_change, Limits limits = {});

    /// What a method answers: a result, or an error (the other is then null).
    using Reply = std::function<void(const QJsonValue& result, const RpcError* error)>;

    /// Answers one message (one line, without its end). `reply` gets the answer, now or later (a
    /// command that is still running); it is called once, and with nothing for a notification.
    void handle(const QByteArray& line, const std::function<void(QByteArray)>& reply);
    /// The same, for a caller that has the method and its parameters. Never throws.
    void call(const QString& method, const QJsonObject& params, const Reply& reply);
    /// A method whose answer is there at once. Throws RpcError.
    [[nodiscard]] QJsonValue call(const QString& method, const QJsonObject& params = {});

    void set_can_change(bool on) noexcept { can_change_ = on; }
    [[nodiscard]] bool can_change() const noexcept { return can_change_; }
    [[nodiscard]] const Limits& limits() const noexcept { return limits_; }

private:
    /// The answer, or undefined when `reply` will be called later.
    QJsonValue run(const QString& method, const QJsonObject& params, const Reply& reply);
    void must_change() const;
    [[nodiscard]] QString drawing_id(const QJsonObject& params);

    Backend& backend_;
    bool can_change_;
    Limits limits_;
};

// The pieces the methods are made of; the tests use them too.

/// An object's number in the connection: text, as a number can lose its end in JavaScript.
[[nodiscard]] QString id_text(std::uint64_t id);
/// 0 when `value` is not one.
[[nodiscard]] std::uint64_t id_value(const QJsonValue& value);
[[nodiscard]] QJsonObject object_json(mc_doc& doc, std::uint64_t id);
/// The parts of an object that `objects.list` filters on, without making all of its JSON.
[[nodiscard]] QString object_type_name(mc_doc& doc, std::uint64_t id);
[[nodiscard]] QString object_layer_name(mc_doc& doc, std::uint64_t id);
[[nodiscard]] bool object_bounds(mc_doc& doc, std::uint64_t id, double box[4]);
[[nodiscard]] QJsonObject drawing_info(mc_doc& doc, const DrawingRef& ref);
[[nodiscard]] QJsonArray layers_json(mc_doc& doc);
[[nodiscard]] QJsonArray blocks_json(mc_doc& doc);

/// The ops of `edit` run on `work`. Throws RpcError (kBadOp) at the first that fails; `work` is
/// then not to be used. `labels` gets the names the ops gave.
struct EditOutcome {
    Changes changes;
    QJsonArray results; ///< for each op: {"op": n, "id"/"ids": ...}, in the numbers of `work`
    std::vector<std::pair<std::string, std::uint64_t>> labels;
    /// An object of the drawing that is now `second` in `work`.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> replaced;
};
[[nodiscard]] EditOutcome run_edit(mc_doc& work, const QJsonArray& ops, const Limits& limits);
/// Takes everything but `changes.created` out of `work`, so that what is left is the fragment to
/// place in the drawing.
void keep_only_created(mc_doc& work, const Changes& changes);
/// The drawing's contents as text for PasteDocumentCommand.
[[nodiscard]] std::string fragment_text(mc_doc& work);
/// Every object of `doc`, in draw order.
[[nodiscard]] std::vector<std::uint64_t> all_objects(mc_doc& doc);
/// A way to tell an object from the others when it comes back from the drawing under a number
/// of its own.
[[nodiscard]] std::string object_signature(mc_doc& doc, std::uint64_t id);

/// A drawing file as a Backend: what `musacad --mcp file.dxf` and the tests use.
class FileBackend final : public Backend {
public:
    /// Throws RpcError when the file cannot be read; "" is a new, empty drawing.
    explicit FileBackend(const std::string& path);
    [[nodiscard]] std::string mode() const override { return "file"; }
    [[nodiscard]] std::vector<DrawingRef> drawings() override;
    [[nodiscard]] DocPtr read(const std::string& drawing) override;
    [[nodiscard]] DocPtr working_copy(const std::string& drawing) override;
    std::vector<std::uint64_t> commit(const std::string& drawing, mc_doc& work, const Changes& changes) override;
    void save(const std::string& drawing, const std::string& path, const std::string& dxf_version) override;
    [[nodiscard]] bool changed() const noexcept { return changed_; }

private:
    DocPtr doc_;
    bool changed_ = false;
};

} // namespace musacad::live
