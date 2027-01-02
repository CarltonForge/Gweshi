#include "tui.hpp"
#include "commands.hpp"
#include "context.hpp"
#include "edit.hpp"
#include "prompts.hpp"
#include "scanner.hpp"
#include "verify.hpp"
#include "edit_grammar.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>

#include <cstdio>
#include <sys/wait.h>
#include <mutex>
#include <atomic>
#include <thread>
#include <condition_variable>

import std;

namespace {

enum class MsgRole { User, Assistant, System, Error };

struct ChatEntry {
    MsgRole role;
    std::string text;
};

struct ShellOutput {
    int exit_code = 0;
    std::string output;
};

ShellOutput run_shell_command(const std::filesystem::path& work_dir, std::string_view cmd) {
    std::string full_cmd = std::format("cd \"{}\" && {} 2>&1", work_dir.string(), cmd);
    FILE* pipe = popen(full_cmd.c_str(), "r");
    if (!pipe) {
        return {-1, "Failed to spawn shell command."};
    }

    std::string result;
    char buffer[4096];
    while (std::fgets(buffer, sizeof(buffer), pipe) != nullptr) {
        result += buffer;
    }

    int status = pclose(pipe);
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : status;
    return {code, result};
}

std::pair<std::string_view, std::string_view> split_once(std::string_view sv, char delimiter) {
    auto pos = sv.find(delimiter);
    if (pos == std::string_view::npos) {
        return {sv, {}};
    }
    return {sv.substr(0, pos), sv.substr(pos + 1)};
}

std::string to_lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char &c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

bool is_code_keyword(std::string_view tok) {
    static constexpr auto KEYWORDS = std::to_array<std::string_view>({
        "auto",     "bool",      "break",  "case",     "catch",    "char",     "class",    "const",     "constexpr",
        "continue", "default",   "delete", "do",       "double",   "else",     "enum",     "explicit",  "export",
        "extern",   "false",     "float",  "for",      "if",       "import",   "inline",   "int",       "long",
        "module",   "namespace", "new",    "noexcept", "nullptr",  "operator", "private",  "protected", "public",
        "return",   "short",     "signed", "sizeof",   "static",   "struct",   "switch",   "template",  "this",
        "throw",    "true",      "try",    "typedef",  "typename", "uint32_t", "uint64_t", "int32_t",   "unsigned",
        "using",    "virtual",   "void",   "while"
    });

    static constexpr auto EXTRA_KEYWORDS = std::to_array<std::string_view>({
        "fn",       "let",       "mut",         "pub",       "impl",      "trait",     "match",
        "use",      "mod",       "crate",       "self",      "Self",      "where",     "async",
        "await",    "loop",      "uniform",     "layout",    "in",        "out",       "html",
        "var",      "defer",     "errdefer",    "comptime",  "orelse",    "unreachable",
        "union",    "error",     "test",        "undefined", "null",      "and",       "or",
        "u8",       "u16",       "u32",         "u64",       "i32",       "f32",       "usize",
        "anytype",  "anyerror"
    });

    return std::ranges::find(KEYWORDS, tok) != KEYWORDS.end() ||
           std::ranges::find(EXTRA_KEYWORDS, tok) != EXTRA_KEYWORDS.end();
}

ftxui::Element render_code_line(std::string_view raw_line, int scope_depth) {
    using namespace ftxui;
    const Color google_blue = Color::RGB(138, 180, 248);
    const Color string_green = Color::RGB(129, 201, 149);
    const Color num_yellow = Color::RGB(253, 214, 99);
    const Color comment_gray = Color::RGB(130, 138, 150);
    const Color guide_gray = Color::RGB(75, 82, 95);

    Elements row;

    std::size_t leading_spaces = 0;
    while (leading_spaces < raw_line.size() && raw_line[leading_spaces] == ' ') {
        ++leading_spaces;
    }

    int indent_levels = static_cast<int>(leading_spaces / 2);
    int guides_to_draw = std::max(indent_levels, scope_depth);

    if (guides_to_draw > 0 && leading_spaces > 0) {
        std::size_t step = (leading_spaces >= static_cast<std::size_t>(guides_to_draw) * 4) ? 4 : 2;
        std::size_t pos = 0;
        while (pos < leading_spaces) {
            row.push_back(text("│") | color(guide_gray));
            std::size_t pad = std::min(step - 1, leading_spaces - pos - 1);
            if (pad > 0) {
                row.push_back(text(std::string(pad, ' ')));
            }
            pos += step;
        }
    } else if (leading_spaces > 0) {
        row.push_back(text(std::string(leading_spaces, ' ')));
    }

    std::string_view code = raw_line.substr(leading_spaces);
    if (code.empty()) {
        row.push_back(text(" "));
        return hbox(std::move(row));
    }

    if (code.starts_with('#')) {
        row.push_back(text(std::string(code)) | color(Color::MagentaLight));
        return hbox(std::move(row));
    }

    std::size_t i = 0;
    while (i < code.size()) {
        if (i + 1 < code.size() && code[i] == '/' && code[i + 1] == '/') {
            row.push_back(text(std::string(code.substr(i))) | color(comment_gray));
            break;
        }

        if (code[i] == '"' || code[i] == '\'') {
            char quote = code[i];
            std::size_t end = i + 1;
            while (end < code.size()) {
                if (code[end] == '\\' && end + 1 < code.size()) {
                    end += 2;
                    continue;
                }
                if (code[end] == quote) {
                    ++end;
                    break;
                }
                ++end;
            }
            row.push_back(text(std::string(code.substr(i, end - i))) | color(string_green));
            i = end;
            continue;
        }

        if (std::isdigit(static_cast<unsigned char>(code[i])) &&
            (i == 0 || !std::isalnum(static_cast<unsigned char>(code[i - 1])))) {
            std::size_t end = i;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '.')) {
                ++end;
            }
            row.push_back(text(std::string(code.substr(i, end - i))) | color(num_yellow));
            i = end;
            continue;
        }

