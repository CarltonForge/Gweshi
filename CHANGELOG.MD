# Changelog

All notable changes to this project will be documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.0.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [0.5.0] - 02-01-2027 (Use today's date)

### 🧠 Added
- **Global Context Awareness**: `ContextBuilder` now automatically injects compacted project scan data (`<project_knowledge>`) into all `/edit`, `/ask`, and `/create` prompts. The LLM now inherently knows your project's APIs (e.g., SDL3 GPU), build system, and architecture without explicit user prompting.
- **Smart Line Hints**: The edit system now scans target files for keywords from the user's request and injects line-number hints (e.g., "HINT: Relevant code around Line 156") to guide the LLM to the exact location.
- **Instant Abort Mechanism**: Added a thread-safe CURL abort callback. Users can now press `Escape` during generation to instantly cancel in-flight requests and free the worker thread.

### 🛡️ Changed
- **Bulletproof Edit Loop**: Implemented truncation detection. If an LLM response is cut off mid-generation, the system now automatically detects the missing markers and retries with doubled token limits (up to 16k), preventing silent failures.
- **Smart Retry Routing**: Separated `EDIT_RETRY` (for parse/validation failures, prompting the model to expand search context) from `EDIT_REPAIR` (for compiler errors, prompting the model to fix broken code), eliminating infinite retry loops.
- **Increased Token Budgets**: Raised default `max_tokens` from 512 to 4096/8192 across chat and edit endpoints to provide sufficient headroom for large GPU codebase modifications.

### 🔒 Fixed
- **Safer Daemon Termination**: Updated `stop_daemon` to specifically target `llama-server.*--port {}` processes, preventing accidental termination of unrelated local services sharing the same port.
- **Safe Context Truncation**: `compact_scan_json` now safely truncates at the last valid newline, preventing mangled UTF-8 characters or broken JSON syntax from being sent to the LLM.

---

## [0.4.0] - 29-11-2026
### Added
- Initial release of Gweshi Local AI.
- Basic TUI with `/ask`, `/edit`, `/create`, and `/scan project` commands.
- Local Llama.cpp runtime integration.
