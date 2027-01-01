"""Measure initial clause boundaries and warm conversion latency on the fixed sample."""
import argparse
import hashlib
from pathlib import Path
import re
import subprocess

import sample_markdown as sample


CASES = """入力履歴の|保持
監査ログへ|記録
結果を|返す
私の|端末
台帳を|更新
大腸の|検査
操作の|履歴
原文を|保存し
付与範囲外の|操作
証明書の|更新
権限を|付与
試行の|結果
確認待ちを|全選択
記録者と|日時
対象外の|明細
中断時の|回収
一件を|表示
二件を|表示
設定を|変更する
会議の|資料
画面を|確認する
事故物件を|確認する
日本事故物件監視協会
監査ログ
初期化する
模擬証明書
三回|実行する
二秒以内に
事故物件
担当者が|記録を|確認する""".splitlines()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("manifest", type=Path)
    args = parser.parse_args()
    table = (sample.TSF / "romajitokana.cpp").read_text(encoding="utf-8")
    keys = {kana: key for key, kana in re.findall(r'\{L"([a-z-]+)", L"([ぁ-ゖー])"\}', table)}
    tagger = sample.MeCab.Tagger(f'-r nul -d "{sample.ROOT / "third_party/mecab/unidic-lite"}"')
    inputs = []
    for example in CASES:
        pieces = example.split("|")
        readings = [sample.reading(tagger, p) for p in pieces]
        kana = "".join(readings).replace("にっぽんじこ", "にほんじこ")
        ends = {sum(map(len, readings[:i])) for i in range(1, len(readings))}
        inputs.append(("".join(pieces), kana, ends))

    indexed = {hashlib.sha256(t.encode()).hexdigest(): t for t in sample.phrases(args.directory)}
    hashes = args.manifest.read_text(encoding="ascii").splitlines()
    if len(hashes) != 9000 or len(set(hashes)) != 9000:
        parser.error("Expected the 9,000-item Phase 1 manifest")
    fingerprint = hashlib.sha256()
    for index, h in enumerate(hashes):
        if h not in indexed:
            parser.error("Fixed sample missing from the Markdown directory")
        text = indexed[h]
        kana = sample.reading(tagger, text)
        if not kana or any(c not in keys for c in kana):
            parser.error("The reading of a fixed sample could not be reproduced")
        romaji = "".join(keys[c] for c in kana)
        fingerprint.update(f"{text}\t{kana}\t{romaji}\n".encode())
        if index < 300:
            inputs.append((text, kana, None))
    if fingerprint.hexdigest() != "16c834f0ea37611f98c3b23b65f4b712bbca95d517c360c2aeaf10199c6d8086":
        parser.error("Sample order or inferred readings differ from the Phase 1 baseline")

    lines = ["".join(keys[k] for k in kana) + "\t" + text + "\n" for text, kana, _ in inputs]
    run = subprocess.run([sample.RUNNER, "--sample-profile"], input="".join(lines),
                         capture_output=True, check=True, encoding="utf-8")
    tp = fp = fn = exact = 0
    times = []
    for (text, kana, ends), line in zip(inputs, run.stdout.splitlines(), strict=True):
        actual, shown, _, micros, offsets = line.split("\t")
        if actual != kana:
            raise ValueError("Romaji did not reproduce the reading")
        if ends is None:
            times.append(int(micros))
            continue
        observed = {int(offset) for offset in offsets.split(",") if offset}
        tp += len(observed & ends)
        fp += len(observed - ends)
        fn += len(ends - observed)
        exact += observed == ends
        if observed != ends or "事故物件" in text:
            print(text, shown, sorted(ends), sorted(observed))
    times.sort()
    print(f"exact={exact}/{len(CASES)} tp={tp} fp={fp} fn={fn} F1={2*tp/(2*tp+fp+fn):.4f}")
    print(f"n={len(times)} median_us={times[149]} p95_us={times[284]}")


if __name__ == "__main__":
    main()
