#include "edit.hpp"
#include "runtime.hpp"  // for trim()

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

// First line that is exactly `marker` (trailing blanks allowed), so that a
// comment such as "// =======" is not taken for a separator.
std::size_t find_marker(std::string_view text, std::string_view marker) {
    for (auto pos = text.find(marker); pos != std::string_view::npos; pos = text.find(marker, pos + 1)) {
        if (pos != 0 && text[pos - 1] != '\n')
            continue;
        auto rest = text.substr(pos + marker.size());
        rest = rest.substr(0, rest.find('\n'));
        if (rest.find_first_not_of(" \t\r") == std::string_view::npos)
            return pos;
    }
    return std::string_view::npos;
}

// Applies every edit in memory, in order. Any failure rejects the whole set.
std::expected<std::string, std::string> patch(std::string content, std::string_view path,
                                              std::span<const FileEdit> edits) {
    for (std::size_t i = 0; i < edits.size(); ++i) {
        const auto &search = edits[i].search;
        const auto pos = content.find(search);
        if (pos == std::string::npos) {
            return std::unexpected(std::format("Edit {}: search text was not found in {}", i + 1, path));
        }
        if (content.find(search, pos + 1) != std::string::npos) {
            return std::unexpected(std::format(
                "Edit {}: search text matched more than once in {}. Include more surrounding lines.", i + 1, path));
        }
        content.replace(pos, search.size(), edits[i].replace);
    }
    return content;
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
        const auto search_start = find_marker(remaining, search_marker);
        if (search_start == std::string_view::npos) {
            break;
        }
        remaining.remove_prefix(search_start + search_marker.size());

        const auto separator_start = find_marker(remaining, separator_marker);
        if (separator_start == std::string_view::npos) {
            return std::unexpected("SEARCH block is missing ======= separator");
        }

        std::string search = trim_block(remaining.substr(0, separator_start));
        if (search.empty()) {
            return std::unexpected("SEARCH block contains empty search text");
        }
        remaining.remove_prefix(separator_start + separator_marker.size());

        const auto replace_start = find_marker(remaining, replace_marker);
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
    if (auto patched = patch(std::move(*current), path, edits); !patched) {
        return std::unexpected(patched.error());
    }
    return {};
}

std::expected<void, std::string> apply_edits(const Project &project, std::string_view path,
                                             std::span<const FileEdit> edits) {
    auto current = project.read_file(path);
    if (!current) {
        return std::unexpected(current.error());
    }
    auto patched = patch(std::move(*current), path, edits);
    if (!patched) {
        return std::unexpected(patched.error());
    }
    return project.write_file(path, *patched);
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
        for (char &c : lower_body)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        
        constexpr std::string_view lazy_patterns[] = {
            "// put ", "// your code here", "// implementation here", 
            "// todo: implement", "// ...", "/* ... */", 
            "// rest of code", "// existing code", "// ... rest of file"
        };
        
        for (std::string_view pattern : lazy_patterns) {
            if (lower_body.find(pattern) != std::string_view::npos) {
                return std::unexpected(
                    std::format("Generated {} contained lazy placeholder comments instead of full code", raw_path));
            }
        }

        files.push_back(FileWrite{.path = std::string(raw_path), .contents = std::string(body)});
        remaining.remove_prefix(body_end + end_marker.size());
    }

    if (files.empty()) {
        return std::unexpected("No <<<FILE: path>>> blocks found in response");
    }
    return files;
}

// ============================================================
// NEW FUNCTIONS - placed OUTSIDE the anonymous namespace
// ============================================================

bool is_response_truncated(std::string_view response) {
    // Count SEARCH and REPLACE markers
    std::size_t search_count = 0;
    std::size_t replace_count = 0;
    
    constexpr std::string_view search_marker = "<<<<<<< SEARCH";
    constexpr std::string_view replace_marker = ">>>>>>> REPLACE";
    
    std::size_t pos = 0;
    while ((pos = response.find(search_marker, pos)) != std::string_view::npos) {
        ++search_count;
        pos += search_marker.size();
    }
    
    pos = 0;
    while ((pos = response.find(replace_marker, pos)) != std::string_view::npos) {
        ++replace_count;
        pos += replace_marker.size();
    }
    
    // Truncated if markers don't match or no blocks at all
    if (search_count != replace_count) return true;
    if (search_count == 0) return true;
    
    // Check if response ends with proper closing
    auto trimmed = trim(response);
    if (!trimmed.ends_with(">>>>>>> REPLACE")) return true;
    
    return false;
}

std::string generate_line_hints(std::string_view file_content, std::string_view request) {
    // Extract keywords from request (split by spaces, filter short words)
    std::vector<std::string> keywords;
    constexpr std::string_view delimiters = " \t\n\r";
    std::size_t start = 0;
    
    while (start < request.size()) {
        std::size_t end = request.find_first_of(delimiters, start);
        if (end == std::string_view::npos) end = request.size();
        
        std::string_view word = request.substr(start, end - start);
        if (word.size() >= 4) { // Only consider words 4+ chars
            keywords.push_back(std::string(word));
        }
        
        start = (end == std::string_view::npos) ? request.size() : end + 1;
    }
    
    if (keywords.empty()) return "";
    
    // Search for keywords in file and collect line numbers
    std::vector<std::pair<std::size_t, std::string>> matches; // (line_num, keyword)
    std::size_t line_num = 1;
    std::size_t pos = 0;
    
    while (pos < file_content.size()) {
        std::size_t line_end = file_content.find('\n', pos);
        if (line_end == std::string_view::npos) line_end = file_content.size();
        
        std::string_view line = file_content.substr(pos, line_end - pos);
        
        for (const auto& keyword : keywords) {
            if (line.find(keyword) != std::string_view::npos) {
                matches.push_back({line_num, keyword});
            }
        }
        
        pos = (line_end == file_content.size()) ? file_content.size() : line_end + 1;
        ++line_num;
    }
    
    if (matches.empty()) return "";
    
    // Generate hint string
    std::string hints = "HINT: The relevant code is likely around these lines:\n";
    for (const auto& [line, keyword] : matches) {
        hints += std::format("- Line {} (contains \"{}\")\n", line, keyword);
    }
    hints += "\nUse these line numbers to locate the exact code to modify.";
    
    return hints;
}