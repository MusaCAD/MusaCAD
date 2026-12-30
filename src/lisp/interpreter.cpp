// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/interpreter.hpp"

#include <algorithm>
#include <utility>

#include "builtins.hpp"
#include "musacad/lisp/printer.hpp"
#include "musacad/lisp/reader.hpp"

// The evaluator is a machine with its own stack: the frames of what is being evaluated are in a
// vector on the heap, not in the C++ call stack. Each step either evaluates the expression in
// `cur` or hands the value in `val` to the frame on top. Because all of the state is in plain
// data, the machine can stop between two steps (to wait for the user, or at the end of a time
// slice) and go on later; and a program that recurses deeply cannot overflow the native stack.

namespace musacad::lisp {

namespace {

enum class FK : std::uint8_t {
    Top,        // a: forms still to run; b: a read error to raise after them (string) or nil
    Call,       // a: the function; b: argument forms still to evaluate; the values are on vstack
    Body,       // a: forms still to run; c: the function (kept alive); bbase: bindings to undo
    Progn,      // a: forms still to run
    If,         // a: (then else)
    Cond,       // a: clauses still to try; b: the forms of the clause that matched; phase 1/2
    Setq,       // sym: the variable the value goes to; a: pairs still to do
    And,        // a: forms still to run
    Or,         // a: forms still to run
    While,      // a: the whole form; b: body forms still to run; phase 0: the test is running
    Repeat,     // a: body; b: body forms still to run; count: rounds still to start
    Foreach,    // sym; a: items still to do; b: body; c: body forms still to run; bbase
    Catch,      // vl-catch-all-apply: vbase and bbase say where to go back to
    MapCar,     // a: function; b: results (reversed); count: number of lists, held on vstack
    Filter,     // a: function; b: items after d; c: results (reversed); d: the cell being tested
    ErrHandler, // the user's *error* is running
};

struct Frame {
    FK kind = FK::Top;
    std::uint32_t phase = 0;
    std::int64_t count = 0;
    std::size_t vbase = 0;
    std::size_t bbase = 0;
    Symbol* sym = nullptr;
    Value a, b, c, d;
};

struct Binding {
    Symbol* sym;
    Value old;
};

const Value kNil;

const Value& car_of(const Value& v) { return v.is_cons() ? v.car() : kNil; }
const Value& cdr_of(const Value& v) { return v.is_cons() ? v.cdr() : kNil; }

enum class Pump { Finished, Budget, Waiting };

} // namespace

namespace {

/// The memory limit counts while this interpreter runs, not for other values of the thread.
struct HeapLimitScope {
    explicit HeapLimitScope(std::size_t bytes) noexcept { set_heap_limit(bytes); }
    ~HeapLimitScope() { set_heap_limit(0); }
    HeapLimitScope(const HeapLimitScope&) = delete;
    HeapLimitScope& operator=(const HeapLimitScope&) = delete;
};

} // namespace

struct Interpreter::Impl {
    explicit Impl(Interpreter& interp) : I(interp) {}

    Interpreter& I;
    std::vector<Frame> frames;
    std::vector<Value> vstack;
    std::vector<Binding> bindings;
    Value cur;
    Value val;
    bool eval_mode = false;
    bool active = false;
    bool waiting = false;
    bool wait_requested = false;
    bool in_error_handler = false;
    std::optional<LispError> terminal_error;
    std::optional<LispError> injected;
    int nested_depth = 0;
    Symbol* s_lambda = nullptr;
    Symbol* s_error = nullptr;

    // ---- small helpers ----

    void push_frame(Frame&& f) {
        if (frames.size() >= I.limits_.max_frames) {
            throw LispError("stack overflow");
        }
        frames.push_back(std::move(f));
    }

    void restore_bindings(std::size_t mark) {
        while (bindings.size() > mark) {
            Binding& b = bindings.back();
            b.sym->value = std::move(b.old);
            bindings.pop_back();
        }
    }

    void bind(Symbol* s, Value v) {
        bindings.push_back(Binding{s, std::move(s->value)});
        s->value = std::move(v);
    }

    void ret(Value v) {
        val = std::move(v);
        eval_mode = false;
    }

    void eval_next(const Value& expr) {
        cur = expr;
        eval_mode = true;
    }

    /// An expression that needs no frame: an atom or a quoted thing.
    bool eval_simple(const Value& e, Value& out) {
        switch (e.kind()) {
        case Kind::Sym:
            out = e.as_symbol()->value;
            return true;
        case Kind::Cons: {
            const Value& h = e.car();
            if (h.is_symbol() && h.as_symbol()->special == Special::Quote) {
                out = car_of(e.cdr());
                return true;
            }
            return false;
        }
        default:
            out = e;
            return true;
        }
    }

