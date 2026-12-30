// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <cstddef>
#include <cstdint>
#include <exception>
#include <initializer_list>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace musacad::lisp {

// The data of the AutoLISP interpreter. A Value is 16 bytes: a kind and either the number
// itself or a pointer. Strings, lists, user functions and the handles the host gives out are
// reference counted. AutoLISP cannot change a list in place and has no closures, so data can
// never point back at itself and counting is enough (no garbage collector). Values are not
// thread safe: one interpreter and its values belong to one thread.

/// An error of the running program. `message` is what AutoLISP shows after "; error: " and what
/// `vl-catch-all-error-message` gives back. `note` is a second line only a person reads (for
/// example "Musa CAD does not have this AutoLISP function"); it is not part of the message.
class LispError : public std::exception {
public:
    explicit LispError(std::string message, std::string note = {})
        : message_(std::move(message)), note_(std::move(note)) {}
    [[nodiscard]] const char* what() const noexcept override { return message_.c_str(); }
    [[nodiscard]] const std::string& message() const noexcept { return message_; }
    [[nodiscard]] const std::string& note() const noexcept { return note_; }

private:
    std::string message_;
    std::string note_;
};

enum class Kind : std::uint8_t {
    Nil,     ///< nil: false, and the empty list
    Int,     ///< 32-bit integer
    Real,    ///< double
    Sym,     ///< symbol (never nil)
    Subr,    ///< built-in function
    // From here on the value points at a counted object.
    Str,
    Cons,
    Usubr,   ///< function made by defun or lambda
    Ename,   ///< entity name: opaque, given out by the host
    Pickset, ///< selection set: opaque, given out by the host
    File,    ///< open file: opaque, given out by the host
    Error,   ///< what vl-catch-all-apply returns after an error
};

struct Object {
    std::uint32_t refs = 1;
};

struct Symbol;
struct SubrInfo;
struct Cons;
struct Str;
struct Usubr;
struct Handle;
struct ErrorObj;

class Value {
public:
    Value() noexcept = default; ///< nil
    Value(const Value& o) noexcept : u_(o.u_), kind_(o.kind_) { retain(); }
    Value(Value&& o) noexcept : u_(o.u_), kind_(o.kind_) { o.kind_ = Kind::Nil; }
    Value& operator=(const Value& o) noexcept {
        if (this != &o) {
            Value tmp(o);
            swap(tmp);
        }
        return *this;
    }
    Value& operator=(Value&& o) noexcept {
        if (this != &o) {
            Value tmp(std::move(o));
            swap(tmp);
        }
        return *this;
    }
    ~Value() { release(); }

    void swap(Value& o) noexcept {
        std::swap(u_, o.u_);
        std::swap(kind_, o.kind_);
    }

    // Making values.
    [[nodiscard]] static Value integer(std::int32_t v) noexcept;
    [[nodiscard]] static Value real(double v) noexcept;
    [[nodiscard]] static Value symbol(Symbol* s) noexcept;
    [[nodiscard]] static Value subr(const SubrInfo* s) noexcept;
    [[nodiscard]] static Value string(std::string s);
    [[nodiscard]] static Value cons(Value car, Value cdr);
    [[nodiscard]] static Value usubr(std::unique_ptr<Usubr> u);
    /// A handle the host gives out: `kind` is Ename, Pickset or File; `id` means what the host
    /// wants it to.
    [[nodiscard]] static Value handle(Kind kind, std::uint64_t id);
    [[nodiscard]] static Value error_object(std::string message);
    /// T or nil.
    [[nodiscard]] static Value boolean(bool b, Symbol* t_symbol) noexcept;

