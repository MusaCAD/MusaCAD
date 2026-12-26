// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/font_files.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <ios>

namespace musacad::core::io {

namespace {

namespace fs = std::filesystem;

std::string lower(std::string_view in) {
    std::string s(in);
    for (char& c : s) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
}

std::string utf8_of(const std::u8string& s) { return {s.begin(), s.end()}; }

/// Big-endian numbers of a part of the file.
class Bytes {
public:
    Bytes(std::ifstream& f, std::uint64_t at, std::size_t size) : data_(size) {
        f.clear();
        f.seekg(static_cast<std::streamoff>(at));
        f.read(data_.data(), static_cast<std::streamsize>(size));
        data_.resize(static_cast<std::size_t>(std::max<std::streamsize>(f.gcount(), 0)));
    }
    [[nodiscard]] std::size_t size() const { return data_.size(); }
    [[nodiscard]] std::uint32_t u16(std::size_t i) const {
        return i + 2 <= data_.size() ? (byte(i) << 8) | byte(i + 1) : 0;
    }
    [[nodiscard]] std::uint32_t u32(std::size_t i) const { return (u16(i) << 16) | u16(i + 2); }
    [[nodiscard]] std::uint32_t byte(std::size_t i) const { return static_cast<unsigned char>(data_[i]); }

private:
    std::vector<char> data_;
};

/// A name record's text: UTF-16 on the Windows and Unicode platforms, else one byte a letter.
std::string name_text(const Bytes& b, std::size_t at, std::size_t length, bool wide) {
    std::string out;
    if (at + length > b.size()) {
        return out;
    }
    for (std::size_t i = 0; i + (wide ? 2 : 1) <= length; i += wide ? 2 : 1) {
        const std::uint32_t c = wide ? b.u16(at + i) : b.byte(at + i);
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0xD800 || c > 0xDFFF) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

bool read_face(std::ifstream& f, std::uint64_t at, FontFile& out) {
    constexpr std::size_t kMaxTables = 200;
    constexpr std::size_t kMaxNames = 1u << 20;
    const Bytes head(f, at, 12);
    const std::uint32_t tag = head.u32(0);
    if (head.size() < 12 || (tag != 0x00010000 && tag != 0x4F54544F && tag != 0x74727565)) { // 1.0, OTTO, true
        return false;
    }
    const std::size_t tables = std::min<std::size_t>(head.u16(4), kMaxTables);
    const Bytes dir(f, at + 12, tables * 16);
    for (std::size_t t = 0; t < tables; ++t) {
        const std::uint32_t name = dir.u32(t * 16);
        const std::uint32_t where = dir.u32(t * 16 + 8);
        const std::size_t size = std::min<std::size_t>(dir.u32(t * 16 + 12), kMaxNames);
        if (name == 0x4F532F32) { // OS/2: fsType
            const Bytes os2(f, where, std::min<std::size_t>(size, 10));
            // Bit 1 alone: restricted licence embedding. With another bit the least strict holds.
            out.restricted = out.restricted || (os2.u16(8) & 0x000Fu) == 0x0002u;
        } else if (name == 0x6E616D65) { // name
            const Bytes b(f, where, size);
            const std::size_t count = b.u16(2);
            const std::size_t texts = b.u16(4);
            for (std::size_t i = 0; i < count && 6 + (i + 1) * 12 <= b.size(); ++i) {
                const std::size_t r = 6 + i * 12;
                const std::uint32_t platform = b.u16(r);
                const std::uint32_t id = b.u16(r + 6);
                if (id != 1 && id != 4 && id != 16) { // family, full name, typographic family
                    continue;
                }
                const std::string text = name_text(b, texts + b.u16(r + 10), b.u16(r + 8), platform != 1);
                if (!text.empty() && std::find(out.families.begin(), out.families.end(), text) == out.families.end()) {
                    out.families.push_back(text);
                }
            }
        }
    }
    return !out.families.empty();
}

} // namespace

bool read_font_file(const std::string& path, FontFile& out) {
    out = {};
    out.path = path;
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return false;
    }
    const Bytes head(f, 0, 12);
    if (head.u32(0) != 0x74746366) { // ttcf: a collection of fonts
        return read_face(f, 0, out);
    }
    const std::size_t faces = std::min<std::size_t>(head.u32(8), 64);
    const Bytes at(f, 12, faces * 4);
    bool any = false;
    for (std::size_t i = 0; i < faces; ++i) {
        any = read_face(f, at.u32(i * 4), out) || any;
    }
    return any;
}

std::vector<std::string> font_folders() {
    std::vector<std::string> out;
    const auto under = [&](const char* variable, const char* rest) {
        if (const char* root = std::getenv(variable); root != nullptr && *root != '\0') {
            out.push_back((fs::path(root) / rest).string());
        }
    };
#if defined(_WIN32)
    under("WINDIR", "Fonts");
    under("LOCALAPPDATA", "Microsoft/Windows/Fonts");
#elif defined(__APPLE__)
    out = {"/System/Library/Fonts", "/Library/Fonts"};
    under("HOME", "Library/Fonts");
#else
    // The last three: the computer's own, as an app in a Flatpak sandbox sees them.
    out = {"/usr/share/fonts", "/usr/local/share/fonts", "/run/host/fonts", "/run/host/local-fonts", "/run/host/user-fonts"};
    under("HOME", ".fonts");
    under("HOME", ".local/share/fonts");
    under("XDG_DATA_HOME", "fonts");
#endif
    return out;
}

std::vector<FontFile> installed_fonts(const std::vector<std::string>& folders) {
    std::vector<std::string> paths;
    for (const std::string& folder : folders) {
        std::error_code ec;
        fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec);
        for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
            std::error_code file_ec;
            const std::string e = lower(utf8_of(it->path().extension().u8string()));
            if ((e == ".ttf" || e == ".otf" || e == ".ttc") && it->is_regular_file(file_ec)) {
                paths.push_back(it->path().string());
            }
        }
    }
    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());
    std::vector<FontFile> out;
    for (const std::string& p : paths) {
        if (FontFile f; read_font_file(p, f)) {
            out.push_back(std::move(f));
        }
    }
    return out;
}

bool font_file_is(const FontFile& file, std::string_view named) {
    const std::string want = lower(named.substr(0, named.find('|')));
    if (want.empty()) {
        return false;
    }
    return lower(utf8_of(fs::path(file.path).filename().u8string())) == want ||
           std::any_of(file.families.begin(), file.families.end(), [&](const std::string& f) { return lower(f) == want; });
}

} // namespace musacad::core::io
