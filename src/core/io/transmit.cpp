// SPDX-License-Identifier: LGPL-3.0-or-later
// Copyright (C) 2026 Pranay Kiran

#include "musacad/core/io/transmit.hpp"

#include "musacad/core/image.hpp"
#include "musacad/core/io/dxf_encoding.hpp"
#include "musacad/core/io/file_writer.hpp"
#include "musacad/core/io/font_files.hpp"
#include "musacad/core/io/native_format.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <sstream>

namespace musacad::core::io {

namespace {

namespace fs = std::filesystem;
using Kind = TransmitFile::Kind;

std::string lower(std::string s) {
    for (char& c : s) {
        c = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    }
    return s;
}

std::string extension(const fs::path& p) { return lower(p.extension().string()); }

bool read_file(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return !f.bad();
}

/// A drawing names files; only the kinds it can use are packed, whatever name it gives.
bool allowed(Kind kind, const fs::path& p) {
    const std::string e = extension(p);
    const auto in = [&](std::initializer_list<const char*> list) {
        return std::any_of(list.begin(), list.end(), [&](const char* x) { return e == x; });
    };
    switch (kind) {
    case Kind::Drawing:
    case Kind::Reference:
        return in({".musa", ".dxf"});
    case Kind::Image:
        return in({".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tif", ".tiff", ".webp"});
    case Kind::Font:
        return in({".ttf", ".otf", ".ttc"});
    case Kind::Data:
        return in({".csv", ".txt", ".tsv", ".xlsx", ".xlsm"});
    }
    return false;
}

/// The file `named` in a drawing in `dir`: where it says, else one of that name beside the
/// drawing. Empty when there is none.
std::string locate(Kind kind, const std::string& dir, const std::string& named) {
    std::string text = named;
#ifndef _WIN32
    std::replace(text.begin(), text.end(), '\\', '/');
#endif
    const fs::path given(text);
    std::error_code ec;
    for (const fs::path& p : {given.is_absolute() ? given : fs::path(dir) / given, fs::path(dir) / given.filename()}) {
        if (allowed(kind, p) && fs::is_regular_file(p, ec)) {
            const fs::path full = fs::weakly_canonical(p, ec);
            return ec ? p.string() : full.string();
        }
    }
    return {};
}

/// The lines of a DXF file that name another file, with their place in the text.
struct DxfName {
    Kind kind = Kind::Reference;
    std::size_t begin = 0;
    std::size_t end = 0;
};
std::vector<DxfName> dxf_names(std::string_view text) {
    std::vector<DxfName> out;
    std::size_t pos = 0;
    std::size_t begin = 0;
    std::size_t end = 0;
    const auto line = [&] {
        if (pos >= text.size()) {
            return false;
        }
        begin = pos;
        const std::size_t nl = text.find('\n', pos);
        end = nl == std::string_view::npos ? text.size() : nl;
        pos = end + 1;
        if (end > begin && text[end - 1] == '\r') {
            --end;
        }
        return true;
    };
    const auto trimmed = [&] {
        std::string_view v = text.substr(begin, end - begin);
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t')) {
            v.remove_prefix(1);
        }
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t')) {
            v.remove_suffix(1);
        }
        return std::string(v);
    };
    enum class In { Other, Block, Image } in = In::Other;
    bool reference = false;
    std::optional<DxfName> path;
    const auto close = [&] {
        if (path && (in == In::Image || (in == In::Block && reference))) {
            path->kind = in == In::Image ? Kind::Image : Kind::Reference;
            out.push_back(*path);
        }
        path.reset();
        reference = false;
    };
    while (line()) {
        const std::string code = trimmed();
        if (!line()) {
            break;
        }
        if (code == "0") {
            close();
            const std::string v = trimmed();
            in = v == "BLOCK" ? In::Block : v == "IMAGEDEF" ? In::Image : In::Other;
        } else if (in == In::Block && code == "70") {
            const std::string v = trimmed();
            reference = (std::strtol(v.c_str(), nullptr, 10) & 4) != 0;
        } else if (in != In::Other && code == "1" && end > begin && !path) {
            path = DxfName{Kind::Reference, begin, end};
        }
    }
    close();
    return out;
}

