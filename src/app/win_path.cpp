// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The installer's "Add musacad to PATH" option. It is done here because an NSIS string holds
// 1024 characters and would cut a longer PATH, and not in musacad.exe, which antivirus programs
// flagged when it both edited PATH and started another program (#312).

#include "musacad/app/win_path.hpp"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include "musacad/app/path_list.hpp"

namespace musacad::app {

namespace {

bool same_folder(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) ==
           CSTR_EQUAL;
}

/// The folder that holds musacad.exe alone, so that Qt's DLLs are not on everyone's PATH.
std::wstring command_folder() {
    std::wstring exe(32768, L'\0');
    const DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
    if (n == 0 || n >= exe.size()) {
        return {};
    }
    exe.resize(n);
    const std::size_t slash = exe.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : exe.substr(0, slash) + L"\\bin";
}

int change_machine_path(const std::wstring& folder, bool add) {
    HKEY key = nullptr;
    LSTATUS status =
        RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
    if (status != ERROR_SUCCESS) {
        std::fprintf(stderr, "musacad: cannot open the machine's PATH (error %ld).\n", status);
        return 1;
    }
    DWORD type = REG_EXPAND_SZ;
    DWORD bytes = 0;
    std::wstring before;
    status = RegQueryValueExW(key, L"Path", nullptr, &type, nullptr, &bytes);
    if (status == ERROR_SUCCESS && (type == REG_SZ || type == REG_EXPAND_SZ)) {
        std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 1, L'\0');
        status = RegQueryValueExW(key, L"Path", nullptr, &type, reinterpret_cast<BYTE*>(buffer.data()), &bytes);
        before = buffer.data();
    } else if (status == ERROR_SUCCESS) {
        status = ERROR_INVALID_DATATYPE;
    } else if (status == ERROR_FILE_NOT_FOUND) {
        type = REG_EXPAND_SZ;
        status = ERROR_SUCCESS;
    }
    if (status != ERROR_SUCCESS) { // never write over a PATH that could not be read
        std::fprintf(stderr, "musacad: cannot read the machine's PATH (error %ld).\n", status);
        RegCloseKey(key);
        return 1;
    }
    const std::optional<std::wstring> after = change_path_list(before, folder, add, same_folder);
    if (!after) {
        RegCloseKey(key);
        return 0;
    }
    // The value's type stays as it was: PATH holds %SystemRoot% unexpanded.
    status = RegSetValueExW(key, L"Path", 0, type, reinterpret_cast<const BYTE*>(after->c_str()),
                            static_cast<DWORD>((after->size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        std::fprintf(stderr, "musacad: cannot write the machine's PATH (error %ld).\n", status);
        return 1;
    }
    // Explorer reads it again, so a terminal opened from now on has it.
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"),
                        SMTO_ABORTIFHUNG, 2000, &ignored);
    return 0;
}

} // namespace

std::optional<int> run_path_option(int argc, char* argv[]) {
    if (argc != 2) {
        return std::nullopt;
    }
    const bool add = std::strcmp(argv[1], "--add-to-path") == 0;
    if (!add && std::strcmp(argv[1], "--remove-from-path") != 0) {
        return std::nullopt;
    }
    const std::wstring folder = command_folder();
    if (folder.empty()) {
        std::fputs("musacad: cannot locate the application directory.\n", stderr);
        return 1;
    }
    return change_machine_path(folder, add);
}

} // namespace musacad::app