    bool is_lambda_form(const Value& v) const {
        return v.is_cons() && v.car().is_symbol() && v.car().as_symbol() == s_lambda;
    }

    Value make_usubr(const Value& params, const Value& body, Symbol* name) {
        auto u = std::make_unique<Usubr>();
        u->name = name;
        u->body = body;
        bool locals = false;
        for (const Value* p = &params; p->is_cons(); p = &p->cdr()) {
            const Value& s = p->car();
            if (!s.is_symbol()) {
                detail::bad_type("symbolp", s);
            }
            if (s.as_symbol()->name == "/") {
                locals = true;
                continue;
            }
            (locals ? u->locals : u->params).push_back(s.as_symbol());
        }
        return Value::usubr(std::move(u));
    }

    Value resolve(const Value& v) {
        switch (v.kind()) {
        case Kind::Subr:
        case Kind::Usubr:
            return v;
        case Kind::Sym: {
            const Value& sv = v.as_symbol()->value;
            if (sv.is_function()) {
                return sv;
            }
            if (sv.is_nil()) {
                throw LispError("no function definition: " + v.as_symbol()->name);
            }
            if (is_lambda_form(sv)) {
                return make_usubr(car_of(sv.cdr()), cdr_of(sv.cdr()), nullptr);
            }
            throw LispError("bad function: " + print_value(sv, true));
        }
        case Kind::Cons:
            if (is_lambda_form(v)) {
                return make_usubr(car_of(v.cdr()), cdr_of(v.cdr()), nullptr);
            }
            [[fallthrough]];
        default:
            throw LispError("bad function: " + print_value(v, true));
        }
    }

    // ---- errors ----

    bool terminate_with_error(const LispError& e) {
        frames.clear();
        vstack.clear();
        wait_requested = false;
        terminal_error = e;
        const Value handler = s_error->value;
        const bool callable = handler.is_function() || is_lambda_form(handler);
        if (!in_error_handler && callable) {
            in_error_handler = true;
            try {
                Value fn = resolve(handler);
                Frame f;
                f.kind = FK::ErrHandler;
                frames.push_back(std::move(f));
                vstack.push_back(Value::string(e.message()));
                call_function(fn, 0);
                return true;
            } catch (const LispError& e2) {
                frames.clear();
                vstack.clear();
                terminal_error = e2;
            }
        }
        std::string text = "; error: " + terminal_error->message() + "\n";
        if (!terminal_error->note().empty()) {
            text += terminal_error->note() + "\n";
        }
        I.host_.write(text);
        restore_bindings(0);
        return false;
    }

    /// Finds the vl-catch-all-apply that is to get the error. Returns false when the program is
    /// over; throws on to the native caller when this is a nested run.
    bool handle_error(const LispError& e, std::size_t stop) {
        for (std::size_t i = frames.size(); i > stop;) {
            --i;
            if (frames[i].kind == FK::Catch) {
                const std::size_t vb = frames[i].vbase;
                const std::size_t bb = frames[i].bbase;
                frames.erase(frames.begin() + static_cast<std::ptrdiff_t>(i), frames.end());
                vstack.resize(vb);
                restore_bindings(bb);
                wait_requested = false;
                ret(Value::error_object(e.message()));
                return true;
            }
        }
        if (stop > 0) {
            frames.erase(frames.begin() + static_cast<std::ptrdiff_t>(stop), frames.end());
            throw e;
        }
        return terminate_with_error(e);
    }

    // ---- calling ----

    void begin_call(const Value& fn, const Value& args) {
        Frame f;
        f.kind = FK::Call;
        f.a = fn;
        f.b = args;
        f.vbase = vstack.size();
        push_frame(std::move(f));
        advance_call();
    }

    void advance_call() {
        Frame& f = frames.back();
        while (f.b.is_cons()) {
            Value next = f.b.cdr();
            Value v;
            if (eval_simple(f.b.car(), v)) {
                vstack.push_back(std::move(v));
                f.b = std::move(next);
                continue;
            }
            cur = f.b.car();
            f.b = std::move(next);
            eval_mode = true;
            return;
        }
        Value fn = std::move(f.a);
        const std::size_t vb = f.vbase;
        frames.pop_back();
        call_function(fn, vb);
    }

