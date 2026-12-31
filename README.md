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

### Terminal Commands
- `ls`, `pwd`, `cat <file>`, etc.: Run standard terminal commands directly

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

## Self-Learning & Fine-Tuning

Gweshi automatically logs every verified `/edit` and approved `/create` interaction to `~/.gweshi/dataset.jsonl` in chat JSONL format. This dataset can be used to fine-tune custom models.

Apple Silicon users can fine-tune a custom Gweshi model using `mlx-lm` and swap it in with `/model`. Linux users can also fine-tune a custom Gweshi model using `mlx-lm` and swap it in with `/model`. The fine-tuned model will be used for future interactions, improving accuracy and relevance for your specific coding patterns.

## Self-Learning & Custom Model Distillation

Gweshi continuously builds a personal fine-tuning dataset as you work without slowing down runtime inference:

- **Automatic Trajectory Logging:** Every approved `/create` and compiler-verified `/edit` (`cmake --build`, `cargo check`, `tsc`, `make`) is appended in standard chat JSONL format to `~/.gweshi/dataset.jsonl`.
- **Additive Adaptation (LoRA):** Fine-tuning attaches Low-Rank Adaptation (LoRA) layers on top of an open-weight coding base model (such as Qwen2.5-Coder, Apache-2.0). This preserves the base model's general programming knowledge while specializing it in Gweshi's exact `SEARCH/REPLACE` patch format, C++23/GPU patterns, and coding style.
- **Avoiding Overfitting:** Collect **50–200+ verified examples** in `~/.gweshi/dataset.jsonl` before training. Training for hundreds of iterations on only a handful of examples will overfit the model to those specific files and degrade general reasoning.

### Training Your Own `gweshi.gguf` (Apple Silicon)

Install `mlx-lm` in an isolated tool environment:

```bash
brew install uv
uv tool install mlx-lm
```

Once `~/.gweshi/dataset.jsonl` has enough verified examples, split the dataset, train LoRA adapters on your Mac's GPU, and quantize to GGUF:

```bash
# 1. Split dataset.jsonl into train.jsonl and valid.jsonl
mkdir -p ~/.gweshi/data && python3 -c '
import pathlib
src = pathlib.Path.home() / ".gweshi/dataset.jsonl"
lines = src.read_text().splitlines()
split = max(1, int(len(lines) * 0.9))
(pathlib.Path.home() / ".gweshi/data/train.jsonl").write_text("\n".join(lines[:split]) + "\n")
(pathlib.Path.home() / ".gweshi/data/valid.jsonl").write_text("\n".join(lines[split:] or lines[:1]) + "\n")
'

# 2. Train LoRA adapters
mlx_lm.lora \
  --model mlx-community/Qwen2.5-Coder-7B-Instruct-bf16 \
  --train \
  --data ~/.gweshi/data \
  --iters 300 \
  --batch-size 2 \
  --num-layers 16 \
  --adapter-path ~/.gweshi/adapters

# 3. Fuse adapters & quantize to GGUF
mlx_lm.fuse \
  --model mlx-community/Qwen2.5-Coder-7B-Instruct-bf16 \
  --adapter-path ~/.gweshi/adapters \
  --save-path ~/.gweshi/gweshi-7b-fused

python3 ~/llama.cpp/convert_hf_to_gguf.py ~/.gweshi/gweshi-7b-fused --outfile ~/.gweshi/gweshi-7b-f16.gguf --outtype f16
llama-quantize ~/.gweshi/gweshi-7b-f16.gguf ~/.gweshi/gweshi-7b-q4_k_m.gguf Q4_K_M
```

Activate your newly trained model inside Gweshi:

```text
/model /Users/<you>/.gweshi/gweshi-7b-q4_k_m.gguf
```




## License

Gweshi is dual-licensed:

1. **Open Source Use**: Licensed under GNU AGPL-3.0, requiring any modified or hosted versions to remain open-source under the same license.
2. **Proprietary Use**: A commercial license is available for closed-source or proprietary use cases.

For more details, see the LICENSE file.

## Build & Global Installation

Use the cross-platform install script to build and install `gweshi` globally on **Linux** or **macOS**:

```bash
./scripts/install.sh
```

### What It Does
* **Linux:** Configures CMake with Ninja + Clang (`libc++`), fetches FTXUI, builds the binary, and installs it to `~/.local/bin/gweshi`.
* **macOS:** Configures CMake with Ninja + Homebrew LLVM (or system Clang), builds the binary, and installs it to `/usr/local/bin/gweshi`.

### Usage
Once installed, run `gweshi` from any project directory:

```bash
cd /path/to/your/project
gweshi
```