/// One file of the package while it is made: the names its drawing gives, by file.
struct Entry {
    TransmitFile file;
    std::optional<Document> doc; ///< a .musa drawing
    std::string text;            ///< a .dxf drawing
    std::map<std::pair<Kind, std::string>, std::string> names; ///< as it names a file -> as the package does
};

void fonts_of(const Document& doc, std::set<std::string>& out) {
    const auto add = [&](const std::string& f) {
        if (!f.empty()) {
            out.insert(f);
        }
    };
    for (const TextStyle& s : doc.text_styles) {
        add(s.font);
    }
    const auto texts = [&](const auto& d) {
        for (const DocText& t : d.texts) {
            add(t.font);
        }
        for (const DocMText& m : d.mtexts) {
            add(m.font);
        }
        for (const DocAttDef& a : d.attdefs) {
            add(a.text.font);
        }
    };
    texts(doc);
    for (const DocBlockDef& b : doc.block_defs) {
        texts(b);
    }
    for (const DocLeader& l : doc.leaders) {
        add(l.font);
    }
    for (const DocMLeader& l : doc.mleaders) {
        add(l.font);
    }
}

class Collector {
public:
    explicit Collector(const TransmitOptions& options) : options_(options) {}

    IoResult run(const std::string& path) {
        std::error_code ec;
        const fs::path full = fs::weakly_canonical(fs::path(path), ec);
        const std::string root = ec ? path : full.string();
        Entry first;
        first.file = {Kind::Drawing, root, unique(fs::path(root).filename().string()), {}, false};
        seen_[root] = 0;
        entries.push_back(std::move(first));
        if (const IoResult r = open(0); !r.ok) {
            return r;
        }
        // The list grows as the references name files of their own.
        for (std::size_t i = 1; i < entries.size(); ++i) {
            if (entries[i].file.kind == Kind::Reference && !entries[i].file.missing && !open(i).ok) {
                entries[i].file.missing = true; // there, and not a drawing that opens
            }
        }
        if (options_.fonts && !fonts.empty()) {
            pack_fonts();
        }
        return IoResult::success({});
    }

    std::vector<Entry> entries;
    std::set<std::string> fonts;
    std::vector<std::string> fonts_absent;
    std::vector<std::string> fonts_restricted;

private:
    void pack_fonts() {
        const std::vector<FontFile> have =
            installed_fonts(options_.font_folders.empty() ? font_folders() : options_.font_folders);
        for (const std::string& named : fonts) {
            bool packed = false;
            bool kept = false;
            for (const FontFile& f : have) { // a family's regular, bold and italic are files of their own
                if (!font_file_is(f, named)) {
                    continue;
                }
                if (f.restricted) {
                    kept = true;
                    continue;
                }
                packed = true;
                if (seen_.try_emplace(f.path, entries.size()).second) {
                    Entry e;
                    e.file = {Kind::Font, f.path, unique(fs::path(f.path).filename().string()), entries[0].file.name, false};
                    entries.push_back(std::move(e));
                }
            }
            if (!packed) {
                (kept ? fonts_restricted : fonts_absent).push_back(named);
            }
        }
    }

    std::string unique(const std::string& name) {
        const fs::path p(name);
        std::string out = name;
        for (int n = 2; !taken_.insert(lower(out)).second; ++n) {
            out = p.stem().string() + "-" + std::to_string(n) + p.extension().string();
        }
        return out;
    }

    /// `as_written` is the name as the drawing's file has it; a DXF may write it in codes.
    void need(std::size_t by, Kind kind, const std::string& as_written) {
        if (as_written.empty() || entries[by].names.contains({kind, as_written})) {
            return;
        }
        const std::string named = entries[by].doc ? as_written : dxf_unescape_unicode(as_written);
        const std::string dir = fs::path(entries[by].file.path).parent_path().string();
        std::string full;
        // An image of a .musa drawing is inside the drawing's folder, or it is not drawn.
        if (kind == Kind::Image && entries[by].doc) {
            std::string inside;
            std::error_code ec;
            if (resolve_image_path(dir, named, inside) && allowed(kind, inside) && fs::is_regular_file(inside, ec)) {
                full = inside;
            }
        } else {
            full = locate(kind, dir, named);
        }
        const std::string key = full.empty() ? "?" + named : full;
        const auto [it, fresh] = seen_.try_emplace(key, entries.size());
        if (fresh) {
            std::string plain = named;
            std::replace(plain.begin(), plain.end(), '\\', '/');
            Entry e;
            e.file = {kind, full.empty() ? named : full,
                      unique(fs::path(full.empty() ? plain : full).filename().string()), entries[by].file.name, full.empty()};
            entries.push_back(std::move(e));
        }
        entries[by].names[{kind, as_written}] = entries[it->second].file.name;
    }