    void call_function(const Value& fn, std::size_t argbase) {
        const std::size_t n = vstack.size() - argbase;
        if (fn.kind() == Kind::Subr) {
            const SubrInfo* s = fn.as_subr();
            if (static_cast<int>(n) < s->min_args) {
                throw LispError("too few arguments");
            }
            if (s->max_args >= 0 && static_cast<int>(n) > s->max_args) {
                throw LispError("too many arguments");
            }
            if (s->op != Op::None) {
                machine_op(s->op, argbase);
                return;
            }
            I.current_subr_ = s;
            Value r = s->fn(I, Args(vstack.data() + argbase, n));
            vstack.resize(argbase);
            ret(std::move(r));
            return;
        }
        if (fn.kind() != Kind::Usubr) {
            throw LispError("bad function: " + print_value(fn, true));
        }
        const Usubr& u = fn.as_usubr();
        if (n < u.params.size()) {
            throw LispError("too few arguments");
        }
        if (n > u.params.size()) {
            throw LispError("too many arguments");
        }
        if (frames.size() >= I.limits_.max_frames) {
            throw LispError("stack overflow");
        }
        Frame f;
        f.kind = FK::Body;
        f.bbase = bindings.size();
        f.a = u.body;
        f.c = fn;
        for (std::size_t i = 0; i < u.params.size(); ++i) {
            bind(u.params[i], std::move(vstack[argbase + i]));
        }
        for (Symbol* local : u.locals) {
            bind(local, Value{});
        }
        vstack.resize(argbase);
        frames.push_back(std::move(f));
        ret(Value{});
    }

    void machine_op(Op op, std::size_t argbase) {
        switch (op) {
        case Op::Apply: {
            Value fn = resolve(vstack[argbase]);
            Value lst = vstack[argbase + 1];
            detail::list_arg(lst);
            vstack.resize(argbase);
            for (const Value* p = &lst; p->is_cons(); p = &p->cdr()) {
                vstack.push_back(p->car());
            }
            call_function(fn, argbase);
            return;
        }
        case Op::Eval: {
            Value e = vstack[argbase];
            vstack.resize(argbase);
            eval_next(e);
            return;
        }
        case Op::CatchApply: {
            Value fnv = vstack[argbase];
            Value lst = vstack[argbase + 1];
            vstack.resize(argbase);
            Frame f;
            f.kind = FK::Catch;
            f.vbase = argbase;
            f.bbase = bindings.size();
            push_frame(std::move(f));
            Value fn = resolve(fnv);
            detail::list_arg(lst);
            for (const Value* p = &lst; p->is_cons(); p = &p->cdr()) {
                vstack.push_back(p->car());
            }
            call_function(fn, argbase);
            return;
        }
        case Op::MapCar: {
            Value fn = resolve(vstack[argbase]);
            vstack.erase(vstack.begin() + static_cast<std::ptrdiff_t>(argbase));
            const std::size_t lists = vstack.size() - argbase;
            for (std::size_t i = 0; i < lists; ++i) {
                detail::list_arg(vstack[argbase + i]);
            }
            Frame f;
            f.kind = FK::MapCar;
            f.a = std::move(fn);
            f.count = static_cast<std::int64_t>(lists);
            f.vbase = argbase;
            push_frame(std::move(f));
            ret(Value{});
            return;
        }
        case Op::RemoveIf:
        case Op::RemoveIfNot:
        case Op::Some:
        case Op::Every:
        case Op::MemberIf: {
            Value fn = resolve(vstack[argbase]);
            Value lst = vstack[argbase + 1];
            detail::list_arg(lst);
            vstack.resize(argbase);
            Frame f;
            f.kind = FK::Filter;
            f.a = std::move(fn);
            f.b = std::move(lst);
            f.count = static_cast<std::int64_t>(op);
            f.vbase = argbase;
            push_frame(std::move(f));
            ret(Value{});
            return;
        }
        case Op::Load: {
            const std::string name = detail::str_arg(vstack[argbase]);
            const bool has_fallback = vstack.size() - argbase > 1;
            Value fallback = has_fallback ? vstack[argbase + 1] : Value{};
            vstack.resize(argbase);
            std::optional<std::string> text;
            if (auto path = I.host_.find_file(name)) {
                text = I.host_.read_file(*path);
            }
            if (!text) {
                if (has_fallback) {
                    ret(std::move(fallback));
                    return;
                }
                throw LispError("LOAD failed: \"" + name + "\"");
            }
            push_forms(*text);
            ret(Value{});
            return;
        }
        case Op::None:
            break;
        }
    }

    /// Reads all forms of `text` and puts a Top frame that runs them.
    void push_forms(std::string_view text) {
        Reader reader(text, I.symbols_);
        ListBuilder forms;
        Value err;
        for (;;) {
            Value v;
            const ReadStatus st = reader.next(v);
            if (st == ReadStatus::Ok) {
                forms.push(std::move(v));
            } else {
                if (st == ReadStatus::Error) {
                    err = Value::string(reader.error());
                }
                break;
            }
        }
        Frame f;
        f.kind = FK::Top;
        f.a = forms.take();
        f.b = std::move(err);
        push_frame(std::move(f));
    }

