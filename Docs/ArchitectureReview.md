# 架構檢視（2026-12）

最後更新：2026-12-24

本文檢視整個 repo 的分層、重複與殘留，每項都在程式碼中查證過。行號以 main `8a1f9c9` 為準，
引擎的路徑與名稱已換成改名後的 Senshu。這裡只列建議，尚未動工；引擎改名已另外完成，見文末〈引擎改名〉。

## 結論

分層方向是對的：平台 host → `ChiaKeyCore` → OpenVanilla module → 引擎。問題集中在三處：

1. **引擎的測試沒有進 CI。** 後面每一步都靠這些測試把關，所以要最先補。
2. **同一件事有兩到三份實作，而且已經出現差異。** 使用者詞庫的匯入匯出、詞庫套件的開啟驗證、全形轉換、符號表合併都是如此。
3. **macOS host 沒有用 `ChiaKeyCore` 的 `Runtime`／`Engine`。** 第 2 點的重複多半由此而來。

不建議整體重寫，也不建議一次把 macOS 搬到 `Runtime`。先收斂重複的零件，最後再評估搬遷。

## 目前的結構

| 層 | macOS | Windows |
| --- | --- | --- |
| Host | `Loaders/OSX-IMK` | `Loaders/Windows-TSF` |
| 組裝 | `OpenVanillaLoader.mm` 自己組 `PVLoader` | `ChiaKeyCore::Runtime` 組 `PVLoader` |
| Module | 靜態 6 個 package，外加 4 個 bundle | 靜態 3 個 package |
| 引擎 | `OVIMMandarin` + `Frameworks/Senshu` + `Formosa` | 相同 |
| 建置 | `Takao.xcodeproj` | CMake |

macOS app 只從 `ChiaKeyCore` 編入 `LexiconPackageManifest`、`LexiconPackageSignature`、`LexiconPackageStore`
三個檔案，`ChiaKeyCore.cpp` 不在 Xcode 專案裡。

## 發現

依「價值對風險」排序。價值與風險都是相對判斷，不是量測值。

### 1. 引擎測試不在 CI（價值高、風險低）

- PR 上的程式檢查只有 `core-msvc.yml`（另有只檢查說明文字的 `pr-notes.yml`），內容是 `ChiaKeyCore` 與 TSF 的 CTest。
- 下列腳本在 `.github/` 裡完全沒有被引用，只能手動跑：`test-senshu-core.sh`、`test-learning-store.sh`、
  `test-bigram-store.sh`、`test-user-phrase-import.sh`、`test-legacy-import.sh`、`test-phrase-editor-import.sh`、
  `test-temporary-english-session.sh`。
- `Frameworks/Senshu/Tests` 的 19 個測試中，只有 `TestPhraseCompletion` 進了 CI
  （`Loaders/Windows-TSF/CMakeLists.txt:354`）。
- macOS app 也不會在 PR 上建置，要到發版才編譯（`release-macos.yml`）。`symbol-metadata.yml:3` 說明了原因：
  GitHub 的 macOS runner 常常排不到。

建議把 C++ 引擎測試登記到 `ChiaKeyCore/CMakeLists.txt` 的 CTest，讓現有的 Ubuntu job 執行。
能否直接在 Linux 編過還沒試，`-DOV_USE_SQLITE` 與系統 SQLite 的差異要先確認。

**2026-12-24 已處理 C++ 的部分**：測試登記在 `ChiaKeyCore/CMakeLists.txt`，單獨建置時才啟用（`CHIAKEY_ENGINE_TESTS`）。
Linux 用系統 SQLite 跑 17 個，Windows 用內附的 3.6.11 跑 16 個。`TestTypingRepair`、`TestSentenceLog` 測的是
只在 macOS 編譯的輸入記錄，仍只能在 macOS 跑；`TestUserPhraseImport` 需要 `unistd.h` 與較新的 SQLite，不在 Windows 跑。

Objective-C++ 的測試仍需要 macOS，可併入 `compatibility-checks`。

### 2. MJSR 匯入匯出有三份實作，行為已不同（價值高、風險中）

