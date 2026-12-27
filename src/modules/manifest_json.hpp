// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <string>

#include "musacad/modules/manifest.hpp"

class QJsonObject;

namespace musacad::modules {

/// What a module.json says, with its icons in `folder` ("" for none). False, with the reason and
/// what was read before it in `out`, when this version of the program cannot use the module.
[[nodiscard]] bool parse_manifest(const QJsonObject& o, const std::string& folder, ModuleInfo& out, std::string& error);

} // namespace musacad::modules
