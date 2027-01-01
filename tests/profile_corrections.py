"""Repeat the fixed conversion and Windows TSF correction checks with local Markdown."""
import argparse
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

from profile_learning import load_cases
from sample_markdown import RUNNER
from summarize_conversion_events import read_logs, summarize

REGRESSION_CASES = {"要求識別子": "yowukixyuwushikibetsushi", "の人手比較は": "nohitodehikakuha",
                    "で前と同じ": "demaetoonaji", "ひな形を追加": "hinagatawotsuika"}


def cold(rows):
    batch = "".join(f"{keys}\t{text}\n" for text, _, keys in rows)
    with tempfile.TemporaryDirectory() as directory:
        result = subprocess.run([RUNNER, "--sample-profile"], input=batch, capture_output=True,
                                encoding="utf8", check=True,
                                env=dict(os.environ, TEMP=directory, TMP=directory))
    counts = Counter()
    for (text, kana, keys), line in zip(rows, result.stdout.splitlines(), strict=True):
        actual, shown, reachable, _, _ = line.split("\t")
        if actual != kana or reachable not in ("0", "1"):
            raise ValueError("Invalid sample profile")
        if text in REGRESSION_CASES and (REGRESSION_CASES[text] != keys or text != shown):
            raise ValueError("Technical input regression")
        counts["initial" if text == shown else "alternate" if reachable == "1" else "unreachable"] += 1
    return counts


def live(rows, version):
    with tempfile.TemporaryDirectory() as directory:
        cases = Path(directory) / "inputs.tsv"
        log = Path(directory) / "events.jsonl"
        cases.write_text("".join(f"{keys}\t{text}\n" for text, _, keys in rows), encoding="utf8")
        script = Path(__file__).with_name("live_input.ps1")
        result = subprocess.run(["pwsh", "-NoProfile", "-STA", "-File", script, "-Version", version,
                                 "-Cases", cases, "-Log", log], capture_output=True, encoding="utf8", errors="replace",
                                timeout=300, check=False, creationflags=subprocess.CREATE_NO_WINDOW,
                                env=dict(os.environ, TEMP=directory, TMP=directory))
        if result.returncode:
            raise RuntimeError(f"Live input failed ({version}): {result.stderr[:500]}")
        return verify_live(rows, result.stdout.splitlines(), log)


def verify_live(rows, lines, log):
    observations = [json.loads(line) for line in lines]
    events = [json.loads(line) for line in read_logs([log])]
    counts = summarize(read_logs([log]))
    starts = {}
    cycles = Counter()
    ends = []
    for event in events:
        key = event["conversion_id"]
        kind = event["event"]
        if kind == "begin":
            if key in starts:
                raise ValueError("Duplicate conversion")
            starts[key] = event
        if kind == "action" and event.get("action") == "candidate_select":
            cycles[key] += 1
        if kind in ("commit", "cancel"):
            ends.append(event)

    def digest(text):
        return hashlib.sha256(text.encode("utf8")).hexdigest().upper()

    def check(event, condition, case):
        if not condition:
            raise ValueError(f"Case {case}: editor and TSF differ at {event}")

    terminals = iter(ends)
    for case, ((expected, reading, _), obs) in enumerate(zip(rows, observations, strict=True), 1):
        previous = ""
        for attempt in range(1 + int(obs["Retry"])):
            end = next(terminals, None)
            check("completion", end and end["edit_session_succeeded"] is True, case)
            key = end["conversion_id"]
            start = starts.pop(key, None)
            check("reading", start and start["reading"] == end["reading"] == reading, case)
            check("link", start["previous_cancelled_id"] == previous, case)
            check("candidate selection", cycles[key] == (0 if attempt else obs["Cycles"]), case)
            initial = end["initial_proposal"]
            check("first display", digest(initial) == obs["RetryHash" if attempt else "InitialHash"], case)
            if not attempt:
                check("initial result", (initial == expected) == obs["Initial"], case)
            if obs["Retry"] and not attempt:
                check("cancel", end["event"] == "cancel" and obs["Cleared"] and obs["Cycles"] == 3, case)
                previous = key
            else:
                check("commit", end["event"] == "commit" and digest(end["final_text"]) == obs["FinalHash"], case)
                check("final result", (end["final_text"] == expected) == obs["Matched"] and
                      (obs["Retry"] or obs["Matched"]), case)
    if starts or next(terminals, None) is not None:
        raise ValueError("Unpaired TSF events")
    expected = {
        "commits": len(rows),
        "initial_accepts": sum(row["Initial"] for row in observations),
        "same_reading_retries": sum(row["Retry"] for row in observations),
        "reselected": sum(not row["Initial"] and not row["Retry"] for row in observations),
        "candidate_actions": sum(row["Cycles"] for row in observations),
        "malformed": 0,
        "failed_edits": 0,
    }
    if ([row["Case"] for row in observations] != list(range(1, len(rows) + 1))
            or any(counts[key] != value for key, value in expected.items())):
        raise ValueError("Editor and TSF results differ")
    counts["unresolved"] = sum(not row["Matched"] for row in observations)
    return counts


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--live", choices=("Before", "After"))
    args = parser.parse_args()
    fixed, extra = load_cases(args.directory, args.manifest)
    if args.live:
        rows = [row for row in fixed[::90] if row[2].isalpha()]
        print(args.live, json.dumps(live(rows, args.live)))
        return
    if not REGRESSION_CASES.keys() <= {row[0] for row in fixed}:
        raise ValueError("Missing regression cases")
    with ThreadPoolExecutor(max_workers=9) as pool:
        results = list(pool.map(cold, [fixed[i:i + 1000] for i in range(0, len(fixed), 1000)] + [extra]))
    scores = sum(results[:-1], Counter())
    print("fixed", json.dumps(scores))
    print("additional", json.dumps(results[-1]))
    if scores["initial"] < 8550:
        raise SystemExit("Initial exact match below 95%")


if __name__ == "__main__":
    main()
