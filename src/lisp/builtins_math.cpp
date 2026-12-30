// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// Arithmetic, comparison, math and bit functions.
// Reference: Autodesk "AutoLISP Reference" (Arithmetic, Equality and Conditional, Bitwise).

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>

#include "builtins.hpp"

namespace musacad::lisp::detail {

namespace {

struct Num {
    bool real = false;
    std::int32_t i = 0;
    double d = 0.0;
    [[nodiscard]] double as_double() const { return real ? d : static_cast<double>(i); }
};

Num to_num(const Value& v) {
    Num n;
    if (v.is_int()) {
        n.i = v.as_int();
    } else if (v.is_real()) {
        n.real = true;
        n.d = v.as_real();
    } else {
        bad_type("numberp", v);
    }
    return n;
}

Value from_num(const Num& n) { return n.real ? Value::real(n.d) : Value::integer(n.i); }

// + - * /: integers stay integers and wrap at 32 bits; one real makes the result real; a
// division of integers drops the remainder. A single argument is returned as it is (and
// negated by `-`). No argument gives 0. Autodesk's text for the one-argument and no-argument
// cases is thin; these follow what its examples show.
Value fold(Args args, char op) {
    if (args.empty()) {
        return Value::integer(0);
    }
    Num acc = to_num(args[0]);
    if (args.size() == 1) {
        if (op == '-') {
            if (acc.real) {
                acc.d = -acc.d;
            } else {
                acc.i = wrap32(-static_cast<std::int64_t>(acc.i));
            }
        }
        return from_num(acc);
    }
    for (std::size_t k = 1; k < args.size(); ++k) {
        const Num x = to_num(args[k]);
        if (!acc.real && !x.real) {
            const std::int64_t a = acc.i;
            const std::int64_t b = x.i;
            switch (op) {
            case '+':
                acc.i = wrap32(a + b);
                break;
            case '-':
                acc.i = wrap32(a - b);
                break;
            case '*':
                acc.i = wrap32(a * b);
                break;
            default:
                if (b == 0) {
                    throw LispError("divide by zero");
                }
                acc.i = wrap32(a / b);
                break;
            }
        } else {
            const double a = acc.as_double();
            const double b = x.as_double();
            switch (op) {
            case '+':
                acc.d = a + b;
                break;
            case '-':
                acc.d = a - b;
                break;
            case '*':
                acc.d = a * b;
                break;
            default:
                if (b == 0.0) {
                    throw LispError("divide by zero");
                }
                acc.d = a / b;
                break;
            }
            acc.real = true;
        }
    }
    return from_num(acc);
}

Value fn_add(Interpreter&, Args a) { return fold(a, '+'); }
Value fn_sub(Interpreter&, Args a) { return fold(a, '-'); }
Value fn_mul(Interpreter&, Args a) { return fold(a, '*'); }
Value fn_div(Interpreter&, Args a) { return fold(a, '/'); }

Value fn_rem(Interpreter&, Args args) {
    Num acc = to_num(args[0]);
    for (std::size_t k = 1; k < args.size(); ++k) {
        const Num x = to_num(args[k]);
        if (!acc.real && !x.real) {
            if (x.i == 0) {
                throw LispError("divide by zero");
            }
            // INT_MIN rem -1 is 0, and the plain operator would trap
            acc.i = x.i == -1 ? 0 : acc.i % x.i;
        } else {
            const double b = x.as_double();
            if (b == 0.0) {
                throw LispError("divide by zero");
            }
            acc.d = std::fmod(acc.as_double(), b);
            acc.real = true;
        }
    }
    return from_num(acc);
}

Value fn_inc(Interpreter&, Args a) {
    const Num n = to_num(a[0]);
    return n.real ? Value::real(n.d + 1.0) : Value::integer(wrap32(static_cast<std::int64_t>(n.i) + 1));
}

Value fn_dec(Interpreter&, Args a) {
    const Num n = to_num(a[0]);
    return n.real ? Value::real(n.d - 1.0) : Value::integer(wrap32(static_cast<std::int64_t>(n.i) - 1));
}

Value fn_abs(Interpreter&, Args a) {
    const Num n = to_num(a[0]);
    if (n.real) {
        return Value::real(std::fabs(n.d));
    }
    return Value::integer(n.i < 0 ? wrap32(-static_cast<std::int64_t>(n.i)) : n.i);
}

Value fn_fix(Interpreter&, Args a) {
    const Num n = to_num(a[0]);
    if (!n.real) {
        return Value::integer(n.i);
    }
    const double t = std::trunc(n.d);
    if (t >= -2147483648.0 && t <= 2147483647.0) {
        return Value::integer(static_cast<std::int32_t>(t));
    }
    return Value::real(t); // outside the 32-bit integers: stays a real
}

Value fn_float(Interpreter&, Args a) { return Value::real(to_num(a[0]).as_double()); }

Value min_max(Args args, bool want_max) {
    Num best = to_num(args[0]);
    bool any_real = best.real;
    for (std::size_t k = 1; k < args.size(); ++k) {
        const Num x = to_num(args[k]);
        any_real = any_real || x.real;
        if (want_max ? x.as_double() > best.as_double() : x.as_double() < best.as_double()) {
            best = x;
        }
    }
    // One real among the arguments makes the answer a real.
    return any_real ? Value::real(best.as_double()) : Value::integer(best.i);
}

Value fn_min(Interpreter&, Args a) { return min_max(a, false); }
Value fn_max(Interpreter&, Args a) { return min_max(a, true); }

// A square root or logarithm of a number that has none is reported as a bad number, which is
// how AutoLISP answers (the exact wording is not in Autodesk's reference).
Value fn_sqrt(Interpreter&, Args a) {
    const double x = num_arg(a[0]);
    if (x < 0.0) {
        bad_type("numberp", a[0]);
    }
    return Value::real(std::sqrt(x));
}

Value fn_exp(Interpreter&, Args a) { return Value::real(std::exp(num_arg(a[0]))); }

Value fn_log(Interpreter&, Args a) {
    const double x = num_arg(a[0]);
    if (x <= 0.0) {
        bad_type("numberp", a[0]);
    }
    return Value::real(std::log(x));
}

Value fn_sin(Interpreter&, Args a) { return Value::real(std::sin(num_arg(a[0]))); }
Value fn_cos(Interpreter&, Args a) { return Value::real(std::cos(num_arg(a[0]))); }

Value fn_atan(Interpreter&, Args a) {
    const double y = num_arg(a[0]);
    if (a.size() == 1) {
        return Value::real(std::atan(y));
    }
    return Value::real(std::atan2(y, num_arg(a[1])));
}

Value fn_expt(Interpreter&, Args a) {
    const Num base = to_num(a[0]);
    const Num power = to_num(a[1]);
    const double b = base.as_double();
    const double p = power.as_double();
    if (b == 0.0 && p < 0.0) {
        throw LispError("divide by zero");
    }
    const double r = std::pow(b, p);
    if (!base.real && !power.real && power.i >= 0 && std::fabs(r) <= 2147483647.0) {
        return Value::integer(static_cast<std::int32_t>(r));
    }
    return Value::real(r);
}

Value fn_gcd(Interpreter&, Args a) {
    std::int64_t g = std::llabs(static_cast<long long>(int_arg(a[0])));
    for (std::size_t k = 1; k < a.size(); ++k) {
        std::int64_t b = std::llabs(static_cast<long long>(int_arg(a[k])));
        while (b != 0) {
            const std::int64_t t = g % b;
            g = b;
            b = t;
        }
    }
    return Value::integer(wrap32(g));
}

Value fn_bitnot(Interpreter&, Args a) { return Value::integer(~int_arg(a[0])); }

Value fn_logand(Interpreter&, Args a) {
    std::int32_t r = -1;
    for (const Value& v : a) {
        r &= int_arg(v);
    }
    return Value::integer(r);
}

Value fn_logior(Interpreter&, Args a) {
    std::int32_t r = 0;
    for (const Value& v : a) {
        r |= int_arg(v);
    }
    return Value::integer(r);
}

// (lsh n bits): bits above zero shift left, below zero shift right with the sign carried along.
Value fn_lsh(Interpreter&, Args a) {
    const std::int32_t n = int_arg(a[0]);
    const std::int32_t bits = int_arg(a[1]);
    if (bits >= 32) {
        return Value::integer(0);
    }
    if (bits >= 0) {
        return Value::integer(static_cast<std::int32_t>(static_cast<std::uint32_t>(n) << bits));
    }
    if (bits <= -32) {
        return Value::integer(n < 0 ? -1 : 0);
    }
    return Value::integer(n >> -bits);
}

// (boole func int1 int2 ...): func is a 4-bit truth table: 8 for the bits where both are 0, 4 for
// int1 = 0 and int2 = 1, 2 for int1 = 1 and int2 = 0, 1 for both 1. So 1 is AND, 7 is OR, 6 is XOR.
Value fn_boole(Interpreter&, Args a) {
    const std::int32_t func = int_arg(a[0]);
    if (a.size() == 1) {
        return Value::integer(-1);
    }
    auto acc = static_cast<std::uint32_t>(int_arg(a[1]));
    for (std::size_t k = 2; k < a.size(); ++k) {
        const auto b = static_cast<std::uint32_t>(int_arg(a[k]));
        std::uint32_t r = 0;
        if ((func & 8) != 0) {
            r |= ~acc & ~b;
        }
        if ((func & 4) != 0) {
            r |= ~acc & b;
        }
        if ((func & 2) != 0) {
            r |= acc & ~b;
        }
        if ((func & 1) != 0) {
            r |= acc & b;
        }
        acc = r;
    }
    return Value::integer(static_cast<std::int32_t>(acc));
}

enum class Cmp { Eq, Ne, Lt, Gt, Le, Ge };

bool compare_pair(const Value& a, const Value& b, Cmp c) {
    int order = 0;
    if (a.is_number() && b.is_number()) {
        if (a.is_int() && b.is_int()) {
            order = a.as_int() < b.as_int() ? -1 : (a.as_int() > b.as_int() ? 1 : 0);
        } else {
            const double x = a.number();
            const double y = b.number();
            if (std::isnan(x) || std::isnan(y)) {
                return c == Cmp::Ne;
            }
            order = x < y ? -1 : (x > y ? 1 : 0);
        }
    } else if (a.is_string() && b.is_string()) {
        const int r = a.as_string().compare(b.as_string());
        order = r < 0 ? -1 : (r > 0 ? 1 : 0);
    } else if (c == Cmp::Eq) {
        return a.same(b);
    } else if (c == Cmp::Ne) {
        return !a.same(b);
    } else {
        bad_type("numberp", a.is_number() || a.is_string() ? b : a);
    }
    switch (c) {
    case Cmp::Eq:
        return order == 0;
    case Cmp::Ne:
        return order != 0;
    case Cmp::Lt:
        return order < 0;
    case Cmp::Gt:
        return order > 0;
    case Cmp::Le:
        return order <= 0;
    case Cmp::Ge:
        return order >= 0;
    }
    return false;
}

// All of them take any number of arguments and compare each with the next: (< 1 2 3) is T.
Value compare_chain(Interpreter& I, Args args, Cmp c) {
    for (std::size_t k = 0; k + 1 < args.size(); ++k) {
        if (!compare_pair(args[k], args[k + 1], c)) {
            return Value{};
        }
    }
    if (args.size() == 1 && c != Cmp::Eq && c != Cmp::Ne) {
        // one argument is still checked for being a number or a string
        if (!args[0].is_number() && !args[0].is_string()) {
            bad_type("numberp", args[0]);
        }
    }
    return I.truth(true);
}

Value fn_eq(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Eq); }
Value fn_ne(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Ne); }
Value fn_lt(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Lt); }
Value fn_gt(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Gt); }
Value fn_le(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Le); }
Value fn_ge(Interpreter& I, Args a) { return compare_chain(I, a, Cmp::Ge); }

