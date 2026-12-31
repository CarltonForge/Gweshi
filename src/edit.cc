#include "edit.hpp"

import std;

namespace {

std::string trim_block(std::string_view sv) {
    while (!sv.empty() && (sv.front() == '\n' || sv.front() == '\r')) {
        sv.remove_prefix(1);
    }
    constexpr std::string_view whitespace = " \t\n\r\f\v";
    const auto end = sv.find_last_not_of(whitespace);
    if (end == std::string_view::npos)
        return {};
    return std::string(sv.substr(0, end + 1));
}

} // namespace

std::size_t count_occurrences(std::string_view haystack, std::string_view needle) {
    if (needle.empty())
        return 0;
    std::size_t count = 0;
    std::size_t pos = 0;
    while ((pos = haystack.find(needle, pos)) != std::string_view::npos) {
        ++count;
        pos += needle.size();
    }
    return count;
}

std::expected<std::vector<FileEdit>, std::string> parse_edits(std::string_view response) {
    constexpr std::string_view search_marker = "<<<<<<< SEARCH";
    constexpr std::string_view separator_marker = "=======";
    constexpr std::string_view replace_marker = ">>>>>>> REPLACE";

    std::vector<FileEdit> edits;
    std::string_view remaining = response;

    while (true) {
        auto search_start = remaining.find(search_marker);
        if (search_start == std::string_view::npos) {
            break;
        }

        remaining.remove_prefix(search_start + search_marker.size());

        auto separator_start = remaining.find(separator_marker);
        if (separator_start == std::string_view::npos) {
            return std::unexpected("SEARCH block is missing ======= separator");
        }

        std::string search = trim_block(remaining.substr(0, separator_start));
        if (search.empty()) {
            return std::unexpected("SEARCH block contains empty search text");
        }

        remaining.remove_prefix(separator_start + separator_marker.size());

        auto replace_start = remaining.find(replace_marker);
        if (replace_start == std::string_view::npos) {
            return std::unexpected("SEARCH block is missing >>>>>>> REPLACE marker");
        }

        std::string replace = trim_block(remaining.substr(0, replace_start));
        edits.push_back(FileEdit{std::move(search), std::move(replace)});

        remaining.remove_prefix(replace_start + replace_marker.size());
    }

    if (edits.empty()) {
        return std::unexpected("No valid SEARCH/REPLACE blocks were found in the model response");
    }

    return edits;
}

std::expected<void, std::string> validate_edits(const Project &project, std::string_view path,
                                                std::span<const FileEdit> edits) {
    auto current = project.read_file(path);
    if (!current) {
        return std::unexpected(current.error());
    }

    for (std::size_t i = 0; i < edits.size(); ++i) {
        std::size_t matches = count_occurrences(*current, edits[i].search);

        if (matches == 0) {
            return std::unexpected(std::format("Edit {}: search text was not found in {}", i + 1, path));
        }

        if (matches > 1) {
            return std::unexpected(std::format("Edit {}: search text matched {} times in {}. Refusing ambiguous edit.",
                                               i + 1, matches, path));
        }
    }

    return {};
}

std::expected<void, std::string> apply_edits(const Project &project, std::string_view path,
                                             std::span<const FileEdit> edits) {
    if (auto valid = validate_edits(project, path, edits); !valid) {
        return std::unexpected(valid.error());
    }

    auto current = project.read_file(path);
    if (!current) {
        return std::unexpected(current.error());
    }

    for (const auto &edit : edits) {
        auto pos = current->find(edit.search);
        if (pos != std::string::npos) {
            current->replace(pos, edit.search.size(), edit.replace);
        }
    }

    return project.write_file(path, *current);
}

std::expected<std::vector<FileWrite>, std::string> parse_multi_files(std::string_view response) {
    constexpr std::string_view start_prefix = "<<<FILE:";
    constexpr std::string_view start_suffix = ">>>";
    constexpr std::string_view end_marker = "<<<END_FILE>>>";

    std::vector<FileWrite> files;
    std::string_view remaining = response;

    while (true) {
        auto header_start = remaining.find(start_prefix);
        if (header_start == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(header_start + start_prefix.size());

        auto header_end = remaining.find(start_suffix);
        if (header_end == std::string_view::npos) {
            return std::unexpected("Malformed <<<FILE: path>>> header");
        }

        std::string_view raw_path = remaining.substr(0, header_end);
        while (!raw_path.empty() && (raw_path.front() == ' ' || raw_path.front() == '\t')) {
            raw_path.remove_prefix(1);
        }
        while (!raw_path.empty() && (raw_path.back() == ' ' || raw_path.back() == '\t')) {
            raw_path.remove_suffix(1);
        }

        if (raw_path.empty()) {
            return std::unexpected("Empty file path in <<<FILE: >>> block");
        }

        remaining.remove_prefix(header_end + start_suffix.size());
        if (!remaining.empty() && remaining.front() == '\r')
            remaining.remove_prefix(1);
        if (!remaining.empty() && remaining.front() == '\n')
            remaining.remove_prefix(1);

        auto body_end = remaining.find(end_marker);
        if (body_end == std::string_view::npos) {
            return std::unexpected(std::format("Missing <<<END_FILE>>> for {}", raw_path));
        }

        std::string_view body = remaining.substr(0, body_end);
        if (!body.empty() && body.back() == '\n')
            body.remove_suffix(1);
        if (!body.empty() && body.back() == '\r')
            body.remove_suffix(1);

        std::string lower_body(body);
        for (char& c : lower_body) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (lower_body.find("// put ") != std::string::npos ||
            lower_body.find("// your code here") != std::string::npos ||
            lower_body.find("// implementation here") != std::string::npos ||
            lower_body.find("// todo: implement") != std::string::npos) {
            return std::unexpected(std::format("Generated {} contained lazy placeholder comments instead of full code", raw_path));
        }

        files.push_back(FileWrite{.path = std::string(raw_path), .contents = std::string(body)});

        remaining.remove_prefix(body_end + end_marker.size());
    }

    if (files.empty()) {
        return std::unexpected("No <<<FILE: path>>> blocks found in response");
    }

    return files;
}