**2026-12-24 已處理**（[chiakich/ChiaKey#188](https://github.com/chiakich/ChiaKey/pull/188)）：三處都改用 `Senshu/Headers/UserPhraseArchive.h`，
`Scripts/test-user-phrase-parity.sh` 對照三條路徑。下面是當時的狀況。

| 位置 | 使用者 |
| --- | --- |
| `Senshu/Source/BPMFUserPhraseHelper.cpp:130` | macOS CLI 與 loader |
| `PhraseEditor/OSX/PEUserPhraseStore.mm:1055` 起 | macOS 詞彙編輯器與偏好設定 |
| `ChiaKeyCore/Source/UserPhraseStore.cpp:783` 起 | Windows 詞彙編輯器 |

已查到的差異：

- **欄位數**：CLI 要求至少 4 欄（`BPMFUserPhraseHelper.cpp:182`），另外兩份只要 2 欄
  （`PEUserPhraseStore.mm:1145`、`UserPhraseStore.cpp:819`）。同一份只有「詞、注音」的手寫檔，CLI 會靜默略過。
- **註解**：CLI 只認 `# ` 開頭（`:166`），另外兩份認所有 `#` 開頭的行。
- **舊權重**：編輯器與 Windows 匯入後會把舊的 −1.0 佔位值換成新先驗（`UserPhraseStore.cpp:838`），CLI 不做，
  要等輸入法初始化時才由 `OVIMSmartMandarin.cpp:1890` 補上。
- **匯出的資料表**：`LearningCacheTables` 的用意是讓各路徑共用同一份清單，但 macOS 編輯器匯出時把四張表寫死
  （`PEUserPhraseStore.mm:845`）。之後新增學習資料表時，這條路徑會漏掉。
- **大小上限**：256 MiB 與 96 MiB 各定義三次（`BPMFUserPhraseHelper.cpp:32`、`PEUserPhraseStore.mm:47`、
  `UserPhraseStore.cpp:53`）。

`legacy` 匯入（Yahoo! 奇摩舊檔，合併而不覆蓋）只有 macOS 編輯器有，屬於真正的功能差異，收斂時要保留。

建議抽出只依賴 sqlite3 的 `UserPhraseArchive`（讀、寫、還原學習資料），三處改成呼叫它。先用同一組檔案對三份實作
寫對照測試，固定現況，再決定每項差異採用哪一種行為。

### 3. 詞庫套件的「開啟並驗證」寫了六次（價值高、風險低）

**2026-12-24 已處理**（[chiakich/ChiaKey#187](https://github.com/chiakich/ChiaKey/pull/187)）：六處都改用 `ChiaKeyCore/LexiconDatabase.h` 的
`OpenLexiconDatabase()`。下面是當時的狀況。

每一處都是同一串：開連線、`ValidateChiaKeyPackageDatabase`、`CheckPairedBigramStore`，有的再加 `ProtectLexiconFromWrites`。

- `OpenVanillaLoader.mm:38`（已安裝套件）、`:69`（內附套件）
- `ChiaKeyCore.cpp:437`（內附）、`:592`（已安裝）、`:612`（暫存）
- `EditorLexicon.h:62`

漏掉其中一項檢查，後果是載入不成對的 bigram，或學習資料寫進唯讀詞庫。建議在 `ChiaKeyCore` 提供單一函式，
回傳連線、套件鎖與失敗原因，六處都改用它。

### 4. 全形轉換的結果在兩個平台不同（價值中、風險低，需要產品決定）

**2026-12-24 已處理**：依使用者決定統一成標準全形（原本 Windows 的結果），兩邊共用
`OVOFFullWidthCharacter/FullWidthText.h`。下面是當時的狀況。

- macOS 用查表（`OVOFFullWidthCharacter.cpp:36`）：`"` → `”`、`'` → `’`、`[` → `〔`、`]` → `〕`、`` ` `` → `‘`。
- Windows 用固定位移（`OutputFilter.cpp:71`）：同樣的字元得到 `＂`、`＇`、`［`、`］`、`｀`。

文件沒有記載這是刻意的差異。先決定要哪一種，再讓兩邊共用同一張表。

### 5. 組字器放在 module 的 header 裡（價值中、風險中）

- `SenshuComposer` 約 600 行，全部寫在 `ModulePackages/OVIMMandarin/OVIMSmartMandarin.h:91`，
  但它只操作 `Graph` 與 `LanguageModel`，屬於引擎。
- 結果是引擎反過來依賴上層：引擎的 6 個測試與 `Tools/WalkerGoldSet.cpp:51` 都要 include `OVIMMandarin` 的 header。
- `OVIMMandarin` 的 `handleKey` 長達 825 行（`OVIMSmartMandarin.cpp:480`–`1304`），混合了按鍵解析、標點、選字與加詞。

建議先把組字器與它的測試一起搬進引擎，內容不動；再把 `handleKey` 依按鍵類別拆成函式。第二步要等選字研究告一段落。

### 6. 引擎幾乎全在 header（價值中、風險中）

- `LanguageModel.h` 2157 行、`Graph.h` 1673 行、`Node.h` 751 行；`Source/Node.cpp` 只有 15 行，放四個可調參數。
- `LanguageModel` 同時負責查詞庫、學習資料的儲存與遷移（`:963`–`1370`）、編輯器的鎖與檔案時間戳（`:808`–`910`）、
  bigram／trigram 檔案的開啟（`:1612`–`1668`）。
- 檔內有 48 處 `virtual`，但目前只查到測試會繼承 `LanguageModel`（`TestLearningStore.cpp:972`），拆檔時可一併檢視。

建議先把學習資料那一塊拆成 `UserLearningStore`，再把實作移到 `.cpp`。
移出 inline 可能影響速度，要用 `Scripts/bench-keystrokes.sh` 前後量測。

### 7. source 清單手動維護（價值中、風險低）

**2026-12-24 已處理一部分**（[chiakich/ChiaKey#186](https://github.com/chiakich/ChiaKey/pull/186)）：`test-ios-core-syntax.sh` 改讀 `core-build-settings.sh`，
其餘清單仍是手動維護。下面是當時的狀況。

- 核心的 16 個檔案在 `core-build-settings.sh:14`、`ChiaKeyCore/CMakeLists.txt:71`、`test-ios-core-syntax.sh:35` 各列一次。
  `test-ios-core-syntax.sh:23` 的註解自己寫著要手動同步。
- 另外 4 支腳本（`test-senshu-core.sh`、`test-learning-store.sh`、`test-bigram-store.sh`、`eval-walker-goldset.sh`）
  各自列出 `Node.cpp`，還有多支測試自行列出 include 路徑。
- 模組識別字也重複：Xcode、CMake、shell 各一份。`CMakeLists.txt:99` 的註解說明了風險，寫錯仍可編譯，
  但執行時查不到資料。

建議讓 `test-ios-core-syntax.sh` 先改用 `core-build-settings.sh`，再讓測試都經過 CMake。Xcode 專案維持手動。

### 8. 設定鍵散落各處（價值中、風險中）

智慧注音的設定鍵以字串寫在五個地方：module（`OVIMSmartMandarin.cpp:1932`）、`ChiaKeyCore.cpp:126`、
`ChiaKeyEngine.cpp:835`、`SettingsForm.cs`、`TakaoSmartPhonetic.m`。新增一項設定要改五處，預設值也各寫一次。
C++ 的三處可共用一份鍵名與預設值。C# 與 Objective-C 用測試比對即可，不必產生程式碼。

**2026-12-24 已處理**：鍵名與預設值放在 `OVIMSmartMandarinSettings.h`，module、`ChiaKeyCore`（含 C API）與 TSF 共用。
`Scripts/tests/test_smart_mandarin_settings.py` 比對 C# 與 Objective-C，已登記在 `ChiaKeyCore` 的 CTest，PR 會執行。
鍵名各處一致，預設值有兩處不同：

- macOS 偏好設定的 `CandidateSelectionKeys` 原本預設為 `12345678`，開過偏好設定後，許氏與倚天 26 鍵的選字鍵會變成數字。
  已依使用者決定改為空字串，由 module 依鍵盤配置決定（許氏為 `asdfzxcv`，倚天 26 鍵為 `asdfjkl;`）。已存下的設定不轉換。
- 維持原狀：Windows 上 module 建構子的 `ShowCandidateListWithSpace`、`ClearComposingTextWithEsc` 初始值與其他地方相反。
  `ChiaKeyCore` 在載入 module 前就會寫入這兩個鍵，所以不影響使用者。

### 9. 符號表合併邏輯重複（價值低、風險低）

`ChiaKeyCore.cpp:238` 的註解寫明它與 macOS 的 `mergeCannedMessagesData`（`OpenVanillaLoader.mm:1038`）是同一套合併規則。
macOS 可改用核心版本。

**2026-12-24 已處理相同的部分**：兩邊並不完全相同。分類的走訪與日期過濾、`UserCannedMessages.txt` 的讀取是一樣的，
已移到 `ChiaKeyCore/CannedMessages.h` 共用。以下差異各自保留：

| 情況 | macOS | `ChiaKeyCore`（Windows） |
| --- | --- | --- |
| 沒有內容的分類、空的按鈕或訊息 | 保留 | 略過 |
| 沒有 `Name` 或不是 dictionary 的分類 | 合併時保留，符號視窗載入時會丟出例外 | 略過 |
| 訊息裡的 `\n` 兩個字元 | 不轉換 | 轉成換行 |
| `IsSymbolButtonList` 為 `1` | 不算 | 視為 true |
| `UserCannedMessages.txt` 用 CRLF 換行 | 每行留著 `\r` | 去掉 `\r` |
| 只有 `Name`、沒有 `Text` 的訊息 | 送出 `Name` | 略過 |
| 同時有 `Messages` 與 `IsSymbolButtonList` 的分類 | 顯示訊息清單 | 顯示符號按鈕 |
| 詞庫的 `canned_messages` | 經 `fetchLatestValueByKeyAndPopulateUserDB`，可取自使用者資料庫 | 只讀詞庫 |

### 10. 簽章模組機制已無作用（價值中、風險低）

- `YKSignedModuleLoadingSystem` 只載入 `/Library/Application Support/ChiaKey/SignedModules` 裡、用 Yahoo 時代金鑰簽過的
  模組（`OpenVanillaLoader.mm:547`）。repo 的打包流程沒有任何簽署步驟，也沒有對應私鑰。
- 一般的 `Modules` 目錄不驗簽就會載入（`OpenVanillaLoader.mm:563`），所以它也沒有提供實際保護。
- 相關的 `Keyring`、`Minotaur` 與 `ModuleSign` target 約 1,800 行。其中 `SQLiteCryptoInit.cpp`、`DevPublicKey.c`、
  `DevUserDBKeyPhrase.c`、`DevVendorDBKeyPhrase.c` 只彼此引用，外部沒有呼叫者，SEE 加密早已停用。

`BPMFUserPhraseHelper.cpp:242` 還借用 `Minotaur` 的十六進位解碼，要先換掉（第 2 項完成後自然消失）。
移除前請確認沒有使用者仍在用舊的簽章模組。`ACKNOWLEDGEMENTS` 的出處要保留。

### 11. 沒有被建置的程式碼（已處理）

2026-12-24 已刪除：10 個沒有納入建置的 `ModulePackages` 模組、重複的 `OVLoaderUserPersistence.cpp`、`Frameworks/Graphene`、
沒有被引用的 Ruby／Perl 腳本、`ExternalLibraries/zlib`，以及只處理 V1 資料庫的 `SenshuBuilder` 與 `PhraseTool`。

刻意保留：

- `TestOpenVanilla` 與 `UnitTest++`：是 OpenVanilla 的單元測試，只是不在 `Takao-All` 的相依鏈裡。
- `ModuleSign`：與簽章模組機制一起決定（第 10 項）。

### 12. 文件互相矛盾（價值中、風險低）

- `Architecture.md:24` 寫「暫時先不管 Windows」，`:95` 把 Windows loader 列為移除候選，`:119` 把 Windows 支援列為非目標。
  README 與 `ProjectStructure.md` 則把 Windows 列為正式發佈平台。
- `ProjectStructure.md` 的 Resources 一節仍說內附詞庫是 `ChiaKeySource.db`，但 2.0 起只載入 V2 套件（`Architecture.md` 自己也這樣寫）。
- `ProjectStructure.md` 說 source 清單以 `test-core-smoke.sh` 為準，實際已移到 `core-build-settings.sh`。

### 13. macOS 改用 `Runtime`（價值高、風險高，最後才做）

`OpenVanillaLoader.mm` 與 `ChiaKeyCore::Runtime` 各自組裝一次 `PVLoader`。合併後，第 3、8、9 項可以徹底解決。
但 macOS 有 `Runtime` 沒有的需求：背景 reload、bundle 模組、更多靜態 package，以及不同的偏好設定路徑。
建議先完成前面各項，再寫一份獨立設計。

## 建議順序

每一步都是一個可單獨 review 的 PR。

| 步驟 | 內容 | 對應 |
| --- | --- | --- |
| 1 | 引擎測試進 CI | 1 |
| 2 | 修正互相矛盾的文件 | 12 |
| 3 | 刪除沒有被建置的程式碼，分批進行 | 11 |
| 4 | `test-ios-core-syntax.sh` 共用 source 清單 | 7 |
| 5 | 合併詞庫套件的開啟驗證 | 3 |
| 6 | 決定全形對應表並共用 | 4 |
| 7 | 為三份 MJSR 實作寫對照測試，再抽出共用版本 | 2 |
| 8 | 移除簽章模組機制 | 10 |
| 9 | 組字器搬進引擎 | 5 |
| 10 | 拆出 `UserLearningStore` | 6 |
| 11 | 共用設定鍵與符號表合併 | 8、9 |
| 12 | 拆 `handleKey`；評估 macOS 改用 `Runtime` | 5、13 |

步驟 9、10、12 會大幅改動 `Graph.h`、`LanguageModel.h` 與 `OVIMSmartMandarin.*`，應等選字研究合併後再做。

## 引擎改名

引擎原名 Manjusri，2026-12-24 改名為 Senshu（千秋）。這次只改名稱，不改行為。原作者的著作權聲明都保留。

### 改了什麼

| 原名 | 新名 |
| --- | --- |
| `Frameworks/Manjusri`、`HeaderShims/Manjusri` | `Frameworks/Senshu`、`HeaderShims/Senshu` |
| `Manjusri` namespace、`Manjusri.h` | `Senshu`、`Senshu.h` |
| `MJSR*.h`（六個） | 去掉 `MJSR`，例如 `UserPhrasePrior.h` |
| `ManjusriComposer`、`ManjusriBuilder`、`libManjusri.a` | `SenshuComposer`、`SenshuBuilder`、`libSenshu.a` |
| `MANJUSRI_*`、`MJSR_MAX_*` | `SENSHU_*`、`SENSHU_MAX_*` |
| `Scripts/test-manjusri-core.sh` | `Scripts/test-senshu-core.sh` |

### 刻意保留的舊名稱

| 名稱 | 原因 |
| --- | --- |
| `MJSR version 1.0.0`，以及提到 MJSR 格式的註解與文件 | 匯出檔的檔頭，與 Yahoo! 奇摩輸入法互通 |
| `"mjsrexport"` | 解開舊匯出檔的金鑰，只有常數名稱改為 `SENSHU_EXPORT_KEY` |
| `Manjusri-bpmf-cin` | 舊資料庫的資料表名稱 |
| `ACKNOWLEDGEMENTS`、`CONTRIBUTING.md` 的 Manjusri | 說明引擎的出處 |

使用者資料庫與現行詞庫的表名、欄名都不含舊名稱，不受影響。

### 其他 repo

- **`ChiaKey-Lexicon-V2/tools/package.sh:14`** 直接引用舊路徑 `Frameworks/Manjusri`，預設指向旁邊的 `../ChiaKey`。
  改名合併後，本機建置會失敗，必須同時更新。它的 CI 用 `engine.lock` 固定引擎版本，更新 lock 時才會遇到。
- `ChiaKey-iOS` 的 Xcode 專案引用 `Vendor/ChiaKey/.../Manjusri`。更新它的 submodule 時才需要跟著改。
- `ChiaKey-Lexicon` 只在文件與註解提到，不影響執行。

### 未合併的工作（2026-12-24）

沒有開啟中的 PR。下列分支改到會被改名的檔案：

| 分支 | 現況 |
| --- | --- |
| `fix/lexicon-package-failure-reason`（只在 origin） | 目前可乾淨合併。若還要，最好先合併 |
| `feat/traditional-punctuation-width`、`exp/bos-next-reading`、`exp/near-tie-generalization`、`feat/typing-repair-log`、`dev/viterbi-daily`、`worktree-agent-aa4dff238071c6a28` | 改名前就已與 main 衝突 |
| worktree `ChiaKey-bigram-override`、`ChiaKey-lm` | `Node.h`、`WalkerGoldSet.cpp` 有未 commit 的修改 |

`feat/bigram-store` 的內容已在 main，檢視當時沒有未 commit 的修改。

建議在選字研究開始改引擎之前合併這個分支。若研究先動工，就等它合併後，再於最新的 main 重做改名。

## 驗證範圍

- 重複與殘留的結論來自讀程式碼與搜尋引用，沒有逐項實際移除後再建置。
- 改名前的基準：macOS Release build 成功，14 支測試腳本以 2026 年 6 月的 V1 詞庫通過；`test-core-smoke.sh`
  在該詞庫下因缺少聯想詞而失敗，改用較新的 V1 詞庫後通過。
- 改名後：同一組 15 支測試腳本（使用較新的 V1 詞庫）與 macOS Release build 都通過。
- 沒有建置 Windows 與 iOS。