        if (std::isalpha(static_cast<unsigned char>(code[i])) || code[i] == '_') {
            std::size_t end = i;
            while (end < code.size() && (std::isalnum(static_cast<unsigned char>(code[end])) || code[end] == '_')) {
                ++end;
            }
            std::string_view word = code.substr(i, end - i);
            if (is_code_keyword(word)) {
                row.push_back(text(std::string(word)) | bold | color(google_blue));
            } else if (end < code.size() && code[end] == '(') {
                row.push_back(text(std::string(word)) | color(Color::CyanLight));
            } else {
                row.push_back(text(std::string(word)) | color(Color::White));
            }
            i = end;
            continue;
        }

        if (code[i] == '{' || code[i] == '}') {
            row.push_back(text(std::string(1, code[i])) | bold | color(Color::YellowLight));
            ++i;
            continue;
        }

        std::size_t end = i + 1;
        while (end < code.size() && !std::isalnum(static_cast<unsigned char>(code[end])) && code[end] != '_' &&
               code[end] != '"' && code[end] != '\'' && code[end] != '{' && code[end] != '}' &&
               !(end + 1 < code.size() && code[end] == '/' && code[end + 1] == '/')) {
            ++end;
        }
        row.push_back(text(std::string(code.substr(i, end - i))) | color(Color::GrayLight));
        i = end;
    }

    return hbox(std::move(row));
}

void append_wrapped_spans(ftxui::Elements &out, std::string_view segment, ftxui::Color col, bool is_bold) {
    using namespace ftxui;
    std::size_t i = 0;
    while (i < segment.size()) {
        if (segment[i] == ' ') {
            out.push_back(text(" "));
            ++i;
        } else {
            std::size_t next_space = segment.find(' ', i);
            std::string_view word =
                (next_space == std::string_view::npos) ? segment.substr(i) : segment.substr(i, next_space - i);
            auto elem = text(std::string(word)) | color(col);
            if (is_bold)
                elem = elem | bold;
            out.push_back(std::move(elem));
            i = (next_space == std::string_view::npos) ? segment.size() : next_space;
        }
    }
}

ftxui::Element render_markdown_line(const std::string &line, ftxui::Color base_col) {
    using namespace ftxui;
    const Color google_blue = Color::RGB(138, 180, 248);

    if (line.empty()) {
        return text(" ");
    }

    Elements segments;
    std::size_t pos = 0;

    while (pos < line.size()) {
        std::size_t open = line.find("**", pos);
        if (open == std::string::npos) {
            append_wrapped_spans(segments, std::string_view(line).substr(pos), base_col, false);
            break;
        }

        if (open > pos) {
            append_wrapped_spans(segments, std::string_view(line).substr(pos, open - pos), base_col, false);
        }

        std::size_t close = line.find("**", open + 2);
        if (close == std::string::npos) {
            append_wrapped_spans(segments, std::string_view(line).substr(open + 2), google_blue, true);
            break;
        }

        append_wrapped_spans(segments, std::string_view(line).substr(open + 2, close - (open + 2)), google_blue, true);
        pos = close + 2;
    }

    return hflow(std::move(segments));
}

