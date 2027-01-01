"""Compare local Markdown phrases with the first IME candidate. Requires mecab-python3."""

import argparse
import hashlib
from pathlib import Path
import re
import subprocess

import MeCab


ROOT = Path(__file__).resolve().parents[1]
TSF = ROOT / "src/GenerativeIME.Tsf"
RUNNER = TSF / "build/x64/Debug/fkey_conversion_test.exe"


def phrases(root):
    seen = set()
    texts = set()
    files = 0
    for path in root.rglob("*.md"):
        if not path.is_file() or path.is_symlink():
            continue
        files += 1
        data = path.read_bytes()
        digest = hashlib.sha256(data).digest()
        if digest in seen:
            continue
        seen.add(digest)
        fence = None
        for line in data.decode("utf-8-sig", errors="replace").splitlines():
            marker = re.match(r"^\s*(```+|~~~+)", line)
            if marker:
                if not fence:
                    fence = marker[1]
                elif marker[1].startswith(fence):
                    fence = None
                continue
            if fence or line.startswith(("    ", "\t")):
                continue
            line = re.sub(r"`[^`]*`|https?://\S+", " ", line)
            for text in re.findall(r"[一-龯々ぁ-ゖァ-ヶー]+", line):
                if 4 <= len(text) <= 16 and re.search(r"[一-龯]", text):
                    texts.add(text)
    print(f"files={files} unique_files={len(seen)} unique_phrases={len(texts)}")
    return sorted(texts, key=lambda s: hashlib.sha256(s.encode()).digest())


def reading(tagger, text):
    node = tagger.parseToNode(text)
    kana = ""
    while node:
        if node.surface:
            fields = node.feature.split(",")
            if re.fullmatch(r"[ぁ-ゖァ-ヶー]+", node.surface):
                kana += node.surface
            elif len(fields) > 17 and re.fullmatch(r"[ァ-ヶー]+", fields[17]):
                # Pronunciation loses the spelling of long vowels such as こう.
                kana += fields[17]
            else:
                return None
        node = node.next
    return "".join(chr(ord(c) - 96) if "ァ" <= c <= "ヶ" else c for c in kana)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--limit", type=int, default=300)
    parser.add_argument("--manifest", type=Path, help="Create or reuse a local ordered list of sample hashes")
    parser.add_argument("--show-differences", action="store_true")
    parser.add_argument("--coverage", action="store_true",
                        help="Check whether the initial clause lists can reconstruct each reference")
    args = parser.parse_args()
    if not args.directory.is_dir() or args.limit < 1:
        parser.error("Supply an existing directory and a positive sample size")
    table = (TSF / "romajitokana.cpp").read_text(encoding="utf-8")
    keys = {kana: key for key, kana in re.findall(r'\{L"([a-z-]+)", L"([ぁ-ゖー])"\}', table)}
    tagger = MeCab.Tagger(f'-r nul -d "{ROOT / "third_party/mecab/unidic-lite"}"')
    cases = []
    skipped = 0
    texts = phrases(args.directory)
    manifest = args.manifest
    reuse = manifest is not None and manifest.exists()
    if reuse:
        hashes = manifest.read_text(encoding="ascii").splitlines()
        if len(hashes) != args.limit or len(set(hashes)) != args.limit:
            parser.error("The manifest must contain --limit distinct hashes")
        by_hash = {hashlib.sha256(t.encode()).hexdigest(): t for t in texts}
        if not all(h in by_hash for h in hashes):
            parser.error("Fixed sample missing from the corpus. Refusing to substitute new text")
        texts = [by_hash[h] for h in hashes]
    for text in texts:
        kana = reading(tagger, text)
        if not kana or any(c not in keys for c in kana):
            skipped += 1
            continue
        cases.append((text, kana, "".join(keys[c] for c in kana)))
        if len(cases) == args.limit:
            break
    if not cases:
        parser.error("No eligible phrases")
    if manifest is not None and len(cases) != args.limit:
        parser.error("Not enough eligible phrases for the fixed sample")
    fingerprint = hashlib.sha256()
    for case in cases:
        fingerprint.update(("\t".join(case) + "\n").encode())
    print(f"sample_sha256={fingerprint.hexdigest()}")
    result = subprocess.run(
        [RUNNER, "--sample-coverage" if args.coverage else "--sample-input"],
        check=True, capture_output=True,
        input="".join(keys + ("\t" + text if args.coverage else "") + "\n"
                      for text, _, keys in cases), encoding="utf-8",
    )
    matches = recoverable = 0
    for (text, kana, _), row in zip(cases, result.stdout.splitlines(), strict=True):
        fields = row.split("\t")
        if args.coverage:
            actual, shown, found = fields
            if found not in ("0", "1") or (shown == text and found != "1"):
                raise ValueError("Invalid candidate coverage")
            recoverable += shown != text and found == "1"
        else:
            actual, shown = fields
        if actual != kana:
            raise ValueError("Romaji did not reproduce the inferred reading")
        if shown == text:
            matches += 1
        elif args.show_differences:
            print(text, kana, shown, sep="\t")
    if manifest is not None and not reuse:
        with manifest.open("x", encoding="ascii") as out:
            for text, _, _ in cases:
                print(hashlib.sha256(text.encode()).hexdigest(), file=out)
    print(f"tested={len(cases)} exact={matches} differences={len(cases)-matches} skipped={skipped}")
    if args.coverage:
        print(f"other_candidates={recoverable} unreachable={len(cases)-matches-recoverable}")


if __name__ == "__main__":
    main()
