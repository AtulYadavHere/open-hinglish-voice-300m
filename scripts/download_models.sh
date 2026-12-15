#!/usr/bin/env bash
set -euo pipefail

# Download clean open-source baseline models into ./models/ (never committed to git).
# For non-commercial research preview TTS (gradium/phonon-40m-hi, CC-BY-NC-4.0), accept terms on
# Hugging Face first and export HF_TOKEN before running, OR swap in your Apache-2.0 TTS model.

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MODELS_DIR="${ROOT_DIR}/models"
mkdir -p "${MODELS_DIR}/shruti" "${MODELS_DIR}/gemma" "${MODELS_DIR}/phonon-40m-hi/voices"

echo "[1/3] Downloading Shruti STT (udgamlabs/Shruti, Apache-2.0)..."
curl -fL --retry 3 -o "${MODELS_DIR}/shruti/shruti.cact" \
  "https://huggingface.co/udgamlabs/Shruti/resolve/main/shruti.cact"

echo "[2/3] Downloading baseline General Brain (unsloth/gemma-3-270m-it-GGUF)..."
curl -fL --retry 3 -o "${MODELS_DIR}/gemma/gemma-3-270m-it-Q4_0.gguf" \
  "https://huggingface.co/unsloth/gemma-3-270m-it-GGUF/resolve/main/gemma-3-270m-it-Q4_0.gguf"

cp "${ROOT_DIR}/config/demo_shop_facts.json" "${MODELS_DIR}/gemma/facts.json"
cp "${ROOT_DIR}/config/runtime_guardrails.json" "${MODELS_DIR}/gemma/runtime_guardrails.json"
cp "${ROOT_DIR}/config/telecaller.gbnf" "${MODELS_DIR}/gemma/telecaller.gbnf"

echo "[3/3] Checking optional Phonon-40M-hi (CC-BY-NC-4.0 non-commercial preview)..."
if [[ -n "${HF_TOKEN:-}" ]]; then
  AUTH_HEADER=(-H "Authorization: Bearer ${HF_TOKEN}")
  curl -fL --retry 3 "${AUTH_HEADER[@]}" -o "${MODELS_DIR}/phonon-40m-hi/config.json" \
    "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/config.json"
  curl -fL --retry 3 "${AUTH_HEADER[@]}" -o "${MODELS_DIR}/phonon-40m-hi/tokenizer.json" \
    "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/tokenizer.json"
  curl -fL --retry 3 "${AUTH_HEADER[@]}" -o "${MODELS_DIR}/phonon-40m-hi/model.q4k.gguf" \
    "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/model.q4k.gguf"
  curl -fL --retry 3 "${AUTH_HEADER[@]}" -o "${MODELS_DIR}/phonon-40m-hi/default-voice.safetensors" \
    "https://huggingface.co/gradium/phonon-40m-hi/resolve/main/default-voice.safetensors"
  curl -fL --retry 3 "${AUTH_HEADER[@]}" -o "${MODELS_DIR}/phonon-40m-hi/voices/female_neha.safetensors" \
    "https://huggingface.co/gradium/phonon-voices/resolve/main/voices/SQgpIzX5a9SGAWKG.safetensors"
  echo "Done. Models staged in ${MODELS_DIR}"
else
  echo "Skipped Phonon-40M-hi download (set HF_TOKEN after accepting CC-BY-NC-4.0 terms if testing non-commercial preview)."
fi
