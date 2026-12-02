"""Compare local causal-LM candidate likelihood on the committed-context cases."""
import json
import os
import sys
import time
from pathlib import Path

root = Path(__file__).resolve().parents[1]
os.environ.setdefault("HF_HOME", str(root / "tests/committed-context-models/hf"))
os.environ.setdefault("HF_HUB_OFFLINE", "1")
sys.path.insert(0, str(root / "tests/committed-context-python"))

import torch
from transformers import AutoModelForCausalLM, AutoTokenizer


def main():
    torch.set_num_threads(1)
    path = root / "tests/committed-context-models/rinna-neox-small"
    tokenizer = AutoTokenizer.from_pretrained(path, use_fast=False, local_files_only=True)
    model = AutoModelForCausalLM.from_pretrained(path, local_files_only=True).eval()
    cases = json.loads((root / "tests/committed-context-evaluation.json").read_text(encoding="utf-8"))
    report = []
    with torch.inference_mode():
        def log_probability(tokens):
            inputs = torch.tensor([[tokenizer.bos_token_id] + tokens], dtype=torch.long)
            logits = model(inputs, use_cache=False).logits[0]
            values = logits[:-1].log_softmax(-1).gather(1, inputs[0, 1:, None])[:, 0]
            return float(values.sum())

        for case in cases:
            start = time.perf_counter()
            prev = case["prev"]
            before = tokenizer.encode(prev, add_special_tokens=False) if prev else []
            prefix_score = log_probability(before) if before else 0.0
            scores = []
            for candidate in case["modes"]["segments"]["scores"]:
                word = candidate["candidate"]
                full = tokenizer.encode(prev + word, add_special_tokens=False)
                common = 0
                while common < min(len(before), len(full)) and before[common] == full[common]:
                    common += 1
                # A boundary merge can change prefix tokens; subtract the same
                # prefix likelihood instead of dropping a candidate-specific span.
                score = log_probability(full) - prefix_score
                scores.append({"candidate": word, "score": score, "tokens": full[common:],
                               "per_character": score / len(word), "common_prefix_tokens": common})
            row = {"id": case["id"], "prev": prev, "expected": case["expected"], "scores": scores,
                   "winner": max(scores, key=lambda x: x["score"])["candidate"],
                   "per_character": max(scores, key=lambda x: x["per_character"])["candidate"],
                   "elapsed_ms": (time.perf_counter() - start) * 1000}
            report.append(row)
            print(row["id"], row["expected"], row["winner"], row["per_character"],
                  round(row["elapsed_ms"], 2), flush=True)
    (root / "tests/committed-context-causal.json").write_text(
        json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
