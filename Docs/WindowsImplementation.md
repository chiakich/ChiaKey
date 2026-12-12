# Windows 實作指南

最後更新：2026-10-05

功能與 UI 的歷史來源、已補齊項目及尚缺差異見 [原版 Windows KeyKey 對照](WindowsParity.md)。

這份文件說明已接入 `ChiaKeyCore` 的 Windows TSF 前端架構、移植限制與更新機制。

PR #18 的好打注音中文詞語補全已接入 Windows：三項橫向建議、Tab 補入、
Shift+Tab 循環與放開送出、滑鼠選取、未完成注音及自動同音字重判，沿用
「聯想詞提示」開關。行為、限制與驗證見 [中文詞語補全](ChinesePhraseCompletion.md)。

「外觀」的「候選字排列」可改成橫式，存於 `Windows.plist` 的 `OneDimensionalCandidatePanelStyle`
（`vertical` 預設、`horizontal`，與 Mac loader 同名）。核心依 `EngineConfig::horizontalCandidatePanel`
讓一般選字改用橫式面板；詞語補全也用同一個面板，`CandidateState::phraseCompletion` 區分兩者，
補全仍畫在文字上方、帶 TAB 提示，橫式選字畫在下方、帶選字鍵與頁碼。

遊戲的 UILess 候選字介面、診斷工具與實機驗證步驟見
[Windows 遊戲輸入相容性](WindowsGameCompatibility.md)。
開發環境、完整建置／測試、本機註冊及 commit message 規則集中在
[CONTRIBUTING.md](../CONTRIBUTING.md)。

## 目前狀態

### 共同發版

自 `v1.2.7` 起兩平台共用 `vX.Y.Z`／`vX.Y.Z-beta.N`，同一 GitHub release
包含 macOS `.pkg`、Windows `Setup.exe`、兩者的 `SHA256SUMS.txt` 及平台 notes。
Windows 仍標示為預覽版，GitHub release 的 stable／Beta 標記由共同版號決定。
兩邊成功才公開 release，draft 期間先上傳完整產物，避免舊 mac 更新器看到缺少
`.pkg` 的版本。Windows workflow 也支援手動建置測試用的 `win-vX.Y.Z-beta.N`，
必須提供與 CMake 專案版本相符的 tag（目前預設 `win-v0.1.0-beta.2`）；
僅建置，檢查完成後另行發布，不自動更新 CDN。

已出貨的 macOS 用戶端讀 `/chiakey/appcast.json`（schema 1、頂層 stable／beta 與 `.pkg` URL）；
2.0.0-beta.3 起改讀下面的 macOS 平台 feed。
平台 feed 在 `/chiakey/updates/macos/appcast.json` 與
`/chiakey/updates/windows/appcast.json`，同樣使用 schema 1，加上 platform 與
平台專屬 notes_url。詞庫維持既有共用介面。
Windows 先讀自己的 CDN feed，並與 GitHub SHA256SUMS.txt 交叉核對；失敗時
回到 GitHub，辨識共同 `v*` 及舊 `win-v*`，依實際 Windows installer 篩選。
同名重發的 `win-v0.1.0-beta.1` 測試預覽可直接更新至共同版本；重發前的原建置需手動安裝一次新版。

release notes 從 conventional commit messages 產生：win／mac scope 分平台，
未指定平台的使用者變更預設共用；舊提交依 Windows 關鍵字及檔案路徑分流。
使用 feat／fix／perf／revert 描述使用者變更，內部重構使用 refactor／chore。
workflow 的 notes_macos／notes_windows 可補充 Markdown，無須額外 JSON 檔。

`.github/workflows/core-msvc.yml` 在 `windows-latest` 上編譯核心並跑 smoke test，
另一個 job 編譯 TSF 前端（DLL、圖示、設定程式）並跑 `chiakey_tsf_engine_test`。
詞庫不在 git 裡，所以由一個 `macos-26` job 用 `install-lexicon-release.sh
--dry-run --keep-downloads` 下載並驗證，再以 artifact 交給 Windows job。

已在 Windows 上實際執行過的：注音組字、選字、標點、多 context 隔離、設定即時
重載、學習寫入落到磁碟，以及引擎一結束就存檔。

