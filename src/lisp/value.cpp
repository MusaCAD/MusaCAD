// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/lisp/value.hpp"

#include <algorithm>
#include <cmath>

namespace musacad::lisp {

namespace {

thread_local std::size_t g_heap_bytes = 0;
thread_local std::size_t g_heap_limit = 0;

constexpr std::size_t kConsBytes = sizeof(Cons);
constexpr std::size_t kObjectOverhead = 32;

void account(std::size_t bytes) {
    g_heap_bytes += bytes;
    if (g_heap_limit != 0 && g_heap_bytes > g_heap_limit) {
        g_heap_bytes -= bytes;
        throw LispError("out of memory");
    }
}

void unaccount(std::size_t bytes) noexcept {
    g_heap_bytes = bytes > g_heap_bytes ? 0 : g_heap_bytes - bytes;
}

void delete_now(Kind k, Object* o) noexcept {
    switch (k) {
    case Kind::Str: {
        auto* s = static_cast<Str*>(o);
        unaccount(kObjectOverhead + s->s.capacity());
        delete s;
        break;
    }
    case Kind::Cons:
        unaccount(kConsBytes);
        delete static_cast<Cons*>(o);
        break;
    case Kind::Usubr:
        delete static_cast<Usubr*>(o);
        break;
    case Kind::Ename:
    case Kind::Pickset:
    case Kind::File:
        delete static_cast<Handle*>(o);
        break;
    case Kind::Error:
        delete static_cast<ErrorObj*>(o);
        break;
    default:
        break;
    }
}

} // namespace

std::size_t heap_bytes() noexcept { return g_heap_bytes; }
void set_heap_limit(std::size_t bytes) noexcept { g_heap_limit = bytes; }

// A long list is a chain of cells, and a list can be nested as deep as a program builds it. Freeing
// the cells one inside the other would use the native stack in step with the data, so the cells
// wait in a list and one loop frees them: the stack stays flat for any list.
void Value::destroy_object(Kind k, Object* o) noexcept {
    thread_local std::vector<std::pair<Kind, Object*>> pending;
    thread_local bool busy = false;
    pending.emplace_back(k, o);
    if (busy) {
        return;
    }
    busy = true;
    while (!pending.empty()) {
        const auto [kind, obj] = pending.back();
        pending.pop_back();
        delete_now(kind, obj);
    }
    busy = false;
}

Value Value::integer(std::int32_t v) noexcept {
    Value r;
    r.kind_ = Kind::Int;
    r.u_.i = v;
    return r;
}

Value Value::real(double v) noexcept {
    Value r;
    r.kind_ = Kind::Real;
    r.u_.d = v;
    return r;
}

Value Value::symbol(Symbol* s) noexcept {
    Value r;
    r.kind_ = Kind::Sym;
    r.u_.sym = s;
    return r;
}

Value Value::subr(const SubrInfo* s) noexcept {
    Value r;
    r.kind_ = Kind::Subr;
    r.u_.subr = s;
    return r;
}

Value Value::string(std::string s) {
    account(kObjectOverhead + s.capacity());
    auto* o = new Str;
    o->s = std::move(s);
    Value r;
    r.kind_ = Kind::Str;
    r.u_.obj = o;
    return r;
}

Value Value::cons(Value car, Value cdr) {
    account(kConsBytes);
    auto* o = new Cons;
    o->car = std::move(car);
    o->cdr = std::move(cdr);
    Value r;
    r.kind_ = Kind::Cons;
    r.u_.obj = o;
    return r;
}

Value Value::usubr(std::unique_ptr<Usubr> u) {
    Value r;
    r.kind_ = Kind::Usubr;
    r.u_.obj = u.release();
    return r;
}

Value Value::handle(Kind kind, std::uint64_t id) {
    auto* o = new Handle;
    o->id = id;
    Value r;
    r.kind_ = kind;
    r.u_.obj = o;
    return r;
}

Value Value::error_object(std::string message) {
    auto* o = new ErrorObj;
    o->message = std::move(message);
    Value r;
    r.kind_ = Kind::Error;
    r.u_.obj = o;
    return r;
}

bool Value::same(const Value& o) const noexcept {
    if (kind_ != o.kind_) {
        return false;
    }
    switch (kind_) {
    case Kind::Nil:
        return true;
    case Kind::Int:
        return u_.i == o.u_.i;
    case Kind::Real:
        return u_.d == o.u_.d;
    case Kind::Sym:
        return u_.sym == o.u_.sym;
    case Kind::Subr:
        return u_.subr == o.u_.subr;
    case Kind::Ename:
    case Kind::Pickset:
    case Kind::File:
        return handle_id() == o.handle_id();
    default:
        return u_.obj == o.u_.obj;
    }
}

// ---- symbols ----

SymbolTable::SymbolTable() {
    t_ = intern("T");
    t_->value = Value::symbol(t_);
}

Symbol* SymbolTable::intern(std::string_view name) {
    const auto it = map_.find(name);
    if (it != map_.end()) {
        return it->second.get();
    }
    auto sym = std::make_unique<Symbol>();
    sym->name = std::string(name);
    Symbol* raw = sym.get();
    map_.emplace(raw->name, std::move(sym));
    return raw;
}

Symbol* SymbolTable::intern_ci(std::string_view name) {
    std::string up(name);
    for (char& c : up) {
        if (c >= 'a' && c <= 'z') {
            c = static_cast<char>(c - 'a' + 'A');
        }
    }
    return intern(up);
}

Symbol* SymbolTable::find(std::string_view name) const {
    const auto it = map_.find(name);
    return it == map_.end() ? nullptr : it->second.get();
}

std::vector<Symbol*> SymbolTable::all() const {
    std::vector<Symbol*> out;
    out.reserve(map_.size());
    for (const auto& kv : map_) {
        out.push_back(kv.second.get());
    }
    return out;
}

// ---- lists ----

void ListBuilder::push(Value v) {
    Value cell = Value::cons(std::move(v), Value{});
    Cons* raw = cell.fresh_cons();
    if (last_ == nullptr) {
        head_ = std::move(cell);
    } else {
        last_->cdr = std::move(cell);
    }
    last_ = raw;
}

Value ListBuilder::take() {
    last_ = nullptr;
    return std::exchange(head_, Value{});
}

Value ListBuilder::take_with_tail(Value tail) {
    if (last_ == nullptr) {
        return tail;
    }
    last_->cdr = std::move(tail);
    last_ = nullptr;
    return std::exchange(head_, Value{});
}

Value make_list(std::initializer_list<Value> items) { return make_list(std::span<const Value>(items.begin(), items.size())); }

Value make_list(std::span<const Value> items) {
    ListBuilder b;
    for (const Value& v : items) {
        b.push(v);
    }
    return b.take();
}

Value reverse_list(const Value& list) {
    Value out;
    for (const Value* p = &list; p->is_cons(); p = &p->cdr()) {
        out = Value::cons(p->car(), std::move(out));
    }
    return out;
}

bool proper_length(const Value& v, std::size_t& n) noexcept {
    n = 0;
    const Value* p = &v;
    while (p->is_cons()) {
        ++n;
        p = &p->cdr();
    }
    return p->is_nil();
}

bool list_to_vector(const Value& v, std::vector<Value>& out) {
    const Value* p = &v;
    while (p->is_cons()) {
        out.push_back(p->car());
        p = &p->cdr();
    }
    return p->is_nil();
}

// ---- equal ----

namespace {

constexpr int kMaxEqualDepth = 2000;

bool equal_rec(const Value& a, const Value& b, double fuzz, int depth) {
    if (depth > kMaxEqualDepth) {
        throw LispError("stack overflow");
    }
    const Value* pa = &a;
    const Value* pb = &b;
    for (;;) {
        if (pa->is_number() && pb->is_number()) {
            if (pa->is_int() && pb->is_int()) {
                return pa->as_int() == pb->as_int();
            }
            return std::fabs(pa->number() - pb->number()) <= fuzz;
        }
        if (pa->kind() != pb->kind()) {
            return false;
        }
        switch (pa->kind()) {
        case Kind::Str:
            return pa->as_string() == pb->as_string();
        case Kind::Cons:
            if (pa->object() == pb->object()) {
                return true;
            }
            if (!equal_rec(pa->car(), pb->car(), fuzz, depth + 1)) {
                return false;
            }
            pa = &pa->cdr();
            pb = &pb->cdr();
            continue;
        case Kind::Usubr:
            return pa->object() == pb->object();
        default:
            return pa->same(*pb);
        }
    }
}

} // namespace

bool values_equal(const Value& a, const Value& b, double fuzz) { return equal_rec(a, b, fuzz, 0); }

} // namespace musacad::lisp
