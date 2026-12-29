#pragma once
import std;

namespace fs = std::filesystem;

std::string read_file_contents(const fs::path& filepath);
void scan_project(const fs::path& root_dir);


