# Gweshi Local AI

Gweshi is a local AI coding assistant that integrates with llama.cpp's `llama-server` to provide intelligent code assistance, editing, and project analysis.

## Configuration

Gweshi uses a JSON configuration file located at `~/.gweshi/config.json`. The configuration supports the following fields:

```json
{
  "model": "/path/to/model.gguf",
  "llama_server": "/opt/homebrew/bin/llama-server",
  "port": 8089,
  "context_size": 16384,
  "gpu_layers": 40,
  "api_key": "gweshi-local"
}
```

Configuration can be overridden using environment variables:
- `GWESHI_MODEL`: Path to the GGUF model file
- `GWESHI_SERVER`: Path to the `llama-server` binary
- `GWESHI_PORT`: Port number for the local server

## Commands

### Model Management
- `/model`: Show current model and server configuration
- `/model <path>`: Switch to a new model and restart the daemon

### Project Navigation
- `/ls`: List all files in the project
- `/read <file>`: Read and display the contents of a file
- `/scan project`: Perform a project scan and summarize it

### AI Interaction
- `/ask <question>`: Ask a question about the project
- `/edit <file> <request>`: Edit a file using AI assistance with validation
- `/check`: Run project verification tools

### File Operations
- `/write <file> <contents>`: Write contents to a file
- `/save <file>`: Save the last AI response to a file

## Build Verification

Gweshi includes a verification system that runs project checks using configured tools. The `/check` command executes verification and reports results.

## Quick Start

1. Install `llama-server` (e.g., via Homebrew)
2. Place a GGUF model file in a known location
3. Run `gweshi` in your project directory
4. Configure the model path using `/model <path>` or set `GWESHI_MODEL` environment variable

## Requirements

- C++23 compiler with modules support
- `llama-server` binary
- GGUF model file
- `libcurl` for HTTP communication

## License

Gweshi is dual-licensed:

1. **Open Source Use**: Licensed under GNU AGPL-3.0, requiring any modified or hosted versions to remain open-source under the same license.
2. **Proprietary Use**: A commercial license is available for closed-source or proprietary use cases.

For more details, see the LICENSE file.