ftxui::Element render_rich_message(const std::string &text, ftxui::Color col = ftxui::Color::Default) {
    using namespace ftxui;
    Elements blocks;

    bool in_code_block = false;
    std::string code_lang;
    Elements code_lines;
    int brace_depth = 0;

    auto flush_code_block = [&]() {
        if (code_lines.empty() && code_lang.empty())
            return;
        std::string label = code_lang.empty() ? " code " : std::format(" {} ", code_lang);
        blocks.push_back(
            window(ftxui::text(label) | bold | color(Color::RGB(138, 180, 248)), vbox(std::move(code_lines))) |
            color(Color::GrayDark));
        code_lines.clear();
        code_lang.clear();
        brace_depth = 0;
    };

    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        std::string line = (end == std::string::npos) ? text.substr(start) : text.substr(start, end - start);
        std::string_view trimmed_line = trim(line);

        if (trimmed_line.starts_with("```")) {
            if (!in_code_block) {
                in_code_block = true;
                code_lang = std::string(trim(trimmed_line.substr(3)));
                brace_depth = 0;
            } else {
                in_code_block = false;
                flush_code_block();
            }
        } else if (in_code_block) {
            int closes_before = 0;
            for (char c : trimmed_line) {
                if (c == '}')
                    ++closes_before;
                else
                    break;
            }
            int render_depth = std::max(0, brace_depth - closes_before);
            code_lines.push_back(render_code_line(line, render_depth));
            for (char c : line) {
                if (c == '{')
                    ++brace_depth;
                else if (c == '}' && brace_depth > 0)
                    --brace_depth;
            }
        } else if (trimmed_line.starts_with("### ")) {
            blocks.push_back(ftxui::text(std::string(trimmed_line.substr(4))) | bold | color(Color::RedLight));
        } else if (trimmed_line.starts_with("## ")) {
            blocks.push_back(ftxui::text(std::string(trimmed_line.substr(3))) | bold |
                             color(Color::RGB(138, 180, 248)));
        } else if (trimmed_line.starts_with("# ")) {
            blocks.push_back(ftxui::text(std::string(trimmed_line.substr(2))) | bold | underlined |
                             color(Color::RGB(138, 180, 248)));
        } else {
            blocks.push_back(render_markdown_line(line, col));
        }

        if (end == std::string::npos)
            break;
        start = end + 1;
    }

    if (in_code_block) {
        flush_code_block();
    }

    return vbox(std::move(blocks));
}

std::string render_wave_frame(std::size_t tick) {
    static constexpr std::array<std::string_view, 8> BARS = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    std::string wave;
    wave.reserve(48);
    for (std::size_t i = 0; i < 12; ++i) {
        std::size_t idx = (tick + i) % (BARS.size() * 2 - 2);
        if (idx >= BARS.size()) {
            idx = (BARS.size() * 2 - 2) - idx;
        }
        wave += BARS[idx];
    }
    return wave;
}

// Helper to check if a runtime error is an abort sentinel
bool is_abort_error(const std::string &err) {
    return err == "__ABORTED__";
}

} // namespace

