"""Count successful TSF edits locally. Input files must be in chronological order."""
import argparse
from collections import Counter
import json
from pathlib import Path


def summarize(lines):
    counts = Counter(commits=0, initial_accepts=0, candidate_actions=0, reselected=0,
                     same_reading_retries=0, cancels=0, failed_edits=0, malformed=0)
    cancelled = {}
    retried = set()
    selected = set()
    for line in lines:
        try:
            row = json.loads(line)
        except (ValueError, UnicodeError):
            counts["malformed"] += 1
            continue
        if not isinstance(row, dict) or not isinstance(row.get("conversion_id"), str):
            counts["malformed"] += 1
            continue
        key = row["conversion_id"]
        kind = row.get("event")
        if kind == "begin":
            previous = row.get("previous_cancelled_id")
            if isinstance(previous, str) and cancelled.pop(previous, None) == row.get("reading") and row.get("reading"):
                retried.add(key)
        elif kind == "action" and row.get("action") == "candidate_select":
            counts["candidate_actions"] += 1
            selected.add(key)
        elif kind in ("commit", "cancel"):
            if row.get("edit_session_succeeded") is not True:
                counts["failed_edits"] += 1
            elif kind == "cancel":
                counts["cancels"] += 1
                cancelled[key] = row.get("reading")
            elif row.get("initial_proposal") and row.get("final_text"):
                counts["commits"] += 1
                if key in retried:
                    counts["same_reading_retries"] += 1
                elif key in selected:
                    counts["reselected"] += 1
                elif row.get("explicit_edit") is False and row["final_text"] == row["initial_proposal"]:
                    counts["initial_accepts"] += 1
                else:
                    counts["other_commits"] += 1
            selected.discard(key)
            retried.discard(key)
    return counts


def read_logs(files):
    for path in files:
        with path.open("rb") as stream:
            yield from stream


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("files", type=Path, nargs="+")
    print(json.dumps(summarize(read_logs(parser.parse_args().files)), sort_keys=True))
