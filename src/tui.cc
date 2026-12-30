
#include "tui.hpp"
#include "scanner.hpp"
#include "commands.hpp"
#include "prompts.hpp"
#include "context.hpp"
#include "edit.hpp"
#include "verify.hpp"

#include <ftxui/component/component.hpp>
#include <ftxui/component/screen_interactive.hpp>
#include <ftxui/dom/elements.hpp>

import std;

namespace {

enum class MsgRole {
    User,
    Assistant,
    System,
    Error
};

struct ChatEntry {
    MsgRole role;
    std::string text;
};

std::pair<std::string_view, std::string_view> split_once(std::string_view sv, char delimiter) {
    auto pos = sv.find(delimiter);
    if (pos == std::string_view::npos) {
        return {sv, {}};
    }
    return {sv.substr(0, pos), sv.substr(pos + 1)};
}

std::string to_lower_copy(std::string_view sv) {
    std::string out(sv);
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

// Render multi-line text cleanly inside FTXUI without collapsing newlines
// Parse **bold** markdown spans into clean FTXUI elements with Google Blue highlights
// Helper to push word-by-word text elements so hflow wraps cleanly inline
void append_wrapped_spans(ftxui::Elements& out, std::string_view segment, ftxui::Color col, bool is_bold) {
    using namespace ftxui;
    std::size_t i = 0;
    while (i < segment.size()) {
        if (segment[i] == ' ') {
            out.push_back(text(" "));
            ++i;
        } else {
            std::size_t next_space = segment.find(' ', i);
            std::string_view word = (next_space == std::string_view::npos)
                ? segment.substr(i)
                : segment.substr(i, next_space - i);
            auto elem = text(std::string(word)) | color(col);
            if (is_bold) elem = elem | bold;
            out.push_back(std::move(elem));
            i = (next_space == std::string_view::npos) ? segment.size() : next_space;
        }
    }
}

ftxui::Element render_markdown_line(const std::string& line, ftxui::Color base_col) {
    using namespace ftxui;
    const Color google_blue = Color::RGB(138, 180, 248); // #8AB4F8 (Google Blue)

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

ftxui::Element render_multiline(const std::string& text, ftxui::Color col = ftxui::Color::Default) {
    using namespace ftxui;
    Elements lines;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        std::string line = (end == std::string::npos)
            ? text.substr(start)
            : text.substr(start, end - start);
        lines.push_back(render_markdown_line(line, col));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return vbox(std::move(lines));
}

// Zero-cost 80ms wave animation frame generator
std::string render_wave_frame(std::size_t tick) {
    static constexpr std::array<std::string_view, 8> BARS = {
        "▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"
    };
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

} // namespace

int run_tui(Project& project, GweshiConfig& config, LlamaRuntime& runtime) {
    using namespace ftxui;

    auto screen = ScreenInteractive::FullscreenAlternateScreen();

    std::mutex state_mutex;
    std::vector<ChatEntry> history;
    std::string last_response;
    std::atomic<bool> is_thinking{false};
    std::atomic<std::size_t> wave_tick{0};
    std::string status_text = "Ready";

    // Pending approval callback state
    std::mutex approval_mutex;
    std::condition_variable approval_cv;
    bool awaiting_approval = false;
    std::string approval_prompt;
    std::optional<bool> approval_result;

    // Command history for Up/Down arrow navigation
    std::vector<std::string> cmd_history;
    int history_idx = -1;

    auto append_msg = [&](MsgRole role, std::string text) {
        {
            std::lock_guard lock(state_mutex);
            history.push_back({role, std::move(text)});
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

    append_msg(
        MsgRole::System,
        "Welcome to Gweshi Local AI.\n"
        "Commands: /ask <q> | /create <req> | /edit <file> <req> | /write <file> <txt> | /save <file> | /scan project | /check | /ls | /read <file> | /model | /clear | /exit"
    );

    // Lightweight background wave animator (sleeps completely when idle)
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

    // Worker thread for non-blocking command & LLM execution
    std::jthread worker_thread;

    auto dispatch_command = [&](std::string raw_cmd) {
        std::string_view input = trim(raw_cmd);
        if (input.empty()) return;

        if (input == "/exit" || input == "/quit") {
            screen.Exit();
            return;
        }

        if (input == "/clear") {
            std::lock_guard lock(state_mutex);
            history.clear();
            screen.PostEvent(Event::Custom);
            return;
        }

        if (is_thinking.load()) {
            append_msg(MsgRole::System, "Gweshi is still busy—wait for the current task to finish.");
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
                append_msg(
                    MsgRole::System,
                    std::format("Model: {}\nServer: {} (port {}, ctx {})",
                        config.model_path, config.llama_server, config.port, config.context_size)
                );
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
                    for (const auto& f : *files) {
                        auto rel = std::filesystem::relative(f, project.root(), ec);
                        if (!ec) listing += rel.string() + "\n";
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
                    out += res->success
                        ? std::format("\n{} passed.", res->tool_name)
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
                    append_msg(MsgRole::System, std::format("--- {} ---\n{}", path, *contents));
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
                    append_msg(MsgRole::Error, "Usage: /write <file> <contents>");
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
append_msg(MsgRole::Error, "Nothing to save or missing filename. Usage: /save ");
finish();
return;
}
if (!request_user_approval(std::format("Save {} bytes of last response to '{}'?", cached_reply.size(), path))) {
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
if (auto res = runtime.chat_stream(
prompts::system_base(),
prompts::scan_summary(compact),
append_stream_token,
160
)) {
std::lock_guard lock(state_mutex);
last_response = *res;
} else {
append_msg(MsgRole::Error, res.error());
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
if (auto res = runtime.chat_stream(
prompts::system_base(),
prompts::ask(question, *ctx),
append_stream_token,
2048
)) {
std::lock_guard lock(state_mutex);
last_response = *res;
} else {
append_msg(MsgRole::Error, res.error());
}
finish();
return;
}
// Multi-file creation command: /create 
if (in.starts_with("/create ")) {
std::string_view req = trim(in.substr(8));
if (req.empty()) {
append_msg(MsgRole::Error, "Usage: /create ");
finish();
return;
}
auto ctx = ContextBuilder::build(project, req);
std::string context_str = ctx.value_or("");
set_status("Generating files...");
auto response = runtime.chat(
prompts::system_agent(),
prompts::create_files(req, context_str),
3072
);
if (!response) {
append_msg(MsgRole::Error, response.error());
finish();
return;
}
auto parsed_files = parse_multi_files(*response);
if (!parsed_files) {
append_msg(MsgRole::Error, std::format("Could not parse generated files: {}", parsed_files.error()));
append_msg(MsgRole::Assistant, *response);
finish();
return;
}
std::string preview = std::format("Gweshi generated {} file(s):\n", parsed_files->size());
for (const auto& f : *parsed_files) {
preview += std::format("  • {} ({} bytes)\n", f.path, f.contents.size());
}
append_msg(MsgRole::System, std::string(trim(preview)));
if (!request_user_approval(std::format("Create/overwrite all {} file(s)?", parsed_files->size()))) {
append_msg(MsgRole::System, "Multi-file creation cancelled.");
finish();
return;
}
for (const auto& f : *parsed_files) {
if (auto w = project.write_file(f.path, f.contents); !w) {
append_msg(MsgRole::Error, std::format("Failed writing {}: {}", f.path, w.error()));
finish();
return;
}
}
append_msg(MsgRole::System, std::format("Successfully wrote {} file(s).", parsed_files->size()));
finish();
return;
}
if (in.starts_with("/edit ")) {
auto [raw_path, raw_req] = split_once(in.substr(6), ' ');
std::string_view path = trim(raw_path);
std::string_view req = trim(raw_req);
if (path.empty() || req.empty()) {
append_msg(MsgRole::Error, "Usage: /edit  ");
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
for (std::size_t attempt = 1; attempt <= 3; ++attempt) {
set_status(std::format("Generating edit ({}/3)...", attempt));
std::string prompt = (attempt == 1)
? prompts::edit_initial(path, req, current_file)
: prompts::edit_repair(path, current_file, last_err.value_or("Compiler error"));
auto response = runtime.chat(prompts::system_agent(), prompt, 1536);
if (!response) {
last_err = response.error();
append_msg(MsgRole::Error, *last_err);
continue;
}
std::string_view trimmed_resp = trim(*response);
append_msg(MsgRole::Assistant, std::string(trimmed_resp));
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
append_msg(MsgRole::Error, *last_err);
continue;
}
current_file = project.read_file(path).value_or(current_file);
append_msg(MsgRole::System, "Edit applied. Running verification...");
set_status("Verifying build...");
auto ver = verify_project(project);
if (!ver) {
last_err = ver.error();
append_msg(MsgRole::Error, *last_err);
continue;
}
if (ver->success) {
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
append_msg(MsgRole::Error, "Unknown command. Try /ask, /create, /edit, /write, /save, /scan project, /check, /ls, /read, /model, /clear, or /exit.");
finish();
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
// Handle Up/Down command history + [Y/N] approval hotkeys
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
return true; // Block other input while awaiting approval
}
}
if (event == Event::ArrowUp && !cmd_history.empty()) {
if (history_idx > 0) --history_idx;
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
{
std::lock_guard lock(state_mutex);
current_status = status_text;
for (const auto& entry : history) {
switch (entry.role) {
case MsgRole::User:
chat_elements.push_back(
hbox({
text("❯ ") | bold | color(Color::Cyan),
text(entry.text) | bold | color(Color::CyanLight)
})
);
break;
case MsgRole::Assistant:
chat_elements.push_back(
vbox({
text("Gweshi") | bold | color(Color::GreenLight),
render_multiline(entry.text, Color::White) | xflex
}) | borderEmpty
);
break;
case MsgRole::System:
chat_elements.push_back(
render_multiline(entry.text, Color::GrayLight)
);
break;
case MsgRole::Error:
chat_elements.push_back(
render_multiline(entry.text, Color::RedLight)
);
break;
}
chat_elements.push_back(separatorEmpty());
}
}
// Wave animation bar when Gweshi is thinking/streaming
Element wave_bar = text("");
if (is_thinking.load(std::memory_order_relaxed)) {
std::string wave = render_wave_frame(wave_tick.load(std::memory_order_relaxed));
wave_bar = hbox({
text("  " + wave + " ") | bold | color(Color::CyanLight),
text(current_status) | color(Color::YellowLight)
});
}
// Bottom bar: either [Y/N] approval prompt or standard command input
Element bottom_bar;
{
std::lock_guard lock(approval_mutex);
if (awaiting_approval) {
bottom_bar = hbox({
text(" ⚠  " + approval_prompt + " ") | bold | color(Color::YellowLight),
text("[Y] Approve") | bold | color(Color::GreenLight),
text("  /  "),
text("[N] Cancel ") | bold | color(Color::RedLight)
}) | borderRounded | color(Color::Yellow);
} else {
bottom_bar = hbox({
text(" ❯ ") | bold | color(Color::CyanLight),
input_box->Render() | xflex
}) | borderRounded;
}
}
std::string model_short = std::filesystem::path(config.model_path).filename().string();
if (model_short.size() > 24) {
model_short = model_short.substr(0, 21) + "...";
}
Element header = hbox({
text(" GWESHI LOCAL AI ") | bold | inverted,
text("  " + project.root().filename().string()) | bold | color(Color::White),
filler(),
text("Model: " + model_short + "  ") | color(Color::GrayLight),
text("[" + current_status + "] ") | bold |
color(is_thinking.load() ? Color::YellowLight : Color::GreenLight)
}) | borderRounded;
Element body = vbox(std::move(chat_elements))
| focusPositionRelative(0.0f, 1.0f)
| yframe
| flex;
return vbox({
header,
body,
wave_bar,
bottom_bar
});
});
screen.Loop(renderer);
return 0;
}
