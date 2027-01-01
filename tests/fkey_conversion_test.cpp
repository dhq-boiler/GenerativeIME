#include <windows.h>
#include <msctf.h>
#include <imm.h>
#include <string>
#include <vector>
#include <unordered_map>
#include "../src/GenerativeIME.Tsf/globals.h"
#include "../src/GenerativeIME.Tsf/bunsetsu.h"
#include "../src/GenerativeIME.Tsf/conversionevents.h"
// Exercise the real key/commit handlers without activating an installed IME.
#include "../src/GenerativeIME.Tsf/textservice.h"
#include "../src/GenerativeIME.Tsf/candidatewindow.h"
#include <cstdio>
#include <clocale>
#include <iostream>
#include <chrono>
#include "../src/GenerativeIME.Tsf/textservice.cpp"

class RecoveryRange final : public ITfRange
{
public:
    std::wstring text = L"k";
    int writes = 0;
    STDMETHODIMP QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP GetText(TfEditCookie, DWORD, WCHAR* out, ULONG max, ULONG* got) override {
        *got = static_cast<ULONG>((std::min)(static_cast<size_t>(max), text.size()));
        std::copy_n(text.data(), *got, out); return S_OK;
    }
    STDMETHODIMP SetText(TfEditCookie, DWORD, const WCHAR* value, LONG count) override {
        text.assign(value, count); ++writes; return S_OK;
    }
    STDMETHODIMP GetContext(ITfContext** out) override { *out = nullptr; return S_OK; }
    STDMETHODIMP GetFormattedText(TfEditCookie, IDataObject**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEmbedded(TfEditCookie, REFGUID, REFIID, IUnknown**) override { return E_NOTIMPL; }
    STDMETHODIMP InsertEmbedded(TfEditCookie, DWORD, IDataObject*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStart(TfEditCookie, LONG, LONG*, const TF_HALTCOND*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEnd(TfEditCookie, LONG, LONG*, const TF_HALTCOND*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndToRange(TfEditCookie, ITfRange*, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftStartRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEndRegion(TfEditCookie, TfShiftDir, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEmpty(TfEditCookie, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP Collapse(TfEditCookie, TfAnchor) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualStart(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP IsEqualEnd(TfEditCookie, ITfRange*, TfAnchor, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareStart(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP CompareEnd(TfEditCookie, ITfRange*, TfAnchor, LONG*) override { return E_NOTIMPL; }
    STDMETHODIMP AdjustForInsert(TfEditCookie, ULONG, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetGravity(TfGravity*, TfGravity*) override { return E_NOTIMPL; }
    STDMETHODIMP SetGravity(TfEditCookie, TfGravity, TfGravity) override { return E_NOTIMPL; }
    STDMETHODIMP Clone(ITfRange**) override { return E_NOTIMPL; }
};

class Composition final : public ITfComposition
{
public:
    ITfRange* range = nullptr;
    CTextService* terminationSink = nullptr;
    int endCount = 0;
    STDMETHODIMP QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP GetRange(ITfRange** out) override {
        *out = range;
        if (!range) return E_NOTIMPL;
        range->AddRef(); return S_OK;
    }
    STDMETHODIMP ShiftStart(TfEditCookie, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP ShiftEnd(TfEditCookie, ITfRange*) override { return E_NOTIMPL; }
    STDMETHODIMP EndComposition(TfEditCookie cookie) override {
        ++endCount;
        if (terminationSink) terminationSink->OnCompositionTerminated(cookie, this);
        return S_OK;
    }
};

class InputCompartment final : public ITfCompartment
{
public:
    LONG flag = 0;
    VARTYPE type = VT_I4;
    STDMETHODIMP QueryInterface(REFIID, void** out) override { *out = nullptr; return E_NOINTERFACE; }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP SetValue(TfClientId, const VARIANT*) override { return E_NOTIMPL; }
    STDMETHODIMP GetValue(VARIANT* out) override {
        VariantInit(out); out->vt = type; out->lVal = flag;
        return type == VT_EMPTY ? S_FALSE : S_OK;
    }
};

class InputContext final : public ITfContext, public ITfCompartmentMgr
{
public:
    InputCompartment disabled, empty;
    DWORD flags = 0;
    HRESULT statusResult = S_OK;
    int edits = 0;
    bool executeEdits = false;
    STDMETHODIMP QueryInterface(REFIID iid, void** out) override {
        *out = nullptr;
        if (iid != IID_ITfCompartmentMgr) return E_NOINTERFACE;
        *out = static_cast<ITfCompartmentMgr*>(this); return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return 1; }
    STDMETHODIMP_(ULONG) Release() override { return 1; }
    STDMETHODIMP GetCompartment(REFGUID guid, ITfCompartment** out) override {
        *out = nullptr;
        if (guid == GUID_COMPARTMENT_KEYBOARD_DISABLED) *out = &disabled;
        if (guid == GUID_COMPARTMENT_EMPTYCONTEXT) *out = &empty;
        return *out ? S_OK : E_NOTIMPL;
    }
    STDMETHODIMP ClearCompartment(TfClientId, REFGUID) override { return E_NOTIMPL; }
    STDMETHODIMP EnumCompartments(IEnumGUID**) override { return E_NOTIMPL; }
    STDMETHODIMP RequestEditSession(TfClientId, ITfEditSession* session, DWORD, HRESULT* result) override {
        if (executeEdits) { ++edits; *result = session->DoEditSession(1); return S_OK; }
        ++edits; *result = E_NOTIMPL; return E_NOTIMPL;
    }
    STDMETHODIMP InWriteSession(TfClientId, BOOL*) override { return E_NOTIMPL; }
    STDMETHODIMP GetSelection(TfEditCookie, ULONG, ULONG, TF_SELECTION*, ULONG*) override { return E_NOTIMPL; }
    STDMETHODIMP SetSelection(TfEditCookie, ULONG, const TF_SELECTION*) override { return E_NOTIMPL; }
    STDMETHODIMP GetStart(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetEnd(TfEditCookie, ITfRange**) override { return E_NOTIMPL; }
    STDMETHODIMP GetActiveView(ITfContextView**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumViews(IEnumTfContextViews**) override { return E_NOTIMPL; }
    STDMETHODIMP GetStatus(TF_STATUS* out) override { *out = {}; out->dwDynamicFlags = flags; return statusResult; }
    STDMETHODIMP GetProperty(REFGUID, ITfProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP GetAppProperty(REFGUID, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP TrackProperties(const GUID**, ULONG, const GUID**, ULONG, ITfReadOnlyProperty**) override { return E_NOTIMPL; }
    STDMETHODIMP EnumProperties(IEnumTfProperties**) override { return E_NOTIMPL; }
    STDMETHODIMP GetDocumentMgr(ITfDocumentMgr**) override { return E_NOTIMPL; }
    STDMETHODIMP CreateRangeBackup(TfEditCookie, ITfRange*, ITfRangeBackup**) override { return E_NOTIMPL; }
};

struct FkeyConversionTest
{
static const std::vector<std::pair<std::wstring, std::wstring>>& MisconversionCases()
{
    static const std::vector<std::pair<std::wstring, std::wstring>> cases = {
        {L"siteikuto", L"していくと"}, {L"nazotteikuto", L"なぞっていくと"},
        {L"kaiteikitai", L"書いていきたい"}, {L"yondeiku", L"読んでいく"},
        {L"kiitekureru", L"聞いてくれる"}, {L"kietekuremasenn", L"消えてくれません"},
        {L"kurikaesitekureta", L"繰り返してくれた"}, {L"yondekureta", L"読んでくれた"},
        {L"unagasareruyouni", L"促されるように"}, {L"atarasikunaruyouni", L"新しくなるように"},
        {L"ataerareruyounisitai", L"与えられるようにしたい"},
        {L"taioutyuu", L"対応中"}, {L"tasukutyuu", L"タスク中"}, {L"utyuu", L"宇宙"},
        {L"taioutyuudesu", L"対応中です"}, {L"tasukutyuudesu", L"タスク中です"},
        {L"tuikazyouhouwo", L"追加情報を"}, {L"tuikanokoumoku", L"追加の項目"},
        {L"sikennkannkyouwo", L"試験環境を"}, {L"sikennyouni", L"試験用に"},
        {L"sikennkannkyouwotekkyo", L"試験環境を撤去"}, {L"kyokatiiki", L"許可地域"},
        {L"kisonnno", L"既存の"}, {L"kousinnsuru", L"更新する"},
        {L"seiseizikoku", L"生成時刻"}, {L"syouninnha", L"承認は"},
        {L"kenntaihagousei", L"検体は合成"}, {L"akusesuki-sakuseihanai", L"アクセスキー作成はない"},
        {L"fumeinomamaizi", L"不明のまま維持"}, {L"tannmatunositei", L"端末の指定"},
        {L"kubunnketuraku", L"区分欠落"},
        {L"kigenntyouka", L"期限超過"}, {L"zidousikenndeha", L"自動試験では"},
        {L"kaisikyokawokakuninnsi", L"開始許可を確認し"},
        {L"syutokudekitabaaino", L"取得できた場合の"}, {L"dekennsasi", L"で検査し"},
        {L"gakotonarukotowokakuninn", L"が異なることを確認"},
        {L"tannmatugotono", L"端末ごとの"}, {L"hennkounasi", L"変更なし"},
        {L"rirekino", L"履歴の"}, {L"eturanndakenara", L"閲覧だけなら"},
        {L"kannrisyano", L"管理者の"}, {L"taisyouha", L"対象は"},
        {L"po-towosyougousi", L"ポートを照合し"}, {L"syoumeisyonokousinn", L"証明書の更新"},
        {L"zennfure-muwosaidohukugousi", L"全フレームを再度復号し"},
        {L"saidokakuninnsuru", L"再度確認する"}, {L"saidoba-no", L"サイドバーの"},
        {L"sinnkisyutoku", L"新規取得"}, {L"kennsyoutaisyou", L"検証対象"},
        {L"naibunettowa-ku", L"内部ネットワーク"}, {L"koukairireki", L"公開履歴"},
        {L"ryoukinnsikenn", L"料金試験"}, {L"syokikasippai", L"初期化失敗"},
        {L"gowukakusuwuhasashimodoshitokini", L"合格数は差し戻し時に"},
        {L"fairunojunn", L"ファイルの順"}, {L"rirekisyoukai", L"履歴照会"},
        {L"kakuninnmati", L"確認待ち"}, {L"sitato", L"したと"},
        {L"kirokuganaitokiha", L"記録がないときは"}, {L"betsunoirai", L"別の依頼"},
        {L"ninnsyouzumi", L"認証済み"}, {L"kenngennhennkou", L"権限変更"},
        {L"jikkouyoyaku", L"実行予約"}, {L"sitaatoni", L"した後に"},
        {L"haisinntyuuno", L"配信中の"}, {L"sikenngoha", L"試験後は"},
        {L"dounyuugono", L"導入後の"}, {L"jissouzumino", L"実装済みの"},
        {L"tourokuzumi", L"登録済み"}, {L"noanngouka", L"の暗号化"},
        {L"woteisisi", L"を停止し"}, {L"wotekiyousi", L"を適用し"},
        {L"wokousinnsi", L"を更新し"}, {L"desousinnsita", L"で送信した"},
        {L"jizennkakuninntorokugadeonaji", L"事前確認と録画で同じ"},
        {L"syuurokuzuminogazouha", L"収録済みの画像は"},
        {L"mennba-gamenngaakenai", L"メンバー画面が開けない"},
        {L"keiyakugotonibettokakuninnsuru", L"契約ごとに別途確認する"},
        {L"jitsuseikyuuhabettokakuninnsuru", L"実請求は別途確認する"},
        {L"purojekutonokannrikenngenngahitsuyou", L"プロジェクトの管理権限が必要"},
        {L"purojekutosettei", L"プロジェクト設定"},
        {L"pe-jisyutokuwotoosu", L"ページ取得を通す"},
        {L"dokuritsuhannteinokonnkyonihatsukawanai", L"独立判定の根拠には使わない"},
        {L"rokugasyori", L"録画処理"}, {L"nogazouha", L"の画像は"},
        {L"habettokakuninnsuru", L"は別途確認する"},
        {L"hozonnzumigazouwokakuninnsite", L"保存済み画像を確認して"},
        {L"aitetosetteiru", L"相手と競っている"}, {L"sitahouga", L"した方が"},
        {L"subeteseijou", L"全て正常"},
        {L"sagyouyoufairuhasubete", L"作業用ファイルは全て"},
        {L"mitougou", L"未統合"}, {L"mijissiha", L"未実施は"},
        {L"kijunnmisettei", L"基準未設定"}, {L"mikakuteinohiyou", L"未確定の費用"},
        {L"saisinnginado", L"再審議など"}, {L"saishouninnsuru", L"再承認する"},
        {L"naiyoufuitti", L"内容不一致"}, {L"hikoukaikennmeihanokosanai", L"非公開件名は残さない"},
        {L"jidousaisikouhasinai", L"自動再試行はしない"},
        {L"jidousaiseihajikkoutannmatu", L"自動再生は実行端末"},
        {L"saiiraino", L"再依頼の"}, {L"saisyougousuru", L"再照合する"},
        {L"syokaihamijikaihonnbunnhenokyohiga", L"初回は短い本文への拒否が"},
        {L"saisyoukai", L"最小解"},
        {L"saisyuukakuninnkara", L"最終確認から"},
        {L"sousinnkanounara", L"送信可能なら"}, {L"kaijofuka", L"解除不可"},
        {L"taisyougainomeisai", L"対象外の明細"}, {L"tyuudannjinokaisyuu", L"中断時の回収"},
        {L"nyuuryokusakinohennka", L"入力先の変化"}, {L"taiwagawaha", L"対話側は"},
        {L"hahimituti", L"は秘密値"}, {L"saigonoataiwosaiyousuru", L"最後の値を採用する"},
        {L"kirokusyatonitiji", L"記録者と日時"}, {L"tourokugonohaitisippai", L"登録後の配置失敗"},
        {L"syougaijiha", L"障害児は"}, {L"unnyoufuka", L"運用負荷"},
        {L"jyuryounitiji", L"受領日時"}, {L"kaisinitijiwosyougousi", L"開始日時を照合し"},
        {L"syutokugonitaisyoutorokugakeizokuwosaikakuninnsi", L"取得後に対象と録画継続を再確認し"},
        {L"sikoubanngou", L"試行番号"}, {L"sikounokekka", L"試行の結果"},
        {L"houritunosikou", L"法律の施行"}, {L"tatamiwosikou", L"畳を敷こう"},
        {L"kekkawokaesu", L"結果を返す"}, {L"tamagowokaesu", L"卵を孵す"},
        {L"daityouwokousinn", L"台帳を更新"}, {L"daityounokennsa", L"大腸の検査"},
        {L"syokikasuru", L"初期化する"}, {L"mukoukasuru", L"無効化する"},
        {L"byouijou", L"秒以上"}, {L"byouinaini", L"秒以内に"},
        {L"kenngennsikkou", L"権限失効"},
        {L"hikisuuyakirokusakinomonndaika", L"引数や記録先の問題か"},
        {L"jikkoupuroguramukaseigyoyoufairuwo", L"実行プログラムか制御用ファイルを"},
        {L"sousanorireki", L"操作の履歴"}, {L"gennbunnwohozonnsi", L"原文を保存し"},
        {L"detaishouwoerabu", L"で対象を選ぶ"}, {L"hajikkousiteinai", L"は実行していない"},
        {L"mogisyoumeisyo", L"模擬証明書"}, {L"syoumeisyonasino", L"証明書なしの"},
        {L"mennba-gamenn", L"メンバー画面"}, {L"eturannkenngennnasi", L"閲覧権限なし"},
        {L"nyuuryokurirekinohoji", L"入力履歴の保持"}, {L"kannsaroguhekiroku", L"監査ログへ記録"},
        {L"fuyohannigainosousa", L"付与範囲外の操作"}, {L"watasinotannmatu", L"私の端末"},
        {L"ikkennwohyouji", L"一件を表示"}, {L"nikennwohyouji", L"二件を表示"},
        {L"sannkaijikkousuru", L"三回実行する"}, {L"nibyouinaini", L"二秒以内に"},
        {L"ikkennsuruto", L"一見すると"},
        {L"kaiginosiryou", L"会議の資料"}, {L"jikobukkennwokakuninnsuru", L"事故物件を確認する"},
        {L"nihonnjikobukkennkannsikyoukai", L"日本事故物件監視協会"},
        {L"sekininnsyakenngennnai", L"責任者権限内"}, {L"betuannkennnosettei", L"別案件の設定"},
        {L"kenngennwohojisuru", L"権限を保持する"}, {L"saikidougonohonnbunn", L"再起動後の本文"},
        {L"taikityuunojikkoukigenn", L"待機中の実行期限"},
        {L"iku", L"行く"}, {L"naito", L"ナイト"},
        {L"toranaito", L"取らないと"}, {L"iranaito", L"要らないと"},
        {L"eteiru", L"得ている"}, {L"eteimasu", L"得ています"},
        {L"iemasu", L"言えます"}, {L"ienai", L"言えない"}, {L"iemasita", L"言えました"},
        {L"kigasiteimasu", L"気がしています"}, {L"kigasiteite", L"気がしていて"},
        {L"siteokimasu", L"しておきます"}, {L"aruiteita", L"歩いていた"},
        {L"mukiatteiru", L"向き合っている"}, {L"hayatteirunoka", L"流行っているのか"},
        {L"syouganai", L"しょうがない"},
        {L"gianteisyutukenn", L"議案提出権"}, {L"kaitukeyoryoku", L"買付余力"},
        {L"riekisouhantorihikikisei", L"利益相反取引規制"},
        {L"kyodouhann", L"挙動犯"}, {L"seitoukoui", L"正当行為"},
        {L"sonkaizai", L"損壊罪"}, {L"kekkahann", L"結果犯"},
        {L"katatekenn", L"片手剣"}, {L"kakutounouryoku", L"格闘能力"},
        {L"netamoto", L"ネタ元"}, {L"sinba-zyonn", L"新バージョン"},
        {L"nangoume", L"何合目"}, {L"funjinn", L"粉塵"}, {L"kaihatu", L"開発"},
        {L"oiteokimasu", L"置いておきます"}, {L"tabeteoku", L"食べておく"},
        {L"yondeoita", L"読んでおいた"}, {L"oitehosii", L"置いてほしい"},
        {L"tabetehosikatta", L"食べてほしかった"}, {L"yondehosikunai", L"読んでほしくない"},
        {L"kaiteoitehosii", L"書いておいてほしい"}, {L"iwayuru", L"いわゆる"},
        {L"honwooku", L"本を置く"}, {L"hosii", L"欲しい"}, {L"hongahosii", L"本が欲しい"},
        {L"maniawane-zow", L"間に合わねーぞw"},
        {L"maniawane-zoww", L"間に合わねーぞww"},
        {L"tesutok", L"テストk"},
        {L"haittenakatta", L"入ってなかった"}, {L"haitteiru", L"入っている"},
        {L"haittenai", L"入ってない"}, {L"tabeteiru", L"食べている"},
        {L"tabeteita", L"食べていた"}, {L"asondeiru", L"遊んでいる"},
        {L"3tuno", L"3つの"}, {L"12tuno", L"12つの"},
        {L"nikiitemita", L"に聞いてみた"}, {L"kiitemiru", L"聞いてみる"},
        {L"tabetemitai", L"食べてみたい"}, {L"asondemiru", L"遊んでみる"},
        {L"mitemiru", L"見てみる"},
        {L"dakazu", L"抱かず"}, {L"tamerareruka", L"溜められるか"},
        {L"toiteimasu", L"解いています"}, {L"nenasai", L"寝なさい"},
        {L"okichau", L"起きちゃう"}, {L"desukutoppuapurike-syon", L"デスクトップアプリケーション"},
        {L"sekyuatekunoroji-zu", L"セキュアテクノロジーズ"}, {L"ninetemo", L"に寝ても"},
        {L"sonotemae", L"その手前"}, {L"annnani", L"あんなに"},
        {L"sitatabini", L"した度に"}, {L"sono", L"その"},
        {L"annna", L"あんな"}, {L"mata", L"また"}
    };
    return cases;
}

struct ContextCase { std::wstring prefix, romaji, expected; };
static const std::vector<ContextCase>& ContextCases()
{
    static const std::vector<ContextCase> cases = {
        {L"第３部試験までに", L"maniawane-zow", L"間に合わねーぞw"},
        {L"設計と実装を", L"susumeyou", L"進めよう"},
        {L"友人にこの本を", L"susumeyou", L"勧めよう"},
        {L"損切りの概念が他にも", L"naika", L"ないか"},
        {L"風邪の診察は", L"naika", L"内科"},
        {L"取引所は", L"koinn", L"コイン"},
        {L"銀行の", L"kouza", L"口座"},
        {L"大学の公開", L"kouza", L"講座"},
        {L"コスプレイベントの", L"ragukosu", L"ラグコス"},
        {L"くて、ボラリティが高くて、低スプレッド、高約定力のある取引環境調子はどう？最初の内はどたばたしたから、一回", L"pe-pa-kouza", L"ペーパー口座"},
        {L"しました。このような「」損切り概念が他にもないかトレードにおける重要洗い出したいです世界平和〜本間昂見抜きの本間昂本間", L"takasi", L"昂"}
    };
    return cases;
}

static const std::vector<std::wstring>& KankenCandidates()
{
    static const std::vector<std::wstring> candidates = {
        L"警察", L"かな", L"明日", L"\U00020B9F", L"山", L"食べる", L"日本", L"川",
        L"一\U0002FFFF", L"一", L"火", L"木", L"龍", L"\U00020B9F野", L"\U0001F600"
    };
    return candidates;
}

static void RerankKankenCandidates(CTextService& service)
{
    auto* result = new PendingContinuationRanking;
    result->seq = service.m_continuationSeq;
    result->started = GetTickCount64();
    result->context = service.m_predictionContext;
    result->document = service.m_docContext;
    result->buffer = service.m_romajiBuffer;
    result->reading = service.m_lastReading;
    result->bunsetsu = service.InBunsetsuMode();
    if (result->bunsetsu)
    {
        for (const auto& part : service.m_bunsetsuList)
        {
            result->readings.push_back(part.reading);
            result->snapshot.push_back(part.candidates);
        }
    }
    else result->snapshot = {service.m_pCandWnd->GetCandidates()};
    result->result = result->snapshot;
    auto& ranked = result->result.back();
    std::swap(ranked[0], ranked[12]);
    std::swap(ranked[4], ranked[7]);
    service.HandleContinuationRanking(result);
}

static int Preview()
{
    // The installed IME can load Release dependencies into this Debug host.
    ImmDisableIME(static_cast<DWORD>(-1));
    struct PreviewState
    {
        CTextService* service;
        CCandidateWindow* candidates;
        InputContext input;
        HWND editor;
        size_t caseIndex = 0;
        size_t contextIndex = 0;
        std::wstring contextExpected;
        std::wstring continuationPrefix;
        static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
        {
            auto* state = reinterpret_cast<PreviewState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
            if (message == WM_COMMAND && state)
            {
                if (LOWORD(wParam) == 1001)
                {
                    auto* service = state->service;
                    service->m_docContext = L"日本語の変換精度を改善するため、入力の文脈と履歴を使って精度向上について検討しています。変換〔入力位置〕";
                    service->m_docVocab = {{L"せいどこうじょう", L"精度向上"}, {L"せいどかいぜん", L"精度改善"}, {L"せいどひょうか", L"精度評価"}};
                    service->m_romajiBuffer = L"sei";
                    service->m_compositionConverted = false;
                    service->UpdatePrediction(&state->input);
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 180});
                    SetWindowTextW(state->editor, L"せい");
                }
                if (LOWORD(wParam) == 1002)
                {
                    state->service->NavigatePrediction(1, nullptr);
                    SetWindowTextW(state->editor, state->candidates->GetSelected().c_str());
                }
                if (LOWORD(wParam) == 1003)
                {
                    state->service->m_predictionActive = false;
                    state->service->m_lastReading = L"じれい";
                    state->candidates->SetCandidates({L"事例", L"辞令"});
                    auto* result = new PendingDebertaReorderRequest(state->service, nullptr,
                        L"じれい", L"他にも出題", L"\n", {L"事例", L"辞令"}, 2, state->service->m_debertaSeq);
                    result->permutedPrefix = {L"辞令", L"事例"};
                    state->service->HandleDebertaReorderDone(result);
                    SetWindowTextW(state->editor, state->candidates->GetSelected().c_str());
                }
                if (LOWORD(wParam) == 1004)
                {
                    auto* service = state->service;
                    service->LeaveBunsetsuMode();
                    service->m_romajiBuffer = L"todokimashita";
                    service->m_compositionConverted = false;
                    service->m_lastCommittedText.clear();
                    service->TryConvertAsync(&state->input);
                    const auto shown = service->InBunsetsuMode() ? bunsetsu::JoinSelected(service->m_bunsetsuList) : state->candidates->GetSelected();
                    SetWindowTextW(state->editor, shown.c_str());
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 230});
                    std::wstring title = L"GenerativeIME · 届きました確認 · 先頭確定=" + std::to_wstring(service->m_lastCommittedText.size());
                    SetWindowTextW(window, title.c_str());
                }
                if (LOWORD(wParam) == 1005)
                {
                    const auto& cases = MisconversionCases();
                    const auto& [romaji, expected] = cases[state->caseIndex % cases.size()];
                    auto* service = state->service;
                    service->LeaveBunsetsuMode();
                    service->m_romajiBuffer = romaji;
                    service->m_compositionConverted = false;
                    service->m_lastCommittedText.clear();
                    service->TryConvertAsync(&state->input);
                    const auto shown = service->InBunsetsuMode() ? bunsetsu::JoinSelected(service->m_bunsetsuList) : state->candidates->GetSelected();
                    SetWindowTextW(state->editor, shown.c_str());
                    std::wstring title = L"GenerativeIME · 誤変換確認 " + std::to_wstring(++state->caseIndex) +
                        L" · " + (shown == expected && service->m_lastCommittedText.empty() ? L"PASS" : L"FAIL");
                    SetWindowTextW(window, title.c_str());
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 230});
                }
                if (LOWORD(wParam) == 1006 || LOWORD(wParam) == 1007)
                {
                    auto* service = state->service;
                    service->LeaveBunsetsuMode();
                    service->m_predictionActive = false;
                    state->continuationPrefix = LOWORD(wParam) == 1006 ? L"設計と実装を" : L"友人にこの本を";
                    service->m_docContext = state->continuationPrefix + L"〔入力位置〕";
                    service->m_romajiBuffer = L"susumeyou";
                    service->m_compositionConverted = false;
                    service->TryConvertAsync(&state->input);
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 280});
                    SetTimer(window, 20, 50, nullptr);
                }
                if (LOWORD(wParam) == 1008)
                {
                    const auto& c = ContextCases()[state->contextIndex++ % ContextCases().size()];
                    auto* service = state->service;
                    service->LeaveBunsetsuMode();
                    service->m_predictionActive = false;
                    state->continuationPrefix = c.prefix;
                    state->contextExpected = c.expected;
                    service->TrackPredictionContext(&state->input);
                    service->m_docContext = c.prefix + L"〔入力位置〕";
                    service->m_romajiBuffer = c.romaji;
                    service->m_compositionConverted = false;
                    service->TryConvertAsync(&state->input);
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 280});
                    SetTimer(window, 20, 50, nullptr);
                }
                if (LOWORD(wParam) == 1009 || LOWORD(wParam) == 1010)
                {
                    KillTimer(window, 20);
                    auto* service = state->service;
                    service->LeaveBunsetsuMode();
                    service->m_predictionActive = false;
                    service->m_compositionConverted = true;
                    state->candidates->SetCandidates(KankenCandidates());
                    RECT rect{}; GetWindowRect(window, &rect);
                    state->candidates->ShowAt({rect.left + 32, rect.top + 320});
                    if (LOWORD(wParam) == 1010) RerankKankenCandidates(*service);
                    SetWindowTextW(state->editor, state->candidates->GetSelected().c_str());
                }
                return 0;
            }
            if (message == WM_TIMER && wParam == 20 && state)
            {
                const auto shown = state->service->InBunsetsuMode() ? bunsetsu::JoinSelected(state->service->m_bunsetsuList) : state->candidates->GetSelected();
                SetWindowTextW(state->editor, (state->continuationPrefix + shown).c_str());
                if (!state->contextExpected.empty())
                {
                    const auto title = L"GenerativeIME · 文脈確認 " + std::to_wstring(state->contextIndex) +
                        L" · " + (shown == state->contextExpected ? L"PASS" : L"WAIT");
                    SetWindowTextW(window, title.c_str());
                }
                return 0;
            }
            if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
            return DefWindowProcW(window, message, wParam, lParam);
        }
    };
    CCandidateWindow candidates;
    candidates.Create();
    auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
    service->m_pCandWnd = &candidates;
    service->InitMessageWindow();
    PreviewState state{service, &candidates};
    WNDCLASSW wc{}; wc.lpfnWndProc = PreviewState::Proc; wc.lpszClassName = L"GimePredictionPreview";
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW); wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    RegisterClassW(&wc);
    HWND window = CreateWindowW(wc.lpszClassName, L"GenerativeIME 文脈予測 動作確認", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
        200, 150, 800, 520, nullptr, nullptr, nullptr, nullptr);
    SetWindowLongPtrW(candidates.GetHwnd(), GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(window));
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state));
    CreateWindowW(L"STATIC", L"候補の表示だけでは本文は変わりません。選択ボタンで明示的に採用します。", WS_CHILD | WS_VISIBLE,
        24, 20, 740, 24, window, nullptr, nullptr, nullptr);
    state.editor = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"せい", WS_CHILD | WS_VISIBLE | ES_READONLY,
        24, 55, 730, 36, window, nullptr, nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"予測を表示", WS_CHILD | WS_VISIBLE, 24, 105, 180, 34, window, reinterpret_cast<HMENU>(1001), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"選択した予測を入力", WS_CHILD | WS_VISIBLE, 220, 105, 220, 34, window, reinterpret_cast<HMENU>(1002), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"通常変換を確認", WS_CHILD | WS_VISIBLE, 456, 105, 180, 34, window, reinterpret_cast<HMENU>(1003), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"とどきましたを変換", WS_CHILD | WS_VISIBLE, 24, 150, 220, 34, window, reinterpret_cast<HMENU>(1004), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"次の誤変換を確認", WS_CHILD | WS_VISIBLE, 260, 150, 220, 34, window, reinterpret_cast<HMENU>(1005), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"設計と実装を＋すすめよう", WS_CHILD | WS_VISIBLE, 24, 195, 300, 34, window, reinterpret_cast<HMENU>(1006), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"本を＋すすめよう", WS_CHILD | WS_VISIBLE, 340, 195, 250, 34, window, reinterpret_cast<HMENU>(1007), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"次の文脈を確認", WS_CHILD | WS_VISIBLE, 600, 195, 170, 34, window, reinterpret_cast<HMENU>(1008), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"漢検順の初回表示", WS_CHILD | WS_VISIBLE, 24, 240, 220, 34, window, reinterpret_cast<HMENU>(1009), nullptr, nullptr);
    CreateWindowW(L"BUTTON", L"漢検順の再表示", WS_CHILD | WS_VISIBLE, 260, 240, 220, 34, window, reinterpret_cast<HMENU>(1010), nullptr, nullptr);
    ShowWindow(window, SW_SHOWNOACTIVATE);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) { TranslateMessage(&message); DispatchMessageW(&message); }
    service->UninitMessageWindow();
    service->m_pCandWnd = nullptr;
    service->Release();
    candidates.Destroy();
    return 0;
}

static void TestCandidatePlacement(int& total, int& failed)
{
    auto check = [&](bool ok, const char* label)
    {
        ++total;
        failed += !ok;
        std::printf("%s candidate placement: %s\n", ok ? "PASS" : "FAIL", label);
    };
    const RECT work{-1880, -1080, 0, -40};
    const auto fit = [&](RECT range, SIZE size, RECT expected)
    {
        const RECT result = CCandidateWindow::FitToWorkArea(range, size, work);
        return EqualRect(&result, &expected);
    };
    check(fit({-500,-800,-400,-780}, {300,200}, {-500,-778,-200,-578}),
          "room below the input preserves the left edge and gap");
    check(fit({-10,-260,0,-242}, {300,200}, {-300,-240,0,-40}),
          "exact fit below stays below and avoids the right edge");
    check(fit({-10,-259,0,-241}, {300,200}, {-300,-461,0,-261}),
          "one pixel less space moves the popup above the input");
    check(fit({-1920,-1080,-1900,-1060}, {300,200}, {-1880,-1058,-1580,-858}),
          "left taskbar and negative monitor coordinates");
    check(fit({-20,-60,0,-40}, {3000,2000}, work),
          "oversized popup fits both dimensions");

    std::vector<RECT> monitors;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT, LPARAM data) -> BOOL
    {
        MONITORINFO info{sizeof(info)};
        if (GetMonitorInfoW(monitor, &info))
            reinterpret_cast<std::vector<RECT>*>(data)->push_back(info.rcWork);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&monitors));
    CCandidateWindow window;
    check(!monitors.empty() && SUCCEEDED(window.Create()) && window.GetHwnd(), "real HWND and monitor available");
    std::printf("monitors tested: %zu\n", monitors.size());
    for (const RECT& area : monitors)
    {
        RECT actual{};
        auto inside = [&]()
        {
            return window.IsVisible() && GetWindowRect(window.GetHwnd(), &actual) &&
                actual.left >= area.left && actual.right <= area.right &&
                actual.top >= area.top && actual.bottom <= area.bottom && !IsRectEmpty(&actual);
        };
        const RECT input{area.right - 8, area.bottom - 20, area.right, area.bottom};
        window.SetCandidates({L"候補"});
        window.ShowForRange(input);
        check(inside() && actual.right == area.right && actual.bottom == input.top - 2,
              "bottom right placement on the input monitor");
        const RECT initial = actual;
        window.SetCandidates(std::vector<std::wstring>(12, std::wstring(1024, L'語')));
        window.SetPredictionLabel(true);
        check(inside() && actual.left == area.left && actual.right == area.right,
              "live prediction resize caps the long candidate width");
        window.SetCandidates({L"候補"});
        check(inside() && EqualRect(&initial, &actual), "shrinking restores the original anchor");
        window.ShowAt({area.left, area.top});
        check(inside() && actual.left == area.left && actual.top == area.top,
              "moving to the top left keeps the popup inside");
    }
    window.Destroy();
}

