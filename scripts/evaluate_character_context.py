"""Evaluate the local Japanese character MLM on the same fixed context cases."""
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
from transformers import AutoModelForMaskedLM, AutoTokenizer


def main():
    torch.set_num_threads(1)
    path = root / "tests/committed-context-models/deberta-base-char"
    tokenizer = AutoTokenizer.from_pretrained(path, local_files_only=True)
    model = AutoModelForMaskedLM.from_pretrained(path, local_files_only=True).eval()
    cases = json.loads((root / "tests/committed-context-evaluation.json").read_text(encoding="utf-8"))
    report = []
    with torch.inference_mode():
        for case in cases:
            start = time.perf_counter()
            before = tokenizer.encode(case["prev"], add_special_tokens=False)
            scores = []
            for candidate in case["modes"]["segments"]["scores"]:
                word = candidate["candidate"]
                mid = tokenizer.encode(word, add_special_tokens=False)
                ids = [tokenizer.cls_token_id] + before + mid + [tokenizer.sep_token_id]
                positions = list(range(len(before) + 1, len(before) + len(mid) + 1))
                rows = []
                for p in positions:
                    row = list(ids)
                    row[p] = tokenizer.mask_token_id
                    rows.append(row)
                masked = list(ids)
                for p in positions:
                    masked[p] = tokenizer.mask_token_id
                rows.append(masked)
                logits = model(torch.tensor(rows), attention_mask=torch.ones((len(rows), len(ids)), dtype=torch.long)).logits.log_softmax(-1)
                pll = sum(float(logits[i, p, mid[i]]) for i, p in enumerate(positions))
                span = sum(float(logits[-1, p, mid[i]]) for i, p in enumerate(positions))
                scores.append({"candidate": word, "pll": pll, "span": span, "tokens": mid})
            row = {"id": case["id"], "expected": case["expected"], "scores": scores,
                   "winner": max(scores, key=lambda x: x["pll"])["candidate"],
                   "span_winner": max(scores, key=lambda x: x["span"])["candidate"],
                   "elapsed_ms": (time.perf_counter() - start) * 1000}
            report.append(row)
            print(row["id"], row["expected"], row["winner"], row["span_winner"], round(row["elapsed_ms"], 2), flush=True)
    (root / "tests/committed-context-character.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