int run_tui(Project &project, GweshiConfig &config, LlamaRuntime &runtime) {
    using namespace ftxui;
    auto screen = ScreenInteractive::FullscreenAlternateScreen();
    std::mutex state_mutex;
    std::vector<ChatEntry> history;
    std::string last_response;
    std::atomic<bool> is_thinking{false};
    std::atomic<std::size_t> wave_tick{0};
    std::string status_text = "Ready";
    float scroll_y = 1.0f;
    std::mutex approval_mutex;
    std::condition_variable approval_cv;
    bool awaiting_approval = false;
    std::string approval_prompt;
    std::optional<bool> approval_result;
    std::vector<std::string> cmd_history;
    int history_idx = -1;
    
    auto append_msg = [&](MsgRole role, std::string text) {
        {
            std::lock_guard lock(state_mutex);
            history.push_back({role, std::move(text)});
            scroll_y = 1.0f;
        }
        screen.PostEvent(Event::Custom);
    };
    
    auto append_stream_token = [&](std::string_view token) {
        {
            std::lock_guard lock(state_mutex);
            if (history.empty() || history.back().role != MsgRole::Assistant) {
                history.push_back({MsgRole::Assistant, std::string(token)});
            } else {
                history.back().text.append(token);
            }
            scroll_y = 1.0f;
        }
        screen.PostEvent(Event::Custom);
    };
    
    auto set_status = [&](std::string s) {
        {
            std::lock_guard lock(state_mutex);
            status_text = std::move(s);
        }
        screen.PostEvent(Event::Custom);
    };
    
    auto request_user_approval = [&](std::string prompt_msg) -> bool {
        {
            std::lock_guard lock(approval_mutex);
            awaiting_approval = true;
            approval_prompt = std::move(prompt_msg);
            approval_result.reset();
        }
        screen.PostEvent(Event::Custom);
        std::unique_lock lock(approval_mutex);
        approval_cv.wait(lock, [&] { return approval_result.has_value(); });
        bool approved = *approval_result;
        awaiting_approval = false;
        approval_prompt.clear();
        approval_result.reset();
        screen.PostEvent(Event::Custom);
        return approved;
    };

    append_msg(MsgRole::System, std::format("Welcome to Gweshi Local AI.\n"
                                            "Commands: /ask  | /create  | /edit   | /write   | /save  | /scan project "
                                            "| /check | /ls | /read  | /model | /train | /clear | /exit\n"
                                            "Scroll: Mouse Wheel or PageUp / PageDown\n"
                                            "Abort: Press Escape during generation to cancel.\n"
                                            GWESHI_VERSION));

    std::jthread wave_thread([&](std::stop_token st) {
        while (!st.stop_requested()) {
            if (is_thinking.load(std::memory_order_relaxed)) {
                wave_tick.fetch_add(1, std::memory_order_relaxed);
                screen.PostEvent(Event::Custom);
                std::this_thread::sleep_for(std::chrono::milliseconds(80));
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(150));
            }
        }
    });

    std::jthread worker_thread;
    
    auto dispatch_command = [&](std::string raw_cmd) {
        std::string_view input = trim(raw_cmd);
        if (input.empty())
            return;
        if (input == "/exit" || input == "/quit") {
            screen.Exit();
            return;
        }
        if (input == "/clear") {
            std::lock_guard lock(state_mutex);
            history.clear();
            scroll_y = 1.0f;
            screen.PostEvent(Event::Custom);
            return;
        }
        if (is_thinking.load()) {
            append_msg(MsgRole::System, "Gweshi is still busy—wait or press Escape to cancel.");
            return;
        }
        append_msg(MsgRole::User, std::string(input));
        
        worker_thread = std::jthread([&, cmd_str = std::string(input)]() {
            is_thinking.store(true);
            set_status("Working...");
            auto finish = [&]() {
                is_thinking.store(false);
                set_status("Ready");
            };
            std::string_view in = trim(cmd_str);
            std::error_code ec;
            
            if (in == "/model") {
                append_msg(MsgRole::System, std::format("Model: {}\nServer: {} (port {}, ctx {})", config.model_path,
                                                        config.llama_server, config.port, config.context_size));
                finish();
                return;
            }
            if (in == "/train") {
                if (!request_user_approval("Run LoRA training and quantize a new Gweshi GGUF model?")) {
                    append_msg(MsgRole::System, "Training cancelled.");
                    finish();
                    return;
                }
                int exit_code = std::system("bash scripts/train.sh");
                if (exit_code == 0) {
                    config.model_path =
                        (GweshiConfig::config_file_path().parent_path() / "gweshi-7b-q4_k_m.gguf").string();
                    (void)config.save();
                    set_status("Restarting runtime...");
                    LlamaRuntime::stop_daemon(config.port);
                    auto next_rt = LlamaRuntime::start(config);
                    if (!next_rt) {
                        append_msg(MsgRole::Error, std::format("Failed to restart runtime: {}", next_rt.error()));
                    } else {
                        runtime = std::move(*next_rt);
                        append_msg(MsgRole::System,
                                   std::format("Training complete. Switched to new model: {}", config.model_path));
                    }
                } else {
                    append_msg(MsgRole::Error, std::format("Training failed with exit code: {}", exit_code));
                }
                finish();
                return;
            }
            if (in.starts_with("/model ")) {
                std::string_view new_model = trim(in.substr(7));
                if (!std::filesystem::exists(new_model)) {
                    append_msg(MsgRole::Error, std::format("Model file not found: {}", new_model));
                    finish();
                    return;
                }
                config.model_path = std::string(new_model);
                (void)config.save();
                set_status("Switching model...");
                LlamaRuntime::stop_daemon(config.port);
                auto next_rt = LlamaRuntime::start(config);
                if (!next_rt) {
                    append_msg(MsgRole::Error, std::format("Failed to switch model: {}", next_rt.error()));
                } else {
                    runtime = std::move(*next_rt);
                    append_msg(MsgRole::System, std::format("Switched active model to: {}", config.model_path));
                }
                finish();
                return;
            }
            if (in == "/ls") {
                if (auto files = project.list_files()) {
                    std::string listing;
                    for (const auto &f : *files) {
                        auto rel = std::filesystem::relative(f, project.root(), ec);
                        if (!ec)
                            listing += rel.string() + "\n";
                    }
                    append_msg(MsgRole::System, listing.empty() ? "(no files)" : std::string(trim(listing)));
                } else {
                    append_msg(MsgRole::Error, files.error());
                }
                finish();
                return;
            }
            if (in == "/check") {
                set_status("Running build check...");
                if (auto res = verify_project(project)) {
                    std::string out = res->output;
                    out += res->success ? std::format("\n{} passed.", res->tool_name)
                                        : std::format("\n{} failed.", res->tool_name);
                    append_msg(res->success ? MsgRole::System : MsgRole::Error, std::string(trim(out)));
                } else {
                    append_msg(MsgRole::Error, res.error());
                }
                finish();
                return;
            }
            if (in.starts_with("/read ")) {
                std::string_view path = trim(in.substr(6));
                if (auto contents = project.read_file(path)) {
                    auto ext = std::filesystem::path(path).extension().string();
                    if (!ext.empty() && ext.front() == '.')
                        ext.erase(0, 1);
                    append_msg(MsgRole::Assistant, std::format("{}\n{}\n{}\n", path, ext, *contents));
                } else {
                    append_msg(MsgRole::Error, contents.error());
                }
                finish();
                return;
            }
            if (in.starts_with("/write ")) {
                auto [raw_path, contents] = split_once(in.substr(7), ' ');
                std::string_view path = trim(raw_path);
                if (path.empty() || contents.empty()) {
                    append_msg(MsgRole::Error, "Usage: /write <path> <contents>");
                    finish();
                    return;
                }
                if (!request_user_approval(std::format("Write {} bytes to '{}'?", contents.size(), path))) {
                    append_msg(MsgRole::System, "Write cancelled.");
                    finish();
                    return;
                }
                if (auto res = project.write_file(path, contents)) {
                    append_msg(MsgRole::System, std::format("Wrote {} bytes to {}.", contents.size(), path));
                } else {
                    append_msg(MsgRole::Error, res.error());
                }
                finish();
                return;
            }
            if (in.starts_with("/save ")) {
                std::string_view path = trim(in.substr(6));
                std::string cached_reply;
                {
                    std::lock_guard lock(state_mutex);
                    cached_reply = last_response;
                }
                if (path.empty() || cached_reply.empty()) {
                    append_msg(MsgRole::Error, "Nothing to save or missing filename. Usage: /save <path>");
                    finish();
                    return;
                }
                if (!request_user_approval(
                        std::format("Save {} bytes of last response to '{}'?", cached_reply.size(), path))) {
                    append_msg(MsgRole::System, "Save cancelled.");
                    finish();
                    return;
                }
                if (auto res = project.write_file(path, cached_reply)) {
                    append_msg(MsgRole::System, std::format("Saved to {}.", path));
                } else {
                    append_msg(MsgRole::Error, res.error());
                }
                finish();
                return;
            }
            if (in == "/scan project") {
                set_status("Scanning project...");
                command cmd = parse_command("/scan project");
                execute_command(cmd);
                auto scan_data = read_file(".gweshi/project_scan.json");
                if (!scan_data) {
                    append_msg(MsgRole::Error, scan_data.error());
                    finish();
                    return;
                }
                std::string compact = compact_scan_json(*scan_data);
                set_status("Generating summary...");
                if (auto res = runtime.chat_stream(prompts::system_base(), prompts::scan_summary(compact),
                                                   append_stream_token, 1024)) {
                    std::lock_guard lock(state_mutex);
                    last_response = *res;
                } else {
                    if (is_abort_error(res.error())) {
                        append_msg(MsgRole::System, "⚠ Generation cancelled by user.");
                    } else {
                        append_msg(MsgRole::Error, res.error());
                    }
                }
                finish();
                return;
            }
            if (in.starts_with("/ask ")) {
                std::string_view question = trim(in.substr(5));
                auto ctx = ContextBuilder::build(project, question);
                if (!ctx) {
                    append_msg(MsgRole::Error, ctx.error());
                    finish();
                    return;
                }
                set_status("Thinking...");
                if (auto res = runtime.chat_stream(prompts::system_base(), prompts::ask(question, *ctx),
                                                   append_stream_token, 2048)) {
                    std::lock_guard lock(state_mutex);
                    last_response = *res;
                } else {
                    if (is_abort_error(res.error())) {
                        append_msg(MsgRole::System, "⚠ Generation cancelled by user.");
                    } else {
                        append_msg(MsgRole::Error, res.error());
                    }
                }
                finish();
                return;
            }
            if (in.starts_with("/create ")) {
                std::string_view req = trim(in.substr(8));
                if (req.empty()) {
                    append_msg(MsgRole::Error, "Usage: /create <request>");
                    finish();
                    return;
                }
                auto ctx = ContextBuilder::build(project, req);
                std::string context_str = ctx.value_or("");
                set_status("Generating files...");
                auto response = runtime.chat(prompts::system_agent(), prompts::create_files(req, context_str), 6144);
                if (!response) {
                    if (is_abort_error(response.error())) {
                        append_msg(MsgRole::System, "⚠ Generation cancelled by user.");
                    } else {
                        append_msg(MsgRole::Error, response.error());
                    }
                    finish();
                    return;
                }
                auto parsed_files = parse_multi_files(*response);
                if (!parsed_files) {
                    append_msg(MsgRole::Error,
                               std::format("Could not parse generated files: {}", parsed_files.error()));
                    append_msg(MsgRole::Assistant, *response);
                    finish();
                    return;
                }
                std::string preview = std::format("Gweshi generated {} file(s):\n", parsed_files->size());
                for (const auto &f : *parsed_files) {
                    auto ext = std::filesystem::path(f.path).extension().string();
                    if (!ext.empty() && ext.front() == '.')
                        ext.erase(0, 1);
                    preview += std::format("{} ({} bytes)\n{}\n{}\n\n", f.path, f.contents.size(), ext, f.contents);
                }
                append_msg(MsgRole::Assistant, std::string(trim(preview)));
                if (!request_user_approval(std::format("Create/overwrite all {} file(s)?", parsed_files->size()))) {
                    append_msg(MsgRole::System, "Multi-file creation cancelled.");
                    finish();
                    return;
                }
                for (const auto &f : *parsed_files) {
                    if (auto w = project.write_file(f.path, f.contents); !w) {
                        append_msg(MsgRole::Error, std::format("Failed writing {}: {}", f.path, w.error()));
                        finish();
                        return;
                    }
                }
                log_training_example("create", prompts::system_agent(), prompts::create_files(req, context_str),
                                     *response);
                append_msg(MsgRole::System, std::format("Successfully wrote {} file(s).", parsed_files->size()));
                finish();
                return;
            }
            if (in.starts_with("/edit ")) {
    auto [raw_path, raw_req] = split_once(in.substr(6), ' ');
    std::string_view path = trim(raw_path);
    std::string_view req = trim(raw_req);
    if (path.empty() || req.empty()) {
        append_msg(MsgRole::Error, "Usage: /edit <path> <request>");
        finish();
        return;
    }
    auto original = project.read_file(path);
    if (!original) {
        append_msg(MsgRole::Error, original.error());
        finish();
        return;
    }
    std::string current_file = *original;
    std::optional<std::string> last_err;
    bool succeeded = false;
    bool approved = false;
    
    // Generate line hints once
    std::string line_hints = generate_line_hints(current_file, req);
    if (!line_hints.empty()) {
        append_msg(MsgRole::System, std::format("📍 Found relevant code hints:\n{}", line_hints));
    }
    
    // Start with 8192 tokens, will auto-increase if truncated
    std::uint32_t current_max_tokens = 8192;
    
    for (std::size_t attempt = 1; attempt <= 4; ++attempt) {
        set_status(std::format("Generating edit ({}/4)...", attempt));
        
        std::string prompt;
        if (attempt == 1) {
            prompt = prompts::edit_initial(path, req, current_file, line_hints);
        } else if (last_err && (last_err->find("not found in") != std::string::npos || 
                                last_err->find("matched more than once") != std::string::npos ||
                                last_err->find("Parse failed") != std::string::npos)) {
            prompt = prompts::edit_retry(path, current_file, req, *last_err);
        } else {
            prompt = prompts::edit_repair(path, current_file, last_err.value_or("Compiler error"), req);
        }

        auto response = runtime.chat(prompts::system_agent(), prompt, current_max_tokens);
        if (!response) {
            if (is_abort_error(response.error())) {
                append_msg(MsgRole::System, "⚠ Edit generation cancelled by user.");
                break;
            }
            last_err = response.error();
            append_msg(MsgRole::Error, std::format("LLM Error: {}", *last_err));
            continue;
        }
        
        std::string_view trimmed_resp = trim(*response);
        
        // TRUNCATION DETECTION: Check if response was cut off
        if (is_response_truncated(trimmed_resp)) {
            append_msg(MsgRole::System, std::format("⚠ Response truncated (attempt {}/4). Retrying with more tokens...", attempt));
            
            // Double the token limit for next attempt
            current_max_tokens = std::min(current_max_tokens * 2, 16384u);
            
            // Don't count this as a failed attempt, just retry
            --attempt;
            if (attempt >= 4) {
                append_msg(MsgRole::Error, "Max token limit reached. Response still truncated.");
                break;
            }
            continue;
        }
        
        append_msg(MsgRole::Assistant, std::format("```diff\n{}\n```", trimmed_resp));
        
        auto edits = parse_edits(trimmed_resp);
        if (!edits) {
            last_err = edits.error();
            append_msg(MsgRole::Error, std::format("Parse failed: {}", *last_err));
            continue;
        }
        
        if (auto val = validate_edits(project, path, *edits); !val) {
            last_err = val.error();
            append_msg(MsgRole::Error, std::format("Validation failed: {}", *last_err));
            continue;
        }
        
        if (!approved) {
            if (!request_user_approval(std::format("Apply {} edit block(s) to '{}'?", edits->size(), path))) {
                append_msg(MsgRole::System, "Edit cancelled.");
                break;
            }
            approved = true;
        }
        
        if (auto app = apply_edits(project, path, *edits); !app) {
            last_err = app.error();
            append_msg(MsgRole::Error, std::format("Apply failed: {}", *last_err));
            continue;
        }
        
        current_file = project.read_file(path).value_or(current_file);
        append_msg(MsgRole::System, "Edit applied. Running verification...");
        set_status("Verifying build...");
        
        auto ver = verify_project(project);
        if (!ver) {
            last_err = ver.error();
            append_msg(MsgRole::Error, std::format("Verification failed: {}", *last_err));
            continue;
        }
        
        if (ver->success) {
            log_training_example("edit", prompts::system_agent(), prompt, trimmed_resp);
            append_msg(MsgRole::System, std::format("{} passed! Edit complete.", ver->tool_name));
            succeeded = true;
            break;
        }
        
        append_msg(MsgRole::Error, std::format("{} failed:\n{}", ver->tool_name, ver->output));
        last_err = ver->output;
    }
    
    if (!succeeded && approved) {
        (void)project.write_file(path, *original);
        append_msg(MsgRole::System, "All attempts failed. Original file restored.");
    }
    finish();
    return;
}

            if (in.starts_with('/')) {
                append_msg(MsgRole::Error, "Unknown slash command. Try /ask, /create, /edit, /write, /save, /scan project, /check, /ls, /read, /model, /train, /clear, or /exit.");
                finish();
                return;
            }

            set_status(std::format("Running: {}", in));
            ShellOutput sh = run_shell_command(project.root(), in);
            std::string_view trimmed_out = trim(sh.output);

            if (sh.exit_code == 0) {
                append_msg(
                    MsgRole::System,
                    trimmed_out.empty()
                        ? "Command completed (exit 0)"
                        : std::string(trimmed_out)
                );
            } else {
                append_msg(
                    MsgRole::Error,
                    trimmed_out.empty()
                        ? std::format("Command failed with exit code {}", sh.exit_code)
                        : std::format("{}\n(exit code {})", trimmed_out, sh.exit_code)
                );
            }
            finish();
            return;
        });
    };

    std::string input_text;
    InputOption input_opt;
    input_opt.multiline = false;
    input_opt.on_enter = [&] {
        if (!input_text.empty()) {
            cmd_history.push_back(input_text);
            history_idx = static_cast<int>(cmd_history.size());
            std::string to_run = std::move(input_text);
            input_text.clear();
            dispatch_command(std::move(to_run));
        }
    };
    
    Component input_box = Input(&input_text, "Type a command (/ask, /create, /edit, /scan project)...", input_opt);
    Component root_component = CatchEvent(input_box, [&](Event event) {
        {
            std::lock_guard lock(approval_mutex);
            if (awaiting_approval) {
                if (event == Event::Character('y') || event == Event::Character('Y') || event == Event::Return) {
                    approval_result = true;
                    approval_cv.notify_one();
                    return true;
                }
                if (event == Event::Character('n') || event == Event::Character('N') || event == Event::Escape) {
                    approval_result = false;
                    approval_cv.notify_one();
                    return true;
                }
                return true;
            }
        }
        
        // ABORT MECHANISM: Escape during generation cancels the in-flight request
        if (event == Event::Escape && is_thinking.load(std::memory_order_relaxed)) {
            runtime.request_abort();
            set_status("Cancelling...");
            append_msg(MsgRole::System, "⚠ Abort requested. Waiting for generation to stop...");
            return true;
        }
        
        // Mouse wheel & PageUp/PageDown scrolling
        if (event.is_mouse()) {
            if (event.mouse().button == Mouse::WheelUp) {
                std::lock_guard lock(state_mutex);
                scroll_y = std::max(0.0f, scroll_y - 0.08f);
                return true;
            }
            if (event.mouse().button == Mouse::WheelDown) {
                std::lock_guard lock(state_mutex);
                scroll_y = std::min(1.0f, scroll_y + 0.08f);
                return true;
            }
        }
        if (event == Event::PageUp) {
            std::lock_guard lock(state_mutex);
            scroll_y = std::max(0.0f, scroll_y - 0.25f);
            return true;
        }
        if (event == Event::PageDown) {
            std::lock_guard lock(state_mutex);
            scroll_y = std::min(1.0f, scroll_y + 0.25f);
            return true;
        }
        if (event == Event::ArrowUp && !cmd_history.empty()) {
            if (history_idx > 0)
                --history_idx;
            input_text = cmd_history[history_idx];
            return true;
        }
        if (event == Event::ArrowDown && !cmd_history.empty()) {
            if (history_idx + 1 < static_cast<int>(cmd_history.size())) {
                ++history_idx;
                input_text = cmd_history[history_idx];
            } else {
                history_idx = static_cast<int>(cmd_history.size());
                input_text.clear();
            }
            return true;
        }
        return false;
    });

    auto renderer = Renderer(root_component, [&] {
        Elements chat_elements;
        std::string current_status;
        float current_scroll = 1.0f;
        {
            std::lock_guard lock(state_mutex);
            current_status = status_text;
            current_scroll = scroll_y;
            for (const auto &entry : history) {
                switch (entry.role) {
                case MsgRole::User:
                    chat_elements.push_back(hbox(
                        {text("❯ ") | bold | color(Color::Cyan), text(entry.text) | bold | color(Color::CyanLight)}));
                    break;
                case MsgRole::Assistant:
                    chat_elements.push_back(vbox({text("Gweshi") | bold | color(Color::GreenLight),
                                                  render_rich_message(entry.text, Color::White) | xflex}));
                    break;
                case MsgRole::System:
                    chat_elements.push_back(render_rich_message(entry.text, Color::GrayLight));
                    break;
                case MsgRole::Error:
                    chat_elements.push_back(render_rich_message(entry.text, Color::RedLight));
                    break;
                }
                chat_elements.push_back(separatorEmpty());
            }
        }
        Element wave_bar = text("");
        if (is_thinking.load(std::memory_order_relaxed)) {
            std::string wave = render_wave_frame(wave_tick.load(std::memory_order_relaxed));
            wave_bar = hbox({text("  " + wave + " ") | bold | color(Color::RGB(138, 180, 248)),
                             text(current_status) | color(Color::YellowLight),
                             filler(),
                             text(" [Esc to cancel] ") | color(Color::GrayDark)});
        }
        Element bottom_bar;
        {
            std::lock_guard lock(approval_mutex);
            if (awaiting_approval) {
                bottom_bar = hbox({text(" ⚠  " + approval_prompt + " ") | bold | color(Color::YellowLight),
                                   text("[Y] Approve") | bold | color(Color::GreenLight), text("  /  "),
                                   text("[N] Cancel ") | bold | color(Color::RedLight)}) |
                             borderRounded | color(Color::Yellow);
            } else {
                bottom_bar =
                    hbox({text(" ❯ ") | bold | color(Color::CyanLight), input_box->Render() | xflex}) | borderRounded;
            }
        }
        std::string model_short = std::filesystem::path(config.model_path).filename().string();
        if (model_short.size() > 24) {
            model_short = model_short.substr(0, 21) + "...";
        }
        Element header = hbox({text(std::format(" GWESHI LOCAL v{} ", GWESHI_VERSION)) | bold | inverted,
                               text("  " + project.root().filename().string()) | bold | color(Color::White), filler(),
                               text("Model: " + model_short + "  ") | color(Color::GrayLight),
                               text("[" + current_status + "] ") | bold |
                                   color(is_thinking.load() ? Color::YellowLight : Color::GreenLight)}) |
                         borderRounded;
        Element body = vbox(std::move(chat_elements)) | focusPositionRelative(0.0f, current_scroll) | yframe | flex;
        return vbox({header, body, wave_bar, bottom_bar});
    });
    
    screen.Loop(renderer);
    return 0;
}