    // Looking at values.
    [[nodiscard]] Kind kind() const noexcept { return kind_; }
    [[nodiscard]] bool is_nil() const noexcept { return kind_ == Kind::Nil; }
    [[nodiscard]] bool is_int() const noexcept { return kind_ == Kind::Int; }
    [[nodiscard]] bool is_real() const noexcept { return kind_ == Kind::Real; }
    [[nodiscard]] bool is_number() const noexcept { return kind_ == Kind::Int || kind_ == Kind::Real; }
    [[nodiscard]] bool is_symbol() const noexcept { return kind_ == Kind::Sym; }
    [[nodiscard]] bool is_string() const noexcept { return kind_ == Kind::Str; }
    [[nodiscard]] bool is_cons() const noexcept { return kind_ == Kind::Cons; }
    [[nodiscard]] bool is_list() const noexcept { return kind_ == Kind::Nil || kind_ == Kind::Cons; }
    [[nodiscard]] bool is_function() const noexcept { return kind_ == Kind::Subr || kind_ == Kind::Usubr; }
    [[nodiscard]] bool is_handle() const noexcept {
        return kind_ == Kind::Ename || kind_ == Kind::Pickset || kind_ == Kind::File;
    }

    [[nodiscard]] std::int32_t as_int() const noexcept { return u_.i; }
    [[nodiscard]] double as_real() const noexcept { return u_.d; }
    /// An Int or a Real as a double.
    [[nodiscard]] double number() const noexcept { return kind_ == Kind::Int ? static_cast<double>(u_.i) : u_.d; }
    [[nodiscard]] Symbol* as_symbol() const noexcept { return u_.sym; }
    [[nodiscard]] const SubrInfo* as_subr() const noexcept { return u_.subr; }
    [[nodiscard]] const std::string& as_string() const noexcept;
    [[nodiscard]] const Cons& as_cons() const noexcept;
    [[nodiscard]] const Usubr& as_usubr() const noexcept;
    [[nodiscard]] const std::string& error_message() const noexcept;
    [[nodiscard]] std::uint64_t handle_id() const noexcept;
    [[nodiscard]] const Value& car() const noexcept;
    [[nodiscard]] const Value& cdr() const noexcept;
    /// The object this value points at, or null for numbers, symbols and nil.
    [[nodiscard]] const Object* object() const noexcept { return kind_ >= Kind::Str ? u_.obj : nullptr; }
    /// True when both are the same thing: the same number, symbol or the same object (not just
    /// equal contents). This is `eq`.
    [[nodiscard]] bool same(const Value& o) const noexcept;
    /// Only for code that has just made a list and still holds the only reference to it.
    [[nodiscard]] Cons* fresh_cons() const noexcept;

private:
    void retain() noexcept {
        if (kind_ >= Kind::Str) {
            ++u_.obj->refs;
        }
    }
    void release() noexcept {
        if (kind_ >= Kind::Str && --u_.obj->refs == 0) {
            destroy_object(kind_, u_.obj);
        }
    }
    static void destroy_object(Kind k, Object* o) noexcept;

    union Payload {
        std::int32_t i;
        double d;
        Symbol* sym;
        const SubrInfo* subr;
        Object* obj;
    } u_{};
    Kind kind_ = Kind::Nil;
};

struct Cons : Object {
    Value car;
    Value cdr;
};
struct Str : Object {
    std::string s;
};
struct Handle : Object {
    std::uint64_t id = 0;
};
struct ErrorObj : Object {
    std::string message;
};
/// A function made by defun or lambda. There is no closure: the names in `params` and `locals`
/// are bound dynamically while it runs.
struct Usubr : Object {
    Symbol* name = nullptr; ///< what defun named it; null for a lambda
    std::vector<Symbol*> params;
    std::vector<Symbol*> locals;
    Value body; ///< list of forms
};

/// The special forms: handled by the evaluator itself, their arguments are not all evaluated.
enum class Special : std::uint8_t {
    None,
    Quote,
    Function,
    Setq,
    If,
    Cond,
    Progn,
    While,
    Repeat,
    Foreach,
    And,
    Or,
    Lambda,
    Defun,
};

/// A symbol is a name with one value. AutoLISP keeps variables and functions in the same slot: a
/// function is the value of its name. An unbound symbol and one set to nil are the same.
struct Symbol {
    std::string name; ///< upper case
    Value value;
    Special special = Special::None;
};