static void TestKankenOrder(int& total, int& failed)
{
    const auto check = [&](bool ok, const char* label)
    {
        ++total;
        failed += !ok;
        std::printf("%s %s\n", ok ? "PASS" : "FAIL", label);
    };
    CCandidateWindow candidates;
    check(SUCCEEDED(candidates.Create()) && candidates.GetHwnd(), "Kanken order candidate HWND is available");

    InputContext input;
    input.executeEdits = true;
    RecoveryRange range;
    Composition composition;
    composition.range = &range;
    auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
    service->m_pCandWnd = &candidates;
    service->m_pComposition = &composition;
    service->TrackPredictionContext(&input);
    const auto key = [&](WPARAM vk)
    {
        BOOL eaten = FALSE;
        return SUCCEEDED(service->OnKeyDown(&input, vk, 0, &eaten)) && eaten;
    };
    const auto windowTitle = [&]()
    {
        wchar_t title[512]{};
        GetWindowTextW(candidates.GetHwnd(), title, ARRAYSIZE(title));
        return std::wstring(title);
    };
    const std::wstring header = L"|変換候補 · Space / ↓ で選択";
    const std::wstring initialRows =
        L"|警察|かな|一|山|川|食べる|火|木|一\U0002FFFF|日本|明日|\U00020B9F|\U00020B9F野|龍|\U0001F600";
    const std::wstring rerankedRows =
        L"|龍|かな|一|川|山|食べる|火|木|一\U0002FFFF|日本|明日|警察|\U00020B9F|\U00020B9F野|\U0001F600";

    candidates.SetCandidates({L"龍", L"一警", L"日本", L"明日", L"警", L"一"});
    check(windowTitle() == L"GIME_CANDS|6|0|龍|一|日本|明日|警|一警" + header,
        "Kanken order uses the hardest character even at the end, then total strokes");
    candidates.SetCandidates(KankenCandidates());
    candidates.ShowAt({20, 20});
    service->ApplyCandidateSelection(&input);
    check(candidates.IsVisible() && windowTitle() == L"GIME_CANDS|15|0" + initialRows + header,
        "Kanken order title sorts across pages, retains equal ranks and fixed rows, and counts supplementary kanji");
    check(candidates.GetCandidates() == KankenCandidates() && candidates.GetSelectedIndex() == 0 &&
        candidates.GetPageStart() == 0 && candidates.GetSelectedDisplayOffset() == 0 && range.text == L"警察",
        "Kanken order opens with the recommendation selected on the first row of page one");

    RerankKankenCandidates(*service);
    check(windowTitle() == L"GIME_CANDS|15|0" + rerankedRows + header &&
        candidates.GetCandidates().front() == L"龍" && candidates.GetSelectedIndex() == 0 && range.text == L"龍",
        "Kanken order continuation rebuilds display rows and retains the new logical first candidate");

    candidates.SetCandidates(KankenCandidates());
    check(key(VK_UP) && range.text == L"\U0001F600" && key(VK_DOWN) && range.text == L"警察" &&
        candidates.GetPageStart() == 0 && key(VK_UP) && range.text == L"\U0001F600" && candidates.GetPageStart() == 9,
        "Kanken order arrows wrap in display order in both directions");
    check(key(VK_NEXT) && range.text == L"警察" && candidates.GetPageStart() == 0 &&
        key(VK_PRIOR) && range.text == L"日本" && candidates.GetPageStart() == 9 && candidates.GetSelectedDisplayOffset() == 0,
        "Kanken order page keys wrap to the first row of each page");
    check(key('9') && candidates.IsVisible() && range.text == L"日本" && composition.endCount == 0,
        "Kanken order number beyond the partial page leaves selection active");
    check(key('2') && !candidates.IsVisible() && range.text == L"明日" && service->m_lastCommittedText == L"明日" &&
        composition.endCount == 1,
        "Kanken order number key commits the displayed row on the second page");

    composition.endCount = 0;
    service->m_pComposition = &composition;
    service->m_bunsetsuList = {{L"てすと", {L"試験"}, 0}, {L"かんじ", KankenCandidates(), 0}};
    service->m_focusedBunsetsu = 1;
    service->RepaintBunsetsu(&input);
    RerankKankenCandidates(*service);
    check(windowTitle() == L"GIME_CANDS|15|0" + rerankedRows + header && range.text == L"試験龍",
        "Kanken order focused clause also refreshes its sorted rows after continuation ranking");
    service->m_bunsetsuList[1].selected = 6;
    service->RepaintBunsetsu(&input);
    check(candidates.GetSelectedIndex() == 6 && candidates.GetSelectedDisplayOffset() == 0 && range.text == L"試験日本" &&
        key(VK_DOWN) && service->m_bunsetsuList[1].selected == 2 && range.text == L"試験明日",
        "Kanken order clause repaint and arrows map display rows to logical clause choices");
    check(key('3') && service->m_lastCommittedText == L"試験警察" && range.text == L"試験警察" &&
        !service->InBunsetsuMode() && composition.endCount == 1,
        "Kanken order clause number commits the entire joined composition");

    composition.endCount = 0;
    service->m_pComposition = &composition;
    service->m_predictionActive = true;
    service->m_compositionConverted = false;
    service->m_romajiBuffer = L"se";
    service->m_predictionWords = {L"精度", L"制度", L"正"};
    service->m_predictionReadings = {L"せいど", L"せいどこうじょう", L"せい"};
    candidates.SetCandidates(service->m_predictionWords);
    candidates.SetPredictionLabel(false);
    candidates.ShowAt({20, 20});
    range.text = L"せ";
    service->HandleContextPrediction(new PendingContextPrediction{service->m_predictionSeq, L"se",
        service->m_predictionWords, service->m_predictionReadings, L"変換", L"", {0, 2, 1}});
    check(windowTitle() == L"GIME_CANDS|3|0|精度|正|制度|文脈からの予測 · Tab / ↓ で選択" && range.text == L"せ" &&
        !service->m_compositionConverted, "Kanken order prediction redisplay selects the recommendation without adopting automatically");
    check(key(VK_DOWN) && candidates.GetSelectedIndex() == 0 && range.text == L"精度" && service->m_lastReading == L"せいど" &&
        key(VK_UP) && candidates.GetSelectedIndex() == 2 && range.text == L"制度" && service->m_lastReading == L"せいどこうじょう",
        "Kanken order prediction arrows adopt and navigate with the matching logical reading");
    check(key('2') && range.text == L"正" && service->m_lastCommittedText == L"正" &&
        service->m_lastCommittedReading == L"せい" && composition.endCount == 1,
        "Kanken order prediction number commits the displayed word and its matching reading");

    composition.endCount = 0;
    service->m_pComposition = &composition;
    service->m_predictionActive = true;
    service->m_compositionConverted = false;
    service->m_romajiBuffer = L"se";
    service->m_predictionWords = {L"精度", L"正"};
    service->m_predictionReadings = {L"せいど", L"せい"};
    candidates.SetCandidates(service->m_predictionWords);
    candidates.ShowAt({20, 20});
    range.text = L"せ";
    check(candidates.IsVisible() && key('1') && service->m_romajiBuffer == L"se1" &&
        range.text == L"せ１" && !service->m_compositionConverted && composition.endCount == 0,
        "Kanken order prediction before adoption keeps the number in the reading");

    service->m_pComposition = nullptr;
    service->m_pCandWnd = nullptr;
    service->Release();
}

