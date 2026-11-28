#!/usr/bin/env bash
# SPDX-License-Identifier: LGPL-3.0-or-later
# Copyright (C) 2026 Pranay Kiran
# Select the platform plugins supplied by the Qt installation used for packaging.
# Source this file with QT_INSTALL_PLUGINS as its argument.
musacad_qt_plugins() {
  local root="$1" plugin group
  local platforms=() wayland=()
  for plugin in libqxcb.so libqoffscreen.so libqminimal.so; do
    if [[ ! -f "$root/platforms/$plugin" ]]; then
      echo "ERROR: required Qt platform plugin is missing: $root/platforms/$plugin" >&2
      return 1
    fi
    platforms+=("$plugin")
  done
  # Qt installations provide either separate Wayland plugins or a single plugin.
  for plugin in "$root"/platforms/libqwayland*.so; do
    if [[ -f "$plugin" ]]; then
      wayland+=("${plugin##*/}")
    fi
  done
  if [[ ${#wayland[@]} -eq 0 ]]; then
    echo "ERROR: Qt Wayland platform plugins are missing. Install qt6-wayland for this Qt version." >&2
    return 1
  fi
  platforms+=("${wayland[@]}")
  printf -v EXTRA_PLATFORM_PLUGINS '%s;' "${platforms[@]}"
  export EXTRA_PLATFORM_PLUGINS="${EXTRA_PLATFORM_PLUGINS%;}"
  EXTRA_QT_PLUGINS="svg;imageformats/qsvg;iconengines/qsvgicon;styles"
  for group in wayland-shell-integration wayland-graphics-integration-client wayland-decoration-client; do
    if [[ -d "$root/$group" ]]; then
      EXTRA_QT_PLUGINS+=";$group"
    fi
  done
  export EXTRA_QT_PLUGINS
}
musacad_qt_plugins "$1"