    // ---- evaluating ----

    void do_eval() {
        Value e = std::move(cur);
        switch (e.kind()) {
        case Kind::Sym:
            ret(e.as_symbol()->value);
            return;
        case Kind::Cons:
            break;
        default:
            ret(std::move(e));
            return;
        }
        const Value& head = e.car();
        if (head.is_symbol()) {
            Symbol* s = head.as_symbol();
            if (s->special != Special::None) {
                special_form(s->special, e);
                return;
            }
            const Value& fv = s->value;
            if (fv.is_function()) {
                begin_call(fv, e.cdr());
                return;
            }
            if (fv.is_nil()) {
                throw LispError("no function definition: " + s->name);
            }
            if (is_lambda_form(fv)) {
                begin_call(resolve(fv), e.cdr());
                return;
            }
            throw LispError("bad function: " + print_value(fv, true));
        }
        if (is_lambda_form(head)) {
            begin_call(resolve(head), e.cdr());
            return;
        }
        if (head.is_function()) {
            begin_call(head, e.cdr());
            return;
        }
        throw LispError("bad function: " + print_value(head, true));
    }

    void setq_run(Value args, Value last) {
        while (args.is_cons()) {
            const Value name = args.car();
            const Value rest = args.cdr();
            if (!name.is_symbol()) {
                detail::bad_type("symbolp", name);
            }
            if (!rest.is_cons()) {
                throw LispError("too few arguments");
            }
            const Value expr = rest.car();
            Value after = rest.cdr();
            Value v;
            if (eval_simple(expr, v)) {
                name.as_symbol()->value = v;
                last = std::move(v);
                args = std::move(after);
                continue;
            }
            Frame f;
            f.kind = FK::Setq;
            f.sym = name.as_symbol();
            f.a = std::move(after);
            push_frame(std::move(f));
            eval_next(expr);
            return;
        }
        ret(std::move(last));
    }

    void special_form(Special sp, const Value& e) {
        const Value& args = e.cdr();
        switch (sp) {
        case Special::Quote:
            ret(car_of(args));
            return;
        case Special::Function: {
            const Value& arg = car_of(args);
            if (is_lambda_form(arg)) {
                ret(make_usubr(car_of(arg.cdr()), cdr_of(arg.cdr()), nullptr));
            } else {
                ret(arg);
            }
            return;
        }
        case Special::Lambda:
            ret(make_usubr(car_of(args), cdr_of(args), nullptr));
            return;
        case Special::Defun: {
            const Value& name = car_of(args);
            if (!name.is_symbol()) {
                detail::bad_type("symbolp", name);
            }
            Symbol* s = name.as_symbol();
            s->value = make_usubr(car_of(cdr_of(args)), cdr_of(cdr_of(args)), s);
            if (s->name.size() > 2 && s->name[0] == 'C' && s->name[1] == ':') {
                I.host_.command_defined(std::string_view(s->name).substr(2));
            }
            ret(name);
            return;
        }
        case Special::Setq:
            setq_run(args, Value{});
            return;
        case Special::Progn: {
            Frame f;
            f.kind = FK::Progn;
            f.a = args;
            push_frame(std::move(f));
            ret(Value{});
            return;
        }
        case Special::If: {
            if (!args.is_cons()) {
                throw LispError("too few arguments");
            }
            Value test;
            if (eval_simple(args.car(), test)) {
                if_branch(test, args.cdr());
                return;
            }
            Frame f;
            f.kind = FK::If;
            f.a = args.cdr();
            push_frame(std::move(f));
            eval_next(args.car());
            return;
        }
        case Special::Cond: {
            Frame f;
            f.kind = FK::Cond;
            f.a = args;
            push_frame(std::move(f));
            cond_next();
            return;
        }
        case Special::While: {
            if (!args.is_cons()) {
                throw LispError("too few arguments");
            }
            Frame f;
            f.kind = FK::While;
            f.a = e;
            push_frame(std::move(f));
            eval_next(args.car());
            return;
        }
        case Special::Repeat: {
            if (!args.is_cons()) {
                throw LispError("too few arguments");
            }
            Frame f;
            f.kind = FK::Repeat;
            f.a = args.cdr();
            push_frame(std::move(f));
            eval_next(args.car());
            return;
        }
        case Special::Foreach: {
            const Value& name = car_of(args);
            if (!name.is_symbol()) {
                detail::bad_type("symbolp", name);
            }
            if (!cdr_of(args).is_cons()) {
                throw LispError("too few arguments");
            }
            Frame f;
            f.kind = FK::Foreach;
            f.sym = name.as_symbol();
            f.b = cdr_of(cdr_of(args));
            push_frame(std::move(f));
            eval_next(car_of(cdr_of(args)));
            return;
        }
        case Special::And: {
            Frame f;
            f.kind = FK::And;
            f.a = args;
            push_frame(std::move(f));
            ret(I.truth(true));
            return;
        }
        case Special::Or: {
            Frame f;
            f.kind = FK::Or;
            f.a = args;
            push_frame(std::move(f));
            ret(Value{});
            return;
        }
        case Special::None:
            break;
        }
    }