static void TestFixedCandidates(int& total, int& failed)
{
    for (bool clauses : {false, true})
    for (bool manual : {false, true})
    {
        InputContext input;
        input.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->m_pComposition = &composition;
        service->m_pCandWnd = &candidates;
        service->InitMessageWindow();
        service->TrackPredictionContext(&input);
        bool ok = SUCCEEDED(candidates.Create());
        service->m_docContext = L"変換〔入力位置〕を改善したい。";
        service->m_docVocab[L"せいど"] = L"制度";
        service->m_romajiBuffer = clauses ? L"seidowo" : L"seido";
        service->TryConvertAsync(&input);
        const auto initial = candidates.GetCandidates();
        const auto expected = clauses ? L"精度を" : L"精度";
        ok = ok && candidates.IsVisible() && service->InBunsetsuMode() == clauses &&
            candidates.GetSelected() == expected && range.text == expected && initial.size() >= 2 &&
            !service->m_wordContext && !service->m_clauseContext;
        auto proposal = initial;
        if (proposal.size() >= 2) std::swap(proposal[0], proposal[1]);
        const auto writes = range.writes;
        if (clauses)
        {
            auto* reply = new PendingBunsetsuDebertaReorderRequest(service, &input, service->m_bunsetsuDebertaSeq);
            reply->rankingMethod = L"confirmed_context";
            reply->readings = {L"せいどを"};
            reply->snapshotCands = {initial};
            reply->permutedCands = {proposal};
            service->HandleBunsetsuDebertaReorderDone(reply);
        }
        else
        {
            auto* reply = new PendingDebertaReorderRequest(service, &input, L"せいど", L"変換", L"",
                initial, initial.size(), service->m_debertaSeq);
            reply->rankingMethod = L"confirmed_context";
            reply->permutedPrefix = proposal;
            service->HandleDebertaReorderDone(reply);
        }
        auto* result = new PendingContinuationRanking;
        result->seq = service->m_continuationSeq;
        result->started = GetTickCount64();
        result->context = &input;
        result->document = service->m_docContext;
        result->buffer = service->m_romajiBuffer;
        result->reading = service->m_lastReading;
        result->bunsetsu = clauses;
        result->readings = {clauses ? L"せいどを" : L"せいど"};
        result->snapshot = {initial};
        result->result = {proposal};
        service->HandleContinuationRanking(result);
        ok = ok && range.writes == writes && range.text == expected && candidates.GetCandidates() == initial &&
            candidates.GetSelectedIndex() == 0 && (!clauses || bunsetsu::JoinSelected(service->m_bunsetsuList) == expected);
        BOOL eaten = FALSE;
        if (manual)
        {
            service->OnKeyDown(&input, VK_DOWN, 0, &eaten);
            ok = ok && eaten && candidates.GetSelectedIndex() != 0 && range.text != expected &&
                range.text == candidates.GetSelected();
        }
        const auto selected = range.text;
        service->OnKeyDown(&input, VK_RETURN, 0, &eaten);
        ok = ok && eaten && service->m_lastCommittedText == selected && composition.endCount == 1;
        ++total; failed += !ok;
        std::printf("%s fixed conversion ignores late proposals and commits visible selection clauses=%d manual=%d\n",
            ok ? "PASS" : "FAIL", clauses, manual);
        service->UninitMessageWindow();
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
        candidates.Destroy();
    }

    CCandidateWindow candidates;
    auto* service = new CTextService();
    service->m_pCandWnd = &candidates;
    service->m_predictionActive = true;
    service->m_romajiBuffer = L"se";
    service->m_predictionWords = {L"制度", L"正", L"精度"};
    service->m_predictionReadings = {L"せいど", L"せい", L"せいどこうじょう"};
    candidates.Create();
    candidates.SetCandidates(service->m_predictionWords);
    candidates.ShowAt({20, 20});
    service->HandleContextPrediction(new PendingContextPrediction{service->m_predictionSeq, L"se",
        service->m_predictionWords, service->m_predictionReadings, L"変換", L"", {2, 0, 1}});
    const bool ok = candidates.GetSelected() == L"制度" && !service->m_compositionConverted &&
        candidates.GetCandidates() == std::vector<std::wstring>{L"制度", L"精度", L"正"} &&
        service->m_predictionReadings == std::vector<std::wstring>{L"せいど", L"せいどこうじょう", L"せい"};
    ++total; failed += !ok;
    std::printf("%s prediction retains the first word and its reading when ranking alternatives\n", ok ? "PASS" : "FAIL");
    service->m_pCandWnd = nullptr;
    service->Release();
    candidates.Destroy();
}

