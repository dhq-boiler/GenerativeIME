"""PLL (pseudo-log-likelihood) scoring reference implementation for DeBERTa v2 MLM.

This is the Python reference for what the C++ DebertaRanker will compute.
Two scoring functions are provided:

  1. score_pll(prev, cand, next):
       Classic Salazar-style PLL. For each token in the candidate span, mask it
       and take log P(true_token | context). Sum over the span. Requires
       len(cand_tokens) forward passes per candidate — accurate but slow.

  2. score_single_pass(prev, cand, next):
       One forward pass, no masking. Extract logits at each candidate position
       and take log P(true_token). Not real PLL — the model sees the true
       token as input — but works surprisingly well as a re-rank score and is
       len(cand_tokens)-times faster. Candidate for the production C++ path.

Usage:
    python scripts/pll_score_deberta.py \
        --model-dir third_party/models/deberta-v2-tiny-ja \
        --cases scripts/pll_eval_cases.jsonl

Cases file format (JSON Lines):
    {"reading": "だい", "prev": "第二次世界", "next": "戦は...", "candidates": ["大","第","代"], "expected": "大"}

Report:
    Per case: candidate log-probs under both scorers, ranked order, whether
    expected is at rank 1.
    Overall: top1 accuracy for each scorer.
"""
from __future__ import annotations

import argparse
import json
import math
import sys
import time
from pathlib import Path


def load_session_and_tokenizer(model_dir: Path):
    import numpy as np
    import onnxruntime as ort
    from transformers import AutoTokenizer

    onnx_path = model_dir / "model.onnx"
    if not onnx_path.exists():
        raise FileNotFoundError(f"model.onnx not found in {model_dir}")

    sess = ort.InferenceSession(
        onnx_path.as_posix(),
        providers=["CPUExecutionProvider"],
    )
    tokenizer = AutoTokenizer.from_pretrained(model_dir.as_posix())
    return sess, tokenizer, np


def _feeds(np, tokenizer, input_ids, attention_mask, needed_inputs):
    feeds = {
        "input_ids": np.asarray(input_ids, dtype=np.int64).reshape(1, -1),
        "attention_mask": np.asarray(attention_mask, dtype=np.int64).reshape(1, -1),
    }
    if "token_type_ids" in needed_inputs:
        feeds["token_type_ids"] = np.zeros_like(feeds["input_ids"])
    return feeds


def _build_full_sequence(tokenizer, prev: str, cand: str, next_: str):
    """Return (input_ids, cand_start, cand_end) where cand tokens occupy [start, end)."""
    prev_ids = tokenizer.encode(prev, add_special_tokens=False) if prev else []
    cand_ids = tokenizer.encode(cand, add_special_tokens=False)
    next_ids = tokenizer.encode(next_, add_special_tokens=False) if next_ else []
    cls_id = tokenizer.cls_token_id
    sep_id = tokenizer.sep_token_id
    seq = [cls_id] + prev_ids + cand_ids + next_ids + [sep_id]
    cand_start = 1 + len(prev_ids)
    cand_end = cand_start + len(cand_ids)
    return seq, cand_start, cand_end, cand_ids


def score_pll(sess, tokenizer, np, prev: str, cand: str, next_: str) -> tuple[float, int]:
    """Classic masked PLL. Returns (log_prob_sum, num_forward_passes)."""
    seq, cand_start, cand_end, cand_ids = _build_full_sequence(tokenizer, prev, cand, next_)
    attn = [1] * len(seq)
    mask_id = tokenizer.mask_token_id
    needed_inputs = {i.name for i in sess.get_inputs()}
    total_logp = 0.0
    passes = 0

    for pos_offset, true_id in enumerate(cand_ids):
        pos = cand_start + pos_offset
        masked = list(seq)
        masked[pos] = mask_id
        feeds = _feeds(np, tokenizer, masked, attn, needed_inputs)
        logits = sess.run(["logits"], feeds)[0][0, pos]
        max_logit = float(logits.max())
        exp = np.exp(logits - max_logit)
        logZ = max_logit + math.log(float(exp.sum()))
        total_logp += float(logits[true_id]) - logZ
        passes += 1
    return total_logp, passes


def score_single_pass(sess, tokenizer, np, prev: str, cand: str, next_: str) -> tuple[float, int]:
    """Single-pass approximation. No masking. Returns (log_prob_sum, num_forward_passes)."""
    seq, cand_start, cand_end, cand_ids = _build_full_sequence(tokenizer, prev, cand, next_)
    attn = [1] * len(seq)
    needed_inputs = {i.name for i in sess.get_inputs()}
    feeds = _feeds(np, tokenizer, seq, attn, needed_inputs)
    logits = sess.run(["logits"], feeds)[0][0]  # (seq, vocab)

    total_logp = 0.0
    for pos_offset, true_id in enumerate(cand_ids):
        pos = cand_start + pos_offset
        pos_logits = logits[pos]
        max_logit = float(pos_logits.max())
        exp = np.exp(pos_logits - max_logit)
        logZ = max_logit + math.log(float(exp.sum()))
        total_logp += float(pos_logits[true_id]) - logZ
    return total_logp, 1


