"""Export the evaluated local continuation scorer; keep all inference local."""
import os
import json
import hashlib
import sys
from pathlib import Path

root = Path(__file__).resolve().parents[1]
os.environ.setdefault("HF_HOME", str(root / "tests/committed-context-models/hf"))
if "--download" in sys.argv:
    os.environ.pop("HF_HUB_OFFLINE", None)
else:
    os.environ.setdefault("HF_HUB_OFFLINE", "1")
sys.path.insert(0, str(root / "tests/committed-context-python"))

import torch
from transformers import AutoModelForCausalLM, AutoTokenizer
from onnxruntime.quantization import QuantType, quantize_dynamic


def main():
    torch.set_num_threads(1)
    source = root / "tests/committed-context-models/rinna-neox-small"
    revision = "84d18c0fa8c9940a61cfc4e25bd9a5686898bac1"
    if "--download" in sys.argv:
        from huggingface_hub import snapshot_download
        snapshot_download("rinna/japanese-gpt-neox-small", revision=revision, local_dir=str(source),
                          allow_patterns=["config.json", "model.safetensors", "special_tokens_map.json",
                                          "spiece.model", "tokenizer_config.json"])
    destination = root / "third_party/models/continuation-ja"
    destination.mkdir(parents=True, exist_ok=True)
    tokenizer = AutoTokenizer.from_pretrained(source, use_fast=False, local_files_only=True)
    model = AutoModelForCausalLM.from_pretrained(source, local_files_only=True, attn_implementation="eager").eval()

    class Scorer(torch.nn.Module):
        def __init__(self):
            super().__init__()
            self.model = model

        def forward(self, input_ids, attention_mask):
            logits = self.model(input_ids=input_ids, attention_mask=attention_mask, use_cache=False).logits
            scores = logits[:, :-1].log_softmax(-1).gather(-1, input_ids[:, 1:, None]).squeeze(-1)
            return (scores * attention_mask[:, 1:]).sum(-1)

    ids = torch.tensor([[tokenizer.bos_token_id] + tokenizer.encode("設計と実装を進めよう", add_special_tokens=False)])
    graph = root / "tests/committed-context-models/continuation-fp32.onnx"
    with torch.inference_mode():
        torch.onnx.export(Scorer(), (ids, torch.ones_like(ids)), str(graph),
                          input_names=["input_ids", "attention_mask"], output_names=["scores"],
                          dynamic_axes={"input_ids": {0: "batch", 1: "sequence"},
                                        "attention_mask": {0: "batch", 1: "sequence"}, "scores": {0: "batch"}},
                          opset_version=17, dynamo=False)
    quantize_dynamic(str(graph), str(destination / "model.onnx"), weight_type=QuantType.QInt8)
    import shutil
    shutil.copyfile(source / "spiece.model", destination / "spm.model")
    metadata = {"source": "https://huggingface.co/rinna/japanese-gpt-neox-small", "revision": revision,
                "license": "MIT", "format": "ONNX dynamic int8", "score": "sum log P(full text)",
                "sha256": hashlib.sha256((destination / "model.onnx").read_bytes()).hexdigest()}
    (destination / "conversion_meta.json").write_text(json.dumps(metadata, indent=2), encoding="utf-8")
    print("bos", tokenizer.bos_token_id, "pad", tokenizer.pad_token_id,
          "model_bytes", (destination / "model.onnx").stat().st_size, flush=True)


if __name__ == "__main__":
    main()
