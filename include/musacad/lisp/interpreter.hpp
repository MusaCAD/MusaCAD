// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "musacad/lisp/host.hpp"
#include "musacad/lisp/value.hpp"

namespace musacad::lisp {

class Interpreter;

using Args = std::span<const Value>;
using NativeFn = Value (*)(Interpreter&, Args);

/// Built-in functions that call back into the program (mapcar and the like) are run by the
/// evaluator itself, so that a `command` or `getpoint` inside them can still wait for the user.
enum class Op : std::uint8_t {
    None,
    Apply,
    Eval,
    MapCar,
    CatchApply,
    RemoveIf,
    RemoveIfNot,
    Some,
    Every,
    MemberIf,
    Load,
};

struct SubrInfo {
    const char* name;
    NativeFn fn;
    int min_args;
    int max_args; ///< -1: any number
    Op op;
};

struct Limits {
    /// Frames of the evaluator on its own stack (nested calls and forms). The native stack does
    /// not grow with them. Past this, the error "stack overflow".
    std::size_t max_frames = 100000;
    /// Evaluation steps for one start; 0 means no limit. Past it: "execution step limit exceeded".
    std::uint64_t max_steps = 0;
    /// Bytes of lists and strings; 0 means no limit. Past it: "out of memory".
    std::size_t max_memory = std::size_t{1} << 30;
    /// How deep a built-in may call back into the program without being able to wait for input
    /// (the predicate of vl-sort, for one).
    int max_nested = 32;
};

enum class Status {
    Idle,    ///< nothing started
    Running, ///< a step budget ran out: call run() again
    Waiting, ///< a host function needs the user: see pending(), then resume()
    Done,    ///< finished: result()
    Error,   ///< stopped by an error nobody caught: error_message()
};

/// A host function that is waiting for the user.
struct PendingCall {
    std::string name;
    std::vector<Value> args;
};

/// The AutoLISP interpreter: one set of global variables, one program running at a time. It is
/// built to be driven in steps: the evaluator keeps its own stack on the heap, so it can stop
/// at a prompt (`Waiting`) or after a time slice (`Running`) and go on later from the same
/// place, with no thread. All of it belongs to one thread, except request_cancel().
class Interpreter {
public:
    explicit Interpreter(Host& host, Limits limits = {});
    ~Interpreter();
    Interpreter(const Interpreter&) = delete;
    Interpreter& operator=(const Interpreter&) = delete;

    [[nodiscard]] Host& host() noexcept { return host_; }
    [[nodiscard]] SymbolTable& symbols() noexcept { return symbols_; }
    [[nodiscard]] const Limits& limits() const noexcept { return limits_; }

    // ---- running ----

    /// Reads every form of `source` and runs them one after the other, as a typed line or a
    /// loaded file. Starts at once and runs until done, waiting or an error (no step budget).
    Status eval_text(std::string_view source);
    /// As eval_text for one form already read.
    Status eval(const Value& form);
    /// Sets up the run without starting it; run() does.
    void begin_text(std::string_view source);
    void begin(const Value& form);
    /// Goes on for at most `max_steps` evaluation steps (0: until it stops by itself). Returns
    /// Running when the budget ran out.
    Status run(std::uint64_t max_steps = 0);
    /// The answer to the host function that is waiting. Runs on, as run(max_steps) does.
    Status resume(Value answer, std::uint64_t max_steps = 0);
    /// Makes the waiting host function fail with `message`.
    Status resume_error(std::string message, std::uint64_t max_steps = 0);
    /// Makes the waiting host function fail as Esc does: "Function cancelled".
    Status resume_cancel(std::uint64_t max_steps = 0);
    /// Throws away whatever is running; the global variables stay.
    void reset();
    /// May be called from another thread (a key press). The program stops with
    /// "Function cancelled" at its next step, and `*error*` runs.
    void request_cancel() noexcept { cancel_.store(true, std::memory_order_relaxed); }

    [[nodiscard]] Status status() const noexcept { return status_; }
    /// The value of the last form, after Done.
    [[nodiscard]] const Value& result() const noexcept { return result_; }
    /// After Error: the message without "; error: ".
    [[nodiscard]] const std::string& error_message() const noexcept { return error_message_; }
    [[nodiscard]] const std::string& error_note() const noexcept { return error_note_; }
    /// While Waiting.
    [[nodiscard]] const std::optional<PendingCall>& pending() const noexcept { return pending_; }
    /// Evaluation steps taken since the last begin.
    [[nodiscard]] std::uint64_t steps() const noexcept { return steps_total_; }

    // ---- variables ----

    [[nodiscard]] Value get(std::string_view name);
    void set(std::string_view name, Value value);
    [[nodiscard]] Value truth(bool b) noexcept { return Value::boolean(b, symbols_.t()); }

    // ---- for the built-in functions ----

    /// Adds a built-in function. Returns its symbol.
    Symbol* def(const char* name, NativeFn fn, int min_args, int max_args, Op op = Op::None);
    [[nodiscard]] const SubrInfo* current_subr() const noexcept { return current_subr_; }
    void write(std::string_view text) { host_.write(text); }
    /// Calls `fn` with `args` and waits for the answer, on the native stack: for the built-ins
    /// that need an answer in the middle of their work (vl-sort's predicate). The called code
    /// may not wait for the user. An error in it passes on as a LispError.
    Value call_nested(const Value& fn, std::span<const Value> args);
    /// Sends the call that is running to the host. A wait is arranged for the evaluator.
    Value forward_to_host(std::string_view name, Args args);
    /// `fn` as something that can be called: a symbol's function, or a quoted lambda made
    /// into one. Throws "no function definition: NAME" or "bad function: ...".
    Value resolve_function(const Value& fn);

private:
    struct Impl;
    friend struct Impl;

    Host& host_;
    Limits limits_;
    SymbolTable symbols_;
    std::deque<SubrInfo> subrs_;
    const SubrInfo* current_subr_ = nullptr;
    std::atomic<bool> cancel_{false};

    Status status_ = Status::Idle;
    Value result_;
    std::string error_message_;
    std::string error_note_;
    std::optional<PendingCall> pending_;
    std::uint64_t steps_total_ = 0;

    std::unique_ptr<Impl> impl_;
};

/// The text AutoLISP shows at the command line for the value of a typed expression: prin1 form;
/// a symbol with no name (what `(princ)` returns) shows nothing.
[[nodiscard]] std::string echo_text(const Value& v);

} // namespace musacad::lisp
