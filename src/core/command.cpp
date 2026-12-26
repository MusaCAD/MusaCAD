// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/command.hpp"

#include "command_make.hpp"

#include <utility>

namespace musacad::core {

namespace {

const command_make::Kind& kind_of(const CommandVariant& command) {
    using namespace command_make;
    const std::size_t index = command.index();
    if (index < kParts[1]) {
        return kind_in_part<0>(index);
    }
    if (index < kParts[2]) {
        return kind_in_part<1>(index);
    }
    return index < kParts[3] ? kind_in_part<2>(index) : kind_in_part<3>(index);
}

} // namespace

Command::Command() = default;

Command::Command(const Command& other) : CommandVariant() {
    if (!other.valueless_by_exception()) {
        kind_of(other).copy(*this, other);
    }
}

Command::Command(Command&& other) noexcept : CommandVariant() {
    if (!other.valueless_by_exception()) {
        kind_of(other).move(*this, other);
    }
}

Command& Command::operator=(const Command& other) {
    if (this != &other && !other.valueless_by_exception()) {
        kind_of(other).copy(*this, other);
    }
    return *this;
}

Command& Command::operator=(Command&& other) noexcept {
    if (this != &other && !other.valueless_by_exception()) {
        kind_of(other).move(*this, other);
    }
    return *this;
}

Command::~Command() = default;

} // namespace musacad::core