    IoResult open(std::size_t i) {
        const std::string path = entries[i].file.path;
        if (extension(path) == ".dxf") {
            Document doc;
            if (const IoResult r = load_dxf(path, doc); !r.ok) {
                return r;
            }
            fonts_of(doc, fonts);
            if (!read_file(path, entries[i].text)) {
                return IoResult::failure("Cannot open file: " + path);
            }
            const std::string text = entries[i].text;
            for (const DxfName& n : dxf_names(text)) {
                need(i, n.kind, text.substr(n.begin, n.end - n.begin));
            }
            return IoResult::success({});
        }
        Document doc;
        if (const IoResult r = load_native(path, doc); !r.ok) {
            return r;
        }
        fonts_of(doc, fonts);
        if (i == 0 && options_.bind) {
            bind_references(doc);
        }
        entries[i].doc = std::move(doc);
        std::vector<std::pair<Kind, std::string>> uses;
        for (const DocBlockDef& b : entries[i].doc->block_defs) {
            uses.emplace_back(Kind::Reference, b.xref_path);
        }
        for (const DocImageDef& d : entries[i].doc->image_defs) {
            if (d.bytes.empty()) {
                uses.emplace_back(Kind::Image, d.source);
            }
        }
        for (const DataLink& l : entries[i].doc->data_links) {
            uses.emplace_back(Kind::Data, l.path);
        }
        for (const auto& [kind, named] : uses) {
            need(i, kind, named);
        }
        return IoResult::success({});
    }

    const TransmitOptions& options_;
    std::set<std::string> taken_;
    std::map<std::string, std::size_t> seen_;
};

/// The drawing's bytes with every name as the package has it.
std::string packed(const Entry& e) {
    const auto name = [&](Kind kind, const std::string& named) {
        const auto it = e.names.find({kind, named});
        return it != e.names.end() ? it->second : named;
    };
    if (!e.doc) {
        std::string out;
        std::size_t at = 0;
        for (const DxfName& n : dxf_names(e.text)) {
            out.append(e.text, at, n.begin - at);
            out += dxf_escape_unicode(name(n.kind, e.text.substr(n.begin, n.end - n.begin)));
            at = n.end;
        }
        out.append(e.text, at);
        return out;
    }
    Document doc = *e.doc;
    for (DocBlockDef& b : doc.block_defs) {
        b.xref_path = name(Kind::Reference, b.xref_path);
    }
    for (DocImageDef& d : doc.image_defs) {
        if (d.bytes.empty()) {
            d.source = name(Kind::Image, d.source);
        }
    }
    for (DataLink& l : doc.data_links) {
        l.path = name(Kind::Data, l.path);
    }
    return serialize_native(doc);
}

const char* kind_name(Kind k) {
    switch (k) {
    case Kind::Drawing:
        return "drawing";
    case Kind::Reference:
        return "reference";
    case Kind::Image:
        return "image";
    case Kind::Font:
        return "font";
    case Kind::Data:
        return "data link";
    }
    return "";
}

} // namespace

std::size_t TransmitPackage::missing() const {
    return static_cast<std::size_t>(
        std::count_if(files.begin(), files.end(), [](const TransmitFile& f) { return f.missing; }));
}

