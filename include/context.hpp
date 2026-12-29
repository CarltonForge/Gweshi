
#pragma once

#include "project.hpp"
import std;

class ContextBuilder {
public:
    static std::expected<std::string, std::string> build(
        const Project& project,
        std::string_view question
    );

private:
    static std::size_t score_file(
        const std::filesystem::path& path,
        std::string_view contents,
        std::string_view question
    );
    static bool is_stop_word(std::string_view word);
    static bool is_supported_file(const std::filesystem::path& path);
};
