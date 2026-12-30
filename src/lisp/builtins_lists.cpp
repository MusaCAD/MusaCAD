// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// List functions. Reference: Autodesk "AutoLISP Reference" (List-Handling Functions).

#include <algorithm>
#include <cmath>
#include <cstring>
#include <deque>

#include "builtins.hpp"

namespace musacad::lisp::detail {

namespace {

constexpr int kMaxSubstDepth = 2000;

Value fn_car(Interpreter&, Args a) { return list_arg(a[0]).is_cons() ? a[0].car() : Value{}; }
Value fn_cdr(Interpreter&, Args a) { return list_arg(a[0]).is_cons() ? a[0].cdr() : Value{}; }

// caar, cadr, cddr ... up to four letters. Applied from the last letter to the first.
Value fn_cxr(Interpreter& I, Args a) {
    const char* name = I.current_subr()->name;
    const std::size_t len = std::strlen(name);
    Value v = a[0];
    for (std::size_t i = len - 1; i-- > 1;) { // the letters between the c and the r, last first
        list_arg(v);
        Value next = v.is_cons() ? (name[i] == 'a' ? v.car() : v.cdr()) : Value{};
        v = std::move(next);
    }
    return v;
}

Value fn_cons(Interpreter&, Args a) { return Value::cons(a[0], a[1]); }
Value fn_list(Interpreter&, Args a) { return make_list(a); }

Value fn_append(Interpreter&, Args a) {
    if (a.empty()) {
        return Value{};
    }
    ListBuilder b;
    for (std::size_t k = 0; k + 1 < a.size(); ++k) {
        list_arg(a[k]);
        for (const Value* p = &a[k]; p->is_cons(); p = &p->cdr()) {
            b.push(p->car());
        }
    }
    return b.take_with_tail(a.back());
}

Value fn_reverse(Interpreter&, Args a) { return reverse_list(list_arg(a[0])); }

Value fn_length(Interpreter&, Args a) {
    std::size_t n = 0;
    list_arg(a[0]);
    if (!proper_length(a[0], n)) {
        bad_type("listp", a[0]);
    }
    return Value::integer(static_cast<std::int32_t>(n));
}

Value fn_nth(Interpreter&, Args a) {
    const std::int32_t n = int_arg(a[0]);
    list_arg(a[1]);
    if (n < 0) {
        return Value{};
    }
    const Value* p = &a[1];
    for (std::int32_t i = 0; i < n && p->is_cons(); ++i) {
        p = &p->cdr();
    }
    return p->is_cons() ? p->car() : Value{};
}

Value fn_last(Interpreter&, Args a) {
    list_arg(a[0]);
    const Value* p = &a[0];
    while (p->is_cons() && p->cdr().is_cons()) {
        p = &p->cdr();
    }
    return p->is_cons() ? p->car() : Value{};
}

Value fn_member(Interpreter&, Args a) {
    list_arg(a[1]);
    for (const Value* p = &a[1]; p->is_cons(); p = &p->cdr()) {
        if (values_equal(a[0], p->car())) {
            return *p;
        }
    }
    return Value{};
}

Value fn_assoc(Interpreter&, Args a) {
    list_arg(a[1]);
    for (const Value* p = &a[1]; p->is_cons(); p = &p->cdr()) {
        const Value& item = p->car();
        if (item.is_cons() && values_equal(a[0], item.car())) {
            return item;
        }
    }
    return Value{};
}

Value subst_rec(const Value& new_item, const Value& old_item, const Value& list, int depth) {
    if (depth > kMaxSubstDepth) {
        throw LispError("stack overflow");
    }
    if (values_equal(list, old_item)) {
        return new_item;
    }
    if (!list.is_cons()) {
        return list;
    }
    ListBuilder b;
    const Value* p = &list;
    for (; p->is_cons(); p = &p->cdr()) {
        const Value& item = p->car();
        if (values_equal(item, old_item)) {
            b.push(new_item);
        } else if (item.is_cons()) {
            b.push(subst_rec(new_item, old_item, item, depth + 1));
        } else {
            b.push(item);
        }
    }
    return b.take_with_tail(values_equal(*p, old_item) && !p->is_nil() ? new_item : *p);
}

// (subst new old list): every item equal to `old` is replaced, in the sublists too.
Value fn_subst(Interpreter&, Args a) { return subst_rec(a[0], a[1], list_arg(a[2]), 0); }

Value fn_vl_remove(Interpreter&, Args a) {
    list_arg(a[1]);
    ListBuilder b;
    for (const Value* p = &a[1]; p->is_cons(); p = &p->cdr()) {
        if (!values_equal(a[0], p->car())) {
            b.push(p->car());
        }
    }
    return b.take();
}

Value fn_vl_position(Interpreter&, Args a) {
    list_arg(a[1]);
    std::int32_t i = 0;
    for (const Value* p = &a[1]; p->is_cons(); p = &p->cdr(), ++i) {
        if (values_equal(a[0], p->car())) {
            return Value::integer(i);
        }
    }
    return Value{};
}

Value fn_vl_list_star(Interpreter&, Args a) {
    ListBuilder b;
    for (std::size_t k = 0; k + 1 < a.size(); ++k) {
        b.push(a[k]);
    }
    return b.take_with_tail(a.back());
}

Value fn_vl_list_length(Interpreter&, Args a) {
    std::size_t n = 0;
    if (!a[0].is_list() || !proper_length(a[0], n)) {
        return Value{}; // not a proper list: nil (Autodesk: dotted lists give nil)
    }
    return Value::integer(static_cast<std::int32_t>(n));
}

// eq: the very same object. Numbers and symbols that look alike are the same; two strings or
// lists made separately are not. (AutoLISP says two reals are never eq; here equal reals are.)
Value fn_eq(Interpreter& I, Args a) { return I.truth(a[0].same(a[1])); }

// (equal a b [fuzz]): reals within `fuzz` of each other are equal, also inside lists.
Value fn_equal(Interpreter& I, Args a) {
    const double fuzz = a.size() > 2 ? std::fabs(num_arg(a[2])) : 0.0;
    return I.truth(values_equal(a[0], a[1], fuzz));
}

Value fn_vl_consp(Interpreter& I, Args a) { return I.truth(a[0].is_cons()); }
Value fn_listp(Interpreter& I, Args a) { return I.truth(a[0].is_list()); }
Value fn_atom(Interpreter& I, Args a) { return I.truth(!a[0].is_cons()); }
Value fn_null(Interpreter& I, Args a) { return I.truth(a[0].is_nil()); }

// ---- sorting ----

struct Sorter {
    Interpreter& interp;
    const Value& pred;

