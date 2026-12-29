#pragma once
import std;

enum class command {
  Scan_project,
  Ask,
  Write,
  Unknown
};


command parse_command(std::string_view input);

void execute_command(command uc);