TSF 前端在 `ChiaKey-Source/Loaders/Windows-TSF`：inline 組字、仿 KeyKey 的候選窗、
語言列與工作列狀態圖示（中文模式依輸入法顯示「注／倉／簡／中」，保留英文與全半形狀態）、`ChiaKeySettings.exe` 設定程式，
以及倉頡、簡易與使用者 `.cin` 字表（`%APPDATA%\ChiaKey\Tables\Generic\*.cin`）。

設定程式與安裝器使用 Mac 的 `ChiaKey.icns` 角色圖示；建置時從該檔的 PNG
representation 產生 `app.ico`，同時嵌入設定程式的 Win32 圖示與 managed resource。
偏好設定採用可調整大小的視窗與自動量測分組，依現有 Windows／macOS 偏好設定的
圖示分類整理；小螢幕只做垂直捲動。三語排版與縮放 fixture 已接入 CTest。
浮動狀態列目前不編入 TSF，設定中不提供浮動列、半透明與系統匣選項。
模式通知與 Windows TSF 語言列保留；已載入自動更新層的宿主會在輸入閒置時自動載入新版 DLL（詳見 WindowsReload.md）。
偏好設定視窗直接讀取內嵌的橘色角色圖示；詞彙編輯器使用 Mac 的
`PhraseEditor.icns` 紫色角色圖示，轉成內嵌的 `phrase-editor.ico`。
TIP profile 的 `badge.ico` 則由 `qian.svg` 產生，
兩者不共用圖像，也不在「千」字背後繪製底色。

「一般設定」與語言列右鍵選單提供「簡體輸出」，預設關閉，選項保存於
`Preferences/Windows.plist` 的 `SimplifiedOutput`。送出文字時沿用 Mac
`OVOFHanConvert-TC2SC` 的詞級轉換（OpenCC `tw2s` 字典加上
`TaiwanToSimplifiedOverrides.txt`）；組字、候選與學習資料維持原始繁體。
英文、符號、emoji 與 UTF-16 surrogate pair 原樣保留；切換中英、焦點移動
和宿主結束組字時也會套用輸出轉換。

「一般設定」的「開啟輸入法時使用」決定每個程式第一次啟用千秋時的中英模式，保存於
`Windows.plist` 的 `InitialInputMode`（`Chinese` 預設、`English`、`LastUsed`）。
`LastUsed` 把使用者自己的切換（單擊 Shift 等切換鍵、語言列、選用輸入法）寫進
TSF global compartment，新程式啟用時與 `OnSetThreadFocus` 讀回並安靜套用；
熱重載還原、組字無法送出而被拒絕的切換與安全桌面不寫入，有組字的程式等使用者自己切換。
共享值的低兩位是模式，接著 14 位是每次寫入加一的計數，再上去 15 位是寫入執行緒的標記，
兩個程式同時從同一個舊值切換，除非標記剛好相同，也會寫出不同的值；
執行緒記住自己最後套用或寫入的值，`OnSetThreadFocus` 只跟隨還沒看過的新切換，所以程式裡自己的模式不會在切回來時被舊值蓋掉。

從外部改 `GUID_COMPARTMENT_KEYBOARD_OPENCLOSE` 的切換（工作列輸入指示器，或像 VB6 的
`IMEMode` 那樣每次取得焦點就呼叫 `ImmSetOpenStatus` 的宿主）只套用在該程式，不跳通知也
不同步：兩者分不出來，而後者會在每次焦點移動時把所有程式改成英文。
global compartment 只活在這次登入，登出後回到中文。Caps Lock 英文模式本來就跟著系統鍵盤狀態，
不另外同步。

AppContainer（開始選單搜尋、Store app）與桌面程式共用 `%APPDATA%\ChiaKey`：桌面程式
第一次建立它時會開放給 `ALL APPLICATION PACKAGES` 並標成 Low integrity。這代表任何
Store app 都讀得到學習資料庫，是刻意接受的取捨。共用目錄出現之前，AppContainer
先用自己的暫存目錄，之後每分鐘重試一次，成功就讓新的 `Engine` 搬過去。

