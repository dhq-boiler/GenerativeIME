"""Latency benchmark for DeBERTa v2 tiny (ONNX Runtime CPU).

Measures three shapes:

  1. Single: bs=1, seq=16          — cold-path per-candidate scoring
  2. Sequential 5: 5 × (bs=1, seq=16) — 5 candidates scored one after the other
  3. Batch 5:  bs=5, seq=16        — 5 candidates scored in one Run()

Reports mean / p50 / p95 / min / max across N iterations after M warm-up runs.

Also optionally runs the same set on an int8 dynamically-quantized copy of the
model, so we can decide whether quantization is worth the risk on the C++ side.

Usage:
    python scripts/bench_deberta_latency.py \
        --model-dir third_party/models/deberta-v2-tiny-ja \
        --iters 100 --warmup 10 \
        [--quantize]
"""
from __future__ import annotations

import argparse
import json
import statistics
import time
from pathlib import Path


def bench_one(sess, feeds_builder, iters: int, warmup: int) -> dict:
    for _ in range(warmup):
        sess.run(None, feeds_builder())

    samples = []
    for _ in range(iters):
        feeds = feeds_builder()
        t0 = time.perf_counter()
        sess.run(None, feeds)
        samples.append((time.perf_counter() - t0) * 1000)

    samples.sort()
    return {
        "iters": iters,
        "mean_ms": round(statistics.mean(samples), 3),
        "p50_ms": round(samples[len(samples) // 2], 3),
        "p95_ms": round(samples[int(len(samples) * 0.95)], 3),
        "min_ms": round(samples[0], 3),
        "max_ms": round(samples[-1], 3),
    }


def build_feeds_factory(sess, np, batch: int, seq_len: int):
    needed = {i.name for i in sess.get_inputs()}
    def factory():
        f = {
            "input_ids": np.ones((batch, seq_len), dtype=np.int64),
            "attention_mask": np.ones((batch, seq_len), dtype=np.int64),
        }
        if "token_type_ids" in needed:
            f["token_type_ids"] = np.zeros((batch, seq_len), dtype=np.int64)
        return f
    return factory


def bench_session(sess, np, iters: int, warmup: int, label: str) -> dict:
    print(f"\n[bench] === {label} ===")
    single = bench_one(sess, build_feeds_factory(sess, np, 1, 16), iters, warmup)
    print(f"  single (bs=1, seq=16)  mean={single['mean_ms']}ms p95={single['p95_ms']}ms")

    seq5 = {"iters": iters, "wall_samples_ms": []}
    factory = build_feeds_factory(sess, np, 1, 16)
    for _ in range(warmup):
        for _ in range(5):
            sess.run(None, factory())
    for _ in range(iters):
        t0 = time.perf_counter()
        for _ in range(5):
            sess.run(None, factory())
        seq5["wall_samples_ms"].append((time.perf_counter() - t0) * 1000)
    seq5["wall_samples_ms"].sort()
    seq5_stats = {
        "mean_ms": round(statistics.mean(seq5["wall_samples_ms"]), 3),
        "p50_ms": round(seq5["wall_samples_ms"][len(seq5["wall_samples_ms"]) // 2], 3),
        "p95_ms": round(seq5["wall_samples_ms"][int(len(seq5["wall_samples_ms"]) * 0.95)], 3),
        "min_ms": round(seq5["wall_samples_ms"][0], 3),
        "max_ms": round(seq5["wall_samples_ms"][-1], 3),
    }
    print(f"  sequential x5          mean={seq5_stats['mean_ms']}ms p95={seq5_stats['p95_ms']}ms")

    batch5 = bench_one(sess, build_feeds_factory(sess, np, 5, 16), iters, warmup)
    print(f"  batch (bs=5, seq=16)   mean={batch5['mean_ms']}ms p95={batch5['p95_ms']}ms")

    return {
        "label": label,
        "single_bs1_seq16": single,
        "sequential_x5": seq5_stats,
        "batch_bs5_seq16": batch5,
    }


def maybe_quantize(model_dir: Path, quantize: bool) -> Path | None:
    if not quantize:
        return None
    from onnxruntime.quantization import QuantType, quantize_dynamic

    src = model_dir / "model.onnx"
    dst = model_dir / "model.int8.onnx"
    if not dst.exists():
        print(f"[quant] dynamic quantizing {src.name} -> {dst.name}")
        quantize_dynamic(
            model_input=src.as_posix(),
            model_output=dst.as_posix(),
            weight_type=QuantType.QInt8,
        )
    else:
        print(f"[quant] reusing existing {dst.name}")
    return dst


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--model-dir", default="third_party/models/deberta-v2-tiny-ja")
    parser.add_argument("--iters", type=int, default=100)
    parser.add_argument("--warmup", type=int, default=10)
    parser.add_argument("--quantize", action="store_true")
    parser.add_argument("--report", default="scripts/bench_deberta_report.json")
    args = parser.parse_args()

    import numpy as np
    import onnxruntime as ort

    model_dir = Path(args.model_dir).resolve()
    fp32_path = model_dir / "model.onnx"
    if not fp32_path.exists():
        raise FileNotFoundError(fp32_path)

    print(f"[main] model dir = {model_dir}")
    print(f"[main] iters = {args.iters}, warmup = {args.warmup}")
    print(f"[main] onnxruntime = {ort.__version__}")
    print(f"[main] providers  = {ort.get_available_providers()}")

    results = {}
    fp32_sess = ort.InferenceSession(fp32_path.as_posix(), providers=["CPUExecutionProvider"])
    results["fp32"] = bench_session(fp32_sess, np, args.iters, args.warmup, "fp32")
    results["fp32"]["file_size_mib"] = round(fp32_path.stat().st_size / (1 << 20), 2)

    int8_path = maybe_quantize(model_dir, args.quantize)
    if int8_path is not None:
        int8_sess = ort.InferenceSession(int8_path.as_posix(), providers=["CPUExecutionProvider"])
        results["int8"] = bench_session(int8_sess, np, args.iters, args.warmup, "int8 (dyn)")
        results["int8"]["file_size_mib"] = round(int8_path.stat().st_size / (1 << 20), 2)

    print("\n=== summary (mean ms) ===")
    for k, v in results.items():
        print(
            f"  {k:5s}  single={v['single_bs1_seq16']['mean_ms']}  "
            f"seq5={v['sequential_x5']['mean_ms']}  "
            f"batch5={v['batch_bs5_seq16']['mean_ms']}  "
            f"({v['file_size_mib']} MiB)"
        )

    Path(args.report).write_text(
        json.dumps(results, indent=2, ensure_ascii=False), encoding="utf-8"
    )
    print(f"\n[main] report written to {args.report}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