    bool less(const Value& x, const Value& y) {
        const Value args[2] = {x, y};
        return !interp.call_nested(pred, std::span<const Value>(args, 2)).is_nil();
    }

    // Merge sort, stable. A predicate that does not order consistently (<= for one) cannot make it
    // read or write out of bounds, which std::sort cannot promise.
    void sort(std::vector<std::size_t>& idx, const std::vector<Value>& items) {
        std::vector<std::size_t> tmp(idx.size());
        merge_sort(idx, tmp, 0, idx.size(), items);
    }

    void merge_sort(std::vector<std::size_t>& idx, std::vector<std::size_t>& tmp, std::size_t lo, std::size_t hi,
                    const std::vector<Value>& items) {
        if (hi - lo < 2) {
            return;
        }
        const std::size_t mid = lo + (hi - lo) / 2;
        merge_sort(idx, tmp, lo, mid, items);
        merge_sort(idx, tmp, mid, hi, items);
        std::size_t i = lo;
        std::size_t j = mid;
        std::size_t k = lo;
        while (i < mid && j < hi) {
            if (less(items[idx[j]], items[idx[i]])) {
                tmp[k++] = idx[j++];
            } else {
                tmp[k++] = idx[i++];
            }
        }
        while (i < mid) {
            tmp[k++] = idx[i++];
        }
        while (j < hi) {
            tmp[k++] = idx[j++];
        }
        std::copy(tmp.begin() + static_cast<std::ptrdiff_t>(lo), tmp.begin() + static_cast<std::ptrdiff_t>(hi),
                  idx.begin() + static_cast<std::ptrdiff_t>(lo));
    }
};

// (vl-sort list less-p). As in AutoLISP, an item that is neither less than its neighbour nor
// greater than it is dropped, so (vl-sort '(3 1 3) '<) is (1 3) and with <= it keeps both.
Value fn_vl_sort(Interpreter& I, Args a) {
    const std::vector<Value> args(a.begin(), a.end()); // call_nested may move the argument stack
    std::vector<Value> items;
    if (!list_to_vector(args[0], items)) {
        bad_type("listp", args[0]);
    }
    Sorter s{I, args[1]};
    std::vector<std::size_t> idx(items.size());
    for (std::size_t k = 0; k < idx.size(); ++k) {
        idx[k] = k;
    }
    s.sort(idx, items);
    ListBuilder b;
    for (std::size_t k = 0; k < idx.size(); ++k) {
        if (k > 0) {
            const Value& prev = items[idx[k - 1]];
            const Value& cur = items[idx[k]];
            if (!s.less(prev, cur) && !s.less(cur, prev)) {
                continue;
            }
        }
        b.push(items[idx[k]]);
    }
    return b.take();
}

// (vl-sort-i list less-p): the positions of the items in sorted order.
Value fn_vl_sort_i(Interpreter& I, Args a) {
    const std::vector<Value> args(a.begin(), a.end());
    std::vector<Value> items;
    if (!list_to_vector(args[0], items)) {
        bad_type("listp", args[0]);
    }
    Sorter s{I, args[1]};
    std::vector<std::size_t> idx(items.size());
    for (std::size_t k = 0; k < idx.size(); ++k) {
        idx[k] = k;
    }
    s.sort(idx, items);
    ListBuilder b;
    for (const std::size_t k : idx) {
        b.push(Value::integer(static_cast<std::int32_t>(k)));
    }
    return b.take();
}

Value fn_acad_strlsort(Interpreter&, Args a) {
    std::vector<Value> items;
    if (!list_to_vector(a[0], items)) {
        bad_type("listp", a[0]);
    }
    for (const Value& v : items) {
        str_arg(v);
    }
    std::stable_sort(items.begin(), items.end(),
                     [](const Value& x, const Value& y) { return x.as_string() < y.as_string(); });
    return make_list(items);
}

Value unreachable(Interpreter&, Args) { return Value{}; }

} // namespace

void register_lists(Interpreter& I) {
    I.def("car", fn_car, 1, 1);
    I.def("cdr", fn_cdr, 1, 1);
    // every combination of two to four a/d letters
    static const std::deque<std::string> names = [] {
        std::deque<std::string> out;
        for (int len = 2; len <= 4; ++len) {
            for (int bits = 0; bits < (1 << len); ++bits) {
                std::string name = "c";
                for (int k = len - 1; k >= 0; --k) {
                    name += ((bits >> k) & 1) != 0 ? 'd' : 'a';
                }
                name += 'r';
                out.push_back(std::move(name));
            }
        }
        return out;
    }();
    for (const std::string& name : names) {
        I.def(name.c_str(), fn_cxr, 1, 1);
    }
    I.def("cons", fn_cons, 2, 2);
    I.def("list", fn_list, 0, -1);
    I.def("append", fn_append, 0, -1);
    I.def("reverse", fn_reverse, 1, 1);
    I.def("length", fn_length, 1, 1);
    I.def("nth", fn_nth, 2, 2);
    I.def("last", fn_last, 1, 1);
    I.def("member", fn_member, 2, 2);
    I.def("assoc", fn_assoc, 2, 2);
    I.def("subst", fn_subst, 3, 3);
    I.def("vl-remove", fn_vl_remove, 2, 2);
    I.def("vl-position", fn_vl_position, 2, 2);
    I.def("vl-list*", fn_vl_list_star, 1, -1);
    I.def("vl-list-length", fn_vl_list_length, 1, 1);
    I.def("vl-consp", fn_vl_consp, 1, 1);
    I.def("eq", fn_eq, 2, 2);
    I.def("equal", fn_equal, 2, 3);
    I.def("listp", fn_listp, 1, 1);
    I.def("atom", fn_atom, 1, 1);
    I.def("null", fn_null, 1, 1);
    I.def("not", fn_null, 1, 1);
    I.def("vl-sort", fn_vl_sort, 2, 2);
    I.def("vl-sort-i", fn_vl_sort_i, 2, 2);
    I.def("acad_strlsort", fn_acad_strlsort, 1, 1);
    // These run inside the evaluator (see Op).
    I.def("apply", unreachable, 2, 2, Op::Apply);
    I.def("eval", unreachable, 1, 1, Op::Eval);
    I.def("mapcar", unreachable, 2, -1, Op::MapCar);
    I.def("vl-catch-all-apply", unreachable, 2, 2, Op::CatchApply);
    I.def("vl-remove-if", unreachable, 2, 2, Op::RemoveIf);
    I.def("vl-remove-if-not", unreachable, 2, 2, Op::RemoveIfNot);
    I.def("vl-some", unreachable, 2, 2, Op::Some);
    I.def("vl-every", unreachable, 2, 2, Op::Every);
    I.def("vl-member-if", unreachable, 2, 2, Op::MemberIf);
    I.def("load", unreachable, 1, 2, Op::Load);
}

} // namespace musacad::lisp::detail
