#include "scanner.hpp"
#include "json.hpp"
import std;

namespace fs = std::filesystem;
using json = nlohmann::json;

std::string read_file_contents(const fs::path &filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        return ""; // handle the error soon
    }
    std::ostringstream buffer;
    buffer << file.rdbuf();
    return buffer.str();
}

void scan_project(const fs::path &root_dir) {
    json project_data = json::array();

    // use recursive_directory_iterator to walk through all folders and subfolders
    for (auto it = fs::recursive_directory_iterator(root_dir); it != fs::recursive_directory_iterator(); ++it) {
        const auto &entry = *it;

        // skip hidden/build folders like .git or build
        if (entry.is_directory()) {
            std::string dir_name = entry.path().filename().string();
            if (dir_name.starts_with(".") || dir_name == "build") {
                it.disable_recursion_pending(); // tells iterator to not enter this folder
                continue;
            }
        }

        // process regular files
        if (entry.is_regular_file()) {
            std::string filename = entry.path().filename().string();

            // skip hidden files (like .DS_Store) and the output JSON itself
            if (filename.starts_with('.') || filename == "project_scan.json" || filename == "json.hpp") {
                continue;
            }
            json file_obj;
            file_obj["folder"] = entry.path().parent_path().filename().string();
            file_obj["filename"] = entry.path().filename().string();
            file_obj["path"] = entry.path().string();
            file_obj["content"] = read_file_contents(entry.path());

            project_data.push_back(file_obj);
        }
    }

    fs::path output_dir = root_dir / ".gweshi";
    fs::create_directories(output_dir); // safely create .gweshi/ if missing

    // write the formatted JSON to a file (4 spaces indentation)
    std::ofstream output_file(output_dir / "project_scan.json");
    output_file << project_data.dump(4, ' ', false, json::error_handler_t::replace);
    std::print("Scan complete! saved to project_scan.json\n");
}
