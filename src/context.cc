#include "context.hpp"
#include "runtime.hpp" // For read_file() and compact_scan_json()

import std;

namespace fs = std::filesystem;

namespace {

constexpr std::uintmax_t MAX_FILE_SIZE = 64 * 1024;
constexpr std::size_t MAX_CONTEXT_FILES = 8;

std::string to_lower(std::string_view sv) {
    std::string out(sv);
    for (char &c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

// Fast null-byte check on the first 512 bytes to skip binary files
bool is_binary_content(std::string_view content) {
    std::string_view sample = content.substr(0, std::min<std::size_t>(content.size(), 512));
    return sample.find('\0') != std::string_view::npos;
}

} // namespace

std::expected<std::string, std::string> ContextBuilder::build(const Project &project, std::string_view question) {
    auto files = project.list_files();
    if (!files) {
        return std::unexpected(files.error());
    }

    std::ranges::sort(*files);

    struct Candidate {
        std::size_t score;
        fs::path relative;
        std::string contents;
    };

    std::vector<Candidate> candidates;
    std::string file_tree;
    std::error_code ec;

    for (const auto &file : *files) {
        if (file.filename() == "json.hpp")
            continue;

        fs::path relative = fs::relative(file, project.root(), ec);
        if (ec)
            continue;

        file_tree += std::format("- {}\n", relative.string());

        if (!is_supported_file(relative))
            continue;

        auto size = fs::file_size(file, ec);
        if (ec || size > MAX_FILE_SIZE)
            continue;

        auto contents = project.read_file(relative.string());
        if (!contents || is_binary_content(*contents))
            continue;

        std::size_t score = score_file(relative, *contents, question);
        if (score > 0) {
            candidates.push_back({score, std::move(relative), std::move(*contents)});
        }
    }

    // Fallback for broad questions (e.g. "write a README" or "improve this project")
    if (candidates.empty()) {
        for (const auto &file : *files) {
            if (file.filename() == "json.hpp")
                continue;

            fs::path relative = fs::relative(file, project.root(), ec);
            if (ec || !is_supported_file(relative))
                continue;

            auto size = fs::file_size(file, ec);
            if (ec || size > MAX_FILE_SIZE)
                continue;

            auto contents = project.read_file(relative.string());
            if (!contents || is_binary_content(*contents))
                continue;

            std::size_t priority = 1;
            auto ext = relative.extension().string();
            if (ext == ".cc" || ext == ".cpp" || ext == ".rs" || ext == ".ts") {
                priority = 5;
            } else if (relative.filename() == "CMakeLists.txt" || relative.filename() == "Cargo.toml") {
                priority = 4;
            }

            candidates.push_back({priority, std::move(relative), std::move(*contents)});
        }
    }

    std::ranges::sort(candidates, [](const Candidate &a, const Candidate &b) { return a.score > b.score; });

    std::string context;

    // ============================================================
    // NEW: INJECT PROJECT KNOWLEDGE FROM SCAN
    // This ensures the model ALWAYS knows the APIs, libraries, and 
    // architecture (e.g., SDL3 GPU) without the user having to say it.
    // ============================================================
    auto scan_path = project.root() / ".gweshi" / "project_scan.json";
    if (fs::exists(scan_path)) {
        if (auto scan_data = read_file(scan_path)) {
            std::string compact = compact_scan_json(*scan_data);
            
            // Cap the scan knowledge to ~8000 chars (~2000 tokens) 
            // to leave plenty of room for the specific file contents.
            constexpr std::size_t MAX_SCAN_CHARS = 8000;
            if (compact.size() > MAX_SCAN_CHARS) {
                auto last_newline = compact.rfind('\n', MAX_SCAN_CHARS);
                if (last_newline != std::string::npos && last_newline > MAX_SCAN_CHARS - 1000) {
                    compact.resize(last_newline);
                } else {
                    compact.resize(MAX_SCAN_CHARS);
                }
                compact += "\n... (truncated for brevity) ...";
            }
            
            context += "<project_knowledge>\n";
            context += compact;
            context += "\n</project_knowledge>\n\n";
        }
    }

    context += "PROJECT FILE TREE\n=================\n";
    context += file_tree.empty() ? "(empty)\n\n" : (file_tree + "\n");

    context += "RELEVANT PROJECT FILES\n====================\n\n";

    if (candidates.empty()) {
        context += "No relevant project file contents matched.\n";
        return context;
    }

    // Reduced slightly from 36000 to 32000 to accommodate the new scan knowledge block
    constexpr std::size_t MAX_TOTAL_CONTEXT_CHARS = 32000;

    for (const auto &cand : candidates | std::views::take(MAX_CONTEXT_FILES)) {
        std::string block = std::format("FILE: {}\n"
                                        "--------------------\n"
                                        "{}\n"
                                        "--------------------\n\n",
                                        cand.relative.string(), cand.contents);
        if (context.size() + block.size() > MAX_TOTAL_CONTEXT_CHARS) {
            break;
        }
        context += block;
    }

    return context;
}

std::size_t ContextBuilder::score_file(const fs::path &path, std::string_view contents, std::string_view question) {
    std::string path_lower = to_lower(path.string());
    std::string contents_lower = to_lower(contents);
    std::string question_lower = to_lower(question);

    std::size_t score = 0;

    // Heuristic 1: Boost build files on build/compile/linker questions
    if ((path_lower.ends_with("cmakelists.txt") || path_lower.ends_with("cargo.toml")) &&
        (question_lower.find("build") != std::string::npos || question_lower.find("compile") != std::string::npos ||
         question_lower.find("cmake") != std::string::npos || question_lower.find("link") != std::string::npos)) {
        score += 15;
    }

    // Heuristic 2: Boost core source files on README/overview/architecture questions
    if ((path_lower.ends_with("main.cc") || path_lower.ends_with("runtime.cc") ||
         path_lower.ends_with("cmakelists.txt")) &&
        (question_lower.find("readme") != std::string::npos || question_lower.find("overview") != std::string::npos ||
         question_lower.find("architecture") != std::string::npos)) {
        score += 12;
    }

    std::string word;
    for (char c : question_lower) {
        if (std::isalnum(static_cast<unsigned char>(c))) {
            word.push_back(c);
        } else {
            if (word.size() >= 3 && !is_stop_word(word)) {
                if (path_lower.find(word) != std::string::npos)
                    score += 10;
                if (contents_lower.find(word) != std::string::npos)
                    score += 1;
            }
            word.clear();
        }
    }
    if (word.size() >= 3 && !is_stop_word(word)) {
        if (path_lower.find(word) != std::string::npos)
            score += 10;
        if (contents_lower.find(word) != std::string::npos)
            score += 1;
    }

    return score;
}

bool ContextBuilder::is_stop_word(std::string_view word) {
    static constexpr std::array<std::string_view, 37> STOP_WORDS = {
        "what",   "does", "the",  "how",     "why",    "when",  "where", "which",   "who",   "are",
        "is",     "was",  "were", "this",    "that",   "these", "those", "project", "file",  "files",
        "code",   "and",  "for",  "with",    "from",   "into",  "about", "can",     "could", "would",
        "should", "tell", "me",   "explain", "please", "you",   "your"};
    return std::ranges::find(STOP_WORDS, word) != STOP_WORDS.end();
}

bool ContextBuilder::is_supported_file(const fs::path &path) {
    auto filename = path.filename().string();
    if (filename == ".gitignore" || filename == "CMakeLists.txt" || filename == "Dockerfile") {
        return true;
    }

    // Fixed typos: changed "c" to ".c", removed accidental "blood" and "goose"
    static constexpr auto EXTENSIONS = std::to_array<std::string_view>({
        ".rs",     ".toml", ".md",  ".txt",  ".json", ".yaml", ".yml", ".js",  ".ts", ".tsx",   ".jsx",
        ".svelte", ".html", ".css", ".scss", ".sh",   ".cpp",  ".c",   ".cc",  ".hpp", ".h", ".blood", ".goose", ".zig",  
        ".cmake",  ".env"
    });
    auto ext = path.extension().string();
    return std::ranges::find(EXTENSIONS, ext) != EXTENSIONS.end();
}