#include "config.hpp"

#include <nlohmann/json.hpp>

import std;

namespace fs = std::filesystem;

fs::path GweshiConfig::config_file_path() {
    const char *home = std::getenv("HOME");
    if (home && *home) {
        return fs::path(home) / ".gweshi" / "config.json";
    }
    return fs::path(".gweshi") / "config.json";
}

std::expected<void, std::string> GweshiConfig::save() const {
    fs::path path = config_file_path();
    std::error_code ec;

    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path(), ec);
        if (ec) {
            return std::unexpected(std::format("Failed to create config directory: {}", ec.message()));
        }
    }

    nlohmann::json j = {{"model", model_path},          {"llama_server", llama_server}, {"port", port},
                        {"context_size", context_size}, {"gpu_layers", gpu_layers},     {"api_key", api_key}};

    std::ofstream file(path, std::ios::trunc);
    if (!file) {
        return std::unexpected(std::format("Could not write {}", path.string()));
    }

    file << j.dump(2) << '\n';
    return {};
}

std::expected<GweshiConfig, std::string> GweshiConfig::load() {
    GweshiConfig cfg;
    fs::path path = config_file_path();
    std::error_code ec;

    if (fs::exists(path, ec)) {
        std::ifstream file(path);
        if (!file) {
            return std::unexpected(std::format("Could not open {}", path.string()));
        }

        try {
            nlohmann::json j;
            file >> j;
            cfg.model_path = j.value("model", cfg.model_path);
            cfg.llama_server = j.value("llama_server", cfg.llama_server);
            cfg.port = j.value("port", cfg.port);
            cfg.context_size = j.value("context_size", cfg.context_size);
            cfg.gpu_layers = j.value("gpu_layers", cfg.gpu_layers);
            cfg.api_key = j.value("api_key", cfg.api_key);
        } catch (const nlohmann::json::exception &e) {
            return std::unexpected(std::format("Invalid JSON in {}: {}", path.string(), e.what()));
        }
    } else {
        if (auto res = cfg.save(); !res) {
            return std::unexpected(res.error());
        }
    }

    if (const char *env_model = std::getenv("GWESHI_MODEL"); env_model && *env_model) {
        cfg.model_path = env_model;
    }
    if (const char *env_server = std::getenv("GWESHI_SERVER"); env_server && *env_server) {
        cfg.llama_server = env_server;
    }
    if (const char *env_port = std::getenv("GWESHI_PORT"); env_port && *env_port) {
        try {
            cfg.port = static_cast<std::uint16_t>(std::stoul(env_port));
        } catch (...) {
            return std::unexpected("Invalid GWESHI_PORT environment variable");
        }
    }

    return cfg;
}

void log_training_example(std::string_view task_type, std::string_view system_prompt, std::string_view user_prompt,
                          std::string_view verified_output) {
    fs::path dataset_path = GweshiConfig::config_file_path().parent_path() / "dataset.jsonl";
    std::error_code ec;
    fs::create_directories(dataset_path.parent_path(), ec);

    nlohmann::json record = {{"task", task_type},
                             {"messages",
                              {{{"role", "system"}, {"content", system_prompt}},
                               {{"role", "user"}, {"content", user_prompt}},
                               {{"role", "assistant"}, {"content", verified_output}}}}};

    std::ofstream file(dataset_path, std::ios::app);
    if (file) {
        file << record.dump() << '\n';
    }
}
