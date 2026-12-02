"""Compare segment and contiguous tokenization against fixed context cases."""
import json, sys
from pathlib import Path
import numpy as np
import onnxruntime as ort
from tokenizers import Tokenizer
sys.stdout.reconfigure(encoding="utf-8")
root = Path(__file__).resolve().parents[1]
t = Tokenizer.from_file(str(root / "third_party/models/deberta-v2-tiny-ja/tokenizer.json"))
opts = ort.SessionOptions(); opts.intra_op_num_threads = 1
session = ort.InferenceSession(str(root / "third_party/models/deberta-v2-tiny-ja/model.onnx"), sess_options=opts, providers=["CPUExecutionProvider"])
cases = [
("logged_precision", "誤変換リストを参照してさらに変換", "改善\n", ["制度", "精度", "西土"], "精度"),
("logged_precision_short", "誤変換リストを参照してさらに", "改善\n", ["制度", "精度", "西土"], "精度"),
("conversion_accuracy", "日本語の変換", "を改善したい。", ["制度", "精度"], "精度"),
("measurement_accuracy", "測定の", "を高める。", ["制度", "精度"], "精度"),
("tax_system", "税金の", "を見直す。", ["精度", "制度"], "制度"),
("social_system", "社会保障", "を改革する。", ["精度", "制度"], "制度"),
("file_open", "設定ファイルを", "。", ["啓", "開く", "披く"], "開く"),
("book_open", "本を", "。", ["啓", "開く", "披く"], "開く"),
("meeting_material", "会議で配る", "を印刷する。", ["死霊", "資料"], "資料"),
("ghost", "墓地に潜む", "が人を襲った。", ["資料", "死霊"], "死霊"),
("bored", "モンハンの大剣にちょっと", "から別の武器を使う。", ["秋田", "飽きた", "飽田", "飽き足"], "飽きた"),
("travel", "旅行で", "から東京へ帰る。", ["秋田", "飽きた", "飽田", "飽き足"], "秋田"),
("accident", "日本", "物件監視協会", ["自己", "事故", "仕込", "じこ"], "事故"),
("self", "", "紹介をする", ["自己", "事故", "仕込", "じこ"], "自己"),
]
def lp(ids, positions, truth, all_masked):
    total = 0.
    for k,p in enumerate(positions):
        masked = list(ids)
        for q in positions if all_masked else [p]: masked[q] = 4
        a = np.asarray([masked], dtype=np.int64)
        feed = {"input_ids": a, "attention_mask": np.ones_like(a)}
        if any(i.name == "token_type_ids" for i in session.get_inputs()): feed["token_type_ids"] = np.zeros_like(a)
        logits = session.run(["logits"], feed)[0][0,p].astype(np.float64)
        total += logits[truth[k]] - logits.max() - np.log(np.exp(logits-logits.max()).sum())
    return total
report=[]
for name,prev,nxt,cands,expected in cases:
    row={"id":name,"expected":expected,"modes":{}}
    for mode in ["segments","contiguous"]:
        scores=[]
        for cand in cands:
            if mode=="segments":
                before=t.encode(prev,add_special_tokens=False).ids if prev else []
                mid=t.encode(cand,add_special_tokens=False).ids
                after=t.encode(nxt,add_special_tokens=False).ids if nxt else []
                ids=[1]+before+mid+after+[2]; positions=list(range(len(before)+1,len(before)+len(mid)+1))
            else:
                enc=t.encode(prev+cand+nxt,add_special_tokens=False)
                positions=[i+1 for i,(a,b) in enumerate(enc.offsets) if b>len(prev) and a<len(prev)+len(cand)]
                ids=[1]+enc.ids+[2]; mid=[ids[p] for p in positions]
            pll=lp(ids,positions,mid,False); span=lp(ids,positions,mid,True)
            scores.append({"candidate":cand,"count":len(mid),"pll":pll,"span":span,"mean":pll/len(mid)})
        row["modes"][mode]=scores
    report.append(row)
    print(name,expected,[(m, max(row["modes"][m],key=lambda x:x["pll"])["candidate"],max(row["modes"][m],key=lambda x:x["mean"])["candidate"]) for m in row["modes"]])
(root/"tests/context-tokenization-comparison.json").write_text(json.dumps(report,ensure_ascii=False,indent=2),encoding="utf-8")
