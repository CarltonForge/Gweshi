#pragma once

#include "config.hpp"
#include <sys/types.h>
#include <atomic>
import std;

typedef void CURL;

class LlamaRuntime {
  private:
    CURL *client_ = nullptr;
    pid_t server_pid_ = -1;
    std::string base_url_;
    std::string api_key_;
    mutable std::atomic<bool> abort_requested_{false};

    LlamaRuntime(CURL *client, pid_t pid, std::string base_url, std::string api_key);

  public:
    LlamaRuntime(LlamaRuntime &&other) noexcept;
    LlamaRuntime &operator=(LlamaRuntime &&other) noexcept;

    LlamaRuntime(const LlamaRuntime &) = delete;
    LlamaRuntime &operator=(const LlamaRuntime &) = delete;

    ~LlamaRuntime();

    void cleanup();

    static std::expected<LlamaRuntime, std::string> start(const GweshiConfig &config);
    static void stop_daemon(std::uint16_t port);

    void request_abort();
    bool is_abort_requested() const;

    std::expected<std::string, std::string> chat(std::string_view system_prompt, std::string_view user_prompt,
                                                 std::uint32_t max_tokens = 4096) const;

    std::expected<std::string, std::string> chat_stream(std::string_view system_prompt, std::string_view user_prompt,
                                                        const std::function<void(std::string_view)> &on_token,
                                                        std::uint32_t max_tokens = 4096) const;
};

constexpr std::string_view trim(std::string_view s) {
    constexpr std::string_view whitespace = " \t\n\r\f\v";
    const auto start = s.find_first_not_of(whitespace);
    if (start == std::string_view::npos)
        return {};
    const auto end = s.find_last_not_of(whitespace);
    return s.substr(start, end - start + 1);
}

std::expected<std::string, std::string> read_file(const std::filesystem::path &path);

std::string compact_scan_json(std::string_view raw_json);