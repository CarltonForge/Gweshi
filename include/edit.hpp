#pragma once

#include "project.hpp"
import std;

struct FileEdit {
    std::string search;
    std::string replace;
};

struct FileWrite {
    std::string path;
    std::string contents;
};

std::size_t count_occurrences(std::string_view haystack, std::string_view needle);

[[nodiscard]] std::expected<std::vector<FileEdit>, std::string> parse_edits(std::string_view response);

[[nodiscard]] std::expected<void, std::string> validate_edits(const Project &project, std::string_view path,
                                                              std::span<const FileEdit> edits);

[[nodiscard]] std::expected<void, std::string> apply_edits(const Project &project, std::string_view path,
                                                           std::span<const FileEdit> edits);

[[nodiscard]] std::expected<std::vector<FileWrite>, std::string> parse_multi_files(std::string_view response);

// Detect if a response was truncated (cut off mid-generation)
[[nodiscard]] bool is_response_truncated(std::string_view response);

// Generate line hints by searching for keywords from the request
[[nodiscard]] std::string generate_line_hints(std::string_view file_content, std::string_view request);