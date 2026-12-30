
#!/usr/bin/env bash
set -euo pipefail

GWESHI_DIR="$HOME/.gweshi"
DATASET="$GWESHI_DIR/dataset.jsonl"
DATA_DIR="$GWESHI_DIR/data"
ADAPTER_DIR="$GWESHI_DIR/adapters"
FUSED_DIR="$GWESHI_DIR/gweshi-7b-fused"
F16_GGUF="$GWESHI_DIR/gweshi-7b-f16.gguf"
OUT_GGUF="$GWESHI_DIR/gweshi-7b-q4_k_m.gguf"
BASE_MODEL="mlx-community/Qwen2.5-Coder-7B-Instruct-bf16"

if [ ! -f "$DATASET" ]; then
    echo "Error: No dataset found at $DATASET"
    exit 1
fi

echo "[1/5] Stopping llama-server daemon to free Unified Memory..."
pkill -f "llama-server" || true
sleep 1

echo "[2/5] Preparing 90/10 train & validation split..."
mkdir -p "$DATA_DIR"
python3 -c '
import pathlib
src = pathlib.Path.home() / ".gweshi/dataset.jsonl"
lines = src.read_text().splitlines()
split = max(1, int(len(lines) * 0.9))
(pathlib.Path.home() / ".gweshi/data/train.jsonl").write_text("\n".join(lines[:split]) + "\n")
(pathlib.Path.home() / ".gweshi/data/valid.jsonl").write_text("\n".join(lines[split:] or lines[:1]) + "\n")
print(f"Prepared {split} train and {len(lines) - split} valid examples.")
'

echo "[3/5] Fine-tuning LoRA adapters on Apple Silicon..."
mlx_lm.lora \
  --model "$BASE_MODEL" \
  --train \
  --data "$DATA_DIR" \
  --iters 150 \
  --batch-size 1 \
  --max-seq-length 1024 \
  --num-layers 8 \
  --grad-checkpoint \
  --mask-prompt \
  --adapter-path "$ADAPTER_DIR"

echo "[4/5] Fusing adapters and converting to GGUF..."
mlx_lm.fuse \
  --model "$BASE_MODEL" \
  --adapter-path "$ADAPTER_DIR" \
  --save-path "$FUSED_DIR"

uv run --with gguf --with sentencepiece --with transformers --with torch --with numpy --with protobuf \
  python3 "$HOME/llama.cpp/convert_hf_to_gguf.py" "$FUSED_DIR" \
  --outfile "$F16_GGUF" \
  --outtype f16

echo "[5/5] Quantizing to Q4_K_M and cleaning up..."
llama-quantize "$F16_GGUF" "$OUT_GGUF" Q4_K_M
rm -rf "$F16_GGUF" "$FUSED_DIR"

echo "Done! Custom model saved to $OUT_GGUF"