void bind_references(Document& doc) {
    std::map<std::string, std::string> renamed;
    std::set<std::string> taken;
    for (const DocBlockDef& b : doc.block_defs) {
        taken.insert(lower(b.name));
    }
    std::vector<std::string> bound;
    for (DocBlockDef& b : doc.block_defs) {
        if (!b.xref_path.empty()) {
            bound.push_back(b.name + "|");
            b.xref_path.clear();
            b.xref_flags = 0;
        }
    }
    for (DocBlockDef& b : doc.block_defs) {
        for (const std::string& prefix : bound) {
            if (!b.name.starts_with(prefix)) {
                continue;
            }
            const std::string origin = prefix.substr(0, prefix.size() - 1);
            const std::string own = b.name.substr(prefix.size());
            std::string to;
            for (int n = 0; to.empty() || !taken.insert(lower(to)).second; ++n) {
                to = origin + "$" + std::to_string(n) + "$" + own;
            }
            renamed[b.name] = to;
            b.name = to;
            break;
        }
    }
    const auto fix = [&](std::string& name) {
        if (const auto it = renamed.find(name); it != renamed.end()) {
            name = it->second;
        }
    };
    for (DocInsert& in : doc.inserts) {
        fix(in.block_name);
    }
    for (DocBlockDef& b : doc.block_defs) {
        for (DocInsert& in : b.inserts) {
            fix(in.block_name);
        }
    }
    for (DocMLeader& l : doc.mleaders) {
        fix(l.content_block);
    }
}

std::string zip_archive(const std::vector<std::pair<std::string, std::string>>& files) {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) {
                c = (c & 1u) != 0 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[i] = c;
        }
        return t;
    }();
    std::string out;
    std::string directory;
    const auto le = [](std::string& s, std::size_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) {
            s += static_cast<char>((v >> (8 * i)) & 0xFFu);
        }
    };
    for (const auto& [name, bytes] : files) {
        std::uint32_t crc = 0xFFFFFFFFu;
        for (const char c : bytes) {
            crc = table[(crc ^ static_cast<unsigned char>(c)) & 0xFFu] ^ (crc >> 8);
        }
        crc ^= 0xFFFFFFFFu;
        const std::size_t at = out.size();
        // Version 2.0, names in UTF-8 (bit 11), stored, 1 January 1980.
        const auto common = [&](std::string& s) {
            le(s, 20, 2);
            le(s, 0x0800, 2);
            le(s, 0, 2);
            le(s, 0, 2);
            le(s, 0x0021, 2);
            le(s, crc, 4);
            le(s, bytes.size(), 4);
            le(s, bytes.size(), 4);
            le(s, name.size(), 2);
            le(s, 0, 2);
        };
        le(out, 0x04034b50u, 4);
        common(out);
        out += name;
        out += bytes;
        le(directory, 0x02014b50u, 4);
        le(directory, 20, 2);
        common(directory);
        le(directory, 0, 2); // comment
        le(directory, 0, 2); // disk
        le(directory, 0, 2);
        le(directory, 0, 4);
        le(directory, at, 4);
        directory += name;
    }
    const std::size_t start = out.size();
    out += directory;
    le(out, 0x06054b50u, 4);
    le(out, 0, 4);
    le(out, files.size(), 2);
    le(out, files.size(), 2);
    le(out, directory.size(), 4);
    le(out, start, 4);
    le(out, 0, 2);
    return out;
}

IoResult transmit_files(const std::string& path, const TransmitOptions& options, TransmitPackage& out) {
    Collector c(options);
    const IoResult r = c.run(path);
    if (!r.ok) {
        return r;
    }
    out = {};
    for (const Entry& e : c.entries) {
        out.files.push_back(e.file);
    }
    out.fonts.assign(c.fonts.begin(), c.fonts.end());
    out.fonts_absent = std::move(c.fonts_absent);
    out.fonts_restricted = std::move(c.fonts_restricted);
    return r;
}

