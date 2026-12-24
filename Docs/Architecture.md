# 千秋輸入法架構

狀態：已採納

最後更新：2026-12-24

這份文件記錄目前的架構方向與理由。主線很簡單：保留已經能動的 macOS 輸入法路徑，Windows 則共用同一套輸入核心，逐步把 Yahoo 時代留下的資料流程與包裝假設換掉，不做整體重寫。

## 關於維護範圍

發佈主線是 macOS 與 Windows 的繁體中文輸入法，兩個平台共用同一個版本號。

```text
macOS（ChiaKey.app）                Windows（TSF DLL）
  -> InputMethodKit host              -> ChiaKeyEngine
  -> OpenVanillaLoader                -> ChiaKeyCore::Runtime / Engine
                    \                /
                     -> PVLoader（OpenVanilla / PlainVanilla modules）
                     -> OVIMMandarin
                     -> Senshu language model
                     -> V2 詞庫套件
```

macOS 輸入法本體自己組裝 `PVLoader`，目前沒有使用 `ChiaKeyCore` 的 `Runtime`，只共用詞庫套件的安裝與驗證程式。Windows 的架構與限制見 [WindowsImplementation.md](WindowsImplementation.md)。

不處理舊 TSM loader、Yahoo web integrations 與 installer-era helpers。

## 主要決策

### 保留現有 IMK runtime

Objective-C++ InputMethodKit runtime 先留著，實測現在的狀態已經能在 Apple Silicon 上編譯執行，且 Yahoo 時代的候選窗與組字行為目前表現還算穩定，無需貿然重寫。而且目前真正值得投入的地方是詞庫 pipeline、更新、驗證、包裝跟 cleanup，大範圍的重構或 porting 到其他語言/架構並非我們的首要目標。

這不代表永遠不換，只是首要任務是先把行為和邊界穩定下來。

現代 IMK runtime 與 Preferences 仍會 link `Carbon.framework`，但只剩 TIS keyboard layout API 在用。舊 TSM loader 與 TSM installer 已經移除。

### 分離可攜核心邊界

加了一個小而明確的 host-neutral core boundary（`ChiaKeyCore`），讓其他平台的 host 可以共用智慧注音引擎。2026-09 評估過 chichi77 KeyKey 的 Windows TSF 與 Linux Fcitx 5 前端後，把它從「單一 context 的 facade」改成桌面 host 需要的形狀。

`ChiaKeyCore` 分兩層：

- `Runtime`：一個 process 一份。開一次詞庫、建 `PVLoader` 與 OVIMMandarin 靜態 package（SmartMandarin、TraditionalMandarin、AssociatedPhrase）、持有 Smart Mandarin 的設定。設定與 loader 狀態以 plist 存在 host 給的 `writablePath/Preferences/` 底下，不碰平台的使用者偏好目錄。
- `Engine`：一個文字欄位一份。包住 `PVLoaderContext`，對外只暴露 key event、state snapshot、以 absolute index 選字、commit acknowledgement。候選面板、around filter 與 output filter 都由 `PVLoaderContext` 處理，行為與 IMK host 一致。

`Engine::Create` 仍保留給單一 context 的 host，它會自己建一個私有 `Runtime`。`Runtime` 有一把 recursive mutex，所有 `Engine` 呼叫都經過它，TSF 這種 in-process 多 thread 的 host 可以直接用。

它不依賴 AppKit、InputMethodKit、UIKit、SwiftUI，也不處理 macOS 的 inline marked text 政策或安裝簽章打包這類事。責任：接 host key event、回傳 reading/composing/candidate/committed text、用 smoke test 固定基本注音行為與多 context 隔離。

iOS 移植已無限期擱置（見 [iOSImplementation.md](iOSImplementation.md)）；`test-ios-core-syntax.sh` 仍保留作為第二個 toolchain 的語法檢查。

### 保留老派組字策略

IMK host 繼續用 inline marked text，候選窗跟工具窗自己畫。沒有可重現的特定 app bug 前，暫時不管。目前這套雖然老派，但也因為保守而避開了不少現代輸入法在 Electron app 裡常踩的浮動組字窗問題。

候選窗後續要先顧可靠性：穩定出現在組字區附近、app 切換後不留壞掉的 composition state、client 給不出可用 geometry 時能安全 fallback。

### 偏好設定作為維護中心

偏好設定 app 的目標角色是使用者面向的維護介面：顯示 app 版本與 input source identity、顯示目前詞庫版本與安裝路徑、檢查 `ChiaKey-Lexicon-V2` 的 GitHub Releases、透過跟 CLI 相同的 validation path 安裝詞庫、可行時重整 process、清楚顯示驗證失敗原因、提供開啟 Application Support 與複製診斷資訊的入口。

更新頁已能顯示詞庫版本、檢查並安裝更新，其餘維護功能還沒做（見 [ModernizationPlan.md](ModernizationPlan.md)）。偏好設定與 CLI 已經改用檔案 + distributed notification 跟執行中的 IME 溝通，不再依賴 XPC。細節見 [PhraseEditorRewrite.md](PhraseEditorRewrite.md)。在 runtime 穩定前，把偏好設定擴張並非首要目標。

### 倉頡與簡易先保留

雖然現在 mac 已不配備簡易與倉頡鍵盤印刷，我也不會這兩種輸入法，但簡單確認後，目前仍可透過 generic module 與 CIN table path 運作。除非測試證明壞掉或難以維護，我認為可以先留著。

