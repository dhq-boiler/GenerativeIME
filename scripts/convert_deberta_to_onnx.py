"""Convert ku-nlp/deberta-v2-tiny-japanese (or compatible HF model) to ONNX.

Usage:
    pip install -r scripts/requirements-onnx.txt
    python scripts/convert_deberta_to_onnx.py \
        --model ku-nlp/deberta-v2-tiny-japanese \
        --out third_party/models/deberta-v2-tiny-ja

Output files (in --out):
    model.onnx            ONNX graph (opset >= 14, dynamic batch/seq axes)
    spm.model             SentencePiece model (copied from the HF tokenizer)
    config.json           HF model config
    tokenizer_config.json HF tokenizer config
    special_tokens_map.json
    conversion_meta.json  Metadata written by this script (hash, opset, shapes, latency)

Verification:
    After export, the script runs a dummy forward pass with onnxruntime CPU
    (bs=1, seq_len=16) and prints wall-clock latency, output shape, and file
    size. This is only a smoke test; real latency benchmarking lives in the
    p1-latency-bench task.
"""
from __future__ import annotations

import argparse
import hashlib
import json
import shutil
import sys
import time
from pathlib import Path


def sha256_file(path: Path, chunk_size: int = 1 << 20) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        while True:
            buf = f.read(chunk_size)
            if not buf:
                break
            h.update(buf)
    return h.hexdigest()


def export_with_optimum(model_id: str, out_dir: Path, opset: int) -> Path:
    """Export via optimum's ORTModelForMaskedLM. Preferred path."""
    from optimum.onnxruntime import ORTModelForMaskedLM
    from transformers import AutoTokenizer

    print(f"[export] optimum path: loading {model_id}", flush=True)
    model = ORTModelForMaskedLM.from_pretrained(model_id, export=True)
    tokenizer = AutoTokenizer.from_pretrained(model_id)

    out_dir.mkdir(parents=True, exist_ok=True)
    model.save_pretrained(out_dir)
    tokenizer.save_pretrained(out_dir)

    onnx_path = out_dir / "model.onnx"
    if not onnx_path.exists():
        # optimum sometimes names it differently for encoder-decoder; DeBERTa v2 MLM
        # is a plain encoder so we expect model.onnx. Fail loud if missing.
        candidates = list(out_dir.glob("*.onnx"))
        raise RuntimeError(
            f"expected {onnx_path} after export, got: {candidates}"
        )
    return onnx_path


def export_with_torch(model_id: str, out_dir: Path, opset: int) -> Path:
    """Fallback: torch.onnx.export. Used only when optimum is unavailable."""
    import torch
    from transformers import AutoModelForMaskedLM, AutoTokenizer

    print(f"[export] torch fallback: loading {model_id}", flush=True)
    tokenizer = AutoTokenizer.from_pretrained(model_id)
    model = AutoModelForMaskedLM.from_pretrained(model_id)
    model.eval()

    out_dir.mkdir(parents=True, exist_ok=True)
    tokenizer.save_pretrained(out_dir)
    model.config.save_pretrained(out_dir)

    sample = tokenizer(
        "これは変換テスト用のダミー文です。",
        return_tensors="pt",
        padding="max_length",
        max_length=16,
        truncation=True,
    )
    onnx_path = out_dir / "model.onnx"

    input_names = ["input_ids", "attention_mask"]
    output_names = ["logits"]
    dynamic_axes = {
        "input_ids": {0: "batch", 1: "seq"},
        "attention_mask": {0: "batch", 1: "seq"},
        "logits": {0: "batch", 1: "seq"},
    }

    with torch.no_grad():
        torch.onnx.export(
            model,
            (sample["input_ids"], sample["attention_mask"]),
            onnx_path.as_posix(),
            input_names=input_names,
            output_names=output_names,
            dynamic_axes=dynamic_axes,
            opset_version=opset,
            do_constant_folding=True,
        )
    return onnx_path


def find_spm_model(out_dir: Path) -> Path | None:
    """DeBERTa v2 tokenizers save SentencePiece as 'spm.model' or 'sentencepiece.bpe.model'."""
    for name in ("spm.model", "sentencepiece.bpe.model", "tokenizer.model"):
        p = out_dir / name
        if p.exists():
            return p
    matches = list(out_dir.glob("*.model"))
    return matches[0] if matches else None


