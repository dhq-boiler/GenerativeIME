"""Profile shared learning separately from the cold Markdown benchmark."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import tempfile

import MeCab
import sample_markdown as sample


def digest(rows):
    return hashlib.sha256("".join("\t".join(row) + "\n" for row in rows).encode()).hexdigest()


def load_cases(directory, manifest):
    hashes = manifest.read_text(encoding="ascii").splitlines()
    if len(set(hashes)) != 9000 or len(hashes) != 9000:
        raise ValueError("Expected the Phase 1 manifest")
    table = (sample.TSF / "romajitokana.cpp").read_text(encoding="utf-8")
    keys = {v: k for k, v in re.findall(r'\{L"([a-z-]+)", L"([ぁ-ゖー])"\}', table)}
    tagger = MeCab.Tagger(f'-r nul -d "{sample.ROOT / "third_party/mecab/unidic-lite"}"')
    texts = {hashlib.sha256(t.encode()).hexdigest(): t for t in sample.phrases(directory)}

    def case(text):
        kana = sample.reading(tagger, text)
        if kana and all(c in keys for c in kana):
            return text, kana, "".join(keys[c] for c in kana)
        return None

    fixed = [case(texts.pop(h)) for h in hashes]
    if None in fixed or digest(fixed) != "16c834f0ea37611f98c3b23b65f4b712bbca95d517c360c2aeaf10199c6d8086":
        raise ValueError("Fixed inputs changed")
    # New Markdown files change the hash-sorted prefix even when all original files remain.
    secondary = manifest.with_name("phase4-a6c7a9cb.sha256")
    extra = [case(texts.pop(h)) for h in secondary.read_text(encoding="ascii").splitlines()]
    if len(extra) != 1000 or None in extra or digest(extra) != "a6c7a9cb060f462b174f7026ce715ab8f3fdffc15102fbdf4935e7a495da1667":
        raise ValueError("Additional inputs changed")
    return fixed, extra


def replay(rows):
    # Test-store files live only for this replay. Never seed the cold run with its references.
    with tempfile.TemporaryDirectory() as directory:
        result = subprocess.run(
            [sample.RUNNER, "--sample-replay"], check=True, encoding="utf-8", capture_output=True,
            env=dict(os.environ, TEMP=directory, TMP=directory),
            input="".join(f"{keys}\t{text}\n" for text, _, keys in rows),
        )
    before = after = 0
    for (_, kana, _), line in zip(rows, result.stdout.splitlines(), strict=True):
        actual, first, learned = line.split("\t")
        if actual != kana or first not in ("0", "1") or learned not in ("0", "1"):
            raise ValueError("Invalid replay result")
        before += int(first)
        after += int(learned)
    print(f"n={len(rows)} cold={before} replay={after}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("manifest", type=Path)
    parser.add_argument("--export-exclusions", type=Path)
    args = parser.parse_args()
    fixed, extra = load_cases(args.directory, args.manifest)
    if args.export_exclusions:
        with args.export_exclusions.open("x", encoding="ascii") as out:
            for text, _, _ in fixed + extra:
                print(hashlib.sha256(text.encode()).hexdigest(), file=out)
        return
    for start, end in [(4, 7), (8, 11), (12, 16)]:
        print(f"length={start}-{end}", end=" ")
        replay([row for row in fixed if start <= len(row[0]) <= end][:100])


if __name__ == "__main__":
    main()
