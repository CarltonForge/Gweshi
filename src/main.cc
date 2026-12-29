#include "scanner.hpp"
#include "commands.hpp"
#include "config.hpp"
#include "runtime.hpp"
#include "prompts.hpp"
#include "project.hpp"
#include "context.hpp"
#include "edit.hpp"
#include "verify.hpp"

import std;

namespace {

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

void print_token_stream(std::string_view token) {
    std::print("{}", token);
    std::cout.flush();
}

} // namespace

constexpr std::size_t MAX_EDIT_ATTEMPTS = 3;

int main() {
    std::println("Gweshi Local AI");

    std::error_code ec;
    auto current_dir = std::filesystem::current_path(ec);
    if (ec) {
        std::println(std::cerr, "Failed to get current directory: {}", ec.message());
        return 1;
    }

    Project project(current_dir);
    std::println("Project: {}", project.root().string());

    auto config_res = GweshiConfig::load();
    if (!config_res) {
        std::println(std::cerr, "Config error: {}", config_res.error());
        return 1;
    }
    GweshiConfig config = std::move(*config_res);
    std::println("Config:  {}\n", GweshiConfig::config_file_path().string());

    std::print("Gweshi initializing...");
    std::cout.flush();

    auto runtime_res = LlamaRuntime::start(config);
    if (!runtime_res) {
        std::println(std::cerr, "\nFailed to start runtime: {}", runtime_res.error());
        return 1;
    }
    LlamaRuntime runtime = std::move(*runtime_res);
    std::println(" ready!\n");

    std::string last_response;

    while (true) {
        std::print("> ");
        std::cout.flush();

        std::string raw_input;
        if (!std::getline(std::cin, raw_input)) {
            break;
        }

        std::string_view input = trim(raw_input);
        if (input.empty()) {
            continue;
        }

        if (input == "/quit" || input == "/exit") {
            break;
        }

        if (input == "/model") {
            std::println("Active model: {}", config.model_path);
            std::println("Server:       {} (port {}, ctx {})", config.llama_server, config.port, config.context_size);
            continue;
        }

        if (input.starts_with("/model ")) {
            std::string_view new_model = trim(input.substr(7));
            if (new_model.empty()) {
                std::println("Usage: /model <path-to-gguf>");
                continue;
            }
            if (!std::filesystem::exists(new_model)) {
                std::println("Model file not found: {}", new_model);
                continue;
            }

            config.model_path = std::string(new_model);
            if (auto save_res = config.save(); !save_res) {
                std::println("Warning: could not save config: {}", save_res.error());
            }

            std::print("Switching model and restarting daemon...");
            std::cout.flush();

            LlamaRuntime::stop_daemon(config.port);
            auto next_runtime = LlamaRuntime::start(config);
            if (!next_runtime) {
                std::println("\nFailed to switch model: {}", next_runtime.error());
                continue;
            }
            runtime = std::move(*next_runtime);
            std::println(" ready!");
            continue;
        }

        if (input == "/ls") {
            if (auto files = project.list_files()) {
                for (const auto& file : *files) {
                    auto rel = std::filesystem::relative(file, project.root(), ec);
                    if (!ec) {
                        std::println("{}", rel.string());
                    }
                }
            } else {
                std::println("Could not list project: {}", files.error());
            }
            continue;
        }

        if (input == "/check") {
            if (auto result = verify_project(project)) {
                std::print("{}", result->output);
                if (result->success) {
                    std::println("{} passed.", result->tool_name);
                } else {
                    std::println("{} failed.", result->tool_name);
                }
            } else {
                std::println("Verification error: {}", result.error());
            }
            continue;
        }

        if (input == "/scan project") {
            command cmd = parse_command("/scan project");
            execute_command(cmd);

            auto scan_data = read_file(".gweshi/project_scan.json");
            if (!scan_data) {
                std::println("Failed to read .gweshi/project_scan.json: {}", scan_data.error());
                continue;
            }

            std::string compact_scan = compact_scan_json(*scan_data);

            std::println("");
            if (auto response = runtime.chat_stream(
                    prompts::system_base(),
                    prompts::scan_summary(compact_scan),
                    print_token_stream,
                    160
                )) {
                last_response = *response;
                std::println("");
            } else {
                std::println("\nGeneration failed: {}", response.error());
            }
            continue;
        }

        if (input.starts_with("/read ")) {
            std::string_view path = trim(input.substr(6));
            if (auto contents = project.read_file(path)) {
                std::println("{}", *contents);
            } else {
                std::println("Could not read {}: {}", path, contents.error());
            }
            continue;
        }

        if (input.starts_with("/write ")) {
            std::string_view rest = input.substr(7);
            auto [raw_path, contents] = split_once(rest, ' ');
            std::string_view path = trim(raw_path);

            if (path.empty() || contents.empty()) {
                std::println("Usage: /write <file> <contents>");
                continue;
            }

            std::print("Write {} bytes to '{}'? [y/N] ", contents.size(), path);
            std::cout.flush();

            std::string approval;
            std::getline(std::cin, approval);
            std::string lower_approval = to_lower_copy(trim(approval));

            if (lower_approval != "y" && lower_approval != "yes") {
                std::println("Write cancelled.");
                continue;
            }

            if (auto res = project.write_file(path, contents)) {
                std::println("File written.");
            } else {
                std::println("Could not write {}: {}", path, res.error());
            }
            continue;
        }

        if (input.starts_with("/save ")) {
            std::string_view path = trim(input.substr(6));
            if (path.empty() || last_response.empty()) {
                std::println("Nothing to save or missing filename. Usage: /save <file>");
                continue;
            }

            std::print("Save {} bytes of last AI response to '{}'? [y/N] ", last_response.size(), path);
            std::cout.flush();

            std::string approval;
            std::getline(std::cin, approval);
            std::string lower_approval = to_lower_copy(trim(approval));

            if (lower_approval == "y" || lower_approval == "yes") {
                if (auto res = project.write_file(path, last_response)) {
                    std::println("Saved to {}.", path);
                } else {
                    std::println("Could not save {}: {}", path, res.error());
                }
            } else {
                std::println("Save cancelled.");
            }
            continue;
        }

        if (input.starts_with("/ask ")) {
            std::string_view question = trim(input.substr(5));
            auto context = ContextBuilder::build(project, question);
            if (!context) {
                std::println("Could not build project context: {}", context.error());
                continue;
            }

            std::string user_prompt = prompts::ask(question, *context);

            std::println("");
            if (auto response = runtime.chat_stream(
                    prompts::system_base(),
                    user_prompt,
                    print_token_stream,
                    2048
                )) {
                last_response = *response;
                std::println("");
            } else {
                std::println("\nGeneration failed: {}", response.error());
            }
            continue;
        }

        if (input.starts_with("/edit ")) {
            std::string_view rest = input.substr(6);
            auto [raw_path, raw_request] = split_once(rest, ' ');
            std::string_view path = trim(raw_path);
            std::string_view request = trim(raw_request);

            if (path.empty() || request.empty()) {
                std::println("Usage: /edit <file> <request>");
                continue;
            }

            auto original_file = project.read_file(path);
            if (!original_file) {
                std::println("Could not read {}: {}", path, original_file.error());
                continue;
            }

            std::string current_file = *original_file;
            std::optional<std::string> last_error;
            bool edit_succeeded = false;
            bool approved = false;

            for (std::size_t attempt = 1; attempt <= MAX_EDIT_ATTEMPTS; ++attempt) {
                std::println("\nGenerating edit (attempt {}/{})...", attempt, MAX_EDIT_ATTEMPTS);

                std::string user_prompt = (attempt == 1)
? prompts::edit_initial(path, request, current_file)
: prompts::edit_repair(
path,
current_file,
last_error.value_or("No compiler error was provided.")
);
auto response = runtime.chat(prompts::system_agent(), user_prompt, 1536);
if (!response) {
std::println("Generation failed: {}", response.error());
last_error = std::format("Generation failed: {}", response.error());
continue;
}
std::string_view trimmed_response = trim(*response);
if (trimmed_response.empty()) {
std::println("Model returned an empty response.");
last_error = "The model returned an empty response.";
continue;
}
std::println("\nModel response:");
std::println("--------------------");
std::println("{}", trimmed_response);
std::println("--------------------");
auto edits = parse_edits(trimmed_response);
if (!edits) {
std::println("Could not parse model edit: {}", edits.error());
last_error = std::format(
"The previous response was not a valid SEARCH/REPLACE patch: {}",
edits.error()
);
continue;
}
if (attempt > 1 && edits->size() != 1) {
std::println("Repair response contained {} edit blocks. Exactly 1 is required.", edits->size());
last_error = "Repair must contain exactly one SEARCH/REPLACE block.";
continue;
}
if (edits->size() > 3) {
std::println("Model produced {} edit blocks. Maximum allowed is 3.", edits->size());
last_error = "The response contained more than 3 edit blocks. Return only the smallest necessary patch.";
continue;
}
std::optional<std::string> validation_error;
for (std::size_t i = 0; i < edits->size(); ++i) {
std::size_t matches = count_occurrences(current_file, (*edits)[i].search);
if (matches == 0) {
validation_error = std::format("Edit {} search text was not found in {}.", i + 1, path);
break;
}
if (matches > 1) {
validation_error = std::format(
"Edit {} search text matched {} times in {}.", i + 1, matches, path
);
break;
}
}
if (validation_error) {
std::println("Edit validation failed: {}", *validation_error);
last_error = *validation_error;
continue;
}
std::println("Gweshi found {} edit block(s).", edits->size());
std::println("Edit validation passed.");
if (!approved) {
std::print("Apply this edit? [y/N] ");
std::cout.flush();
std::string approval;
std::getline(std::cin, approval);
std::string lower_approval = to_lower_copy(trim(approval));
if (lower_approval != "y" && lower_approval != "yes") {
std::println("Edit cancelled.");
break;
}
approved = true;
}
if (auto res = apply_edits(project, path, *edits); !res) {
std::println("Could not apply edit: {}", res.error());
last_error = std::format("The edit could not be applied: {}", res.error());
continue;
}
auto reloaded = project.read_file(path);
if (!reloaded) {
std::println("Could not read modified file: {}", reloaded.error());
last_error = std::format("Could not read modified file: {}", reloaded.error());
continue;
}
current_file = std::move(*reloaded);
std::println("Edit applied.");
auto verification = verify_project(project);
if (!verification) {
std::println("Verification error: {}", verification.error());
last_error = std::format("Verification error: {}", verification.error());
continue;
}
if (verification->success) {
std::println("{} passed.", verification->tool_name);
std::println("Edit completed successfully.");
edit_succeeded = true;
break;
}
std::println("{} failed:", verification->tool_name);
std::print("{}", verification->output);
last_error = verification->output;
}
if (!edit_succeeded && approved) {
std::println("\nAll edit attempts failed.");
std::println("Restoring original file...");
if (auto res = project.write_file(path, *original_file)) {
std::println("Original file restored.");
} else {
std::println("CRITICAL: Could not restore original file: {}", res.error());
}
}
continue;
}
std::println("Unknown command.");
}
return 0;
}
