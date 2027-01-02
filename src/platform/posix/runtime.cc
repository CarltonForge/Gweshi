#include "runtime.hpp"

#include <curl/curl.h>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

import std;

extern char **environ;

namespace {

struct ChatMessage {
    std::string_view role;
    std::string_view content;
};

void to_json(nlohmann::json &j, const ChatMessage &m) {
    j = nlohmann::json{{"role", m.role}, {"content", m.content}};
}

struct ChatCompletionRequest {
    std::vector<ChatMessage> messages;
    std::uint32_t max_tokens = 4096;
    float temperature = 0.2f;
    bool stream = false;
    bool cache_prompt = true;
};

void to_json(nlohmann::json &j, const ChatCompletionRequest &r) {
    j = nlohmann::json{{"messages", r.messages},
                       {"max_tokens", r.max_tokens},
                       {"temperature", r.temperature},
                       {"stream", r.stream},
                       {"cache_prompt", r.cache_prompt}};
}

std::size_t write_callback(char *ptr, std::size_t size, std::size_t nmemb, void *userdata) {
    auto *response_body = static_cast<std::string *>(userdata);
    response_body->append(ptr, size * nmemb);
    return size * nmemb;
}

// Renamed to avoid collision with the curl_progress_callback typedef in curl.h
int gweshi_progress_callback(void *clientp, curl_off_t /*dltotal*/, curl_off_t /*dlnow*/,
                             curl_off_t /*ultotal*/, curl_off_t /*ulnow*/) {
    auto *runtime = static_cast<const LlamaRuntime *>(clientp);
    return runtime->is_abort_requested() ? 1 : 0;
}

bool is_server_healthy(CURL *client, const std::string &health_url, struct curl_slist *headers) {
    std::string body;
    curl_easy_reset(client);
    curl_easy_setopt(client, CURLOPT_URL, health_url.c_str());
    curl_easy_setopt(client, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(client, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(client, CURLOPT_WRITEDATA, &body);
    curl_easy_setopt(client, CURLOPT_CONNECTTIMEOUT_MS, 200L);
    curl_easy_setopt(client, CURLOPT_TIMEOUT_MS, 500L);

    CURLcode res = curl_easy_perform(client);
    long http_code = 0;
    curl_easy_getinfo(client, CURLINFO_RESPONSE_CODE, &http_code);
    return (res == CURLE_OK && http_code >= 200 && http_code < 300);
}

struct StreamContext {
    std::string line_buffer;
    std::string full_response;
    const std::function<void(std::string_view)> *on_token = nullptr;
};

std::size_t stream_write_callback(char *ptr, std::size_t size, std::size_t nmemb, void *userdata) {
    std::size_t total_bytes = size * nmemb;
    auto *ctx = static_cast<StreamContext *>(userdata);
    ctx->line_buffer.append(ptr, total_bytes);

    std::size_t newline_pos = 0;
    while ((newline_pos = ctx->line_buffer.find('\n')) != std::string::npos) {
        std::string_view line(ctx->line_buffer.data(), newline_pos);
        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        if (line.starts_with("data: ")) {
            std::string_view data = line.substr(6);
            if (data != "[DONE]") {
                try {
                    auto j = nlohmann::json::parse(data);
                    const auto &choices = j.at("choices");
                    if (!choices.empty() && choices[0].contains("delta")) {
                        const auto &delta = choices[0]["delta"];
                        if (delta.contains("content") && delta["content"].is_string()) {
                            std::string chunk = delta["content"].get<std::string>();
                            if (!chunk.empty()) {
                                ctx->full_response += chunk;
                                if (ctx->on_token && *ctx->on_token) {
                                    (*ctx->on_token)(chunk);
                                }
                            }
                        }
                    }
                } catch (...) {
                    // Ignore partial SSE frames
                }
            }
        }

        ctx->line_buffer.erase(0, newline_pos + 1);
    }

    return total_bytes;
}

} // namespace

LlamaRuntime::LlamaRuntime(CURL *client, pid_t pid, std::string base_url, std::string api_key)
    : client_(client), server_pid_(pid), base_url_(std::move(base_url)), api_key_(std::move(api_key)) {}

LlamaRuntime::LlamaRuntime(LlamaRuntime &&other) noexcept
    : client_(other.client_), server_pid_(other.server_pid_), base_url_(std::move(other.base_url_)),
      api_key_(std::move(other.api_key_)) {
    other.client_ = nullptr;
    other.server_pid_ = -1;
}

LlamaRuntime &LlamaRuntime::operator=(LlamaRuntime &&other) noexcept {
    if (this != &other) {
        cleanup();
        client_ = other.client_;
        server_pid_ = other.server_pid_;
        base_url_ = std::move(other.base_url_);
        api_key_ = std::move(other.api_key_);
        other.client_ = nullptr;
        other.server_pid_ = -1;
    }
    return *this;
}

LlamaRuntime::~LlamaRuntime() {
    cleanup();
}

void LlamaRuntime::cleanup() {
    if (client_) {
        curl_easy_cleanup(client_);
        client_ = nullptr;
    }
    server_pid_ = -1;
}

void LlamaRuntime::request_abort() {
    abort_requested_.store(true, std::memory_order_relaxed);
}

bool LlamaRuntime::is_abort_requested() const {
    return abort_requested_.load(std::memory_order_relaxed);
}

void LlamaRuntime::stop_daemon(std::uint16_t port) {
    std::string pattern = std::format("llama-server.*--port {}", port);
    std::string cmd = std::format("pkill -f '{}'", pattern);
    std::system(cmd.c_str());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
}

std::expected<LlamaRuntime, std::string> LlamaRuntime::start(const GweshiConfig &config) {
    if (config.model_path.empty()) {
        return std::unexpected(
            std::format("No model configured.\nSet \"model\" in {} or run with GWESHI_MODEL=/path/to/model.gguf",
                        GweshiConfig::config_file_path().string()));
    }

    if (!std::filesystem::exists(config.model_path)) {
        return std::unexpected(std::format("Model file not found: {}", config.model_path));
    }

    CURL *client = curl_easy_init();
    if (!client) {
        return std::unexpected("Failed to initialize CURL");
    }

    std::string base_url = std::format("http://127.0.0.1:{}", config.port);
    std::string health_url = std::format("{}/health", base_url);
    std::string auth_header = std::format("Authorization: Bearer {}", config.api_key);

    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, auth_header.c_str());

    if (is_server_healthy(client, health_url, headers)) {
        curl_slist_free_all(headers);
        return LlamaRuntime(client, -1, std::move(base_url), config.api_key);
    }

    std::string server_bin = config.llama_server;
    std::string model_path = config.model_path;
    std::string ngl_str = std::to_string(config.gpu_layers);
    std::string ctx_str = std::to_string(config.context_size);
    std::string port_str = std::to_string(config.port);
    std::string key_str = config.api_key;

    char *argv[] = {server_bin.data(),
                    const_cast<char *>("-m"),
                    model_path.data(),
                    const_cast<char *>("-ngl"),
                    ngl_str.data(),
                    const_cast<char *>("-c"),
                    ctx_str.data(),
                    const_cast<char *>("-np"),
                    const_cast<char *>("1"),
                    const_cast<char *>("-fa"),
                    const_cast<char *>("on"),
                    const_cast<char *>("-ctk"),
                    const_cast<char *>("q8_0"),
                    const_cast<char *>("-ctv"),
                    const_cast<char *>("q8_0"),
                    const_cast<char *>("--host"),
                    const_cast<char *>("127.0.0.1"),
                    const_cast<char *>("--port"),
                    port_str.data(),
                    const_cast<char *>("--api-key"),
                    key_str.data(),
                    nullptr};

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/tmp/gweshi-llama.log", O_WRONLY | O_CREAT | O_TRUNC,
                                     0644);
    posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/tmp/gweshi-llama.log", O_WRONLY | O_CREAT | O_APPEND,
                                     0644);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);

    pid_t pid = -1;
    int spawn_err = posix_spawnp(&pid, server_bin.c_str(), &actions, &attr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);

    if (spawn_err != 0) {
        curl_slist_free_all(headers);
        curl_easy_cleanup(client);
        return std::unexpected(std::format("Failed to spawn {}: error code {}", server_bin, spawn_err));
    }

    for (int i = 0; i < 900; ++i) {
        int status = 0;
        pid_t exited = waitpid(pid, &status, WNOHANG);
        if (exited == pid) {
            curl_slist_free_all(headers);
            curl_easy_cleanup(client);
            auto log_msg = read_file("/tmp/gweshi-llama.log").value_or("no log output");
            return std::unexpected(std::format("llama-server exited early:\n{}", log_msg));
        }

        if (is_server_healthy(client, health_url, headers)) {
            curl_slist_free_all(headers);
            return LlamaRuntime(client, pid, std::move(base_url), config.api_key);
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    curl_slist_free_all(headers);
    curl_easy_cleanup(client);
    return std::unexpected("llama-server did not become ready within 90 seconds");
}

std::expected<std::string, std::string> LlamaRuntime::chat(std::string_view system_prompt, std::string_view user_prompt,
                                                           std::uint32_t max_tokens) const {
    abort_requested_.store(false, std::memory_order_relaxed);

    ChatCompletionRequest request{
        .messages = {{.role = "system", .content = system_prompt}, {.role = "user", .content = user_prompt}},
        .max_tokens = max_tokens,
        .temperature = 0.2f,
        .stream = false,
        .cache_prompt = true};

    std::string payload = nlohmann::json(request).dump();
    std::string url = std::format("{}/v1/chat/completions", base_url_);
    std::string response_body;
    std::string auth_header = std::format("Authorization: Bearer {}", api_key_);

    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, auth_header.c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");

    curl_easy_reset(client_);
    curl_easy_setopt(client_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(client_, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(client_, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(client_, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(client_, CURLOPT_WRITEFUNCTION, write_callback);
    curl_easy_setopt(client_, CURLOPT_WRITEDATA, &response_body);

    curl_easy_setopt(client_, CURLOPT_XFERINFOFUNCTION, gweshi_progress_callback);
    curl_easy_setopt(client_, CURLOPT_XFERINFODATA, this);
    curl_easy_setopt(client_, CURLOPT_NOPROGRESS, 0L);

    CURLcode res = curl_easy_perform(client_);
    long status = 0;
    curl_easy_getinfo(client_, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);

    // Corrected constant name: CURLE_ABORTED_BY_CALLBACK (with "ED")
    if (res == CURLE_ABORTED_BY_CALLBACK || abort_requested_.load(std::memory_order_relaxed)) {
        return std::unexpected("__ABORTED__");
    }

    if (res != CURLE_OK) {
        return std::unexpected(std::format("CURL request failed: {}", curl_easy_strerror(res)));
    }
    if (status < 200 || status >= 300) {
        return std::unexpected(std::format("llama-server returned {}: {}", status, response_body));
    }
    try {
        auto parsed = nlohmann::json::parse(response_body);
        return parsed.at("choices").at(0).at("message").at("content").get<std::string>();
    } catch (const nlohmann::json::exception &e) {
        return std::unexpected(std::format("JSON parse error: {}", e.what()));
    }
}

std::expected<std::string, std::string> LlamaRuntime::chat_stream(std::string_view system_prompt,
                                                                  std::string_view user_prompt,
                                                                  const std::function<void(std::string_view)> &on_token,
                                                                  std::uint32_t max_tokens) const {
    abort_requested_.store(false, std::memory_order_relaxed);

    ChatCompletionRequest request{
        .messages = {{.role = "system", .content = system_prompt}, {.role = "user", .content = user_prompt}},
        .max_tokens = max_tokens,
        .temperature = 0.2f,
        .stream = true,
        .cache_prompt = true};
    std::string payload = nlohmann::json(request).dump();
    std::string url = std::format("{}/v1/chat/completions", base_url_);
    std::string auth_header = std::format("Authorization: Bearer {}", api_key_);
    StreamContext stream_ctx;
    stream_ctx.on_token = &on_token;
    struct curl_slist *headers = nullptr;
    headers = curl_slist_append(headers, auth_header.c_str());
    headers = curl_slist_append(headers, "Content-Type: application/json");
    curl_easy_reset(client_);
    curl_easy_setopt(client_, CURLOPT_URL, url.c_str());
    curl_easy_setopt(client_, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(client_, CURLOPT_POSTFIELDS, payload.c_str());
    curl_easy_setopt(client_, CURLOPT_POSTFIELDSIZE, static_cast<long>(payload.size()));
    curl_easy_setopt(client_, CURLOPT_WRITEFUNCTION, stream_write_callback);
    curl_easy_setopt(client_, CURLOPT_WRITEDATA, &stream_ctx);

    curl_easy_setopt(client_, CURLOPT_XFERINFOFUNCTION, gweshi_progress_callback);
    curl_easy_setopt(client_, CURLOPT_XFERINFODATA, this);
    curl_easy_setopt(client_, CURLOPT_NOPROGRESS, 0L);

    CURLcode res = curl_easy_perform(client_);
    long status = 0;
    curl_easy_getinfo(client_, CURLINFO_RESPONSE_CODE, &status);
    curl_slist_free_all(headers);

    if (res == CURLE_ABORTED_BY_CALLBACK || abort_requested_.load(std::memory_order_relaxed)) {
        return std::unexpected("__ABORTED__");
    }

    if (res != CURLE_OK) {
        return std::unexpected(std::format("CURL stream failed: {}", curl_easy_strerror(res)));
    }
    if (status < 200 || status >= 300) {
        return std::unexpected(std::format("llama-server returned {}: {}", status, stream_ctx.line_buffer));
    }
    return stream_ctx.full_response;
}

std::expected<std::string, std::string> read_file(const std::filesystem::path &path) {
    std::ifstream file(path);
    if (!file) {
        return std::unexpected(std::format("Could not open {}", path.string()));
    }
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

std::string compact_scan_json(std::string_view raw_json) {
    try {
        auto j = nlohmann::json::parse(raw_json);
        nlohmann::json compact = nlohmann::json::object();

        for (auto &[key, val] : j.items()) {
            if (val.is_array()) {
                nlohmann::json slim_arr = nlohmann::json::array();
                for (const auto &item : val) {
                    if (item.is_object()) {
                        std::string path_str = item.value("path", item.value("file", ""));
                        if (path_str.find("json.hpp") != std::string::npos ||
                            path_str.find("build/") != std::string::npos ||
                            path_str.find("LICENSE") != std::string::npos) {
                            continue;
                        }

                        nlohmann::json slim_item = nlohmann::json::object();
                        for (auto &[k, v] : item.items()) {
                            if (k == "content" || k == "contents" || k == "source")
                                continue;
                            if (v.is_string() && v.get_ref<const std::string &>().size() > 500) {
                                slim_item[k] = v.get_ref<const std::string &>().substr(0, 500) + "...";
                            } else {
                                slim_item[k] = v;
                            }
                        }
                        slim_arr.push_back(std::move(slim_item));
                    } else {
                        slim_arr.push_back(item);
                    }
                }
                compact[key] = std::move(slim_arr);
            } else if (val.is_string() && val.get_ref<const std::string &>().size() > 1000) {
                compact[key] = val.get_ref<const std::string &>().substr(0, 1000) + "...";
            } else {
                compact[key] = val;
            }
        }

        std::string serialized = compact.dump();
        constexpr std::size_t MAX_SUMMARY_CHARS = 24000;
        if (serialized.size() > MAX_SUMMARY_CHARS) {
            auto last_newline = serialized.rfind('\n', MAX_SUMMARY_CHARS);
            if (last_newline != std::string::npos && last_newline > MAX_SUMMARY_CHARS - 1000) {
                serialized.resize(last_newline);
            } else {
                serialized.resize(MAX_SUMMARY_CHARS);
            }
            serialized += "\n]}\n// (Truncated due to size limits)";
        }
        return serialized;
    } catch (...) {
        constexpr std::size_t MAX_SUMMARY_CHARS = 24000;
        return std::string(raw_json.substr(0, std::min(raw_json.size(), MAX_SUMMARY_CHARS)));
    }
}