def verify_onnx(onnx_path: Path, out_dir: Path) -> dict:
    """Run a dummy forward pass with onnxruntime CPU and return metrics."""
    import numpy as np
    import onnxruntime as ort

    print(f"[verify] loading {onnx_path.name} in onnxruntime CPU", flush=True)
    sess = ort.InferenceSession(
        onnx_path.as_posix(),
        providers=["CPUExecutionProvider"],
    )
    input_meta = {inp.name: inp for inp in sess.get_inputs()}
    output_meta = [out.name for out in sess.get_outputs()]

    seq_len = 16
    batch = 1
    dummy_ids = np.ones((batch, seq_len), dtype=np.int64)
    dummy_mask = np.ones((batch, seq_len), dtype=np.int64)
    feeds: dict = {}
    if "input_ids" in input_meta:
        feeds["input_ids"] = dummy_ids
    if "attention_mask" in input_meta:
        feeds["attention_mask"] = dummy_mask
    if "token_type_ids" in input_meta:
        feeds["token_type_ids"] = np.zeros((batch, seq_len), dtype=np.int64)

    for _ in range(3):
        sess.run(output_meta, feeds)

    t0 = time.perf_counter()
    for _ in range(10):
        outs = sess.run(output_meta, feeds)
    elapsed_ms = (time.perf_counter() - t0) * 1000 / 10

    return {
        "provider": "CPUExecutionProvider",
        "input_names": list(input_meta.keys()),
        "output_names": output_meta,
        "smoke_shape": [batch, seq_len],
        "smoke_output_shape": [list(o.shape) for o in outs],
        "smoke_avg_latency_ms": round(elapsed_ms, 3),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--model", default="ku-nlp/deberta-v2-tiny-japanese")
    parser.add_argument("--out", default="third_party/models/deberta-v2-tiny-ja")
    parser.add_argument("--opset", type=int, default=14)
    parser.add_argument(
        "--no-optimum",
        action="store_true",
        help="Force torch.onnx.export path even if optimum is installed",
    )
    args = parser.parse_args()

    out_dir = Path(args.out).resolve()
    print(f"[main] target model = {args.model}")
    print(f"[main] output dir   = {out_dir}")
    print(f"[main] opset        = {args.opset}")

    used = "optimum"
    if args.no_optimum:
        onnx_path = export_with_torch(args.model, out_dir, args.opset)
        used = "torch"
    else:
        try:
            onnx_path = export_with_optimum(args.model, out_dir, args.opset)
        except ImportError:
            print("[main] optimum not installed, falling back to torch.onnx.export")
            onnx_path = export_with_torch(args.model, out_dir, args.opset)
            used = "torch"

    spm_path = find_spm_model(out_dir)
    if spm_path is None:
        print("[warn] no SentencePiece model file found in output dir!")
        print("       DeBERTa v2 requires spm; C++ inference will not work without it.")
    elif spm_path.name != "spm.model":
        # Normalize the name so C++ code can hard-code 'spm.model'.
        canonical = out_dir / "spm.model"
        if not canonical.exists():
            shutil.copyfile(spm_path, canonical)
            print(f"[main] copied {spm_path.name} -> spm.model")
        spm_path = canonical

    metrics = verify_onnx(onnx_path, out_dir)

    onnx_size_bytes = onnx_path.stat().st_size
    meta = {
        "source_model_id": args.model,
        "exporter": used,
        "opset": args.opset,
        "onnx_file": onnx_path.name,
        "onnx_size_bytes": onnx_size_bytes,
        "onnx_size_mib": round(onnx_size_bytes / (1 << 20), 2),
        "onnx_sha256": sha256_file(onnx_path),
        "spm_file": spm_path.name if spm_path else None,
        "spm_sha256": sha256_file(spm_path) if spm_path else None,
        "verification": metrics,
    }
    (out_dir / "conversion_meta.json").write_text(
        json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8"
    )
    print("[main] === conversion metadata ===")
    print(json.dumps(meta, indent=2, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