## 架構決定：引擎放在 TSF DLL 裡

評估過三個前例後決定 in-process：

| 專案 | 引擎位置 |
|---|---|
| Yahoo KeyKey（2008，Windows） | server process，`BaseIMEServer` 經 MS RPC |
| RIME / Weasel | server process，`WeaselServerApp` |
| 新酷音 windows-chewing-tsf | in-process |

決定的理由是要做新注音那種 inline 虛線組字。`ITfContext`、edit session、
`ITfComposition` 與 `GUID_PROP_ATTRIBUTE` 都是應用程式 process 內的 COM 物件，
不能交給另一個 process 驅動。所以組字、display attribute 與候選窗無論如何都得在
DLL 裡。server 剩下的工作只有引擎與資料庫，卻得在每個按鍵上同步等一次 IPC。

新酷音是需求最接近的前例：注音、繁體、TSF、inline 組字，引擎在 process 內。
他們曾把 UI 拆到 `chewing_tip_host.exe`，四個月後以權限層級問題退回。

`Runtime` 就是 process 邊界的接縫。Yahoo 的 `BIServerRPCInterface.idl` 與它幾乎
一對一，所以日後若要拆成 server，不必重畫邊界。

## TSF 前端的移植來源

TSF 前端的移植起點是 [polobread/KeyKey](https://github.com/polobread/KeyKey) 的
`Source/Loaders/Windows-TSF` 開始。那是 MIT 授權，請保留 Chui-Ping Cheng 的版權
聲明。

目前 TSF 程式碼透過 `ChiaKeyEngine.cpp` 接觸 `ChiaKeyCore`，
`TextService.cpp` 負責 COM 與組字處理。

**要編在我們的 framework tree 上，不要合併他們的。** 他們的 OpenVanilla、
PlainVanilla、Formosa 已經與我們分歧很多，`Mandarin.cpp` 差了一千多行。

## 移植時必須遵守的事項

每一條都是實測踩到的，不是推測。

1. **`keyCode` 要填移位後的字元。** 引擎從 keyCode 判斷注音鍵，修飾鍵不影響這一
   步。送 `keyCode=','` 加 shift 會組出 ㄝ；要送 `keyCode='<'` 才會得到 `，`。
   polobread 的 `PrintableAsciiFromVirtualKey` 就是在做這件事，照用。
2. **必須定義 `WIN32`。** 引擎全部以 `WIN32` 判斷平台，MSVC 只預先定義 `_WIN32`。
   沒定義會靜默走進 POSIX 分支，然後炸在 `dirent.h`。`ChiaKeyCore/CMakeLists.txt`
   已處理，自己寫的 build 檔也要照做。
3. **在 TSF `Deactivate` 時銷毀 `Engine`。** 學習是在 context 結束時存檔的，app 關閉
   時 TSF 送的 `Deactivate` 就是唯一的存檔時機。polobread 在 `Deactivate` 裡做
   `engine_.reset()`，保留它。若為了避開 loader lock 而在 process 結束時刻意不銷毀
   `Runtime`（polobread 就是這樣），沒關係，存檔靠的是 `Engine` 而不是 `Runtime`。
4. **學習資料庫的 connection 絕不能用 `BEGIN IMMEDIATE`。** 詞庫通常裝在
   `Program Files` 底下，一般使用者對那裡是唯讀的。bundled SQLite 3.6.11 在主
   database 唯讀時會拒絕 `BEGIN IMMEDIATE`，即使要寫的是 ATTACH 上去的學習資料庫。
   現代 SQLite 不會這樣，所以 macOS 上測不出來。
5. **詞庫要以讀寫開啟。** 學習資料庫是 `ATTACH` 在詞庫 connection 上的，而被 ATTACH
   的資料庫會沿用唯讀旗標。`Runtime` 先用唯讀 connection 驗證詞庫，驗證通過才以
   讀寫開啟，這樣被拒絕的詞庫不會被寫入，學習也寫得進去。
6. **存檔跑在 app 的 UI thread 上。** `busy_timeout` 因此只設 200 毫秒。不要改成
   PhraseEditor 用的三秒，那會讓 app 在切換焦點時凍住。
7. **一個 process 一個 `Runtime`，一個文字欄位一個 `Engine`。** `Runtime` 有一把
   recursive mutex，所有 `Engine` 呼叫都經過它，TSF 多 thread 呼叫是安全的。

## Inline 組字：新注音的外觀

polobread 已經註冊了 `ITfDisplayAttributeProvider`，也會把 `GUID_PROP_ATTRIBUTE`
套到組字 range 上，但只有一個 `TF_LS_SOLID` 屬性。改成新酷音的雙屬性：

| 範圍 | 線型 | `bAttr` |
|---|---|---|
| 整段組字 | `TF_LS_DOT` | `TF_ATTR_INPUT` |
| 游標所在的詞段 | `TF_LS_SOLID` | `TF_ATTR_INPUT` |

切 range 需要的資料 `EngineState` 已經有了：`wordSegments` 與 `highlight`。

## 建置與測試

請依 [Windows 開發](../CONTRIBUTING.md#windows-開發) 準備 MSVC、Windows SDK、
CMake 與詞庫，建置 x64／Win32 前端並執行 CTest。該指南也包含
`Register-Tip.ps1` 註冊／解除註冊步驟；只測引擎核心時可使用其中的
`ChiaKeyCore` CMake 入口。

## 需要實機的項目

以下都是 GUI 行為，CI 做不到：

1. 註冊 TIP，需要系統管理員權限。
2. 在記事本、Word、Edge 裡實際打字。
3. 目視確認虛線與實線底線。
4. 在 Store app（AppContainer）與以系統管理員身分執行的記事本裡打字。這一項連
   RIME 都沒有看得到的處理，值得先確認。

### 空白鍵與 Tab 診斷

`OutputDebugString` 的 `ChiaKeyTsf` 日誌會記錄空白鍵／Tab 的 TSF 測試與引擎處理
狀態：修飾鍵、中英文／全半形模式、TSF 與引擎是否組字、候選窗、是否吃鍵、組字與
提交文字的 UTF-16 長度、游標與詞段長度；不記錄輸入文字內容。可用 Sysinternals
DebugView 的 Win32 capture 觀察實際宿主與引擎是否一致。

半形且沒有組字時，空白鍵應由宿主輸入 U+0020；中文全形模式則輸入 U+3000。
組字時空白鍵仍由引擎完成注音／開啟選字。好打注音輸入「你好」（標準鍵盤
`su3cl3`），按左方向鍵移到兩字之間，Tab 應切開詞段，再按一次還原；兩次都不
提交文字、不插入 tab、不移走欄位焦點。沒有組字時 Tab 交回宿主。並檢查方向鍵、
Enter、Esc、候選窗、Ctrl+Space 和 Shift+Space。

Windows Server 的原生 x64／Win32 CTest 可驗證引擎與更新／詞彙編輯邏輯，但無法
替代宿主的 TSF focus、候選窗定位與組字底線實測。RDP 中斷或桌面鎖定時也無法
驗證 GUI；仍須在 Windows 11 的記事本、Edge、Store app 與提升權限宿主確認。
從 Mac 遠端手測時，Mac 切到 ABC，Windows App 使用 Scancode，遠端 Windows
啟用千秋，以免客戶端輸入法或 Unicode 傳送繞過 TSF 的實體按鍵路徑。

## 尚未解決

- `Scripts/test-learning-store.sh` 裡的學習並發測試只在 macOS 跑，沒有進 Windows CI。
- 加詞寫入失敗時會顯示「該詞已經存在於資料庫中」。不再謊稱成功，但把寫入失敗
  說成已存在仍不對，需要讓 `addUserUnigram` 的回傳值多一種狀態。

## 按鍵成本與 SQLite 鎖定

2026-12-10 在 i7-8565U 上剖析（`chiakey_keystroke_bench`，5 萬個取樣）：每次按鍵的 CPU
有 54% 花在 SQLite 取得共享鎖的流程，其中檢查殘留日誌檔的 `GetFileAttributesW` 就佔 38%；
SQLite 真正查資料的部分不到 10%。原因是 autocommit 下每條查詢都對詞庫與使用者資料庫
各做一輪鎖定（每輪約 43 微秒），而每次按鍵有 4 到 6 條查詢。

- 作法：Smart Mandarin 處理一次按鍵或選字時包成一個讀取交易
  （`OVSQLiteReadBatch`，在 `OVSQLiteWrapper.h`）。`execute()` 會先結束它，
  學習資料的儲存因此照常自己開交易。直接執行預先編譯語句的寫入不經過 `execute()`，
  要自己先呼叫 `endReadBatch()`（目前只有 `LanguageModel::addUserUnigram`）；
  漏掉的話那筆寫入會併進讀取交易，到按鍵結束才提交，提交失敗就會遺失。
- 代價：共享鎖現在持有整個按鍵的處理時間，不只是單條查詢。別的行程此時存檔要等；
  單一按鍵超過 busy timeout（約 200 ms）時那次存檔會失敗，資料仍在記憶體，下次再寫。
- 實驗結果（Windows，改動前的量測碼）：每次按鍵 CPU 少 55% 到 68%，鎖定相關取樣少 95%。
  正式實作在 macOS 量到每次按鍵 0.172 → 0.119 ms。Windows（i7-8565U，同一時段交替跑
  `89f1f65` 與 `bf166e5`）每次按鍵 CPU：V1 2.42 → 0.99 ms，V2 2.14 → 1.06 ms；
  剖析中 `pagerSharedLock` 由 54% 降到 7.7%，剩下的成本是組字與配置記憶體。
  這台筆電不同時段差距很大，絕對值只能在同一時段內比較。
- 不可改用 `locking_mode=EXCLUSIVE`：每個宿主行程各有一份引擎，獨佔會擋住其他行程寫入
  使用者資料庫。
- 試過無效的：`cache_size`、`mmap_size`（內建 3.6.11 不支援）、`temp_store=MEMORY`。
- 交易之後的主要成本是選字演算法與記憶體配置，不是 SQLite。
- V1 載入慢的主因是使用者加詞預設分數的查詢：沒有索引，3.6.11 每次啟動都排序 37 萬列
  （440 到 520 ms）。已改成單次掃描後在 C++ 選出第 99 百分位，結果相同。
  Windows 上單獨量這條查詢：700 到 811 ms → 約 120 到 150 ms；V1 引擎載入 2180 → 314 ms。
- macOS 連結系統的 SQLite，Windows 編譯內建的 3.6.11，兩邊不是同一個版本。

## Windows 更新機制

偏好設定的「更新」頁開啟時即檢查本體與詞庫，也可分別手動檢查、下載與安裝。
兩者有獨立的自動更新開關，預設皆開啟；已儲存的關閉選項仍保留。
「接受 Beta 版」獨立勾選且預設關閉，套用後手動與背景檢查都使用該選項。
手動檢查與安裝不受三天等待期限制。開啟後，由同一個設定 EXE 的
`/update-background` 桌面 helper 在登入時執行；每分鐘查看設定與每日節流標記，
每天最多連網檢查一次，發布滿三天才自動安裝。下載與 DB 完整性驗證在 helper／
設定程式的背景執行緒處理，TSF DLL 不連網。失敗原因與最後檢查結果可在更新頁看到。

本體接受 `chiakich/ChiaKey` 的共同 `vX.Y.Z`／`vX.Y.Z-beta.N`，
也相容舊 `win-vX.Y.Z`／`win-vX.Y.Z-beta.N` release（排除 draft），尋找版本相符的 `ChiaKey-Windows-X.Y.Z-Setup.exe`，核對該 release 的
`SHA256SUMS.txt`。安裝前再核對下載內容，透過 Windows `runas` 啟動 Inno 安裝器，
使用者仍須回應 UAC 並完成安裝流程；取消不更動現有安裝。已開啟的應用程式在
輸入閒置時自動載入新版；首次從沒有自動載入層的舊版升級仍須重開一次。
新安裝器以原始桌面使用者執行 `/update-register`，把登入啟動
路徑改到新版；舊 helper 注意到路徑改變後退出，新 helper 接手。解除安裝移除啟動項。

詞庫採用與 Mac 相同的 CDN manifest，網路失敗時回到 GitHub。只接受詞庫 repo
release／CDN 的 HTTPS artifact URL，schema 1；DB 的 manifest SHA-256 必須與
GitHub release 校驗清單一致。WinSQLite 唯讀驗證 integrity、必要 tables／metadata、
最小筆數、Shift+, 標點、符號 plist 與禁止的 OneKey 資料，再由實際 bundled core
建立隔離 Runtime 並驗證「你好」組字。optional metadata 也核對 SHA-256。

外部詞庫與更新狀態存於 `%APPDATA%\ChiaKeyUpdates`，與 low-integrity 的學習資料
目錄分開。AppContainer 只有讀取權限，不能修改下載的 EXE 或詞庫啟用指標。
每次下載建立新版本目錄，再以 `File.Replace` 原子更新 `Lexicons/active.txt`；第一行
為目前目錄名、第二行為前一版。TSF 只接受安全目錄名，依序嘗試目前／前一版／內建 DB。
每個 Engine 在沒有組字時才接上新 Runtime，詞彙編輯器亦使用目前載入的 DB。
helper 若發現外部 DB 被移除或損壞，會驗證前一版並修正指標，讓下次檢查能重試。
保留舊版本檔案以供仍持有 SQLite handle 的應用程式繼續使用。

`chiakey_windows_updates` 是離線 CTest：以 fixture 取代網路、不寫入登入啟動項、不
啟動安裝器，涵蓋合法安裝、hash／SQLite／core 拒絕、回退、重新嘗試、Windows
頻道、快取竄改與三天／每日節流；原有 TSF engine test 另測指標解析。
正式發布前仍須實測網路下載、UAC／取消、登入排程、更新中組字與 AppContainer 載入。

## V2 詞庫套件

V2 詞庫的驗證、安裝、啟用、清理是共用 C++，規則見 `LexiconV2Contract.md`，
介面在 `ChiaKeyCore/LexiconPackage.h`。它與上面的 V1 詞庫更新並行，互不影響。
這部分在 macOS 上寫成；Windows 分支 2026-12-10 已用 MSVC 編譯，`chiakey_lexicon_package`
等 CTest 全數通過（片語編輯器改讀套件的部分是之後加的，尚未在 Windows 編譯）：

- 簽章用 CNG（`bcrypt`，已加進 `chiakey_core` 的連結）。測試內嵌一組 OpenSSL
  簽出的固定向量，CNG 的結果對不上時會直接失敗。
- 鎖是「開著的控制代碼」：引擎以 `FILE_SHARE_READ` 開啟 `in-use.lock`，
  安裝者以不共用的方式開啟來測試是否有人在用。目錄內有開啟的控制代碼時無法改名，
  所以清理時安裝者先關掉自己的控制代碼再改名，改名失敗就當作使用中。
- `current.json` 以允許共用刪除的方式讀取。這未必足以讓安裝者在讀取當下完成
  原子替換（`MoveFileExW`），所以寫入端會重試約半秒；實測若仍失敗，改用
  `SetFileInformationByHandle` 搭配 `FILE_RENAME_FLAG_POSIX_SEMANTICS`。
- 宿主行程（含 AppContainer）只用 `ActivePackage::Open`，它不寫任何東西；
  `Installer` 只給 `ChiaKeySettings.exe` 用。設定程式是 C#，需要先在 `ChiaKeyCoreC`
  加上對應的 C 介面。
- 引擎載入已接上但未在 Windows 編譯：`DefaultPaths` 把
  `%APPDATA%\ChiaKeyUpdates\LexiconV2` 填進 `RuntimePaths::lexiconPackageRoot`，
  `Runtime::Create` 有可用套件就用、否則用原本的 `lexiconDatabasePath`；
  `SharedRuntime` 每次刷新比對 `LexiconPackageState()`，套件換了就重建 runtime。
  目前沒有任何東西會安裝套件，所以在下載與安裝接上之前行為與現在相同。
  片語編輯器（`PhraseEditorExports.cpp`）仍拿 V1 詞庫路徑。
- 測試裡的符號連結案例在沒有建立連結權限時會退化成「檔案不存在」，結果相同。
