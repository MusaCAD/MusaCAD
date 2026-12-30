#pragma once
// A temporary folder that belongs to one test process.
//
// CTest runs every test case as its own process, side by side. Tests that wrote
// to a fixed name in the shared temporary folder deleted each other's files.
// Tests call test_temp::dir() instead of std::filesystem::temp_directory_path():
// the folder is new for each process (process id plus a random part) and is
// removed again when the process ends. Inside it the tests keep their own names.
#include <unistd.h>

#include <filesystem>
#include <random>
#include <string>
#include <system_error>

namespace test_temp {

namespace detail {
struct Folder {
    std::filesystem::path path;
    Folder() {
        std::random_device rd;
        const auto base = std::filesystem::temp_directory_path();
        for (int attempt = 0; attempt < 100; ++attempt) {
            auto candidate = base / ("musacad_test_" + std::to_string(::getpid()) + "_" +
                                     std::to_string(rd()));
            std::error_code ec;
            if (std::filesystem::create_directory(candidate, ec)) {
                path = candidate;
                return;
            }
        }
        path = base;  // Could not make a folder of our own: fall back to the shared one.
    }
    ~Folder() {
        std::error_code ec;
        if (path != std::filesystem::temp_directory_path()) std::filesystem::remove_all(path, ec);
    }
};
}  // namespace detail

// The temporary folder of this process.
inline const std::filesystem::path& dir() {
    static detail::Folder folder;
    return folder.path;
}

// A path for a file or folder called `name` inside it.
inline std::filesystem::path path(const std::string& name) { return dir() / name; }

}  // namespace test_temp
