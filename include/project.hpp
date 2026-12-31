
#pragma once

import std;

class Project {
  private:
    std::filesystem::path root_;

    std::expected<std::filesystem::path, std::string> safe_path(std::string_view rel_path) const;
    std::expected<void, std::string> walk(const std::filesystem::path &directory,
                                          std::vector<std::filesystem::path> &files) const;

  public:
    explicit Project(std::filesystem::path root);

    const std::filesystem::path &root() const noexcept {
        return root_;
    }

    std::expected<std::string, std::string> read_file(std::string_view path) const;
    std::expected<void, std::string> write_file(std::string_view path, std::string_view contents) const;
    std::expected<std::vector<std::filesystem::path>, std::string> list_files() const;
};
