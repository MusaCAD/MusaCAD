// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// musacad.exe -- the console front-end for musacad_app.exe on Windows.
//
// musacad_app.exe is a windowed program, so that the Start menu and Explorer open it
// without a console window. But cmd.exe and PowerShell do not wait for a windowed
// program: `musacad_app --check part.musa && echo ok` returns before the check has run,
// and a script can never see the exit code docs/CLI.md promises. This small console
// program runs musacad_app.exe from its own directory with the same command line,
// hands over the console (and any redirections), waits, and exits with the
// application's exit code -- so `musacad --check`, `--plot`, `--help` and `--version`
// behave in every Windows shell exactly as they do on Linux.
//
// It is also the `musacad` of a terminal: the installer puts a copy in the bin folder below
// musacad_app.exe and that folder on PATH, so that Qt's DLLs beside the program are not on
// everyone's PATH. `--add-to-path` and `--remove-from-path` are for the installer: they change
// the machine's PATH here because an NSIS string holds 1024 characters and would cut a longer one.
//
// Deliberately Win32-only and Qt-free: it must start instantly and carry no DLLs.

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

namespace {

// The command line minus its first token (our own program name), quotes preserved.
std::wstring arguments_after_program(const wchar_t* cmdline) {
    const wchar_t* p = cmdline;
    if (*p == L'"') {
        ++p;
        while (*p != L'\0' && *p != L'"') {
            ++p;
        }
        if (*p == L'"') {
            ++p;
        }
    } else {
        while (*p != L'\0' && *p != L' ' && *p != L'\t') {
            ++p;
        }
    }
    while (*p == L' ' || *p == L'\t') {
        ++p;
    }
    return std::wstring(p);
}

// The same folder, however it is written: any case, with or without a last backslash or quotes.
std::wstring folder_key(std::wstring s) {
    std::erase(s, L'"');
    while (!s.empty() && (s.back() == L'\\' || s.back() == L' ')) {
        s.pop_back();
    }
    CharLowerW(s.data());
    return s;
}

// Put `folder` at the end of the machine's PATH, or take it out. Every other entry, and the
// value's type (PATH holds %SystemRoot% unexpanded), stay as they are.
int change_path(const std::wstring& folder, bool add) {
    HKEY key = nullptr;
    LSTATUS status = RegOpenKeyExW(HKEY_LOCAL_MACHINE,
                                   L"SYSTEM\\CurrentControlSet\\Control\\Session Manager\\Environment", 0,
                                   KEY_QUERY_VALUE | KEY_SET_VALUE, &key);
    if (status != ERROR_SUCCESS) {
        std::fwprintf(stderr, L"musacad: cannot open the machine's PATH (error %ld).\n", status);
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
        std::fwprintf(stderr, L"musacad: cannot read the machine's PATH (error %ld).\n", status);
        RegCloseKey(key);
        return 1;
    }

    const std::wstring ours = folder_key(folder);
    std::wstring after;
    bool found = false;
    for (std::size_t at = 0; at <= before.size();) {
        const std::size_t end = std::min(before.find(L';', at), before.size());
        const std::wstring entry = before.substr(at, end - at);
        if (folder_key(entry) == ours) {
            found = true;
        } else {
            after += (at == 0 || after.empty() ? L"" : L";") + entry;
        }
        at = end + 1;
    }
    if (add && !found) {
        after = before + (before.empty() || before.back() == L';' ? L"" : L";") + folder;
    }
    if (add == found) { // already there, or nothing to take out
        RegCloseKey(key);
        return 0;
    }
    status = RegSetValueExW(key, L"Path", 0, type, reinterpret_cast<const BYTE*>(after.c_str()),
                            static_cast<DWORD>((after.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        std::fwprintf(stderr, L"musacad: cannot write the machine's PATH (error %ld).\n", status);
        return 1;
    }
    // Explorer reads it again, so a terminal opened from now on has it.
    DWORD_PTR ignored = 0;
    SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"Environment"),
                        SMTO_ABORTIFHUNG, 2000, &ignored);
    return 0;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    wchar_t self[MAX_PATH];
    const DWORD n = GetModuleFileNameW(nullptr, self, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        std::fputs("musacad: cannot locate the application directory.\n", stderr);
        return 1;
    }
    std::wstring app(self, n);
    const std::size_t slash = app.find_last_of(L"\\/");
    app.erase(slash == std::wstring::npos ? 0 : slash);
    if (argc == 2 && std::wcscmp(argv[1], L"--add-to-path") == 0) {
        return change_path(app, true);
    }
    if (argc == 2 && std::wcscmp(argv[1], L"--remove-from-path") == 0) {
        return change_path(app, false);
    }
    // musacad_app.exe is next to this launcher, or one folder up from the copy in bin.
    if (GetFileAttributesW((app + L"\\musacad_app.exe").c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (const std::size_t up = app.find_last_of(L"\\/"); up != std::wstring::npos) {
            app.erase(up);
        }
    }
    app += L"\\musacad_app.exe";

    std::wstring cmdline = L"\"" + app + L"\"";
    const std::wstring rest = arguments_after_program(GetCommandLineW());
    if (!rest.empty()) {
        cmdline += L' ';
        cmdline += rest;
    }

    // The console's standard handles are passed down explicitly: a windowed child is not
    // attached to our console by CreateProcess, but with these it prints and reads through
    // it -- and a `> file` or `| more` on our command line reaches it unchanged.
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(app.c_str(), cmdline.data(), nullptr, nullptr, TRUE, 0, nullptr,
                        nullptr, &si, &pi)) {
        std::fwprintf(stderr, L"musacad: cannot start \"%ls\" (error %lu).\n", app.c_str(),
                      GetLastError());
        return 1;
    }
    CloseHandle(pi.hThread);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    if (!GetExitCodeProcess(pi.hProcess, &code)) {
        code = 1;
    }
    CloseHandle(pi.hProcess);
    return static_cast<int>(code);
}