    /// `branches` is (then else): the test value decides.
    void if_branch(const Value& test, const Value& branches) {
        if (!branches.is_cons()) {
            throw LispError("too few arguments");
        }
        if (!test.is_nil()) {
            eval_next(branches.car());
        } else if (cdr_of(branches).is_cons()) {
            eval_next(branches.cdr().car());
        } else {
            ret(Value{});
        }
    }

    void cond_next() {
        Frame& f = frames.back();
        while (f.a.is_cons()) {
            Value clause = f.a.car();
            Value rest = f.a.cdr();
            f.a = std::move(rest);
            if (!clause.is_cons()) {
                continue;
            }
            f.b = clause.cdr();
            f.phase = 1;
            eval_next(clause.car());
            return;
        }
        frames.pop_back();
        ret(Value{});
    }

    void foreach_next() {
        Frame& f = frames.back();
        for (;;) {
            if (f.c.is_cons()) {
                Value next = f.c.cdr();
                cur = f.c.car();
                f.c = std::move(next);
                eval_mode = true;
                return;
            }
            if (!f.a.is_cons()) {
                restore_bindings(f.bbase);
                frames.pop_back();
                return; // val keeps the value of the last form
            }
            Value rest = f.a.cdr();
            f.sym->value = f.a.car();
            f.a = std::move(rest);
            f.c = f.b;
        }
    }

    void filter_step() {
        Frame& f = frames.back();
        const auto op = static_cast<Op>(f.count);
        if (f.b.is_cons()) {
            Value cell = f.b;
            Value rest = f.b.cdr();
            f.d = cell;
            f.b = std::move(rest);
            f.phase = 1;
            Value fn = f.a;
            const std::size_t vb = f.vbase;
            vstack.resize(vb);
            vstack.push_back(cell.car());
            call_function(fn, vb);
            return;
        }
        Value result;
        switch (op) {
        case Op::RemoveIf:
        case Op::RemoveIfNot:
            result = reverse_list(f.c);
            break;
        case Op::Every:
            result = I.truth(true);
            break;
        default:
            break;
        }
        frames.pop_back();
        ret(std::move(result));
    }

