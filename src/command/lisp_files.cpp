// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

// `load` and what a routine may read. A routine is code from somewhere else, so it reads AutoLISP
// files only where the user has put or chosen them: the drawing's folder, the support paths, a
// folder a file was loaded from with APPLOAD, and the folder of the running script. It writes
// nothing and deletes nothing yet.

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>
#include <system_error>

#include "musacad/command/command_context.hpp"
#include "musacad/command/lisp_session.hpp"

namespace musacad::command {

namespace fs = std::filesystem;

namespace {
constexpr std::uintmax_t kMaxLispFile = std::uintmax_t{32} << 20;

std::string lower(std::string s) {
    for (char& c : s) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool inside(const fs::path& root, const fs::path& path) {
    std::error_code ec;
    const fs::path r = fs::weakly_canonical(root, ec);
    const fs::path p = fs::weakly_canonical(path, ec);
    if (ec || r.empty()) {
        return false;
    }
    const fs::path rel = p.lexically_relative(r);
    return !rel.empty() && *rel.begin() != "..";
}

/// Is `text` valid UTF-8?
bool valid_utf8(const std::string& text) {
    std::size_t i = 0;
    while (i < text.size()) {
        const auto c = static_cast<unsigned char>(text[i]);
        const std::size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + n > text.size()) {
            return false;
        }
        for (std::size_t k = 1; k < n; ++k) {
            if ((static_cast<unsigned char>(text[i + k]) & 0xC0) != 0x80) {
                return false;
            }
        }
        i += n;
    }
    return true;
}

/// Old routines are often in the local code page (Latin-1 is the usual one): each byte is a character.
std::string latin1_to_utf8(const std::string& text) {
    std::string out;
    for (const char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (c < 0x80) {
            out += ch;
        } else {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}
} // namespace

void LispSession::allow_folder(const fs::path& folder) {
    if (folder.empty()) {
        return;
    }
    if (std::find(allowed_.begin(), allowed_.end(), folder) == allowed_.end()) {
        allowed_.push_back(folder);
    }
}

std::vector<fs::path> LispSession::roots() const {
    std::vector<fs::path> out; // the drawing's folder is the first of the support paths
    for (const std::string& s : proc_.support_paths()) {
        out.emplace_back(s);
    }
    out.insert(out.end(), allowed_.begin(), allowed_.end());
    return out;
}

bool LispSession::under_allowed_folder(const fs::path& path) const {
    const std::vector<fs::path> list = roots();
    return std::any_of(list.begin(), list.end(), [&](const fs::path& r) { return inside(r, path); });
}

bool LispSession::allow_file(std::string_view path, lisp::FileMode mode) {
    return mode == lisp::FileMode::Read && under_allowed_folder(fs::path(std::string(path)));
}

std::optional<std::string> LispSession::find_file(std::string_view name_in) {
    const std::string name(name_in);
    if (name.empty()) {
        return std::nullopt;
    }
    const fs::path given(name);
    const std::string ext = lower(given.extension().string());
    if (ext == ".fas" || ext == ".vlx") {
        write("; " + given.filename().string() + " is compiled AutoLISP, which Musa CAD cannot read.\n");
        return std::nullopt;
    }
    std::vector<fs::path> candidates{given};
    if (ext.empty()) {
        candidates.emplace_back(name + ".lsp");
    }
    std::error_code ec;
    const auto usable = [&](const fs::path& p) { return fs::is_regular_file(p, ec); };

    // A script's own folder first: its relative names are meant from there.
    ScriptHost* host = ctx_ != nullptr && ctx_->view() != nullptr ? ctx_->view()->script_host() : nullptr;
    if (host != nullptr && host->scripted() && !given.is_absolute()) {
        for (const fs::path& c : candidates) {
            const fs::path p = host->script_path(c.string());
            if (usable(p)) {
                allow_folder(p.parent_path());
                return p.string();
            }
        }
    }
    bool outside = false;
    for (const fs::path& c : candidates) {
        if (given.is_absolute()) {
            if (usable(c)) {
                if (under_allowed_folder(c)) {
                    return c.string();
                }
                outside = true;
            }
            continue;
        }
        for (const fs::path& root : roots()) {
            const fs::path p = root / c;
            if (usable(p)) {
                return p.string();
            }
        }
    }
    if (outside) {
        write("; Musa CAD reads AutoLISP files from the drawing's folder, the support paths and folders you loaded "
              "from with APPLOAD. Load " + given.filename().string() + " with APPLOAD first.\n");
    }
    return std::nullopt;
}

std::optional<std::string> LispSession::read_file(std::string_view path_in) {
    const fs::path path{std::string(path_in)};
    std::error_code ec;
    if (!under_allowed_folder(path) || !fs::is_regular_file(path, ec) || fs::file_size(path, ec) > kMaxLispFile) {
        return std::nullopt;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.starts_with("\xEF\xBB\xBF")) {
        text.erase(0, 3); // a UTF-8 mark some editors put first
    }
    return valid_utf8(text) ? text : latin1_to_utf8(text);
}

} // namespace musacad::command