IoResult transmit(const std::string& path, const std::string& destination, const TransmitOptions& options) {
    Collector c(options);
    if (const IoResult r = c.run(path); !r.ok) {
        return r;
    }
    const std::string stem = fs::path(c.entries.front().file.name).stem().string();
    std::vector<std::pair<std::string, std::string>> files;
    std::string list = "Files of " + c.entries.front().file.name + "\r\n\r\n";
    std::size_t missing = 0;
    for (const Entry& e : c.entries) {
        list += e.file.name + "  (" + kind_name(e.file.kind) +
                (e.file.used_by.empty() ? "" : ", used by " + e.file.used_by) + ")";
        if (e.file.missing) {
            ++missing;
            list += "  MISSING: " + e.file.path + "\r\n";
            continue;
        }
        list += "\r\n";
        std::string bytes;
        if (e.file.kind == Kind::Drawing || e.file.kind == Kind::Reference) {
            bytes = packed(e);
        } else if (!read_file(e.file.path, bytes)) {
            return IoResult::failure("Cannot open file: " + e.file.path);
        }
        files.emplace_back(e.file.name, std::move(bytes));
    }
    if (options.dxf && c.entries.front().doc) {
        Document doc = *c.entries.front().doc;
        for (std::size_t i = 0; i < doc.image_defs.size(); ++i) {
            DocImageDef& d = doc.image_defs[i];
            if (d.bytes.empty()) {
                const auto it = c.entries.front().names.find({Kind::Image, d.source});
                d.source = it != c.entries.front().names.end() ? it->second : d.source;
                continue;
            }
            const bool jpeg = d.bytes.size() > 2 && d.bytes[0] == 0xFF && d.bytes[1] == 0xD8;
            const std::string name = stem + "-image" + std::to_string(i + 1) + (jpeg ? ".jpg" : ".png");
            if (options.dxf_version != DxfVersion::R12) {
                files.emplace_back(name, std::string(d.bytes.begin(), d.bytes.end()));
                list += name + "  (image of the DXF copy)\r\n";
            }
            d.source = name;
            d.bytes.clear();
        }
        for (DocBlockDef& b : doc.block_defs) {
            const auto it = c.entries.front().names.find({Kind::Reference, b.xref_path});
            b.xref_path = it != c.entries.front().names.end() ? it->second : b.xref_path;
        }
        R12Conversions done;
        files.emplace_back(stem + ".dxf",
                           options.dxf_version == DxfVersion::R12 ? serialize_dxf_r12(doc, done)
                                                                      : serialize_dxf(doc, options.dxf_version));
        list += stem + ".dxf  (DXF copy)\r\n";
    }
    const auto fonts = [&](const char* title, const auto& names) {
        if (!names.empty()) {
            list += std::string("\r\n") + title + "\r\n";
            for (const std::string& f : names) {
                list += f + "\r\n";
            }
        }
    };
    if (options.fonts) {
        fonts("Fonts used (install the font files to see the texts as they were drawn):", c.fonts);
        fonts("Fonts not included, not installed here:", c.fonts_absent);
        fonts("Fonts not included, their license does not allow it:", c.fonts_restricted);
    } else {
        fonts("Fonts used, not included:", c.fonts);
    }
    files.emplace_back(stem + "-files.txt", list);

    std::error_code ec;
    if (extension(destination) == ".zip") {
        std::size_t total = 0;
        for (const auto& [name, bytes] : files) {
            total += bytes.size() + 2 * name.size() + 100;
        }
        if (total >= 0xFFFFFFFFu || files.size() >= 0xFFFF) {
            return IoResult::failure("The files are too large for one ZIP file: choose a folder.");
        }
        if (const IoResult r = write_file(destination, zip_archive(files)); !r.ok) {
            return r;
        }
    } else {
        const fs::path folder(destination);
        fs::create_directories(folder, ec);
        if (!fs::is_directory(folder, ec)) {
            return IoResult::failure("Cannot make the folder: " + destination);
        }
        // Checked before anything is written: never over an original, nor over another file unasked.
        for (const auto& [name, bytes] : files) {
            const fs::path to = folder / fs::path(name);
            for (const Entry& e : c.entries) {
                if (!e.file.missing && fs::exists(to, ec) && fs::equivalent(to, fs::path(e.file.path), ec)) {
                    return IoResult::failure("The drawing's own files are in that folder: choose another one.");
                }
            }
            if (!options.overwrite && fs::exists(to, ec)) {
                return IoResult::failure(name + " is already in that folder.");
            }
        }
        for (const auto& [name, bytes] : files) {
            if (const IoResult r = write_file((folder / fs::path(name)).string(), bytes); !r.ok) {
                return r;
            }
        }
    }
    std::string said = std::to_string(files.size()) + (files.size() == 1 ? " file" : " files") + " packed into " + destination;
    if (missing != 0) {
        said += "; " + std::to_string(missing) + (missing == 1 ? " file is missing" : " files are missing") +
                ", see " + stem + "-files.txt";
    }
    return IoResult::success(said + ".");
}

} // namespace musacad::core::io