Value fn_minusp(Interpreter& I, Args a) { return I.truth(num_arg(a[0]) < 0.0); }
Value fn_zerop(Interpreter& I, Args a) { return I.truth(num_arg(a[0]) == 0.0); }
Value fn_numberp(Interpreter& I, Args a) { return I.truth(a[0].is_number()); }

} // namespace

void register_math(Interpreter& I) {
    I.def("+", fn_add, 0, -1);
    I.def("-", fn_sub, 0, -1);
    I.def("*", fn_mul, 0, -1);
    I.def("/", fn_div, 0, -1);
    I.def("rem", fn_rem, 2, -1);
    I.def("1+", fn_inc, 1, 1);
    I.def("1-", fn_dec, 1, 1);
    I.def("abs", fn_abs, 1, 1);
    I.def("fix", fn_fix, 1, 1);
    I.def("float", fn_float, 1, 1);
    I.def("min", fn_min, 1, -1);
    I.def("max", fn_max, 1, -1);
    I.def("sqrt", fn_sqrt, 1, 1);
    I.def("expt", fn_expt, 2, 2);
    I.def("exp", fn_exp, 1, 1);
    I.def("log", fn_log, 1, 1);
    I.def("sin", fn_sin, 1, 1);
    I.def("cos", fn_cos, 1, 1);
    I.def("atan", fn_atan, 1, 2);
    I.def("gcd", fn_gcd, 2, -1);
    I.def("~", fn_bitnot, 1, 1);
    I.def("logand", fn_logand, 0, -1);
    I.def("logior", fn_logior, 0, -1);
    I.def("lsh", fn_lsh, 2, 2);
    I.def("boole", fn_boole, 1, -1);
    I.def("=", fn_eq, 1, -1);
    I.def("/=", fn_ne, 1, -1);
    I.def("<", fn_lt, 1, -1);
    I.def(">", fn_gt, 1, -1);
    I.def("<=", fn_le, 1, -1);
    I.def(">=", fn_ge, 1, -1);
    I.def("minusp", fn_minusp, 1, 1);
    I.def("zerop", fn_zerop, 1, 1);
    I.def("numberp", fn_numberp, 1, 1);
    I.set("PI", Value::real(std::numbers::pi));
}

} // namespace musacad::lisp::detail
