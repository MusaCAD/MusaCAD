// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#pragma once

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace musacad::app {

/// A folder as it compares in PATH: without quotes, spaces or backslashes at the end.
inline std::wstring path_entry_name(std::wstring_view entry) {
    std::wstring s(entry);
    std::erase(s, L'"');
    while (!s.empty() && (s.back() == L'\\' || s.back() == L' ')) {
        s.pop_back();
    }
    return s;
}

/// Windows' PATH value with `folder` put at the end (`add`) or taken out. Every other entry
/// stays exactly as it is. `same` compares two folder names; Windows ignores case. Empty when
/// there is nothing to change: the folder is already there, or it was not there to take out.
template <typename Same>
std::optional<std::wstring> change_path_list(const std::wstring& before, const std::wstring& folder, bool add,
                                             Same same) {
    const std::wstring ours = path_entry_name(folder);
    std::wstring after;
    bool found = false;
    bool first = true;
    for (std::size_t at = 0; at <= before.size();) {
        const std::size_t end = std::min(before.find(L';', at), before.size());
        const std::wstring entry = before.substr(at, end - at);
        if (same(path_entry_name(entry), ours)) {
            found = true;
        } else {
            after += (first ? L"" : L";") + entry;
            first = false;
        }
        at = end + 1;
    }
    if (add == found) {
        return std::nullopt;
    }
    if (add) {
        return before + (before.empty() || before.back() == L';' ? L"" : L";") + folder;
    }
    return after;
}

} // namespace musacad::app
