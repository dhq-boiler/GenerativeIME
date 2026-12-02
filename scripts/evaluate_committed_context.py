"""Evaluate committed-context disambiguation without changing the IME."""
import json
import time
from pathlib import Path

import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer


def main():
    root = Path(__file__).resolve().parents[1]
    model = root / "third_party/models/deberta-v2-tiny-ja"
    tokenizer = Tokenizer.from_file(str(model / "tokenizer.json"))
    options = ort.SessionOptions()
    options.intra_op_num_threads = 1
    session = ort.InferenceSession(str(model / "model.onnx"), sess_options=options,
                                 providers=["CPUExecutionProvider"])
    cases = [
        ("design", "設計と実装を", ["勧めよう", "進めよう", "薦めよう", "すすめよう"], "進めよう"),
        ("book", "友人にこの本を", ["勧めよう", "進めよう", "薦めよう", "すすめよう"], "勧めよう"),
        ("work", "作業を", ["勧めよう", "進めよう", "薦めよう", "すすめよう"], "進めよう"),
        ("recommend", "参加を", ["勧めよう", "進めよう", "薦めよう", "すすめよう"], "勧めよう"),
        ("design_reversed", "設計と実装を", ["進めよう", "勧めよう", "薦めよう", "すすめよう"], "進めよう"),
        ("book_reversed", "友人にこの本を", ["進めよう", "勧めよう", "薦めよう", "すすめよう"], "勧めよう"),
        ("work_reversed", "作業を", ["進めよう", "勧めよう", "薦めよう", "すすめよう"], "進めよう"),
        ("recommend_reversed", "参加を", ["進めよう", "勧めよう", "薦めよう", "すすめよう"], "勧めよう"),
        ("analysis", "静的", ["解析", "懐石", "かいせき"], "解析"),
        ("example", "他にも出題", ["事例", "辞令", "じれい"], "事例"),
        ("method", "設定", ["方法", "這う這う", "ほうほう"], "方法"),
        ("materials", "会議で配る", ["死霊", "資料"], "資料"),
        ("ghost", "墓地に潜む", ["資料", "死霊"], "死霊"),
        ("no_context", "", ["勧めよう", "進めよう", "薦めよう", "すすめよう"], None),
    ]
    report = []
    for name, prev, candidates, expected in cases:
        start = time.perf_counter()
        row = {"id": name, "prev": prev, "expected": expected, "modes": {}}
        for mode in ("segments", "contiguous"):
            scores = []
            for candidate in candidates:
                if mode == "segments":
                    before = tokenizer.encode(prev, add_special_tokens=False).ids if prev else []
                    mid = tokenizer.encode(candidate, add_special_tokens=False).ids
                    ids = [1] + before + mid + [2]
                    positions = list(range(len(before) + 1, len(before) + len(mid) + 1))
                else:
                    encoded = tokenizer.encode(prev + candidate, add_special_tokens=False)
                    ids = [1] + encoded.ids + [2]
                    positions = [i + 1 for i, (_, end) in enumerate(encoded.offsets) if end > len(prev)]
                    mid = [ids[p] for p in positions]
                token_scores = []
                def score(all_masked):
                    total = 0.0
                    for k, position in enumerate(positions):
                        masked = list(ids)
                        for p in positions if all_masked else [position]:
                            masked[p] = 4
                        values = np.asarray([masked], dtype=np.int64)
                        feed = {"input_ids": values, "attention_mask": np.ones_like(values)}
                        if any(i.name == "token_type_ids" for i in session.get_inputs()):
                            feed["token_type_ids"] = np.zeros_like(values)
                        logits = session.run(["logits"], feed)[0][0, position].astype(np.float64)
                        maximum = logits.max()
                        value = float(logits[mid[k]] - maximum - np.log(np.exp(logits - maximum).sum()))
                        if not all_masked:
                            token_scores.append(value)
                        total += value
                    return total
                pll, span = score(False), score(True)
                context_score = 0.0
                for position in range(max(1, positions[0] - 12), positions[0]):
                    masked = list(ids)
                    truth = masked[position]
                    masked[position] = 4
                    values = np.asarray([masked], dtype=np.int64)
                    feed = {"input_ids": values, "attention_mask": np.ones_like(values)}
                    if any(i.name == "token_type_ids" for i in session.get_inputs()):
                        feed["token_type_ids"] = np.zeros_like(values)
                    logits = session.run(["logits"], feed)[0][0, position].astype(np.float64)
                    maximum = logits.max()
                    context_score += float(logits[truth] - maximum - np.log(np.exp(logits - maximum).sum()))
                scores.append({"candidate": candidate, "tokens": mid, "token_scores": token_scores, "pll": pll,
                               "span": span, "context_score": context_score,
                               "per_character": pll / len(candidate)})
            winner = max(range(len(scores)), key=lambda i: scores[i]["pll"] + (0.25 if i == 0 else 0))
            sum_supports = scores[winner]["span"] > scores[0]["span"] + 0.25
            supports = (sum_supports or
                        scores[winner]["span"] / len(scores[winner]["tokens"]) >
                        scores[0]["span"] / len(scores[0]["tokens"]) + 0.25)
            if (all("\u3041" <= c <= "\u309f" for c in candidates[winner]) and
                    any("\u4e00" <= c <= "\u9fff" for c in candidates[0]) and not sum_supports):
                supports = False
            confirmed = candidates[winner if winner == 0 or supports else 0]
            row["modes"][mode] = {"scores": scores, "confirmed": confirmed,
                                   "pll": max(scores, key=lambda s: s["pll"])["candidate"],
                                   "context_score": max(scores, key=lambda s: s["context_score"])["candidate"],
                                   "per_character": max(scores, key=lambda s: s["per_character"])["candidate"]}
        row["elapsed_ms"] = (time.perf_counter() - start) * 1000
        report.append(row)
        print(name, expected, {mode: {k: v for k, v in result.items() if k != "scores"}
                              for mode, result in row["modes"].items()}, flush=True)
    path = root / "tests/committed-context-evaluation.json"
    path.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")


if __name__ == "__main__":
    main()
