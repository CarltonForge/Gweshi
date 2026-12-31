#include "commands.hpp"
#include "scanner.hpp"

import std;

command parse_command(std::string_view input) {
    if (input == "scan" || input == "Scan_project" || input == "/scan project") {
        return command::Scan_project;
    }
    return command::Unknown;
}

void execute_command(command uc) {
    switch (uc) {
    case command::Scan_project:
        scan_project(".");
        break;

    case command::Ask:
    case command::Write:
    case command::Unknown:
        std::println("Invalid command entered");
        break;
    }
}
