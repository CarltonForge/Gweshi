
#pragma once

import std;

struct GweshiConfig {

    std::string model_path;
    std::string llama_server = "/opt/homebrew/bin/llama-server";
    std::uint16_t port = 8089;
    std::uint32_t context_size = 16384;
    std::int32_t gpu_layers = 40;
    std::string api_key = "gweshi-local";

    static std::filesystem::path config_file_path();
    static std::expected<GweshiConfig, std::string> load();
    std::expected<void, std::string> save() const;
};
void log_training_example(std::string_view task_type, std::string_view system_prompt, std::string_view user_prompt,
                          std::string_view verified_output);
