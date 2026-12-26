// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include "musacad/core/command.hpp"

#include <array>
#include <cstddef>
#include <utility>
#include <variant>

// Copying and moving a Command, one function per kind.
//
// std::variant can do this by itself, but the compiler then makes a chain of constructors for
// every kind, as long as the place of the kind in the list, and again for each of copy, move and
// the two assignments. GCC 15 needed 26 GB for that. Here all of them end in the same
// emplace, and the kinds are shared out over command_make_1.cpp to command_make_4.cpp.

namespace musacad::core::command_make {

inline constexpr std::size_t kKinds = std::variant_size_v<CommandVariant>;

// Later kinds cost more, so the parts get smaller: each has about a quarter of the work.
inline constexpr std::array<std::size_t, 5> kParts{0, kKinds / 2, kKinds * 71 / 100,
                                                   kKinds * 87 / 100, kKinds};

struct Kind {
    void (*copy)(CommandVariant& to, const CommandVariant& from);
    void (*move)(CommandVariant& to, CommandVariant& from);
};

template <std::size_t I> void copy_kind(CommandVariant& to, const CommandVariant& from) {
    if (const auto* kind = std::get_if<I>(&from)) {
        std::variant_alternative_t<I, CommandVariant> copy(*kind);
        to.emplace<I>(std::move(copy));
    }
}

template <std::size_t I> void move_kind(CommandVariant& to, CommandVariant& from) {
    if (auto* kind = std::get_if<I>(&from)) {
        to.emplace<I>(std::move(*kind));
    }
}

template <std::size_t First, std::size_t... I>
constexpr std::array<Kind, sizeof...(I)> kinds_from(std::index_sequence<I...> /*places*/) {
    return {Kind{&copy_kind<First + I>, &move_kind<First + I>}...};
}

/// The functions of kind `index`, which must be in part `Part`. Each part is made in its own file.
template <std::size_t Part> const Kind& kind_in_part(std::size_t index) {
    static constexpr auto kinds = kinds_from<kParts[Part]>(
        std::make_index_sequence<kParts[Part + 1] - kParts[Part]>{});
    return kinds[index - kParts[Part]];
}

extern template const Kind& kind_in_part<0>(std::size_t index);
extern template const Kind& kind_in_part<1>(std::size_t index);
extern template const Kind& kind_in_part<2>(std::size_t index);
extern template const Kind& kind_in_part<3>(std::size_t index);

} // namespace musacad::core::command_make