static void TestJoinedExclusion(int& total, int& failed)
{
    wchar_t temp[MAX_PATH]{}, guid[40]{};
    GUID id{};
    const auto size = GetTempPathW(MAX_PATH, temp);
    const bool unique = size && size < MAX_PATH && SUCCEEDED(CoCreateGuid(&id)) && StringFromGUID2(id, guid, 40);
    const auto directory = std::wstring(temp) + L"GenerativeIME-joined-" + guid;
    if (!unique || !CreateDirectoryW(directory.c_str(), nullptr))
    {
        ++total; ++failed;
        std::puts("FAIL joined exclusion temporary store");
        return;
    }
    LearningStore writer(directory), reader(directory);
    const std::wstring reading = L"かいぎのしりょう", surface = L"会議の資料";
    BYTE original[256]{};
    const bool saved = GetKeyboardState(original) != FALSE;
    enum class Step { Learn, Exclude, Reenter, Choose };
    for (Step step : {Step::Learn, Step::Exclude, Step::Reenter, Step::Choose})
    {
        InputContext input;
        input.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->m_pComposition = &composition;
        service->m_pCandWnd = &candidates;
        service->m_pLearning = step == Step::Learn || step == Step::Exclude ? &writer : &reader;
        service->m_imeMode = ImeMode::Hiragana;
        service->TrackPredictionContext(&input);
        bool ok = saved && SUCCEEDED(service->InitMessageWindow()) && SUCCEEDED(candidates.Create());
        auto press = [&](WPARAM key, bool shift = false) {
            BYTE state[256]{};
            if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
            BOOL eaten = FALSE;
            return SetKeyboardState(state) && SUCCEEDED(service->OnKeyDown(&input, key, 0, &eaten)) && eaten;
        };
        for (auto key : std::wstring(L"KAIGINOSIRYOU")) ok = ok && press(key);
        ok = ok && press(VK_SPACE);
        const auto& parts = service->m_bunsetsuList;
        const bool intact = parts.size() == 2 && parts[0].reading == L"かいぎの" && parts[1].reading == L"しりょう";
        if (step == Step::Learn)
            ok = ok && intact && range.text == surface && press(VK_RETURN) && reader.GetFav(reading) == surface;
        else if (step == Step::Exclude)
            ok = ok && parts.empty() && range.text == surface && press(VK_DELETE, true) &&
                reader.IsBlacklisted(reading, surface) && !reader.IsBoundaryBlacklisted(reading, {4});
        else
        {
            const auto alternative = range.text;
            ok = ok && intact && !alternative.empty() && alternative != surface &&
                alternative == bunsetsu::JoinSelected(parts) && reader.IsBlacklisted(reading, surface);
            if (step == Step::Choose)
            {
                ok = ok && press(VK_RIGHT);
                if (ok)
                {
                    const auto limit = candidates.GetCandidates().size();
                    for (size_t i = 0; i < limit && range.text != surface; ++i) ok = ok && press(VK_SPACE);
                    ok = ok && range.text == surface && press(VK_LEFT) && range.text == surface;
                }
            }
            const auto expected = step == Step::Choose ? surface : alternative;
            ok = ok && press(VK_RETURN) && composition.endCount == 1 && range.text == expected &&
                service->m_lastCommittedText == expected && writer.IsBlacklisted(reading, surface);
            if (step == Step::Reenter) ok = ok && SUCCEEDED(writer.ForgetReading(reading));
        }
        if (saved) SetKeyboardState(original);
        ++total; failed += !ok;
        std::printf("%s joined exclusion step=%d\n", ok ? "PASS" : "FAIL", static_cast<int>(step));
        service->UninitMessageWindow();
        service->m_pLearning = nullptr;
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
    }
    for (bool continuation : {false, true})
    {
        InputContext input;
        input.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pComposition = &composition;
        service->m_pCandWnd = &candidates;
        service->m_pLearning = &reader;
        service->TrackPredictionContext(&input);
        bool ok = SUCCEEDED(candidates.Create());
        service->EnterBunsetsuMode({{L"あめの", {L"雨の"}}, {L"はし", {L"箸", L"橋", L"端"}}}, &input);
        ok = ok && range.text == L"雨の箸" && SUCCEEDED(writer.Blacklist(L"あめのはし", L"雨の橋"));
        const auto& parts = service->m_bunsetsuList;
        const std::vector<std::wstring> readings = {parts[0].reading, parts[1].reading};
        const std::vector<std::vector<std::wstring>> snapshot = {parts[0].candidates, parts[1].candidates};
        const std::vector<std::vector<std::wstring>> ranked = {{}, {L"橋", L"端", L"箸"}};
        if (continuation)
        {
            auto* reply = new PendingContinuationRanking;
            reply->seq = service->m_continuationSeq;
            reply->started = GetTickCount64();
            reply->context = &input;
            reply->document = service->m_docContext;
            reply->buffer = service->m_romajiBuffer;
            reply->reading = service->m_lastReading;
            reply->bunsetsu = true;
            reply->readings = readings;
            reply->snapshot = snapshot;
            reply->result = ranked;
            service->HandleContinuationRanking(reply);
        }
        else
        {
            auto* reply = new PendingBunsetsuDebertaReorderRequest(service, &input, service->m_bunsetsuDebertaSeq);
            reply->rankingMethod = L"confirmed_context";
            reply->preserveContext = true;
            reply->readings = readings;
            reply->snapshotCands = snapshot;
            reply->permutedCands = ranked;
            service->HandleBunsetsuDebertaReorderDone(reply);
        }
        ok = ok && range.text == L"雨の端" && bunsetsu::JoinSelected(parts) == range.text &&
            !reader.IsBlacklisted(L"はし", L"橋");
        ++total; failed += !ok;
        std::printf("%s joined exclusion after async ranking continuation=%d\n", ok ? "PASS" : "FAIL", continuation);
        service->m_pLearning = nullptr;
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
    }
    for (auto file : {L"learning.txt", L"blacklist.txt", L"boundary_blacklist.txt"})
        DeleteFileW((directory + L"\\" + file).c_str());
    RemoveDirectoryW(directory.c_str());
}

static void TestPredictionExclusion(int& total, int& failed)
{
    enum class Next { Enter, Continue, Select };
    BYTE original[256]{};
    const bool saved = GetKeyboardState(original) != FALSE;
    for (bool multiple : {false, true})
    for (bool adopted : {false, true})
    for (auto next : {Next::Enter, Next::Continue, Next::Select})
    {
        if (!multiple && next == Next::Select) continue;
        InputContext input;
        input.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        LearningStore store, observer;
        auto* service = new CTextService();
        service->m_pComposition = &composition;
        service->m_pCandWnd = &candidates;
        service->m_pLearning = &store;
        service->TrackPredictionContext(&input);
        service->m_imeMode = ImeMode::Hiragana;
        service->m_romajiBuffer = L"kai";
        range.text = L"かい";
        const auto id = std::to_wstring(total);
        const auto firstReading = L"かいぎ" + id;
        const auto secondReading = L"かいしゃ" + id;
        service->m_predictionActive = true;
        service->m_predictionReadings = {firstReading};
        service->m_predictionWords = {L"会議"};
        if (multiple)
        {
            service->m_predictionReadings.push_back(secondReading);
            service->m_predictionWords.push_back(L"会社");
        }
        bool ok = SUCCEEDED(candidates.Create());
        candidates.SetCandidates(service->m_predictionWords);
        candidates.SetPredictionLabel(false);
        candidates.ShowAt({20, 20});
        auto press = [&](WPARAM key, bool shift = false) {
            BYTE state[256]{};
            if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
            BOOL eaten = FALSE;
            return saved && SetKeyboardState(state) &&
                SUCCEEDED(service->OnKeyDown(&input, key, 0, &eaten)) && eaten;
        };
        if (adopted) ok = ok && press(VK_DOWN) && range.text == L"会議";
        ok = ok && press(VK_DELETE, true) && observer.IsBlacklisted(firstReading, L"会議") &&
            range.text == L"かい" && !service->m_compositionConverted && service->m_lastReading.empty() &&
            candidates.IsVisible() == multiple && service->m_predictionActive == multiple &&
            candidates.GetCandidates().size() == (multiple ? 1u : 0u) && composition.endCount == 0;
        if (next == Next::Continue)
            ok = ok && press('A') && range.text == L"かいあ" && composition.endCount == 0;
        if (next == Next::Select)
            ok = ok && press(VK_DOWN) && range.text == L"会社" && service->m_lastReading == secondReading;
        const std::wstring expected = next == Next::Select ? L"会社" : next == Next::Continue ? L"かいあ" : L"かい";
        ok = ok && press(VK_RETURN) && range.text == expected && service->m_lastCommittedText == expected &&
            composition.endCount == 1 && observer.GetFav(secondReading) == (next == Next::Select ? L"会社" : L"");
        if (saved) SetKeyboardState(original);
        ++total;
        failed += !ok;
        std::printf("%s prediction exclusion multiple=%d adopted=%d next=%d\n",
                    ok ? "PASS" : "FAIL", multiple, adopted, static_cast<int>(next));
        service->m_pLearning = nullptr;
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
    }
}

static void TestResizeCommit(int& total, int& failed)
{
    BYTE original[256]{};
    const bool saved = GetKeyboardState(original) != FALSE;
    enum class Path { SplitWhole, GrowBack, EditReading, Reopen };
    for (Path scenario : {Path::SplitWhole, Path::GrowBack, Path::EditReading, Path::Reopen})
    {
        InputContext input;
        input.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->TrackPredictionContext(&input);
        service->m_romajiBuffer = L"kaigi";
        service->m_lastReading = L"かいぎ";
        const auto press = [&](WPARAM vk, bool shift = false)
        {
            BYTE state[256]{};
            if (shift) state[VK_SHIFT] = state[VK_LSHIFT] = 0x80;
            BOOL claimed = FALSE, eaten = FALSE;
            return saved && SetKeyboardState(state) &&
                SUCCEEDED(service->OnTestKeyDown(&input, vk, 0, &claimed)) && claimed &&
                SUCCEEDED(service->OnKeyDown(&input, vk, 0, &eaten)) && eaten;
        };
        bool ok = SUCCEEDED(candidates.Create());
        if (scenario == Path::SplitWhole)
        {
            candidates.SetCandidates({L"会議", L"懐疑"});
            candidates.ShowAt({20, 20});
            service->ApplyCandidateSelection(&input);
        }
        else
        {
            service->m_bunsetsuList = {{L"かいぎ", {L"会議", L"懐疑"}, 0}};
            service->RepaintBunsetsu(&input);
        }
        ok = ok && press(VK_SPACE) && range.text == L"懐疑" && press(VK_LEFT, true) &&
            service->m_bunsetsuList.size() == 2 && service->m_lastReading == L"かい";
        if (scenario == Path::GrowBack)
            ok = ok && press(VK_RIGHT, true) && service->m_bunsetsuList.size() == 1 &&
                service->m_lastReading == L"かいぎ";
        if (scenario == Path::EditReading)
        {
            ok = ok && press(VK_BACK) && !service->InBunsetsuMode() && range.text == L"かい";
        }
        if (scenario == Path::EditReading || scenario == Path::Reopen)
            service->InitMessageWindow();
        if (scenario == Path::Reopen) candidates.Hide();
        const auto before = candidates.GetSelected();
        ok = ok && press(VK_SPACE) && candidates.IsVisible();
        if (scenario == Path::Reopen)
            ok = ok && candidates.GetSelected() == before && service->m_lastReading == L"かい";
        if (scenario == Path::EditReading || scenario == Path::Reopen) ok = ok && press(VK_SPACE);
        const auto selected = candidates.GetSelected();
        const bool split = scenario == Path::SplitWhole || scenario == Path::Reopen;
        if (scenario != Path::EditReading) ok = ok && selected != before;
        ok = ok && (!split || service->m_bunsetsuList.size() == 2);
        const auto expected = selected + (ok && split
            ? service->m_bunsetsuList[1].Selected() : std::wstring{});
        ok = ok && !selected.empty() && expected != L"懐疑" && range.text == expected &&
            press(VK_RETURN) && range.text == expected && service->m_lastCommittedText == expected &&
            composition.endCount == 1 && !service->InBunsetsuMode();
        if (saved) SetKeyboardState(original);
        ++total;
        failed += !ok;
        std::printf("%s resize and reselect commits the displayed text (scenario %d)\n", ok ? "PASS" : "FAIL", static_cast<int>(scenario));
        if (scenario == Path::EditReading || scenario == Path::Reopen)
            service->UninitMessageWindow();
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
    }
}

struct ConversionProfile
{
    long long micros = 0;
    std::vector<size_t> boundaries;
};