inline const std::string& Value::as_string() const noexcept { return static_cast<const Str*>(u_.obj)->s; }
inline const Cons& Value::as_cons() const noexcept { return *static_cast<const Cons*>(u_.obj); }
inline const Usubr& Value::as_usubr() const noexcept { return *static_cast<const Usubr*>(u_.obj); }
inline const std::string& Value::error_message() const noexcept {
    return static_cast<const ErrorObj*>(u_.obj)->message;
}
inline std::uint64_t Value::handle_id() const noexcept { return static_cast<const Handle*>(u_.obj)->id; }
inline const Value& Value::car() const noexcept { return static_cast<const Cons*>(u_.obj)->car; }
inline const Value& Value::cdr() const noexcept { return static_cast<const Cons*>(u_.obj)->cdr; }
inline Cons* Value::fresh_cons() const noexcept { return static_cast<Cons*>(u_.obj); }

/// All symbols of one interpreter. They live as long as the table does. Names are upper case: the
/// language does not tell upper and lower case apart.
class SymbolTable {
public:
    SymbolTable();
    SymbolTable(const SymbolTable&) = delete;
    SymbolTable& operator=(const SymbolTable&) = delete;

    /// The symbol with exactly this name (already upper case), made when new.
    Symbol* intern(std::string_view name);
    /// As intern, after changing ASCII letters to upper case.
    Symbol* intern_ci(std::string_view name);
    /// Null when there is no such symbol (the name must be upper case).
    [[nodiscard]] Symbol* find(std::string_view name) const;
    [[nodiscard]] Symbol* t() const noexcept { return t_; }
    /// The symbols known now, in no order.
    [[nodiscard]] std::vector<Symbol*> all() const;

private:
    struct Hash {
        using is_transparent = void;
        std::size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
    };
    struct Eq {
        using is_transparent = void;
        bool operator()(std::string_view a, std::string_view b) const noexcept { return a == b; }
    };
    std::unordered_map<std::string, std::unique_ptr<Symbol>, Hash, Eq> map_;
    Symbol* t_ = nullptr;
};

inline Value Value::boolean(bool b, Symbol* t_symbol) noexcept { return b ? symbol(t_symbol) : Value{}; }

// ---- lists ----

/// Builds a list from the front to the back.
class ListBuilder {
public:
    void push(Value v);
    /// The list made so far; the builder is empty afterwards.
    [[nodiscard]] Value take();
    /// The list made so far with `tail` as its last cdr (a dotted list when `tail` is not a list).
    [[nodiscard]] Value take_with_tail(Value tail);
    [[nodiscard]] bool empty() const noexcept { return head_.is_nil(); }

private:
    Value head_;
    Cons* last_ = nullptr;
};

[[nodiscard]] Value make_list(std::initializer_list<Value> items);
[[nodiscard]] Value make_list(std::span<const Value> items);
[[nodiscard]] Value reverse_list(const Value& list);
/// The number of items when `v` is a proper list (nil counts as empty), otherwise nothing.
[[nodiscard]] bool proper_length(const Value& v, std::size_t& n) noexcept;
/// The items of a proper list, or false.
[[nodiscard]] bool list_to_vector(const Value& v, std::vector<Value>& out);

// ---- comparing ----

/// AutoLISP `equal`: numbers within `fuzz` of each other (an integer and a real compare by
/// value), strings and symbols by content, lists item by item. Handles are equal when they are
/// the same one.
[[nodiscard]] bool values_equal(const Value& a, const Value& b, double fuzz = 0.0);

// ---- memory ----

/// Bytes held by lists and strings of this thread, counted by the allocator. While a limit is set
/// (the interpreter sets its own while it runs), making more than that throws
/// LispError "out of memory".
[[nodiscard]] std::size_t heap_bytes() noexcept;
void set_heap_limit(std::size_t bytes) noexcept; ///< 0: no limit

} // namespace musacad::lisp