def evaluate_case(sess, tokenizer, np, case: dict) -> dict:
    prev = case.get("prev", "")
    next_ = case.get("next", "")
    candidates = case["candidates"]
    expected = case["expected"]

    pll_scores = []
    sp_scores = []
    t_pll_ms = 0.0
    t_sp_ms = 0.0
    pll_passes_total = 0

    for cand in candidates:
        t0 = time.perf_counter()
        pll, passes = score_pll(sess, tokenizer, np, prev, cand, next_)
        t_pll_ms += (time.perf_counter() - t0) * 1000
        pll_passes_total += passes
        pll_scores.append(pll)

        t0 = time.perf_counter()
        sp, _ = score_single_pass(sess, tokenizer, np, prev, cand, next_)
        t_sp_ms += (time.perf_counter() - t0) * 1000
        sp_scores.append(sp)

    pll_rank = sorted(range(len(candidates)), key=lambda i: -pll_scores[i])
    sp_rank = sorted(range(len(candidates)), key=lambda i: -sp_scores[i])
    expected_idx = candidates.index(expected)
    return {
        "reading": case.get("reading", ""),
        "expected": expected,
        "candidates": candidates,
        "pll_scores": [round(s, 3) for s in pll_scores],
        "sp_scores": [round(s, 3) for s in sp_scores],
        "pll_top1": candidates[pll_rank[0]],
        "sp_top1": candidates[sp_rank[0]],
        "pll_expected_rank": pll_rank.index(expected_idx) + 1,
        "sp_expected_rank": sp_rank.index(expected_idx) + 1,
        "pll_hit_top1": pll_rank[0] == expected_idx,
        "sp_hit_top1": sp_rank[0] == expected_idx,
        "pll_time_ms": round(t_pll_ms, 2),
        "sp_time_ms": round(t_sp_ms, 2),
        "pll_forward_passes": pll_passes_total,
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--model-dir", default="third_party/models/deberta-v2-tiny-ja")
    parser.add_argument("--cases", default="scripts/pll_eval_cases.jsonl")
    parser.add_argument("--report", default="")
    args = parser.parse_args()

    model_dir = Path(args.model_dir).resolve()
    cases_path = Path(args.cases).resolve()
    if not cases_path.exists():
        print(f"cases file not found: {cases_path}", file=sys.stderr)
        return 1

    sess, tokenizer, np = load_session_and_tokenizer(model_dir)
    print(f"[main] loaded {model_dir}")
    print(f"[main] vocab size = {tokenizer.vocab_size}, mask_id = {tokenizer.mask_token_id}")

    with cases_path.open(encoding="utf-8") as f:
        cases = [json.loads(line) for line in f if line.strip()]

    results = []
    pll_correct = 0
    sp_correct = 0
    for case in cases:
        r = evaluate_case(sess, tokenizer, np, case)
        results.append(r)
        pll_correct += int(r["pll_hit_top1"])
        sp_correct += int(r["sp_hit_top1"])
        print(
            f"\n--- reading={r['reading']!s:>6} expected={r['expected']} "
            f"(cands={r['candidates']}) ---"
        )
        for i, cand in enumerate(r["candidates"]):
            mark_pll = "◎" if cand == r["pll_top1"] else " "
            mark_sp = "◎" if cand == r["sp_top1"] else " "
            print(
                f"  {cand}: pll={r['pll_scores'][i]:8.3f} {mark_pll}   "
                f"sp={r['sp_scores'][i]:8.3f} {mark_sp}"
            )
        print(
            f"  → PLL top1={r['pll_top1']} rank(expected)={r['pll_expected_rank']} "
            f"[{r['pll_time_ms']}ms, {r['pll_forward_passes']} passes]"
        )
        print(
            f"  → SP  top1={r['sp_top1']} rank(expected)={r['sp_expected_rank']} "
            f"[{r['sp_time_ms']}ms, 1 pass]"
        )

    n = len(cases)
    print("\n=== summary ===")
    print(f"  PLL top1 accuracy = {pll_correct}/{n} = {pll_correct / n:.1%}")
    print(f"  SP  top1 accuracy = {sp_correct}/{n} = {sp_correct / n:.1%}")

    if args.report:
        Path(args.report).write_text(
            json.dumps(
                {
                    "cases": results,
                    "pll_top1_accuracy": pll_correct / n,
                    "sp_top1_accuracy": sp_correct / n,
                },
                indent=2,
                ensure_ascii=False,
            ),
            encoding="utf-8",
        )
        print(f"  report written to {args.report}")

    return 0


if __name__ == "__main__":
    sys.exit(main())
