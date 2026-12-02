"""Check quantized continuation scores, candidate padding and warm CPU latency."""
import json
import sys
import time
from pathlib import Path

root = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(root / "tests/committed-context-python"))
import numpy as np
import onnxruntime as ort
import sentencepiece as spm


def main():
    directory = root / "third_party/models/continuation-ja"
    tokenizer = spm.SentencePieceProcessor(model_file=str(directory / "spm.model"))
    options = ort.SessionOptions()
    options.intra_op_num_threads = 1
    start = time.perf_counter()
    session = ort.InferenceSession(str(directory / "model.onnx"), sess_options=options,
                                   providers=["CPUExecutionProvider"])
    print("load_ms", round((time.perf_counter() - start) * 1000, 2), flush=True)
    cases = json.loads((root / "tests/committed-context-evaluation.json").read_text(encoding="utf-8"))
    report = []
    for case in cases:
        words = [s["candidate"] for s in case["modes"]["segments"]["scores"]]
        rows = [[2] + tokenizer.encode(case["prev"] + word) for word in words]
        width = max(map(len, rows))
        ids = np.zeros((len(rows), width), dtype=np.int64)
        attention = np.zeros_like(ids)
        for i, row in enumerate(rows):
            ids[i, :len(row)] = row
            attention[i, :len(row)] = 1
        start = time.perf_counter()
        scores = session.run(["scores"], {"input_ids": ids, "attention_mask": attention})[0].tolist()
        best = max(range(len(scores)), key=lambda i: scores[i])
        chosen = best if case["prev"] and scores[best] - scores[0] >= 1.0 else 0
        result = {"id": case["id"], "expected": case["expected"], "candidates": words, "scores": scores,
                  "winner": words[best], "selected": words[chosen],
                  "elapsed_ms": (time.perf_counter() - start) * 1000}
        report.append(result)
        print(result["id"], result["expected"], result["winner"], result["selected"],
              round(result["elapsed_ms"], 2), flush=True)
    (root / "tests/committed-context-onnx.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
