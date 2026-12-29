
#include "project.hpp"

import std;

namespace fs = std::filesystem;

Project::Project(fs::path root) : root_(std::move(root)) {}

std::expected<fs::path, std::string> Project::safe_path(std::string_view rel_path) const {
    fs::path requested(rel_path);
    if (requested.is_absolute()) {
        return std::unexpected("Absolute paths are not allowed");
    }

    std::error_code ec;
    fs::path canonical_root = fs::weakly_canonical(root_, ec);
    if (ec) {
        return std::unexpected(std::format("Failed to resolve project root: {}", ec.message()));
    }

    fs::path full = fs::weakly_canonical(root_ / requested, ec);
    if (ec) {
        return std::unexpected(std::format("Invalid path '{}': {}", rel_path, ec.message()));
    }

    // Verify canonical path starts with canonical_root
    auto [root_end, full_it] = std::mismatch(
        canonical_root.begin(), canonical_root.end(),
        full.begin(), full.end()
    );

    if (root_end != canonical_root.end()) {
        return std::unexpected("Path escapes project directory");
    }

    return full;
}

std::expected<std::string, std::string> Project::read_file(std::string_view path) const {
    auto resolved = safe_path(path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::ifstream file(*resolved, std::ios::binary);
    if (!file) {
        return std::unexpected(std::format("Could not open {}", path));
    }

    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

std::expected<void, std::string> Project::write_file(std::string_view path, std::string_view contents) const {
    auto resolved = safe_path(path);
    if (!resolved) {
        return std::unexpected(resolved.error());
    }

    std::error_code ec;
    if (resolved->has_parent_path()) {
        fs::create_directories(resolved->parent_path(), ec);
        if (ec) {
            return std::unexpected(std::format("Failed to create directories: {}", ec.message()));
        }
    }

    std::ofstream file(*resolved, std::ios::binary | std::ios::trunc);
    if (!file) {
        return std::unexpected(std::format("Could not write {}", path));
    }

    file.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    if (!file) {
        return std::unexpected(std::format("Failed while writing {}", path));
    }

    return {};
}

std::expected<std::vector<fs::path>, std::string> Project::list_files() const {
    std::vector<fs::path> files;
    if (auto res = walk(root_, files); !res) {
        return std::unexpected(res.error());
    }
    return files;
}

std::expected<void, std::string> Project::walk(
    const fs::path& directory,
    std::vector<fs::path>& files
) const {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(directory, ec)) {
        if (ec) {
            return std::unexpected(std::format("Directory read error: {}", ec.message()));
        }

        const auto& path = entry.path();
        if (entry.is_directory(ec)) {
            auto name = path.filename().string();
            if (name == "target" || name == ".git" || name == "build" || name == ".gweshi") {
                continue;
            }
            if (auto res = walk(path, files); !res) {
                return res;
            }
        } else if (entry.is_regular_file(ec)) {
            if (path.filename()== "json.hpp") continue;
            files.push_back(path);
        }
    }
    return {};
}
