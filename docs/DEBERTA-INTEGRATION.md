# DeBERTa v2 tiny Japanese Integration

Design and operations notes for the DeBERTa-based candidate reranker that replaced the Ollama generative fallback in Phase 4 (2026-09).

## Learning policy (2026-10-01)

All learning records are shared across applications and processes for the same Windows user. The latest persisted pick for a reading wins; process, window class, and title columns are provenance only. Existing two-column and five-column files remain readable without rewriting user history. Candidate and boundary exclusions, and forgetting a reading, propagate through the same shared store.

Learning queries check file identity, last-write time, and size. Changed files are reloaded under a path-derived named mutex; unchanged files keep their parsed cache. Append and compact/replace use that same mutex to prevent competing new-version writers from losing rows. Queries do not wait for a busy writer: they keep the last good cache and check again on the next query. Updates affect subsequent lookups; an active composition is not replaced remotely.

Sharing a preference does not force that candidate to win every sentence: the existing bounded learning bonus and contextual reranker remain active. Old already-loaded DLLs cannot adopt this protocol; each host must load the new version once. No forced unload is performed. See `e2e/shared-learning-2026-10-01.md` for process-level verification.

## What it is

- Model: [`ku-nlp/deberta-v2-tiny-japanese`](https://huggingface.co/ku-nlp/deberta-v2-tiny-japanese)
- Runtime: ONNX Runtime 1.29.0 (CPU, single intra-op thread)
- Tokenizer: SentencePiece (`spm.model`, HF-style `▁` prefix on the prev segment only)
- Role: **reranker only**. Given a candidate list produced by SKK / MeCab / learning, compute a per-candidate PLL (pseudo-log-likelihood) score under `prev`/`next` context and stable-sort by score descending.
- File layout on disk: next to the TSF DLL — `<dll_dir>\models\deberta-v2-tiny-ja\{model.onnx, spm.model}` (plus HF metadata files that the C++ layer doesn't read).

## Why DeBERTa v2 tiny

Selected against Ollama (gemma4:12b) on three axes:

1. **Latency.** fp32 batch5 ≈ 6.8 ms on CPU (measured, `scripts/bench_deberta_report.json`) vs Ollama gemma4:12b's ~1 second+ warmup-hidden latency per prompt.
2. **Footprint.** 55.8 MB model.onnx (+ 15 MB int8 variant available but not adopted) vs multi-GB gemma weights.
3. **Runtime independence.** No external server / no HTTP / no keep-alive management. The model loads inside the TSF DLL process.

Trade-off: DeBERTa is encoder-only (MLM). It **cannot generate new candidates**, only rerank the ones SKK / MeCab produce. Loanword recovery that Ollama's generative fallback previously provided is now handled via dictionary boosting (see Phase 5 `p5-dict-boost` in `docs/tasks.wbs.yaml`).

## Architecture

### `DebertaRanker` (`src/GenerativeIME.Tsf/debertaranker.{h,cpp}`)

- **PIMPL singleton.** `DebertaRanker::GetGlobal()` returns the process-wide instance. First call lazily loads `model.onnx` + `spm.model` on the calling thread (~50-100 ms cold path).
- **Graceful degrade.** Missing / broken files → `IsReady()` returns `false`, `ScoreCandidates()` returns an empty vector, callers keep the original SKK / MeCab order.
- **`ScoreCandidates(prev, cands, next)`.** One ONNX forward per candidate, PLL sum over the candidate token positions. Single-pass approximation (no per-position masking) — matches the Python reference in `scripts/pll_score_deberta.py`.
- **Thread-safe.** `ScoreCandidates` is `const` in behavior; the shared `sp` and `session` members are used read-only after construction.

### `CTextService::DebertaReorder` (`src/GenerativeIME.Tsf/textservice.cpp`)

Synchronous rerank helper. Takes a `cands` vector by reference, gets scores from the ranker, stable-sorts by `-score`, short-circuits on identity permutations. Kept as an internal helper for tests / future sync callers; the two live call sites use the async wrapper below.

### `CTextService::StartDebertaReorderAsync` + `HandleDebertaReorderDone`

Async version fired from two sites:

1. **Whole-reading SKK direct hit** (`textservice.cpp:~1445` area). The `reorderableCount` prefix excludes mask / spelled-letter tails so they stay at the bottom of the candidate list.
2. **Single-morpheme MeCab** (`textservice.cpp:~1555` area). The full candidate list is reorderable (no mask/acronym tail in this branch).

Staleness protocol (`HandleDebertaReorderDone`):

- `permutedPrefix` empty → no-op (identity perm or ranker unready).
- `pending->seq != m_debertaSeq` → superseded by a later fire; drop.
- Candidate window hidden / prediction active / `m_lastReading != pending->reading` → stale; drop.
- User already moved the selection off index 0 → don't yank; drop.
- Otherwise splice `permutedPrefix + displayed[reorderableCount..]` and push via `SetCandidates`.

### `CTextService::StartDebertaWarmupAsync`

Fire-and-forget touch of `DebertaRanker::GetGlobal()` from a background thread, kicked from `Activate()`. Hides the ~50-100 ms model load latency behind the IME's normal startup so the first real conversion doesn't eat it on the message-pump thread.

### Message pump slot

`WM_DEBERTA_REORDER_DONE = WM_USER + 7`. Previous slots `WM_USER + 1, +4, +5, +6` were the Ollama request-done family; **not renumbered** so a stale in-flight message from an old DLL that reaches a new-DLL WndProc after a live-update never gets mis-dispatched.

## Deployment

The installer (`installer/build_installer.ps1`) ships:

- `onnxruntime.dll` (16 MB, from `third_party/onnxruntime/onnxruntime-win-x64-1.29.0/lib/`)
- `abseil_dll.dll` + `libprotobuf.dll` (SentencePiece's vcpkg deps, release variants)
- `models/deberta-v2-tiny-ja/` (56 MB — model.onnx + spm.model + HF metadata JSONs)

Payload total ≈ 347 MB, single-file installer EXE ≈ 176 MB (was ~130 MB pre-DeBERTa). `%ProgramFiles%\GenerativeIME\` layout matches the payload; `debertaranker.cpp::ResolveModelDir()` resolves `<GetModuleFileNameW(g_hInst)>\..\models\deberta-v2-tiny-ja\`.

## Operations

### Latency budget

- Warm forward pass: ~10 ms per candidate on CPU (fp32).
- 5-candidate batch: ~6.8 ms fp32 / ~5.0 ms int8 (int8 not adopted yet).
- First-request cold path: ~50-100 ms model I/O + ORT session init. Hidden by `StartDebertaWarmupAsync` fired from `Activate()`.
- **No hard timeout in the handler.** Staleness (seq / window / reading / selection) drops results that arrive too late to matter. If p99 balloons under future changes (int8 adoption, longer contexts), add a 50 ms guard.

### Verifying the ranker is loaded

Run any conversion, then in DebugView filter for `[GenerativeIME] DeBERTa`:

- `warmup begin (async)` + `warmup done ready=1` on `Activate` → model + spm loaded, IsReady() true.
- `reorder: begin (async)` on each conversion → async worker fired.
- `reorder: applying` → prefix was permuted and pushed to the candidate window.
- `reorder: user already moved, skipping` etc. → staleness path (expected under fast typing).

If `ready=0`, check the DLL install dir for `models/deberta-v2-tiny-ja/{model.onnx,spm.model}`. The DebertaRanker constructor logs the exact missing file path.

### Failure modes

| Symptom | Cause | Fix |
|---|---|---|
| `warmup done ready=0` | model or spm file missing | Reinstall (installer ships them) or manual copy from `third_party/models/deberta-v2-tiny-ja/` |
| `ORT session load failed` | model.onnx corrupted / partial download | Re-run `scripts/install_deberta_model.ps1` (deletes and reconverts) |
| Candidate list never reorders visibly | Every fire is stale (fast typist) or identity perm (SKK order already agrees) | Expected — no fix needed |
| First conversion of the session is stale | Warmup didn't finish before Space | Warmup is fire-and-forget; on ~2s+ old CPUs the first result can be dropped by the seq check. Acceptable. |

## Not covered by this integration

- **Loanword generation** (ウィンドウ from うぃんどう when no dict entry exists). DeBERTa can't generate; handled via `SKK-JISYO.loanwords.utf8` / `SKK-JISYO.godan.utf8` boosting instead.
- **Per-bunsetsu context wiring** (feeding neighbor bunsetsu content as `prev` / `next`). The sync helper accepts `prev`/`next` and the async wrapper forwards them, but the two call sites currently pass empty. Scheduled for a follow-up.
- **int8 quantization.** File-size 4x / latency 20-30% wins measured but accuracy re-verification deferred. Adopt if installer size becomes an issue.

## Related

- `scripts/convert_deberta_to_onnx.py` — HF → ONNX conversion (uses optimum, opset 14)
- `scripts/pll_score_deberta.py` — Python reference implementation (used for PoC accuracy checks, PLL/single-pass agreement 5/5 on skk-misses cases)
- `scripts/bench_deberta_latency.py` — latency benchmark harness
- `scripts/install_onnxruntime.ps1` — idempotent ONNX Runtime prebuilt install
- `scripts/install_deberta_model.ps1` — idempotent model download + ONNX convert
- `docs/tasks.wbs.yaml` — Kudaki-managed WBS. Phase 4 (Ollama撤去) and Phase 6 (installer/WDAC) tasks live here.