static std::pair<std::wstring, bool> InitialCandidate(InputContext& input, const std::wstring& keys,
    const std::wstring& expected = {}, bool* reachable = nullptr, ConversionProfile* profile = nullptr,
    LearningStore* learning = nullptr)
{
    CCandidateWindow candidates;
    Composition composition;
    auto* service = new CTextService();
    service->m_pLearning = learning;
    service->m_pCandWnd = &candidates;
    service->m_pComposition = &composition;
    service->InitMessageWindow();
    service->m_romajiBuffer = keys;
    const auto start = std::chrono::steady_clock::now();
    service->TryConvertAsync(&input);
    if (profile)
    {
        profile->micros = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
        size_t offset = 0;
        if (service->InBunsetsuMode())
            for (const auto& part : service->m_bunsetsuList)
            {
                if (offset) profile->boundaries.push_back(offset);
                offset += part.reading.size();
            }
    }
    const auto shown = service->InBunsetsuMode() ?
        bunsetsu::JoinSelected(service->m_bunsetsuList) : candidates.GetSelected();
    if (reachable)
    {
        // Several clause boundaries can match the same prefix. Greedy matching
        // would incorrectly count some available spellings as absent.
        std::vector<bool> offsets(expected.size() + 1);
        offsets[0] = true;
        auto advance = [&](const std::vector<std::wstring>& choices)
        {
            std::vector<bool> next(offsets.size());
            for (size_t i = 0; i < offsets.size(); ++i)
                if (offsets[i])
                    for (const auto& word : choices)
                        if (!word.empty() && expected.compare(i, word.size(), word) == 0)
                            next[i + word.size()] = true;
            offsets.swap(next);
        };
        if (service->InBunsetsuMode())
        {
            for (const auto& part : service->m_bunsetsuList)
                if (part.candidates.empty()) advance({part.reading});
                else advance(part.candidates);
        }
        else advance(candidates.GetCandidates());
        *reachable = offsets.back();
    }
    const bool intact = service->m_lastCommittedText.empty() &&
        composition.endCount == 0 && service->m_romajiBuffer == keys;
    service->UninitMessageWindow();
    service->m_pLearning = nullptr;
    service->m_pCandWnd = nullptr;
    service->m_pComposition = nullptr;
    service->Release();
    return {shown, intact};
}

static int SampleInput(bool coverage = false, bool profile = false, bool replay = false)
{
    if (!std::setlocale(LC_ALL, ".UTF8")) return 2;
    InputContext input;
    LearningStore writer, reader;
    std::string line;
    while (std::getline(std::cin, line))
    {
        std::wstring expected;
        if (coverage)
        {
            const auto tab = line.find('\t');
            if (tab == std::string::npos || line.size() > 2048) return 2;
            const auto bytes = line.substr(tab + 1);
            expected.resize(bytes.size());
            const int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(),
                static_cast<int>(bytes.size()), expected.data(), static_cast<int>(expected.size()));
            if (n <= 0) return 2;
            expected.resize(n);
            line.resize(tab);
        }
        if (line.empty() || line.size() > 256 ||
            line.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") != std::string::npos) return 2;
        const std::wstring keys(line.begin(), line.end());
        const auto kana = romaji::Convert(keys);
        if (!kana.remaining.empty()) return 2;
        bool reachable = false;
        ConversionProfile metrics;
        const auto [shown, intact] = InitialCandidate(input, keys, expected, coverage ? &reachable : nullptr,
            profile ? &metrics : nullptr);
        if (!intact) return 3;
        if (replay)
        {
            const AppContext source{L"editor.exe", L"Editor", L""};
            const AppContext target{L"notes.exe", L"Notes", L""};
            if (FAILED(writer.Record(kana.hira, expected, source)) ||
                reader.GetFav(kana.hira, target) != expected) return 4;
            const auto [again, valid] = InitialCandidate(input, keys, {}, nullptr, nullptr, &reader);
            if (!valid) return 5;
            std::printf("%ls\t%d\t%d\n", kana.hira.c_str(), shown == expected, again == expected);
            continue;
        }
        std::printf("%ls\t%ls", kana.hira.c_str(), shown.c_str());
        if (coverage) std::printf("\t%d", reachable);
        if (profile)
        {
            std::printf("\t%lld\t", metrics.micros);
            for (auto b : metrics.boundaries) std::printf("%zu,", b);
        }
        std::printf("\n");
    }
    return std::cin.bad() ? 2 : 0;
}

