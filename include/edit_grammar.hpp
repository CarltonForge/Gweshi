#pragma once

import std;

namespace prompts {

// GBNF grammar (llama.cpp) for edit replies. SEARCH can only be consecutive
// lines of `file`, so the model cannot misquote it. Expects LF line endings.
// Returns "" for an empty or very long file: generate without a grammar then.
inline std::string edit_grammar(std::string_view file, std::size_t max_lines = 400) {
    std::vector<std::string_view> lines;
    while (!file.empty()) {
        const auto nl = file.find('\n');
        lines.push_back(file.substr(0, nl));
        if (nl == std::string_view::npos) break;
        file.remove_prefix(nl + 1);
    }
    if (lines.empty() || lines.size() > max_lines) return {};

    std::string rules, starts;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        rules += std::format("s{} ::= \"", i);
        for (const char c : lines[i]) {
            if (c == '\\' || c == '"') { rules += '\\'; rules += c; }
            else if (c == '\t') rules += "\\t";
            else if (c == '\r') rules += "\\r";
            else rules += c;
        }
        rules += "\\n\"";
        if (i + 1 < lines.size()) rules += std::format(" s{}?", i + 1);
        rules += '\n';

        // A SEARCH block may not start on a blank line.
        if (lines[i].find_first_not_of(" \t\r") != std::string_view::npos) {
            if (!starts.empty()) starts += " | ";
            starts += std::format("s{}", i);
        }
    }
    if (starts.empty()) return {};

    const std::string header = R"G(root ::= block block? block?
block ::= "<<<<<<< SEARCH\n" search "=======\n" line* ">>>>>>> REPLACE\n"
line ::= ([^>\n] [^\n]* | ">" ([^>\n] [^\n]*)? | ">>" ([^>\n] [^\n]*)?)? "\n"
)G";
    return header + "search ::= " + starts + "\n" + rules;
}

} // namespace prompts
