# SKK由来の辞書

SKK-JISYO.Lおよびその語幹から生成したSKK-JISYO.mined.utf8の権利者は各辞書ヘッダーに記載したSKK Development Teamと原著作者。GNU GPL第2版またはそれ以降で配布する。GPL第2版の本文は同梱COPYING。

- 原典: https://skk-dev.github.io/dict/
- GPL本文取得元: https://www.gnu.org/licenses/old-licenses/gpl-2.0.txt
- 取得日: 2026-10-11

加工: SKKの送り仮名あり語幹から終止形・有限の活用形を生成し、UniDic-Liteで読み・語彙素を検証。仮名遣い注釈を持つ語幹と誤った不規則音便を除外。独立評価済み1,882組を候補補充辞書へ抽出し、先頭順位・文節境界の根拠にしない。

採用元はリポジトリのcorpus/coverage/mined.tsv。辞書ヘッダーに原典と採用表のSHA256を記載。再生成はpython scripts/mine/build_mined_dictionary.py。採掘器はscripts/mine/conjgap_miner.cpp、実行器はscripts/mine/mine_full_coverage.ps1。これらの変更を含む作業ツリーから生成した。元辞書は直接変更していない。
