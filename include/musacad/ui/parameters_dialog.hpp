// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran
#pragma once

#include <functional>
#include <vector>

#include "musacad/core/command.hpp"
#include "musacad/core/constraints.hpp"

class QWidget;

namespace musacad::ui {

/// PARAMETERS: the Parameters Manager, open beside the drawing. `current` gives the drawing's
/// parameters, `change` carries out a change.
void open_parameters_manager(QWidget* parent, std::function<std::vector<core::ParameterInfo>()> current,
                             std::function<void(core::SetParameterCommand)> change);

} // namespace musacad::ui