static int Run()
{
    InputContext input;
    const wchar_t* expected[] = {L"かいぎ", L"カイギ", L"ｶｲｷﾞ", L"ｋａｉｇｉ", L"kaigi"};
    int total = 0, failed = 0;
    TestCandidatePlacement(total, failed);
    TestKankenOrder(total, failed);
    TestResizeCommit(total, failed);
    TestPredictionExclusion(total, failed);
    // EQ: raw input, whole-reading candidate, and multi-clause candidates.
    // ST: each F6-F10 form followed by Enter or the implicit commit handler.
    for (int mode = 0; mode < 3; ++mode)
    for (int key = 0; key < 5; ++key)
    for (bool implicit : {false, true})
    {
        Composition composition;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->m_pComposition = &composition;
        service->m_pCandWnd = &candidates;
        service->m_romajiBuffer = L"kaigi";
        service->m_lastReading = L"かいぎ";
        candidates.SetCandidates({L"会議", L"懐疑"});
        service->m_compositionConverted = mode != 0;
        if (mode == 2)
        {
            service->m_bunsetsuList = {{L"かい", {L"会", L"貝"}, 1}, {L"ぎ", {L"議"}, 0}};
            service->m_focusedBunsetsu = 1;
        }
        BOOL eaten = FALSE;
        auto* wholeReply = new PendingDebertaReorderRequest(service, nullptr,
            L"かいぎ", L"", L"", {L"会議", L"懐疑"}, 2, service->m_debertaSeq);
        wholeReply->permutedPrefix = {L"懐疑", L"会議"};
        auto* clauseReply = new PendingBunsetsuDebertaReorderRequest(service, nullptr, service->m_bunsetsuDebertaSeq);
        clauseReply->readings = {L"かい", L"ぎ"};
        clauseReply->permutedCands = {{L"貝", L"会"}, {L"議"}};
        service->OnKeyDown(&input, VK_F6 + key, 0, &eaten);
        bool ok = eaten && !service->InBunsetsuMode();
        ok = ok && service->m_fkeyConvertedText == expected[key];
        // ER: results queued before the F-key must not restore old candidates.
        service->HandleDebertaReorderDone(wholeReply);
        service->HandleBunsetsuDebertaReorderDone(clauseReply);
        ok = ok && !service->InBunsetsuMode() && service->m_fkeyConvertedText == expected[key];
        if (implicit) ok = service->CommitConvertedIfAny(nullptr) && ok;
        else service->OnKeyDown(&input, VK_RETURN, 0, &eaten);
        ok = ok && service->m_lastCommittedText == expected[key];
        ok = ok && service->m_romajiBuffer.empty() && !service->m_compositionConverted;
        ++total;
        if (!ok) ++failed;
        std::printf("%s mode=%d F%d commit=%s\n", ok ? "PASS" : "FAIL", mode, key + 6, implicit ? "implicit" : "Enter");
        service->m_pComposition = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
    }
    {
        auto parts = bunsetsu::GroupIntoBunsetsu({{L"せいど", {L"制度", L"精度"}}, {L"を", {L"を"}}},
            *MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        const bool ok = parts.size() == 1 && ClauseCompound(L"変換", parts.front()) == L"精度を";
        ++total; failed += !ok;
        std::printf("%s grouped noun with particle retains compound evidence\n", ok ? "PASS" : "FAIL");
    }
    {
        InputContext host;
        host.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        candidates.Create();
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->InitMessageWindow();
        service->TrackPredictionContext(&host);
        service->m_docContext = L"変換〔入力位置〕を改善したい。";
        service->m_docVocab[L"せいど"] = L"制度";
        service->m_romajiBuffer = L"seido";
        service->TryConvertAsync(&host);
        MSG reply{};
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !received)
        {
            if (PeekMessageW(&reply, service->m_hwndMsg, WM_DEBERTA_REORDER_DONE, WM_DEBERTA_REORDER_DONE, PM_REMOVE))
            {
                DispatchMessageW(&reply);
                received = true;
            }
            else Sleep(1);
        }
        const bool ok = received && candidates.GetSelected() == L"精度" && range.text == L"精度";
        ++total; failed += !ok;
        std::printf("%s document homophone yields to adjacent compound\n", ok ? "PASS" : "FAIL");
        service->m_docContext = L"別の環境にコードを〔入力位置〕する。";
        service->m_lastReading = L"いしょく";
        candidates.SetCandidates({L"移植", L"異色"});
        const auto beforeContinuation = service->m_continuationSeq;
        service->StartDebertaReorderAsync(&host, L"いしょく", candidates.GetCandidates(), 2);
        const auto guardDeadline = GetTickCount64() + 5000;
        bool guarded = false;
        while (GetTickCount64() < guardDeadline && !guarded)
        {
            if (PeekMessageW(&reply, service->m_hwndMsg, WM_DEBERTA_REORDER_DONE, WM_DEBERTA_REORDER_DONE, PM_REMOVE))
            {
                DispatchMessageW(&reply);
                guarded = true;
            }
            else Sleep(1);
        }
        guarded = guarded && service->m_continuationSeq == beforeContinuation &&
            candidates.GetSelected() == L"移植";
        ++total; failed += !guarded;
        std::printf("%s protected verb cannot be overwritten by a prefix-only worker\n", guarded ? "PASS" : "FAIL");
        service->StartDebertaReorderAsync(&host, L"しりょう", {L"資料", L"死霊"}, 2, L"会議で配る", L"を印刷する。");
        auto mailbox = service->m_reorderMailbox;
        service->UninitMessageWindow();
        const auto drained = GetTickCount64() + 5000;
        while (mailbox.use_count() > 1 && GetTickCount64() < drained) Sleep(1);
        const bool closed = mailbox.use_count() == 1 && !mailbox->receiver && !service->m_wordContext;
        ++total; failed += !closed;
        std::printf("%s closed edit context cannot receive a late ranking\n", closed ? "PASS" : "FAIL");
        service->m_pComposition = nullptr; service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    {
        LearningStore writer, reader;
        CCandidateWindow candidates;
        Composition composition;
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->m_pLearning = &reader;
        service->InitMessageWindow();
        const AppContext editor{L"editor.exe", L"Editor", L""};
        bool ok = SUCCEEDED(writer.Blacklist(L"せいど", L"制度"));
        service->m_docVocab[L"せいど"] = L"制度";
        service->m_romajiBuffer = L"seido";
        service->TryConvertAsync(&input);
        const auto shown = candidates.GetCandidates();
        ok = ok && !shown.empty() && std::find(shown.begin(), shown.end(), L"制度") == shown.end();
        ++total; failed += !ok;
        std::printf("%s document suggestions respect a shared exclusion\n", ok ? "PASS" : "FAIL");

        ok = SUCCEEDED(writer.Record(L"せいど", L"精度", editor));
        auto grouped = bunsetsu::GroupIntoBunsetsu({{L"せいど", {L"制度", L"精度"}}, {L"を", {L"を"}}},
            *MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        service->EnterBunsetsuMode(grouped, nullptr);
        const auto& first = service->m_bunsetsuList.front();
        ok = ok && first.Selected() == L"精度を" && ClauseFavorite(&reader, first, {}) == L"精度を" &&
            std::find(first.candidates.begin(), first.candidates.end(), L"制度を") == first.candidates.end();
        ++total; failed += !ok;
        std::printf("%s noun favorite and exclusion survive particle grouping\n", ok ? "PASS" : "FAIL");
        service->ResizeFocusedBunsetsu(-1, nullptr);
        const auto& split = service->m_bunsetsuList.front();
        ok = split.reading == L"せいど" && split.Selected() == L"精度" &&
            std::find(split.candidates.begin(), split.candidates.end(), L"制度") == split.candidates.end();
        ++total; failed += !ok;
        std::printf("%s shrinking a clause respects another editor's selection and exclusion\n", ok ? "PASS" : "FAIL");

        service->ResizeFocusedBunsetsu(+1, nullptr);
        const auto learnedParticle = [&](const std::wstring& suffix) {
            const auto& clause = service->m_bunsetsuList.front();
            return clause.contentLength == 3 && clause.Selected() == L"精度" + suffix &&
                std::find(clause.candidates.begin(), clause.candidates.end(), L"制度" + suffix) == clause.candidates.end();
        };
        ok = learnedParticle(L"を");
        ++total; failed += !ok;
        std::printf("%s growing a clause restores noun learning with a particle\n", ok ? "PASS" : "FAIL");
        service->EnterBunsetsuMode({{L"せいどとは", {L"制度とは"}}}, nullptr);
        service->ResizeFocusedBunsetsu(-1, nullptr);
        ok = learnedParticle(L"と");
        ++total; failed += !ok;
        std::printf("%s shrinking with a remaining particle keeps noun learning\n", ok ? "PASS" : "FAIL");

        for (bool grow : {true, false})
        {
            if (grow) service->EnterBunsetsuMode({{L"へんかんせいど", {L"変換精度"}}, {L"を", {L"を"}}}, nullptr);
            else service->EnterBunsetsuMode({{L"へんかんせいどとは", {L"変換精度とは"}}}, nullptr);
            service->ResizeFocusedBunsetsu(grow ? 1 : -1, nullptr);
            const auto& compound = service->m_bunsetsuList.front();
            const std::wstring suffix = grow ? L"を" : L"と";
            ok = compound.Selected() == L"変換精度" + suffix &&
                 std::find(compound.candidates.begin(), compound.candidates.end(), L"変換制度" + suffix) ==
                    compound.candidates.end();
            ++total; failed += !ok;
            std::printf("%s compound keeps constituent exclusions on resize grow=%d\n", ok ? "PASS" : "FAIL", grow);
        }
        auto homophones = bunsetsu::SplitMecab(L"こうしょうを", *MecabAnalyzer::GetGlobal(), SkkDictionary::GetGlobal());
        ok = homophones.size() == 2 && homophones.front().candidates.size() > 15;
        if (ok)
        {
            const auto deep = homophones.front().candidates[15];
            ok = SUCCEEDED(writer.Record(L"こうしょう", deep, editor));
            service->EnterBunsetsuMode({homophones.front(), homophones.back()}, nullptr);
            service->ResizeFocusedBunsetsu(+1, nullptr);
            ok = ok && service->m_bunsetsuList.front().Selected() == deep + L"を";
        }
        ++total; failed += !ok;
        std::printf("%s resize ranks learned homophones before truncation\n", ok ? "PASS" : "FAIL");
        ok = SUCCEEDED(writer.Record(L"さんどろーね", L"サンドローネ", editor));
        service->EnterBunsetsuMode({{L"さんどろーね", {L"サンドローネ"}}, {L"を", {L"を"}}}, nullptr);
        service->ResizeFocusedBunsetsu(+1, nullptr);
        ok = ok && service->m_bunsetsuList.front().Selected() == L"サンドローネを";
        ++total; failed += !ok;
        std::printf("%s resize preserves a learned multi-morpheme name\n", ok ? "PASS" : "FAIL");

        service->LeaveBunsetsuMode();
        ok = SUCCEEDED(candidates.Create()) && SUCCEEDED(writer.BlacklistBoundary(L"にもどすと", {1}));
        service->m_romajiBuffer = L"nimodosuto";
        service->TryConvertAsync(&input);
        std::wstring joined;
        for (const auto& b : service->m_bunsetsuList) joined += b.reading;
        ok = ok && joined == L"にもどすと" && service->m_bunsetsuList.front().reading != L"に";
        ++total; failed += !ok;
        std::printf("%s rejected particle boundary stays out on reentry\n", ok ? "PASS" : "FAIL");
        ok = service->m_bunsetsuList.size() == 1 && bunsetsu::JoinSelected(service->m_bunsetsuList) == L"に戻すと";
        ++total; failed += !ok;
        std::printf("%s merging rejected clauses retains converted spelling\n", ok ? "PASS" : "FAIL");

        BYTE original[256]{}, shift[256]{};
        shift[VK_SHIFT] = shift[VK_LSHIFT] = 0x80;
        BOOL eaten = FALSE;
        const bool saved = GetKeyboardState(original) != FALSE;
        ok = saved && SetKeyboardState(shift) && SUCCEEDED(service->OnKeyDown(&input, VK_DELETE, 0, &eaten)) && eaten;
        if (saved) SetKeyboardState(original);
        LearningStore reopened;
        ok = ok && !service->InBunsetsuMode() && reopened.IsBoundaryBlacklisted(L"にもどすと", {}) &&
            reopened.IsBoundaryBlacklisted(L"にもどすと", {1});
        service->m_romajiBuffer = L"nimodosuto";
        service->TryConvertAsync(&input);
        ok = ok && service->m_bunsetsuList.size() == 2 && service->m_bunsetsuList.front().reading != L"に" &&
            service->m_bunsetsuList.front().reading + service->m_bunsetsuList.back().reading == L"にもどすと";
        ++total; failed += !ok;
        std::printf("%s Shift+Delete on a merged clause persists and finds another split\n", ok ? "PASS" : "FAIL");

        service->LeaveBunsetsuMode();
        service->m_docVocab[L"にもどすと"] = L"除外語";
        service->m_imeMode = ImeMode::Hiragana;
        service->m_romajiBuffer = L"nimodo";
        service->UpdatePrediction(&input);
        eaten = FALSE;
        ok = service->m_predictionActive && candidates.GetSelected() == L"除外語" &&
            saved && SetKeyboardState(shift) && SUCCEEDED(service->OnKeyDown(&input, VK_DELETE, 0, &eaten)) && eaten;
        if (saved) SetKeyboardState(original);
        ok = ok && writer.IsBlacklisted(L"にもどすと", L"除外語");
        ++total; failed += !ok;
        std::printf("%s unvisited prediction stores the full reading on Shift+Delete\n", ok ? "PASS" : "FAIL");
        service->UpdatePrediction(&input);
        const auto& words = service->m_predictionWords;
        ok = std::find(words.begin(), words.end(), L"除外語") == words.end();
        service->m_romajiBuffer = L"nimodosuto";
        service->TryConvertAsync(&input);
        ok = ok && service->InBunsetsuMode() && bunsetsu::JoinSelected(service->m_bunsetsuList) != L"除外語";
        ++total; failed += !ok;
        std::printf("%s excluded document-only word yields to ordinary conversion\n", ok ? "PASS" : "FAIL");
        service->LeaveBunsetsuMode();
        service->m_romajiBuffer = L"aruku";
        service->TryConvertAsync(&input);
        const auto beforeExclusion = candidates.GetCandidates();
        ok = std::find(beforeExclusion.begin(), beforeExclusion.end(), L"歩く") != beforeExclusion.end() &&
             SUCCEEDED(writer.Blacklist(L"あるく", L"歩く"));
        service->m_romajiBuffer = L"aruku";
        service->TryConvertAsync(&input);
        const auto alternatives = candidates.GetCandidates();
        ok = ok && !alternatives.empty() &&
            std::find(alternatives.begin(), alternatives.end(), L"歩く") == alternatives.end();
        ++total; failed += !ok;
        std::printf("%s single verb respects another editor's exclusion\n", ok ? "PASS" : "FAIL");
        const auto excludeWhole = [&](const std::wstring& reading, const std::wstring& keys,
                                      const std::wstring& surface, const std::vector<size_t>& ends) {
            service->LeaveBunsetsuMode();
            if (FAILED(writer.Record(reading, surface, editor))) return false;
            service->m_romajiBuffer = keys;
            service->TryConvertAsync(&input);
            BOOL handled = FALSE;
            const bool removed = saved && !service->InBunsetsuMode() && candidates.GetSelected() == surface &&
                SetKeyboardState(shift) && SUCCEEDED(service->OnKeyDown(&input, VK_DELETE, 0, &handled)) && handled;
            if (saved) SetKeyboardState(original);
            const bool boundary = writer.IsBoundaryBlacklisted(reading, ends);
            service->m_romajiBuffer = keys;
            service->TryConvertAsync(&input);
            std::vector<size_t> actual;
            size_t pos = 0;
            for (const auto& part : service->m_bunsetsuList)
            {
                if (pos) actual.push_back(pos);
                pos += part.reading.size();
            }
            return removed && writer.IsBlacklisted(reading, surface) && !boundary &&
                pos == reading.size() && actual == ends && bunsetsu::JoinSelected(service->m_bunsetsuList) != surface;
        };
        ok = excludeWhole(L"せいどを", L"seidowo", L"制度を", {});
        ++total; failed += !ok;
        std::printf("%s excluding a whole spelling preserves the grouped particle\n", ok ? "PASS" : "FAIL");
        ok = excludeWhole(L"かいぎのしりょう", L"kaiginosiryou", L"会議の死霊", {4});
        ++total; failed += !ok;
        std::printf("%s excluding a whole spelling leaves unseen boundaries alone\n", ok ? "PASS" : "FAIL");
        candidates.Destroy();
        service->UninitMessageWindow();
        service->m_pLearning = nullptr;
        service->m_pCandWnd = nullptr;
        service->m_pComposition = nullptr;
        service->Release();
    }
    // REG-1: exercise both real worker entry points, without an installed IME.
    for (bool multi : {false, true})
    {
        HWND receiver = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_hwndMsg = receiver;
        if (multi)
        {
            service->m_bunsetsuList = {{L"へんかん", {L"変換"}, 0}, {L"せいど", {L"制度", L"精度", L"西土"}, 0}};
            service->StartBunsetsuDebertaReorderAsync(nullptr);
        }
        else service->StartDebertaReorderAsync(nullptr, L"せいど", {L"制度", L"精度", L"西土", L"せいど"}, 3, L"変換", L"を改善したい。");
        MSG reply{};
        const UINT kind = multi ? WM_BUNSETSU_DEBERTA_REORDER_DONE : WM_DEBERTA_REORDER_DONE;
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !(received = PeekMessageW(&reply, receiver, kind, kind, PM_REMOVE))) Sleep(1);
        bool ok = receiver && received;
        if (received && multi)
        {
            auto* req = reinterpret_cast<PendingBunsetsuDebertaReorderRequest*>(reply.lParam);
            ok = req->permutedCands.size() == 2
                && req->permutedCands[1] == std::vector<std::wstring>({L"精度", L"制度", L"西土"})
                && req->rankingMethod == L"dictionary_compound_and_deberta";
            delete req;
        }
        else if (received)
        {
            auto* req = reinterpret_cast<PendingDebertaReorderRequest*>(reply.lParam);
            ok = req->permutedPrefix == std::vector<std::wstring>({L"精度", L"制度", L"西土"})
                && req->displayed.back() == L"せいど" && req->reorderableCount == 3
                && req->rankingMethod == L"dictionary_compound";
            delete req;
        }
        ++total; failed += !ok;
        std::printf("%s compound worker %s\n", ok ? "PASS" : "FAIL", multi ? "multi-clause" : "whole-reading");
        service->m_hwndMsg = nullptr;
        service->Release();
        if (receiver) DestroyWindow(receiver);
    }
    // Loanword spelling preference through real initial and worker paths.
    for (bool multi : {false, true})
    {
        HWND receiver = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_hwndMsg = receiver;
        const std::vector<std::wstring> words = {L"Computer", L"computer", L"コンピューター"};
        if (multi)
        {
            service->EnterBunsetsuMode({{L"こんぴゅーたー", words, 0}, {L"を", {L"を"}, 0}}, nullptr);
            ++total;
            const bool initialOk = service->m_bunsetsuList[0].candidates.front() == L"コンピューター";
            failed += !initialOk;
            std::printf("%s initial loanword clause without learning\n", initialOk ? "PASS" : "FAIL");
        }
        else service->StartDebertaReorderAsync(nullptr, L"こんぴゅーたー", words, words.size(), L"", L"");
        MSG reply{};
        const UINT kind = multi ? WM_BUNSETSU_DEBERTA_REORDER_DONE : WM_DEBERTA_REORDER_DONE;
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !(received = PeekMessageW(&reply, receiver, kind, kind, PM_REMOVE))) Sleep(1);
        bool ok = receiver && received;
        if (received && multi)
        {
            auto* req = reinterpret_cast<PendingBunsetsuDebertaReorderRequest*>(reply.lParam);
            const auto& result = req->permutedCands[0].empty() ? req->snapshotCands[0] : req->permutedCands[0];
            ok = result.front() == L"コンピューター" && result.size() == words.size();
            delete req;
        }
        else if (received)
        {
            auto* req = reinterpret_cast<PendingDebertaReorderRequest*>(reply.lParam);
            ok = !req->permutedPrefix.empty() && req->permutedPrefix.front() == L"コンピューター" && req->permutedPrefix.size() == words.size();
            delete req;
        }
        ++total; failed += !ok;
        std::printf("%s loanword worker %s\n", ok ? "PASS" : "FAIL", multi ? "multi-clause" : "whole-reading");
        service->m_hwndMsg = nullptr;
        service->Release();
        if (receiver) DestroyWindow(receiver);
    }
    struct LoggedCase {
        const wchar_t* reading;
        const wchar_t* prev;
        const wchar_t* next;
        std::vector<std::wstring> words;
        std::vector<std::wstring> expected{};
    };
    const LoggedCase logged[] = {
        {L"ようそ", L"あと一画面に", L"\n", {L"要素", L"沃素", L"ヨウ素", L"I", L"Iodine"}},
        {L"つぎの", L"証拠", L"たいおうへ\n", {L"次の", L"つぎの"}},
        {L"しりょう", L"会議で配る", L"を印刷する。", {L"死霊", L"資料"}, {L"資料", L"死霊"}},
        {L"しりょう", L"墓地に潜む", L"が人を襲った。", {L"資料", L"死霊"}, {L"死霊", L"資料"}}
    };
    for (const auto& c : logged)
    {
        const auto& expected = c.expected.empty() ? c.words : c.expected;
        for (bool withLearning : {false, true})
        {
            if (withLearning && c.expected.empty()) continue;
            LearningStore writer, reader;
            const bool saved = !withLearning || SUCCEEDED(writer.Record(c.reading, c.words.front(),
                AppContext{L"editor.exe", L"Editor", L""}));
            for (bool multi : {false, true})
            {
                HWND receiver = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
                auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
                service->m_hwndMsg = receiver;
                service->m_docContext = std::wstring(c.prev) + L"〔入力位置〕";
                if (withLearning) service->m_pLearning = &reader;
                if (multi)
                    service->EnterBunsetsuMode({{c.reading, c.words, 0}, {L"の", {c.next}, 0}}, nullptr);
                else
                    service->StartDebertaReorderAsync(nullptr, c.reading, c.words, c.words.size(), c.prev, c.next);
                MSG reply{};
                const UINT kind = multi ? WM_BUNSETSU_DEBERTA_REORDER_DONE : WM_DEBERTA_REORDER_DONE;
                const auto deadline = GetTickCount64() + 5000;
                bool received = false;
                while (GetTickCount64() < deadline && !(received = PeekMessageW(&reply, receiver, kind, kind, PM_REMOVE))) Sleep(1);
                bool ok = receiver && received;
                if (received && multi)
                {
                    auto* req = reinterpret_cast<PendingBunsetsuDebertaReorderRequest*>(reply.lParam);
                    const auto& result = req->permutedCands[0].empty() ? req->snapshotCands[0] : req->permutedCands[0];
                    ok = result == expected && saved && (!withLearning || (!req->learned.empty() && req->learned[0] == c.words.front()));
                    delete req;
                }
                else if (received)
                {
                    auto* req = reinterpret_cast<PendingDebertaReorderRequest*>(reply.lParam);
                    const auto& result = req->permutedPrefix.empty() ? req->displayed : req->permutedPrefix;
                    ok = result == expected && saved && (!withLearning || req->learned == c.words.front());
                    delete req;
                }
                ++total; failed += !ok;
                std::printf("%s logged lexical head worker %s\n", ok ? "PASS" : "FAIL", multi ? "multi-clause" : "whole-reading");
                service->m_pLearning = nullptr;
                service->m_hwndMsg = nullptr;
                service->Release();
                if (receiver) DestroyWindow(receiver);
            }
        }
    }
    for (const std::wstring sequence : {L"ka", L"sha", L"no"})
    {
        Composition composition;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->SetComposition(&composition);
        service->m_pCandWnd = &candidates;
        service->m_romajiBuffer = L"kaigi";
        service->m_lastReading = L"かいぎ";
        service->m_compositionConverted = TRUE;
        candidates.SetCandidates({L"会議"});
        BOOL eaten = FALSE;
        bool ok = true;
        for (size_t i = 0; i < sequence.size(); ++i)
        {
            service->OnKeyDown(&input, static_cast<WPARAM>(sequence[i] - L'a' + L'A'), 0, &eaten);
            if (i == 0) service->SetComposition(nullptr);
            ok = ok && eaten && service->m_romajiBuffer == sequence.substr(0, i + 1)
                && service->m_deferredRomajiStart == (i + 1 < sequence.size());
        }
        ok = ok && service->m_lastCommittedText == L"会議" && !service->GetComposition()
            && !romaji::Convert(service->m_romajiBuffer).hira.empty();
        ++total; failed += !ok;
        std::printf("%s implicit commit waits for kana, consonants=%zu\n", ok ? "PASS" : "FAIL", sequence.size() - 1);
        service->m_pCandWnd = nullptr;
        service->Release();
    }
    // Regression: Zed ("たなか" -> Space -> "田中" -> without Enter, type "あうと").
    // Starting a vowel composition in the same OnKeyDown right after EndComposition
    // caused Zed to commit 「あ」 immediately and only compose 「うと」. Deferring
    // the post-commit vowel start to WM_DEFERRED_START_COMPOSITION keeps 「あ」 in
    // the new composition both when flushed between keys and when typed rapidly.
    for (bool flushBeforeNextKey : {true, false})
    {
        Composition composition;
        CCandidateWindow candidates;
        HWND receiver = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        auto* service = new CTextService();
        service->m_hwndMsg = receiver;
        service->SetComposition(&composition);
        service->m_pCandWnd = &candidates;
        service->m_romajiBuffer = L"tanaka";
        service->m_lastReading = L"たなか";
        service->m_compositionConverted = TRUE;
        candidates.SetCandidates({L"田中"});
        BOOL eaten = FALSE;
        bool ok = true;

        // 'a' triggers implicit commit of 「田中」 and defers 「あ」 start to next tick.
        service->OnKeyDown(&input, 'A', 0, &eaten);
        service->SetComposition(nullptr);
        MSG deferredMsg{};
        const bool gotDeferredMsg = receiver &&
            PeekMessageW(&deferredMsg, receiver, WM_DEFERRED_START_COMPOSITION, WM_DEFERRED_START_COMPOSITION, PM_REMOVE);
        ok = ok && eaten && gotDeferredMsg
            && service->m_lastCommittedText == L"田中"
            && service->m_deferredRomajiStart
            && service->m_romajiBuffer == L"a";

        if (flushBeforeNextKey)
        {
            service->FlushDeferredCompositionStart();
            ok = ok && !service->m_deferredRomajiStart && service->m_romajiBuffer == L"a";
        }

        for (WPARAM key : {static_cast<WPARAM>('U'), static_cast<WPARAM>('T'), static_cast<WPARAM>('O')})
        {
            service->OnKeyDown(&input, key, 0, &eaten);
            ok = ok && eaten;
        }
        ok = ok && !service->m_deferredRomajiStart
            && service->m_romajiBuffer == L"auto"
            && romaji::Convert(service->m_romajiBuffer).hira == L"あうと";

        ++total; failed += !ok;
        std::printf("%s implicit commit followed by vowel keeps full kana, flush=%d\n",
                    ok ? "PASS" : "FAIL", flushBeforeNextKey ? 1 : 0);
        service->m_hwndMsg = nullptr;
        service->m_pCandWnd = nullptr;
        service->Release();
        if (receiver) DestroyWindow(receiver);
    }
    for (WPARAM key : {VK_ESCAPE, VK_LEFT, VK_BACK})
    {
        auto* service = new CTextService();
        service->m_deferredRomajiStart = true;
        service->m_romajiBuffer = L"k";
        BOOL eaten = FALSE;
        service->OnTestKeyDown(&input, key, 0, &eaten);
        const bool ok = !service->m_deferredRomajiStart && service->m_romajiBuffer.empty();
        ++total; failed += !ok;
        std::printf("%s navigation cancels deferred consonant key=%llu\n", ok ? "PASS" : "FAIL", static_cast<unsigned long long>(key));
        service->Release();
    }
    for (bool currentStarted : {false, true})
    for (bool multi : {false, true})
    {
        Composition oldComposition, currentComposition;
        CCandidateWindow candidates;
        auto* service = new CTextService();
        service->SetComposition(&oldComposition);
        service->m_pCandWnd = &candidates;
        service->m_romajiBuffer = L"kaigi";
        service->m_lastReading = L"かいぎ";
        service->m_compositionConverted = TRUE;
        candidates.SetCandidates({L"会議"});
        if (multi) service->m_bunsetsuList = {{L"かい", {L"会"}, 0}, {L"ぎ", {L"議"}, 0}};
        BOOL eaten = FALSE;
        service->OnKeyDown(&input, 'K', 0, &eaten);
        bool ok = eaten && service->m_lastCommittedText == L"会議" && service->m_romajiBuffer == L"k";
        service->SetComposition(currentStarted ? &currentComposition : nullptr);
        service->OnCompositionTerminated(0, &oldComposition);
        ok = ok && service->m_romajiBuffer == L"k"
            && service->GetComposition() == (currentStarted ? &currentComposition : nullptr);
        service->OnKeyDown(&input, 'A', 0, &eaten);
        ok = ok && eaten && service->m_romajiBuffer == L"ka"
            && DisplayForMode(service->m_romajiBuffer, ImeMode::Hiragana) == L"か";
        ++total; failed += !ok;
        std::printf("%s implicit consonant/vowel after stale termination current=%d clauses=%d\n", ok ? "PASS" : "FAIL", currentStarted, multi);
        service->SetComposition(nullptr);
        service->m_pCandWnd = nullptr;
        service->Release();
    }
    {
        Composition current;
        auto* service = new CTextService();
        service->SetComposition(&current);
        service->m_romajiBuffer = L"ka";
        service->m_lastReading = L"か";
        service->m_compositionConverted = TRUE;
        service->OnCompositionTerminated(0, &current);
        const bool ok = !service->GetComposition() && service->m_romajiBuffer.empty()
            && service->m_lastReading.empty() && !service->m_compositionConverted;
        ++total; failed += !ok;
        std::printf("%s active composition termination clears state\n", ok ? "PASS" : "FAIL");
        service->Release();
    }
    for (EditAction action : {EditAction::EndCommit, EditAction::EndCancel})
    {
        Composition old;
        auto* service = new CTextService();
        old.terminationSink = service;
        service->SetComposition(&old);
        service->m_romajiBuffer = L"k";
        auto* session = new CEditSession(service, nullptr, action, L"会議");
        const HRESULT hr = session->DoEditSession(0);
        session->Release();
        BOOL eaten = FALSE;
        service->OnKeyDown(&input, 'A', 0, &eaten);
        const bool ok = SUCCEEDED(hr) && old.endCount == 1 && !service->GetComposition()
            && eaten && service->m_romajiBuffer == L"ka";
        ++total; failed += !ok;
        std::printf("%s reentrant self-ended composition action=%d\n", ok ? "PASS" : "FAIL", static_cast<int>(action));
        service->Release();
    }
    for (const std::wstring raw : {L"k", L"sh", L"n"})
    {
        RecoveryRange range;
        range.text = raw;
        Composition current;
        current.range = &range;
        auto* service = new CTextService();
        service->SetComposition(&current);
        service->m_romajiBuffer = raw;
        service->OnCompositionTerminated(0, &current);
        const bool ok = !service->GetComposition() && service->m_romajiBuffer == raw
            && service->m_pendingRomajiRange == &range && service->m_pendingRomajiText == raw
            && range.text == raw && range.writes == 0;
        ++total; failed += !ok;
        std::printf("%s host abort defers raw range write chars=%zu\n", ok ? "PASS" : "FAIL", raw.size());
        service->Release();
    }
    for (const WPARAM key : {VK_RETURN, VK_ESCAPE, VK_BACK, VK_LEFT})
    {
        RecoveryRange range;
        Composition current;
        current.range = &range;
        auto* service = new CTextService();
        service->SetComposition(&current);
        service->m_romajiBuffer = L"k";
        service->OnCompositionTerminated(0, &current);
        BOOL eaten = TRUE;
        service->OnTestKeyDown(&input, key, 0, &eaten);
        const bool ok = !service->m_pendingRomajiRange && service->m_romajiBuffer.empty()
            && range.text == L"k" && range.writes == 0;
        ++total; failed += !ok;
        std::printf("%s host editing abandons pending recovery key=%llu\n", ok ? "PASS" : "FAIL", static_cast<unsigned long long>(key));
        service->Release();
    }
    for (int state = 0; state < 6; ++state)
    for (WPARAM key : std::initializer_list<WPARAM>{'J', 'K', 'L', '0', VK_LEFT, VK_RIGHT, VK_SPACE})
    {
        InputContext blocked;
        blocked.disabled.flag = state == 1 || state == 3;
        blocked.empty.flag = state == 2 || state == 3;
        blocked.flags = state == 4 ? TS_SD_READONLY : 0;
        blocked.statusResult = state == 5 ? E_FAIL : S_OK;
        ITfContext* context = state == 0 ? nullptr : &blocked;
        auto* service = new CTextService();
        service->m_romajiBuffer = L"k";
        service->m_deferredRomajiStart = true;
        BOOL eaten = TRUE;
        service->OnTestKeyDown(context, key, 0, &eaten);
        bool ok = !eaten && service->m_romajiBuffer.empty() && !service->m_deferredRomajiStart;
        eaten = TRUE;
        service->OnKeyDown(context, key, 0, &eaten);
        ok = ok && !eaten && service->m_romajiBuffer.empty() && blocked.edits == 0;
        eaten = TRUE;
        service->OnTestKeyUp(context, key, 0, &eaten);
        ok = ok && !eaten;
        eaten = TRUE;
        service->OnKeyUp(context, key, 0, &eaten);
        ok = ok && !eaten;
        ++total; failed += !ok;
        std::printf("%s noneditable shortcuts and no buffered text state=%d key=%llu\n",
                    ok ? "PASS" : "FAIL", state, static_cast<unsigned long long>(key));
        service->Release();
    }
    for (bool unset : {false, true})
    {
        InputContext video, search;
        video.disabled.flag = 1;
        search.disabled.type = search.empty.type = unset ? VT_EMPTY : VT_I4;
        auto* service = new CTextService();
        BOOL eaten = TRUE;
        bool ok = true;
        for (WPARAM key : {'J', 'K', 'L'})
        {
            service->OnKeyDown(&video, key, 0, &eaten);
            ok = ok && !eaten && service->m_romajiBuffer.empty();
        }
        service->OnTestKeyDown(&search, 'A', 0, &eaten);
        ok = ok && eaten;
        service->OnKeyDown(&search, 'A', 0, &eaten);
        ok = ok && eaten && service->m_romajiBuffer == L"a" && search.edits > 0;
        ++total; failed += !ok;
        std::printf("%s video to search starts only newly typed input unset=%d\n", ok ? "PASS" : "FAIL", unset);
        service->Release();
    }
    {
        auto* service = new CTextService();
        service->m_romajiBuffer = L"k";
        service->m_deferredRomajiStart = true;
        service->OnSetFocus(FALSE);
        const bool ok = service->m_romajiBuffer.empty() && !service->m_deferredRomajiStart;
        ++total; failed += !ok;
        std::printf("%s keyboard focus loss discards unattached consonant\n", ok ? "PASS" : "FAIL");
        service->Release();
    }
    {
        CCandidateWindow candidates;
        candidates.Create();
        candidates.SetCandidates({L"事例", L"辞令"});
        candidates.ShowAt({20, 20});
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_lastReading = L"じれい";
        auto* result = new PendingDebertaReorderRequest(service, nullptr,
            L"じれい", L"他にも出題", L"\n", {L"事例", L"辞令"}, 2, service->m_debertaSeq);
        result->permutedPrefix = {L"辞令", L"事例"};
        service->HandleDebertaReorderDone(result);
        bool ok = candidates.GetSelected() == L"事例";
        service->m_bunsetsuList = {{L"しゅつだい", {L"出題"}, 0}, {L"じれい", {L"事例", L"辞令"}, 0}};
        auto* clauses = new PendingBunsetsuDebertaReorderRequest(service, nullptr, service->m_bunsetsuDebertaSeq);
        clauses->readings = {L"しゅつだい", L"じれい"};
        clauses->permutedCands = {{}, {L"辞令", L"事例"}};
        service->HandleBunsetsuDebertaReorderDone(clauses);
        ok = ok && service->m_bunsetsuList[1].Selected() == L"事例";
        ++total; failed += !ok;
        std::printf("%s model results never overwrite ordinary whole or clause conversion\n", ok ? "PASS" : "FAIL");
        service->m_pCandWnd = nullptr;
        service->Release();
        candidates.Destroy();
    }
    for (int state = 0; state < 4; ++state)
    {
        CCandidateWindow candidates;
        candidates.Create();
        candidates.SetCandidates({L"制度", L"精度"});
        candidates.SetPredictionLabel(false);
        candidates.ShowAt({20, 20});
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->m_predictionActive = true;
        service->m_romajiBuffer = L"se";
        service->m_predictionWords = {L"制度", L"精度"};
        service->m_predictionReadings = {L"せいど", L"せいどこうじょう"};
        auto* result = new PendingContextPrediction{service->m_predictionSeq, L"se",
            service->m_predictionWords, service->m_predictionReadings, L"変換", L"", {1, 0}};
        if (state == 1) ++service->m_predictionSeq;
        if (state == 2) service->m_compositionConverted = true;
        if (state == 3) service->m_romajiBuffer = L"sei";
        const int edits = input.edits;
        service->HandleContextPrediction(result);
        const bool ok = candidates.GetSelected() == (state == 0 ? L"精度" : L"制度") &&
            service->m_predictionReadings.front() == (state == 0 ? L"せいどこうじょう" : L"せいど") &&
            service->m_romajiBuffer == (state == 3 ? L"sei" : L"se") &&
            service->m_lastReading.empty() && input.edits == edits;
        ++total; failed += !ok;
        std::printf("%s prediction is suggestion only and ignores stale or adopted results state=%d\n", ok ? "PASS" : "FAIL", state);
        if (state == 0)
        {
            service->NavigatePrediction(1, nullptr);
            const bool selected = service->m_lastReading == L"せいどこうじょう";
            ++total; failed += !selected;
            std::printf("%s explicit prediction adoption uses matching full reading\n", selected ? "PASS" : "FAIL");
        }
        service->m_pCandWnd = nullptr;
        service->Release();
        candidates.Destroy();
    }
    {
        InputContext first, second;
        auto* service = new CTextService();
        service->TrackPredictionContext(&first);
        service->m_docContext = L"前の入力欄〔入力位置〕";
        service->m_docVocab[L"しりょう"] = L"資料";
        const auto seq = service->m_predictionSeq;
        service->TrackPredictionContext(&second);
        const bool ok = service->m_docContext.empty() &&
            service->m_docVocab.empty() && service->m_predictionSeq != seq;
        ++total; failed += !ok;
        std::printf("%s changing input field clears prediction context without changing shared learning\n", ok ? "PASS" : "FAIL");
        service->Release();
    }
    {
        CCandidateWindow candidates;
        candidates.Create(); candidates.SetCandidates({L"死霊", L"資料"}); candidates.ShowAt({20, 20});
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->InitMessageWindow();
        service->m_predictionActive = true;
        service->m_romajiBuffer = service->m_predictionBuffer = L"si";
        service->m_predictionWords = {L"死霊", L"資料"};
        service->m_predictionContextCount = 2;
        service->m_predictionReadings = {L"しりょう", L"しりょうしゅう"};
        service->m_docContext = std::wstring(45, L'あ') + L"。会議で配る〔入力位置〕を印刷する。";
        service->m_docVocab = {{L"かいぎ", L"会議"}, {L"しりょう", L"資料"}, {L"いんさつ", L"印刷"}};
        const auto old = service->m_predictionMailbox;
        service->StartContextPrediction();
        service->StartContextPrediction();
        service->UninitMessageWindow();
        service->InitMessageWindow();
        bool ok = service->m_predictionMailbox != old;
        service->StartContextPrediction();
        MSG reply{};
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !(received = PeekMessageW(&reply, service->m_hwndMsg,
            WM_CONTEXT_PREDICTION_DONE, WM_CONTEXT_PREDICTION_DONE, PM_REMOVE))) Sleep(1);
        ok = ok && received;
        if (received)
        {
            auto* result = reinterpret_cast<PendingContextPrediction*>(reply.lParam);
            ok = ok && result->order.size() == 2;
            service->HandleContextPrediction(result);
        }
        ok = ok && !service->m_compositionConverted && service->m_romajiBuffer == L"si" && candidates.GetSelected() == L"資料";
        ++total; failed += !ok;
        std::printf("%s real prediction worker survives receiver replacement and never adopts automatically\n", ok ? "PASS" : "FAIL");
        service->UninitMessageWindow();
        service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    for (int state = 0; state < 10; ++state)
    {
        CCandidateWindow candidates;
        candidates.Create(); candidates.SetCandidates({L"勧めよう", L"進めよう"}); candidates.ShowAt({20, 20});
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->m_compositionConverted = true;
        service->m_docContext = L"設計と実装を〔入力位置〕";
        service->m_romajiBuffer = L"susumeyou";
        service->m_lastReading = L"すすめよう";
        auto* result = new PendingContinuationRanking;
        result->seq = service->m_continuationSeq;
        result->started = GetTickCount64();
        result->document = service->m_docContext;
        result->buffer = service->m_romajiBuffer;
        result->reading = service->m_lastReading;
        result->snapshot = {{L"勧めよう", L"進めよう"}};
        result->result = {{L"進めよう", L"勧めよう"}};
        if (state == 1) ++service->m_continuationSeq;
        if (state == 2) service->m_romajiBuffer += L"a";
        if (state == 3) service->m_docContext = L"別の欄〔入力位置〕";
        if (state == 4) service->m_lastReading = L"すすめる";
        if (state == 5) service->m_predictionActive = true;
        if (state == 6) candidates.SelectIndex(1);
        if (state == 7) result->started -= continuationranking::kMaximumAgeMs + 1;
        if (state == 8) candidates.SetCandidates({L"勧めよう", L"薦めよう"});
        if (state == 9) service->m_compositionConverted = false;
        const auto before = candidates.GetCandidates();
        service->HandleContinuationRanking(result);
        if (state == 0)
        {
            auto* late = new PendingDebertaReorderRequest(service, nullptr, L"すすめよう", L"設計と実装を", L"",
                {L"勧めよう", L"進めよう"}, 2, service->m_debertaSeq);
            late->rankingMethod = L"dictionary_spelling";
            late->permutedPrefix = late->displayed;
            service->HandleDebertaReorderDone(late);
        }
        const bool ok = state == 0 ? candidates.GetSelected() == L"進めよう" : candidates.GetCandidates() == before;
        ++total; failed += !ok;
        std::printf("%s continuation result respects conversion snapshot and user action state=%d\n", ok ? "PASS" : "FAIL", state);
        service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    for (int state = 0; state < 4; ++state)
    {
        CCandidateWindow candidates;
        candidates.Create(); candidates.SetCandidates({L"勧めよう", L"進めよう"}); candidates.ShowAt({20, 20});
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->m_compositionConverted = true;
        service->m_docContext = L"直前の文章〔入力位置〕";
        service->m_lastReading = L"すすめよう";
        service->m_bunsetsuList = {{L"せっけい", {L"設計"}, 0}, {L"すすめよう", {L"勧めよう", L"進めよう"}, 0}};
        auto* result = new PendingContinuationRanking;
        result->seq = service->m_continuationSeq;
        result->started = GetTickCount64();
        result->document = service->m_docContext;
        result->reading = service->m_lastReading;
        result->bunsetsu = true;
        result->readings = {L"せっけい", L"すすめよう"};
        result->snapshot = {{L"設計"}, {L"勧めよう", L"進めよう"}};
        result->result = {{}, {L"進めよう", L"勧めよう"}};
        if (state == 1) service->m_bunsetsuList[1].selected = 1;
        if (state == 2) service->m_bunsetsuList[0].candidates = {L"設計済み"};
        if (state == 3) result->context = &input;
        service->HandleContinuationRanking(result);
        if (state == 0)
        {
            auto* late = new PendingBunsetsuDebertaReorderRequest(service, nullptr, service->m_bunsetsuDebertaSeq);
            late->rankingMethod = L"dictionary_spelling";
            late->readings = {L"せっけい", L"すすめよう"};
            late->snapshotCands = {{L"設計"}, {L"勧めよう", L"進めよう"}};
            late->permutedCands = {{}, {L"勧めよう", L"進めよう"}};
            service->HandleBunsetsuDebertaReorderDone(late);
        }
        const bool ok = service->m_bunsetsuList[1].candidates.front() == (state == 0 ? L"進めよう" : L"勧めよう");
        ++total; failed += !ok;
        std::printf("%s continuation clauses reject late dictionary, edited snapshot, selection and context state=%d\n", ok ? "PASS" : "FAIL", state);
        service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    {
        ContinuationRanker::GetGlobal();
        CCandidateWindow candidates;
        candidates.Create(); candidates.SetCandidates({L"勧めよう", L"進めよう", L"薦めよう", L"すすめよう"}); candidates.ShowAt({20, 20});
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->InitMessageWindow();
        service->m_compositionConverted = true;
        service->m_docContext = L"設計と実装を〔入力位置〕";
        service->m_romajiBuffer = L"susumeyou";
        service->m_lastReading = L"すすめよう";
        const auto oldMailbox = service->m_continuationMailbox;
        service->StartContinuationRanking();
        service->UninitMessageWindow();
        service->InitMessageWindow();
        service->StartContinuationRanking();
        MSG reply{};
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !(received = PeekMessageW(&reply, service->m_hwndMsg,
            WM_CONTINUATION_RANKING_DONE, WM_CONTINUATION_RANKING_DONE, PM_REMOVE))) Sleep(1);
        if (received) service->HandleContinuationRanking(reinterpret_cast<PendingContinuationRanking*>(reply.lParam));
        const bool ok = received && service->m_continuationMailbox != oldMailbox &&
            candidates.GetSelected() == L"進めよう" && candidates.Count() == 4;
        ++total; failed += !ok;
        std::printf("%s real local continuation worker prioritizes progress and preserves all spellings\n", ok ? "PASS" : "FAIL");
        service->UninitMessageWindow(); service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    for (const auto& c : ContextCases())
    {
        const auto& prefix = c.prefix;
        InputContext conversionContext;
        conversionContext.executeEdits = true;
        RecoveryRange range;
        Composition composition;
        composition.range = &range;
        CCandidateWindow candidates;
        candidates.Create();
        auto* service = new CTextService(CTextService::CandidateUpdates::LivePreview);
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->InitMessageWindow();
        service->TrackPredictionContext(&conversionContext);
        service->m_docContext = prefix + L"〔入力位置〕";
        service->m_romajiBuffer = c.romaji;
        service->TryConvertAsync(&conversionContext);
        MSG reply{};
        const auto deadline = GetTickCount64() + 5000;
        bool received = false;
        while (GetTickCount64() < deadline && !received)
        {
            if (PeekMessageW(&reply, service->m_hwndMsg, 0, 0, PM_REMOVE))
            {
                received = reply.message == WM_CONTINUATION_RANKING_DONE;
                DispatchMessageW(&reply);
            }
            else Sleep(1);
        }
        const auto shown = service->InBunsetsuMode() ? bunsetsu::JoinSelected(service->m_bunsetsuList) : candidates.GetSelected();
        const bool ok = received && range.text == shown && range.writes > 0 &&
            (shown == c.expected || (prefix == L"友人にこの本を" && shown == L"薦めよう"));
        ++total; failed += !ok;
        std::printf("%s actual dictionary and conversion pipeline uses committed context prefix-chars=%zu\n", ok ? "PASS" : "FAIL", prefix.size());
        if (!ok)
        {
            for (wchar_t ch : shown) std::printf(" U+%04X", static_cast<unsigned>(ch));
            std::puts("");
            std::printf("  received=%d range-match=%d writes=%d clauses=%zu\n", received, range.text == shown, range.writes, service->m_bunsetsuList.size());
            for (const auto& part : service->m_bunsetsuList)
            {
                std::printf("  reading:"); for (wchar_t ch : part.reading) std::printf(" U+%04X", static_cast<unsigned>(ch));
                std::printf(" candidates=%zu\n", part.candidates.size());
            }
        }
        service->UninitMessageWindow(); service->m_pComposition = nullptr; service->m_pCandWnd = nullptr; service->Release(); candidates.Destroy();
    }
    for (const auto& c : std::vector<std::pair<std::wstring, std::wstring>>{
        {L"todokimashita", L"とどきました"}, {L"todokimasu", L"とどきます"},
        {L"hatarakimashita", L"はたらきました"}, {L"modorimashita", L"もどりました"},
        {L"norimashita", L"のりました"}, {L"dekakemashita", L"でかけました"},
        {L"harosanzerusu", L"はろさんぜるす"}, {L"niaisukuri-mu", L"にあいすくりーむ"}})
    {
        CCandidateWindow candidates;
        Composition composition;
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->InitMessageWindow();
        service->m_romajiBuffer = c.first;
        service->TryConvertAsync(&input);
        const auto shown = service->InBunsetsuMode() ? bunsetsu::JoinSelected(service->m_bunsetsuList) : candidates.GetSelected();
        std::wstring preservedReading = service->m_lastReading;
        if (service->InBunsetsuMode())
        {
            preservedReading.clear();
            for (const auto& part : service->m_bunsetsuList) preservedReading += part.reading;
        }
        bool ok = service->m_romajiBuffer == c.first && preservedReading == c.second &&
            service->m_lastCommittedText.empty() && service->m_recentContext.empty();
        if (c.second == L"とどきました") ok = ok && shown == L"届きました";
        ++total; failed += !ok;
        std::printf("%s conversion never commits a particle-like word prefix reading-chars=%zu\n", ok ? "PASS" : "FAIL", c.second.size());
        if (!ok)
        {
            std::printf("  buffer-preserved=%d reading-preserved=%d committed-prefix=%zu display:",
                service->m_romajiBuffer == c.first, preservedReading == c.second, service->m_lastCommittedText.size());
            for (wchar_t ch : shown) std::printf(" U+%04X", static_cast<unsigned>(ch));
            std::puts("");
        }
        BOOL eaten = FALSE;
        service->OnKeyDown(&input, VK_F6, 0, &eaten);
        const bool editable = eaten && service->m_fkeyConvertedText == c.second &&
            service->m_lastCommittedText.empty() && composition.endCount == 0;
        ++total; failed += !editable;
        std::printf("%s F6 can still change the entire reading including its first character\n", editable ? "PASS" : "FAIL");
        service->UninitMessageWindow();
        service->m_pCandWnd = nullptr; service->m_pComposition = nullptr; service->Release();
    }
    {
        LearningStore store;
        CCandidateWindow candidates;
        Composition composition;
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->m_pLearning = &store;
        service->InitMessageWindow();
        service->m_romajiBuffer = L"kigasiteite";
        const std::wstring reading = L"きがしていて", preferred = L"気がしていて";
        bool ok = SUCCEEDED(store.Record(reading, reading));
        service->TryConvertAsync(&input);
        const auto& words = candidates.GetCandidates();
        ok = ok && candidates.GetSelected() == reading &&
            std::find(words.begin(), words.end(), preferred) != words.end();
        ++total; failed += !ok;
        std::printf("%s learned phrase retains the corrected clause alternative\n", ok ? "PASS" : "FAIL");
        ok = SUCCEEDED(store.Blacklist(reading, preferred));
        service->TryConvertAsync(&input);
        ok = ok && candidates.GetSelected() == reading &&
            std::find(words.begin(), words.end(), preferred) == words.end();
        ++total; failed += !ok;
        std::printf("%s excluded clause alternative stays out of learned phrases\n", ok ? "PASS" : "FAIL");
        service->UninitMessageWindow();
        service->m_pLearning = nullptr;
        service->m_pCandWnd = nullptr;
        service->m_pComposition = nullptr;
        service->Release();
    }
    {
        LearningStore writer, reader;
        CCandidateWindow candidates;
        Composition composition;
        auto* service = new CTextService();
        service->m_pCandWnd = &candidates;
        service->m_pComposition = &composition;
        service->m_pLearning = &reader;
        service->InitMessageWindow();
        const AppContext source{L"editor.exe", L"Editor", L""};
        const AppContext other{L"notes.exe", L"Notes", L""};
        const auto convert = [&]() {
            service->m_romajiBuffer = L"siryou";
            service->TryConvertAsync(&input);
            return candidates.GetCandidates();
        };
        bool ok = SUCCEEDED(writer.Record(L"しりょう", L"死霊", source));
        auto words = convert();
        ok = ok && !words.empty() && words.front() == L"死霊" &&
            std::find(words.begin(), words.end(), L"資料") != words.end();
        ok = ok && SUCCEEDED(writer.Record(L"しりょう", L"資料", other)) &&
            SUCCEEDED(writer.Blacklist(L"しりょう", L"死霊"));
        words = convert();
        ok = ok && !words.empty() && words.front() == L"資料" &&
            std::find(words.begin(), words.end(), L"死霊") == words.end();
        ++total; failed += !ok;
        std::printf("%s shared correction and exclusion apply to learned SKK alternatives\n", ok ? "PASS" : "FAIL");
        ok = SUCCEEDED(writer.Record(L"をおくりだした", L"を送出した", source));
        const auto [phrase, intact] = InitialCandidate(input, L"wookuridashita", {}, nullptr, nullptr, &reader);
        ok = ok && intact && phrase == L"を送出した";
        ++total; failed += !ok;
        std::printf("%s shared phrase correction survives a leading particle\n", ok ? "PASS" : "FAIL");
        service->UninitMessageWindow();
        service->m_pLearning = nullptr;
        service->m_pCandWnd = nullptr;
        service->m_pComposition = nullptr;
        service->Release();
    }
    for (const auto& [romaji, expected] : MisconversionCases())
    {
        const auto [shown, intact] = InitialCandidate(input, romaji);
        const bool ok = shown == expected && intact;
        ++total; failed += !ok;
        std::printf("%s misconversion actual conversion path reading-romaji-chars=%zu %ls\n", ok ? "PASS" : "FAIL", romaji.size(), romaji.c_str());
        if (!ok)
        {
            for (wchar_t ch : shown) std::printf(" U+%04X", static_cast<unsigned>(ch));
            std::puts("");
        }
    }
    TestFixedCandidates(total, failed);
    TestJoinedExclusion(total, failed);
    std::printf("Total: %d run, %d failed\n", total, failed);
    return failed ? 1 : 0;
}
};

int main(int argc, char** argv)
{
    if (argc == 2 && std::string(argv[1]) == "--sample-input") return FkeyConversionTest::SampleInput();
    if (argc == 2 && std::string(argv[1]) == "--sample-coverage") return FkeyConversionTest::SampleInput(true);
    if (argc == 2 && std::string(argv[1]) == "--sample-profile") return FkeyConversionTest::SampleInput(true, true);
#ifdef GENERATIVEIME_TEST_STORE
    if (argc == 2 && std::string(argv[1]) == "--sample-replay") return FkeyConversionTest::SampleInput(true, false, true);
#endif
    if (argc > 1 && std::string(argv[1]) == "--prediction-preview") return FkeyConversionTest::Preview();
    return FkeyConversionTest::Run();
}
