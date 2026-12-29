
#pragma once

#include "project.hpp"
import std;

struct VerificationResult {
    bool success = false;
    std::string tool_name;
    
    std::string output;
};

std::expected<VerificationResult, std::string> verify_project(const Project& project);
