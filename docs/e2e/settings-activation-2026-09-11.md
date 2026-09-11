# Windows 設定検索欄の起動互換性調査

## 確認済み

ユーザー報告: 設定アプリで GenerativeIME が使えず Google 日本語入力に切り替わるように見える。半角全角キーも効かない。

SystemSettings.exe の検索欄へフォーカスすると GoogleIMEJaTIP64.dll がロードされ、GenerativeIME.Tsf.dll は未ロード。物理キー a の送信で半角 a が入力された。Google がロードされている事実だけでは自動フォールバックかアプリ別選択かを断定できない。

DLL のパス・AppContainer 読み取り権限・IMMERSIVESUPPORT カテゴリ登録は存在。一方 ITfTextInputProcessorEx を未実装。旧インストール DLL に対するクラスファクトリからの拡張インターフェース生成は 0x80004002 (E_NOINTERFACE) となることを再現した。

## 変更と検証

ITfTextInputProcessorEx を実装し、QueryInterface と ActivateEx を既存の起動・終了処理につないだ。ActivateEx のフラグは OutputDebugString に出力する。新しいホスト別挙動や UILess UI 実装はこの変更に含めない。

- 旧 DLL: Create ITfTextInputProcessorEx = 0x80004002。
- 新 Release DLL: Create ITfTextInputProcessorEx = 0x00000000。旧インターフェース取得および IUnknown 同一性 PASS。
- tests/build_tests.ps1: 205 run, 0 failed。辞書同期成功、辞書・MeCab コーパス 1807/2078 (87.0%)。
- Release / installer build exit 0、同梱 DLL 一致。

## 残る確認

この互換性不足が報告症状の直接原因かは未確定。新 DLL を設定アプリで選択してロード・変換できること、半角全角で切り替わることを確認する必要がある。UI ツールは Zenkaku_Hankaku キー非対応で、そのキーの自動検証はできなかった。VS MCP は拡張接続不可でデバッグ接続できなかった。修正済み・解決済みとはまだ扱わない。

証跡: tests/settings-interface-before.log、tests/settings-interface-after.log、tests/settings-tests.log、tests/settings-installer.log。

参考: https://learn.microsoft.com/en-us/windows/win32/api/msctf/nn-msctf-itftextinputprocessorex 、https://learn.microsoft.com/en-us/windows/apps/develop/input/input-method-editor-requirements 。


## 再調査：通常の DLL 読み込み（2026-09-11）

更新後も半角固定との報告。新しい SystemSettings プロセスにも本体 DLL は未ロード。インストール済み本体 DLL の通常 LoadLibraryExW(flags=0) が Win32 error 126 で失敗することを再現。前回のインターフェース試験は LOAD_WITH_ALTERED_SEARCH_PATH を使っていたため、この依存解決の欠陥を検出できなかった。

依存するランタイムを静的リンクした GenerativeIME.Loader.dll を COM の入口にし、同じフォルダーの本体を LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32 で遅延ロードする。ホストの PATH / DLL 検索設定は変更しない。DllMain からはロードしない。並行初期化は InitOnce で保護。本体の非同期処理とのアンロード競合を避けるため、ロード後はホスト終了まで常駐する。追加 DLL はインストーラーに同梱、RegisterComServer はその存在を確認して登録する。手動ビルド・登録では scripts/build_loader.ps1 で本体と同じディレクトリに入口 DLL を作る必要がある。

- 通常ロードで拡張・旧インターフェース取得と COM 同一性 PASS。
- 作業フォルダーを Windows、PATH を System32 だけにした独立プロセスでも PASS。
- 入口だけを配置し本体がない場合、DllGetClassObject が 0x8007007E を返すことを確認。
- 全体 205 run, 0 failed、辞書同期・コーパス 87.0% 維持。
- Release / installer exit 0、同梱の入口 DLL と本体 DLL の SHA256 一致。
- installer SHA256 F09A8472D121620F73F8F663F3F9C8E50BCE30D26217FDF9EB0083EA4082179E。

更新後の設定アプリそのものによるロード・半角全角切替は未確認。この修正は独立プロセスで再現した依存解決不良への対処であり、AppContainer 内の全機能対応を保証しない。証跡は tests/settings-loader-*.log。Kudaki MCP はこのターンでは利用可能なツール一覧に存在せず、既存 WBS を直接編集せず本書に追記した。

DLL 検索フラグの根拠: https://learn.microsoft.com/ja-jp/windows/win32/api/libloaderapi/nf-libloaderapi-loadlibraryexa
