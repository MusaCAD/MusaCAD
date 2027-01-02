// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// The Windows installer's PATH option (#312): only Musa CAD's own folder may change.

#include <algorithm>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "musacad/app/path_list.hpp"

namespace {

bool same(const std::wstring& a, const std::wstring& b) {
    const auto lower = [](wchar_t c) { return c >= L'A' && c <= L'Z' ? static_cast<wchar_t>(c - L'A' + L'a') : c; };
    return std::ranges::equal(a, b, {}, lower, lower);
}

const std::wstring kBin = L"C:\\Program Files\\Musa CAD\\bin";

std::wstring changed(const std::wstring& before, bool add) {
    return musacad::app::change_path_list(before, kBin, add, same).value_or(L"unchanged");
}

} // namespace

TEST_CASE("PATH: the folder goes at the end and the rest stays", "[path]") {
    CHECK(changed(L"%SystemRoot%\\system32;C:\\Tools\\", true) == L"%SystemRoot%\\system32;C:\\Tools\\;" + kBin);
    CHECK(changed(L"C:\\Tools;", true) == L"C:\\Tools;" + kBin);
    CHECK(changed(L"", true) == kBin);
}

TEST_CASE("PATH: a folder that is there is not added again, however it is written", "[path]") {
    CHECK(changed(L"C:\\Tools;" + kBin, true) == L"unchanged");
    CHECK(changed(L"c:\\program files\\musa cad\\BIN\\;C:\\Tools", true) == L"unchanged");
    CHECK(changed(L"\"" + kBin + L"\";C:\\Tools", true) == L"unchanged");
    // A longer name is another folder.
    CHECK(changed(kBin + L"2", true) == kBin + L"2;" + kBin);
}

TEST_CASE("PATH: taking the folder out leaves the other entries alone", "[path]") {
    CHECK(changed(L"C:\\A;" + kBin + L";C:\\B", false) == L"C:\\A;C:\\B");
    CHECK(changed(kBin + L";C:\\A;;\"C:\\B;\"", false) == L"C:\\A;;\"C:\\B;\"");
    CHECK(changed(L";C:\\A;" + kBin, false) == L";C:\\A");
    CHECK(changed(L"C:\\A;" + kBin + L"\\;" + kBin, false) == L"C:\\A");
    CHECK(changed(kBin, false).empty());
    CHECK(changed(L"C:\\A;C:\\B", false) == L"unchanged");
}

TEST_CASE("PATH: a value longer than an NSIS string is kept whole", "[path]") {
    std::wstring longer = L"C:\\First";
    while (longer.size() < 5000) {
        longer += L";C:\\Some\\Other\\Folder";
    }
    const std::wstring with = changed(longer, true);
    CHECK(with == longer + L";" + kBin);
    CHECK(changed(with, false) == longer);
}