    void do_return() {
        Frame& f = frames.back();
        switch (f.kind) {
        case FK::Top:
            if (f.a.is_cons()) {
                Value next = f.a.cdr();
                cur = f.a.car();
                f.a = std::move(next);
                eval_mode = true;
                return;
            }
            if (f.b.is_string()) {
                const std::string message = f.b.as_string();
                frames.pop_back();
                throw LispError(message);
            }
            frames.pop_back();
            return;
        case FK::Call:
            vstack.push_back(std::move(val));
            advance_call();
            return;
        case FK::Body:
            if (f.a.is_cons()) {
                Value next = f.a.cdr();
                cur = f.a.car();
                f.a = std::move(next);
                eval_mode = true;
                return;
            }
            restore_bindings(f.bbase);
            frames.pop_back();
            return;
        case FK::Progn:
            if (f.a.is_cons()) {
                Value form = f.a.car();
                Value next = f.a.cdr();
                if (next.is_cons()) {
                    f.a = std::move(next);
                } else {
                    frames.pop_back(); // the last form is a tail position
                }
                eval_next(form);
                return;
            }
            frames.pop_back();
            return;
        case FK::If: {
            Value branches = std::move(f.a);
            frames.pop_back();
            if_branch(val, branches);
            return;
        }
        case FK::Cond:
            if (f.phase == 1) {
                if (val.is_nil()) {
                    cond_next();
                    return;
                }
                if (!f.b.is_cons()) {
                    frames.pop_back(); // a clause with only a test gives the test's value
                    return;
                }
                f.phase = 2;
            }
            if (f.b.is_cons()) {
                Value next = f.b.cdr();
                cur = f.b.car();
                f.b = std::move(next);
                eval_mode = true;
                return;
            }
            frames.pop_back();
            return;
        case FK::Setq: {
            Symbol* s = f.sym;
            Value after = std::move(f.a);
            s->value = val;
            frames.pop_back();
            setq_run(std::move(after), val);
            return;
        }
        case FK::And:
            if (val.is_nil()) {
                frames.pop_back();
                return;
            }
            if (f.a.is_cons()) {
                Value next = f.a.cdr();
                cur = f.a.car();
                f.a = std::move(next);
                eval_mode = true;
                return;
            }
            frames.pop_back();
            ret(I.truth(true));
            return;
        case FK::Or:
            if (!val.is_nil()) {
                frames.pop_back();
                ret(I.truth(true));
                return;
            }
            if (f.a.is_cons()) {
                Value next = f.a.cdr();
                cur = f.a.car();
                f.a = std::move(next);
                eval_mode = true;
                return;
            }
            frames.pop_back();
            return;
        case FK::While:
            if (f.phase == 0) {
                if (val.is_nil()) {
                    frames.pop_back();
                    return;
                }
                f.phase = 1;
                f.b = cdr_of(f.a.cdr());
            }
            if (f.b.is_cons()) {
                Value next = f.b.cdr();
                cur = f.b.car();
                f.b = std::move(next);
                eval_mode = true;
                return;
            }
            f.phase = 0;
            eval_next(car_of(f.a.cdr()));
            return;
        case FK::Repeat:
            if (f.phase == 0) {
                if (!val.is_int()) {
                    detail::bad_type("fixnump", val);
                }
                f.count = val.as_int();
                f.phase = 1;
                f.b = Value{};
                val = Value{};
            }
            if (f.b.is_cons()) {
                Value next = f.b.cdr();
                cur = f.b.car();
                f.b = std::move(next);
                eval_mode = true;
                return;
            }
            if (f.count <= 0 || !f.a.is_cons()) {
                const bool empty_body = !f.a.is_cons();
                frames.pop_back();
                if (empty_body) {
                    ret(Value{});
                }
                return;
            }
            --f.count;
            f.b = f.a.cdr();
            eval_next(f.a.car());
            return;
        case FK::Foreach:
            if (f.phase == 0) {
                if (!val.is_list()) {
                    detail::bad_type("listp", val);
                }
                f.a = std::move(val);
                f.phase = 1;
                f.bbase = bindings.size();
                bindings.push_back(Binding{f.sym, f.sym->value});
                val = Value{};
            }
            foreach_next();
            return;
        case FK::Catch:
            frames.pop_back();
            return;
        case FK::MapCar: {
            if (f.phase == 1) {
                f.b = Value::cons(std::move(val), std::move(f.b));
            }
            f.phase = 1;
            const auto lists = static_cast<std::size_t>(f.count);
            const std::size_t vb = f.vbase;
            vstack.resize(vb + lists);
            bool all = true;
            for (std::size_t i = 0; i < lists; ++i) {
                if (!vstack[vb + i].is_cons()) {
                    all = false;
                    break;
                }
            }
            if (!all) {
                Value result = reverse_list(f.b);
                vstack.resize(vb);
                frames.pop_back();
                ret(std::move(result));
                return;
            }
            Value fn = f.a;
            for (std::size_t i = 0; i < lists; ++i) {
                Value cell = vstack[vb + i];
                vstack.push_back(cell.car());
                vstack[vb + i] = cell.cdr();
            }
            call_function(fn, vb + lists);
            return;
        }
        case FK::Filter: {
            if (f.phase == 1) {
                const auto op = static_cast<Op>(f.count);
                const bool yes = !val.is_nil();
                f.phase = 0;
                switch (op) {
                case Op::RemoveIf:
                    if (!yes) {
                        f.c = Value::cons(f.d.car(), std::move(f.c));
                    }
                    break;
                case Op::RemoveIfNot:
                    if (yes) {
                        f.c = Value::cons(f.d.car(), std::move(f.c));
                    }
                    break;
                case Op::Some:
                    if (yes) {
                        frames.pop_back();
                        return; // val is the first true answer
                    }
                    break;
                case Op::Every:
                    if (!yes) {
                        frames.pop_back();
                        ret(Value{});
                        return;
                    }
                    break;
                case Op::MemberIf:
                    if (yes) {
                        Value cell = std::move(f.d);
                        frames.pop_back();
                        ret(std::move(cell));
                        return;
                    }
                    break;
                default:
                    break;
                }
            }
            filter_step();
            return;
        }
        case FK::ErrHandler:
            restore_bindings(0);
            frames.pop_back();
            return;
        }
    }

    // ---- the loop ----

