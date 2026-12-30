#include "config.hpp"
#include "project.hpp"
#include "runtime.hpp"
#include "tui.hpp"

import std;

int main() {
    std::error_code ec;
    auto current_dir = std::filesystem::current_path(ec);
    if (ec) {
        std::println(std::cerr, "Failed to get current directory: {}", ec.message());
        return 1;
    }

    Project project(current_dir);

    auto config_res = GweshiConfig::load();
    if (!config_res) {
        std::println(std::cerr, "Config error: {}", config_res.error());
        return 1;
    }
    GweshiConfig config = std::move(*config_res);

    std::print("Gweshi initializing...");
    std::cout.flush();

    auto runtime_res = LlamaRuntime::start(config);
    if (!runtime_res) {
        std::println(std::cerr, "\nFailed to start runtime: {}", runtime_res.error());
        return 1;
    }
    LlamaRuntime runtime = std::move(*runtime_res);
    std::println(" ready!");

    return run_tui(project, config, runtime);
}
