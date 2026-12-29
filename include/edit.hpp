
#pragma once

#include "project.hpp"
import std;

struct FileEdit {
    std::string search;
    std::string replace;
};

std::size_t count_occurrences(std::string_view haystack, std::string_view needle);

std::expected<std::vector<FileEdit>, std::string> parse_edits(std::string_view response);

std::expected<void, std::string> validate_edits(
    const Project& project,
    std::string_view path,
    std::span<const FileEdit> edits
);

std::expected<void, std::string> apply_edits(
    const Project& project,
    std::string_view path,
    std::span<const FileEdit> edits
);
