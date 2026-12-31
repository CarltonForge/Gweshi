#include "verify.hpp"

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

import std;

extern char **environ;

namespace {

std::expected<VerificationResult, std::string> run_tool(const Project &project, std::string_view tool_label,
                                                        const std::vector<std::string> &args) {
    int pipe_fds[2];
    if (pipe(pipe_fds) != 0) {
        return std::unexpected(std::format("Failed to create pipe for {}", tool_label));
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[0]);
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&actions, pipe_fds[1], STDERR_FILENO);
    posix_spawn_file_actions_addclose(&actions, pipe_fds[1]);
#ifdef __APPLE__
    posix_spawn_file_actions_addchdir(&actions, project.root().c_str());
#else
    posix_spawn_file_actions_addchdir_np(&actions, project.root().c_str());
#endif

    std::vector<char *> argv;
    argv.reserve(args.size() + 1);
    for (const auto &arg : args) {
        argv.push_back(const_cast<char *>(arg.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = -1;
    int spawn_err = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pipe_fds[1]);

    if (spawn_err != 0) {
        close(pipe_fds[0]);
        return std::unexpected(std::format("Failed to spawn {}: error {}", tool_label, spawn_err));
    }

    std::string output;
    char buffer[4096];
    ssize_t bytes_read = 0;
    while ((bytes_read = read(pipe_fds[0], buffer, sizeof(buffer))) > 0) {
        output.append(buffer, static_cast<std::size_t>(bytes_read));
    }
    close(pipe_fds[0]);

    int status = 0;
    waitpid(pid, &status, 0);
    bool success = WIFEXITED(status) && (WEXITSTATUS(status) == 0);

    return VerificationResult{.success = success, .tool_name = std::string(tool_label), .output = std::move(output)};
}

} // namespace

std::expected<VerificationResult, std::string> verify_project(const Project &project) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const auto &root = project.root();

    if (fs::exists(root / "CMakeLists.txt", ec)) {
        return run_tool(project, "cmake --build build", {"cmake", "--build", "build"});
    }
    if (fs::exists(root / "Cargo.toml", ec)) {
        return run_tool(project, "cargo check", {"cargo", "check"});
    }
    if (fs::exists(root / "tsconfig.json", ec)) {
        return run_tool(project, "npx tsc --noEmit", {"npx", "tsc", "--noEmit"});
    }
    if (fs::exists(root / "Makefile", ec)) {
        return run_tool(project, "make", {"make"});
    }
    if (fs::exists(root / "build.zig", ec)) {
        return run_tool(project, "zig build", {"zig", "build"});
    }
    

    return std::unexpected(
        "No supported build system detected (CMakeLists.txt, Cargo.toml, tsconfig.json, or Makefile)");
}
