#include "context.hpp"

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

    std::string context = "PROJECT FILE TREE\n=================\n";
    context += file_tree.empty() ? "(empty)\n\n" : (file_tree + "\n");

    context += "RELEVANT PROJECT FILES\n====================\n\n";

    if (candidates.empty()) {
        context += "No relevant project file contents matched.\n";
        return context;
    }

    constexpr std::size_t MAX_TOTAL_CONTEXT_CHARS = 36000; // ~9,000 tokens (leaves ~7k tokens for output in 16k ctx)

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

    static constexpr auto EXTENSIONS = std::to_array<std::string_view>({
        ".rs",     ".toml", ".md",  ".txt",  ".json", ".yaml", ".yml", ".js",  ".ts", ".tsx",   ".jsx",
        ".svelte", ".html", ".css", ".scss", ".sh",   ".cpp", "c", "blood", "goose",  ".cc",  ".hpp", ".h", ".zig",  ".cmake", ".env"});
    auto ext = path.extension().string();
    return std::ranges::find(EXTENSIONS, ext) != EXTENSIONS.end();
}