## Repo 邊界

### App repo (`chiakich/ChiaKey`)

負責 macOS app 與 InputMethodKit runtime、Windows TSF host 與安裝程式、runtime 目前需要的 OpenVanilla/PlainVanilla source、偏好設定與詞彙編輯器、本機安裝與測試 scripts、詞庫 installer 與 validator、app 內附詞庫套件的版本釘選，以及架構/更新/相容性文件。

### 詞庫 repo (`chiakich/ChiaKey-Lexicon-V2`)

負責詞庫來源與 attribution、統計資料、建置與打包 scripts，以及簽章後的 GitHub Release assets。App repo 只以 `Packaging/LexiconV2/bundled-package.env` 釘選一個版本，兩個平台發版時各自下載這個版本並內附，不保存詞庫原始資料，也不建置詞庫。

v1.x 使用的 `chiakich/ChiaKey-Lexicon`（`ChiaKeySource.db`）自 2.0 起 app 不再載入，但 CI、Windows 發版流程與部分腳本仍會下載它當測試資料，所以還不能下架。

## Runtime 資料權責

輸入法用三類資料：App bundle resources（app 內建、可離線用的 fallback data）、External release lexicon（下載後安裝到 Application Support 的 release data）、User data（使用者偏好、自訂詞、學習資料，以及複製到 user persistence DB 的符號表資料）。

詞庫更新不能直接覆蓋 user data。Release data 可以刷新 `canned_messages` 這類 prepopulated service data，但個人詞跟學習狀態要確認留在使用者資料層。

```text
已安裝套件：~/Library/Application Support/ChiaKey/LexiconV2/f<格式>/（current.json 指向的套件）
Fallback：ChiaKey.app/Contents/Resources/LexiconV2/（app 內附的套件）
```

已安裝套件缺失、損壞或不相容時，runtime 必須 fallback 到 app 內附的套件。
2.0 起不載入 V1 的 `ChiaKeySource.db`（見 `Docs/LexiconV2Contract.md`）。

## Legacy cleanup 原則

無法測試、沒有維護需求、對於 build、test 沒有幫助，或者它根本不是輸入法功能，就可以移除或封存。舉例像 OneKey 服務等 Yahoo web-service，非輸入法核心功能，可先移除。

高信心 candidates：historical studies 與 internal documents、confirmed-unused helper utilities、產品沒有 exposes 的資料檔與模組。

需要先查 build graph 的 candidates：目前產品沒有 exposes 的 extra modules、`Takao.xcodeproj` 仍引用的 helper apps、仍由 runtime 或偏好設定間接載入的資料檔、仍影響 signing/packaging/local install scripts 的 legacy helper。

Cleanup 用小 commit 進行，且保持 `Takao-All` 可編譯。

## 現代化優先順序

進度追蹤看 [ModernizationPlan.md](ModernizationPlan.md)；這裡只列長期方向。

立即：Debug/Release build 在 Apple Silicon 上持續可成功、local install 與 ad-hoc signing 持續可用、詞庫 release 安裝前必須驗證、詞庫更新後可 reload 或乾淨 relaunch、維護 runtime 與詞庫 contract 文件。

下一階段：補 composition/candidate selection/punctuation/symbol table/lexicon fallback smoke tests、讓偏好設定成為維護中心、從 active Xcode project 移除未使用 targets 與 dead source trees、只在阻礙 build/signing/packaging/runtime 穩定時才替換 deprecated API。

之後：有測試後再重看候選窗 rendering、可考慮用 Swift 改寫偏好設定或小型 helper surface、可考慮用 Rust 或 Swift 做未來詞庫 builder/language model layer、更深的 engine rewrite 等行為被測試固定後再說。

## 測試基線

每個 cleanup 或 runtime change 都要維持：基本注音組字（`ㄋㄧˇ ㄏㄠˇ` -> `你好`）、候選窗顯示/選字/翻頁/取消、全型標點（`Shift+,` -> `，`）、符號表可從 `canned_messages` 顯示分類、Caps Lock/native ASCII 行為符合現代 macOS 慣例、倉頡與簡易維持可用（除非有明確決策移除）、已安裝的詞庫套件驗證失敗時 fallback 到內附套件、App 切換後不留下 stale marked text。

重要 app targets：TextEdit、Safari、Chrome、VS Code/Discord/Slack/Notion/Obsidian 等 Electron apps、Terminal。

## 非目標

短期內先不做：Swift rewrite、engine rewrite、舊 TSM loader support、Yahoo web services相關功能、第三方詞庫資料。

## AI coding agent 資訊揭露

2026-07 的詞彙編輯器（PhraseEditor）改寫由 AI coding agent（Fable 5）主導完成，動機與細節見 [PhraseEditorRewrite.md](PhraseEditorRewrite.md)。評估認為 PhraseEditor 是邊緣組件（使用者詞庫管理工具，不在核心輸入路徑上），不影響輸入法主線行為，所以用 AI 改寫的風險可控。改動範圍內我已盡可能逐項 review，包含 rowid 穩定性假設、WAL 並行讀寫、以及 MJSR 匯入匯出格式相容性。

這次改動把偏好設定與 CLI 的溝通機制從失效的 XPC 換成檔案 + 分散式通知，並移除了 `ChiaKeyServiceClient`。