    void check_limits() {
        if (I.cancel_.exchange(false)) {
            throw LispError("Function cancelled");
        }
        if (I.limits_.max_steps != 0 && I.steps_total_ > I.limits_.max_steps) {
            throw LispError("execution step limit exceeded");
        }
    }

    Pump pump(std::size_t stop, std::uint64_t budget, bool may_yield) {
        std::uint64_t used = 0;
        for (;;) {
            if (waiting) {
                return Pump::Waiting;
            }
            if (!eval_mode && frames.size() == stop && !injected) {
                return Pump::Finished;
            }
            if (may_yield && budget != 0 && used >= budget) {
                return Pump::Budget;
            }
            ++used;
            ++I.steps_total_;
            try {
                if (injected) {
                    LispError e = std::move(*injected);
                    injected.reset();
                    throw e;
                }
                if ((I.steps_total_ & 0xFF) == 0) {
                    check_limits();
                }
                if (eval_mode) {
                    do_eval();
                } else {
                    do_return();
                }
                if (wait_requested) {
                    wait_requested = false;
                    waiting = true;
                }
            } catch (const LispError& e) {
                if (!handle_error(e, stop)) {
                    return Pump::Finished;
                }
            }
        }
    }

    void clear() {
        frames.clear();
        vstack.clear();
        restore_bindings(0);
        cur = Value{};
        val = Value{};
        eval_mode = false;
        active = false;
        waiting = false;
        wait_requested = false;
        in_error_handler = false;
        terminal_error.reset();
        injected.reset();
        nested_depth = 0;
    }
};

// ---- Interpreter ----

Interpreter::Interpreter(Host& host, Limits limits) : host_(host), limits_(limits), impl_(std::make_unique<Impl>(*this)) {
    struct SpecialName {
        const char* name;
        Special special;
    };
    static constexpr SpecialName kSpecials[] = {
        {"QUOTE", Special::Quote}, {"FUNCTION", Special::Function}, {"SETQ", Special::Setq},
        {"IF", Special::If},       {"COND", Special::Cond},         {"PROGN", Special::Progn},
        {"WHILE", Special::While}, {"REPEAT", Special::Repeat},     {"FOREACH", Special::Foreach},
        {"AND", Special::And},     {"OR", Special::Or},             {"LAMBDA", Special::Lambda},
        {"DEFUN", Special::Defun},
    };
    for (const auto& s : kSpecials) {
        symbols_.intern(s.name)->special = s.special;
    }
    impl_->s_lambda = symbols_.intern("LAMBDA");
    impl_->s_error = symbols_.intern("*ERROR*");

    detail::register_math(*this);
    detail::register_lists(*this);
    detail::register_strings(*this);
    detail::register_symbols(*this);
    detail::register_output(*this);
    detail::register_geometry(*this);
    detail::register_units(*this);
    detail::register_host_functions(*this);
}

Interpreter::~Interpreter() {
    // Values hold pointers into the symbol table: let go of them first.
    impl_->clear();
    for (Symbol* s : symbols_.all()) {
        s->value = Value{};
    }
}

Symbol* Interpreter::def(const char* name, NativeFn fn, int min_args, int max_args, Op op) {
    subrs_.push_back(SubrInfo{name, fn, min_args, max_args, op});
    Symbol* s = symbols_.intern_ci(name);
    s->value = Value::subr(&subrs_.back());
    return s;
}

Value Interpreter::get(std::string_view name) { return symbols_.intern_ci(name)->value; }

void Interpreter::set(std::string_view name, Value value) { symbols_.intern_ci(name)->value = std::move(value); }

Value Interpreter::resolve_function(const Value& fn) { return impl_->resolve(fn); }

Value Interpreter::forward_to_host(std::string_view name, Args args) {
    HostResult r = host_.call(name, args);
    switch (r.type) {
    case HostResult::Type::Done:
        return std::move(r.value);
    case HostResult::Type::Error:
        throw LispError(r.message);
    case HostResult::Type::Unsupported: {
        std::string up(name);
        for (char& c : up) {
            if (c >= 'a' && c <= 'z') {
                c = static_cast<char>(c - 'a' + 'A');
            }
        }
        throw LispError("no function definition: " + up, "Musa CAD does not have this AutoLISP function yet.");
    }
    case HostResult::Type::Wait:
        if (impl_->nested_depth > 0) {
            throw LispError("input is not allowed here");
        }
        pending_ = PendingCall{std::string(name), std::vector<Value>(args.begin(), args.end())};
        impl_->wait_requested = true;
        return Value{};
    }
    return Value{};
}

Value Interpreter::call_nested(const Value& fn, std::span<const Value> args) {
    Impl& m = *impl_;
    if (m.nested_depth >= limits_.max_nested) {
        throw LispError("stack overflow");
    }
    ++m.nested_depth;
    // The built-in that asks holds a view of its arguments on vstack: move that vector aside and
    // work on a new one, so the view stays where it is.
    std::vector<Value> saved_stack = std::move(m.vstack);
    m.vstack.clear();
    Value saved_cur = std::move(m.cur);
    Value saved_val = std::move(m.val);
    const bool saved_mode = m.eval_mode;
    const SubrInfo* saved_subr = current_subr_;
    const std::size_t base = m.frames.size();
    const std::size_t bmark = m.bindings.size();
    const auto restore = [&] {
        m.vstack = std::move(saved_stack);
        m.cur = std::move(saved_cur);
        m.eval_mode = saved_mode;
        current_subr_ = saved_subr;
        --m.nested_depth;
    };
    Value result;
    try {
        Value f = m.resolve(fn);
        for (const Value& a : args) {
            m.vstack.push_back(a);
        }
        m.eval_mode = false;
        m.call_function(f, 0);
        m.pump(base, 0, false);
        result = std::move(m.val);
    } catch (...) {
        m.frames.resize(std::min(m.frames.size(), base));
        m.restore_bindings(bmark);
        m.val = std::move(saved_val);
        restore();
        throw;
    }
    m.val = std::move(saved_val);
    restore();
    return result;
}

void Interpreter::begin_text(std::string_view source) {
    reset();
    cancel_.store(false, std::memory_order_relaxed);
    const HeapLimitScope scope(limits_.max_memory);
    Impl& m = *impl_;
    status_ = Status::Running;
    steps_total_ = 0;
    m.active = true;
    try {
        m.push_forms(source);
    } catch (const LispError& e) {
        m.active = false;
        status_ = Status::Error;
        error_message_ = e.message();
        error_note_ = e.note();
        return;
    }
    m.eval_mode = false;
}

void Interpreter::begin(const Value& form) {
    reset();
    cancel_.store(false, std::memory_order_relaxed);
    const HeapLimitScope scope(limits_.max_memory);
    Impl& m = *impl_;
    status_ = Status::Running;
    steps_total_ = 0;
    m.active = true;
    Frame f;
    f.kind = FK::Top;
    f.a = Value::cons(form, Value{});
    m.frames.push_back(std::move(f));
    m.eval_mode = false;
}

Status Interpreter::run(std::uint64_t max_steps) {
    Impl& m = *impl_;
    if (!m.active) {
        return status_;
    }
    if (m.waiting) {
        return status_ = Status::Waiting;
    }
    const HeapLimitScope scope(limits_.max_memory);
    switch (m.pump(0, max_steps, true)) {
    case Pump::Budget:
        return status_ = Status::Running;
    case Pump::Waiting:
        return status_ = Status::Waiting;
    case Pump::Finished:
        break;
    }
    m.active = false;
    pending_.reset();
    if (m.terminal_error) {
        status_ = Status::Error;
        error_message_ = m.terminal_error->message();
        error_note_ = m.terminal_error->note();
        result_ = Value{};
    } else {
        status_ = Status::Done;
        result_ = std::move(m.val);
        m.restore_bindings(0);
    }
    m.frames.clear();
    m.vstack.clear();
    return status_;
}

Status Interpreter::eval_text(std::string_view source) {
    begin_text(source);
    return status_ == Status::Error ? status_ : run(0);
}

Status Interpreter::eval(const Value& form) {
    begin(form);
    return run(0);
}

Status Interpreter::resume(Value answer, std::uint64_t max_steps) {
    Impl& m = *impl_;
    if (status_ != Status::Waiting || !m.waiting) {
        return status_;
    }
    m.waiting = false;
    pending_.reset();
    m.ret(std::move(answer));
    return run(max_steps);
}

Status Interpreter::resume_error(std::string message, std::uint64_t max_steps) {
    Impl& m = *impl_;
    if (status_ != Status::Waiting || !m.waiting) {
        return status_;
    }
    m.waiting = false;
    pending_.reset();
    m.injected = LispError(std::move(message));
    return run(max_steps);
}

Status Interpreter::resume_cancel(std::uint64_t max_steps) { return resume_error("Function cancelled", max_steps); }

void Interpreter::reset() {
    impl_->clear();
    pending_.reset();
    error_message_.clear();
    error_note_.clear();
    result_ = Value{};
    status_ = Status::Idle;
}

std::string echo_text(const Value& v) {
    if (v.is_symbol() && v.as_symbol()->name.empty()) {
        return {};
    }
    return print_value(v, true);
}

} // namespace musacad::lisp
