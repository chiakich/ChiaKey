# 原版 Windows KeyKey 功能與 UI 對照

更新：2026-10-04。目標是恢復原版的本機輸入行為與可辨認的操作介面；此表不是「已完全一致」的宣告。

## 比較基準與來源

原始版本為 repo 中 `d87c1696b8987fb490c5dfb67752b7f13db8727a`（2012-12-03 開源提交）
的 `YahooKeyKey-Source-1.1.2528`。Windows 移除提交為 `7bdb7bc5c0dc40b45b736cdb07ae405bccbd3eae`
（2026-06-23）；其前一版 `b5c291c` 已經刪除 OneKey，因此完整功能盤點使用最初開源版，
並對照刪除前的 tree。歷史有另一條移除提交 `41087ab`，不要把兩條歷史當成兩個產品版本。

主要證據都是版本庫內的原始碼與繁體中文資源：

- `PreferenceApplications/Windows/TakaoPreference.cs` 與各 `Panel*.cs`／`*.zh-TW.resx`。
- `Loaders/Windows-IMM/BaseIMEServer/RPCService.cpp`：真正的按鍵分派，不只 UI 標籤。
- `Loaders/Windows-IMM/BaseIMEUI/BICandidateForm.cs`、`BIStatusBarForm*.cs`、`BISymbolForm.cs`、
  `BIKeyboardForm.cs`、`BIDictionaryForm.cs`。
- `Utilities/PhraseEditor/Windows/EditorForm.h`、`ReadingForm.h` 與本地化資源。

所有上述路徑都相對於原版 source 目錄；新前端在 `ChiaKey-Source/Loaders/Windows-TSF`。
原版是 IMM client＋RPC server＋C++/CLI／WinForms UI；新前端沿用目前已決定的 TSF in-process
架構。沒有將舊 framework tree 覆蓋到千秋，也沒有執行舊版安裝器。

## 功能對照

「已有」表示在目前程式碼找到功能，不代表已完成與舊版的 GUI 對照。「本批」表示已補上程式碼
與適用的自動測試；宿主實測仍須另列。

| 功能 | 原版 Windows 證據／行為 | 新前端狀態 |
|---|---|---|
| 好打／傳統注音、倉頡、簡易、泛用字表 | PanelGeneral 與各輸入法 Panel | 已有，共用現行核心與正式詞庫 |
| 輸入法選單管理 | ModulesSuppressedFromUI | 已有，隱藏項目不顯示，使用中的保留 |
| Ctrl+\\ 切換下一輸入法 | RPCService 呼叫 UseNextInputMethod | 本批修正，依選單順序循環並略過隱藏項目 |
| 單擊 Shift 切中英 | RPCService Shift 分支與 IgnoreShiftAsAlphanumericModeToggleKey | 已有；本批在 Caps Lock 模式啟用時停用 Shift 切換，保留勾選偏好 |
| 開啟時的中英模式 | 原版一律從中文開始 | 新增 `InitialInputMode`：中文（預設，同原版）／英文／上次使用；上次使用存在 TSF global compartment，切回其他程式時同步，跨程序與 Win32 宿主仍待實機（#44） |
| Caps Lock 英文模式 | EnablesCapsLockAsAlphanumericModeToggle、移除大小寫 latch | 本批補上；Caps Lock 開啟時英文小寫、Shift 英文大寫，仍待實機。未啟用時 Caps Lock 不影響中文模式，照樣組字，與微軟注音相同（原本會打出大寫英文，工作列卻仍顯示中文） |
| Ctrl+Space／Shift+Space | 原版 Ctrl+Space 交 Windows，Shift+Space 切全半形 | 現行 TSF 切中英／全半形保持；Windows 系統層行為待實機 |
| 簡繁切換快捷鍵 | ChineseConverterToggleKey，預設 Ctrl+Alt+S | 本批補上 a-z／無；普通 Ctrl+S 保留給宿主 |
| 重送最近文字 | RepeatLastCommitTextKey，預設 Ctrl+Alt+G | 本批補上，組字中不重送；保留實際已轉換文字。第三批改為同一登入工作階段的共享記憶體；跨程序測試通過，宿主實測仍待完成 |
| 字根反查 | ReverseLookup-Generic-cj-cin／Mandarin-bpmf-cin／HanyuPinyin | 本批載入現有反查 package，提供三種選擇與無；實際詞庫測試通過 |
| 提示視窗開關 | ShouldUseNotifyWindow | 第三批補上獨立通知窗，第六批補上原版滑入、右上角堆疊、漸層與模式通知；關閉通知保留反查 tooltip。外觀與宿主仍待 GUI |
| 注音 layout／選字鍵／buffer／空白／Esc／罕用字 | PanelPhonetic | 已有，原有核心與 TSF engine 測試保留 |
| 倉頡／簡易 auto-compose、clear-on-error、dynamic frequency／標點 | PanelCangjie／PanelSimplex | 已有；既有互斥規則與設定流程保留 |
| 泛用表設定／萬用字元／最大字根／空白選第一候選 | PanelGenericSettings | 已有；使用者 .cin 仍走現行 Generic 模組 |
| 橫式候選窗 | 原版 Windows 只有直式；Mac 的 `OneDimensionalCandidatePanelStyle` | 新增「候選字排列」直式／橫式，沿用 Mac 的 key；橫式一列含選字鍵與頁碼，←→ 移動、↑↓／空白換頁，停用多行展開。實機外觀待確認（#44） |
| 候選窗版型與顏色 | BICandidateForm 的色彩／版型常數 | 已有原版主要版型；本批補上 ColorDialog 與 Color signed-ARGB 設定。DPI／字型／定位仍須目視對照 |
| 自訂提示音／測試 | SoundFilename＝Default 或 WAV；PanelMisc | 本批補上自訂 WAV、測試、停用狀態與非同步播放，無效檔案回到系統音；音訊仍待實機 |
| 符號表與罐頭訊息 | BISymbolForm／BISmileyPanel | 已有資料、分類、送出與編輯；原版完整分類排序／按鈕密度仍待視覺對照 |
| 標點螢幕鍵盤 | BIKeyboardForm，Ctrl+Alt+, 開啟後選一鍵送符號 | 第二批補上 46 鍵、原版 420×127 版面／停用鍵／綠色鍵名、一次選鍵與滑鼠點選；物理按鍵走 DirectText，保留句子組字。焦點／外觀仍待實機 |
| 螢幕鍵盤跟隨游標 | KeyboardFormShouldFollowCursor | 第二批補上；預設停用，開啟時由 TSF selection 取得游標位置，跨螢幕邊界限制與 DPI scaling 尚待實機 |
| 詞彙增刪／詞文／讀音／匯入匯出 | EditorForm／ReadingForm／PanelPhrases | 已有，前批補上多音字選讀音與原子寫入；本批補上剪下／複製／貼上選單、依焦點操作與整列複製、說明／關於 |
| 設定的確定／取消／套用 | TakaoPreference | 已有；取消不寫未套用設定。本批新增欄位沿用同一儲存流程。設定視窗的位置與大小在關閉時另存於 SettingsWindow.plist，與設定值無關 |
| 關於頁與選單 | BIAboutPanel／BIStatusBarForm | 本批補上設定關於頁、語言列關於入口與詞彙編輯器關於；保留千秋名稱、版本與專案網址 |
| 獨立浮動狀態列、半透明、最小化到 system tray | BIStatusBarForm／PanelMisc | 目前暫停：TSF 不建立或連結浮動列元件，設定中不提供浮動列、半透明或 tray 選項；模式通知仍獨立保留 |
| 字典搜尋與歷史 | BIDictionaryForm 的 Yahoo 網路查詢／內嵌瀏覽器 | 第五批補上獨立字典、HTTPS 搜尋、八筆歷史、複製／全選與瀏覽器開啟；內嵌頁面改用 WebView2，舊 XML API／Flash 與將字典文字直接送回宿主的橋接未恢復 |
| OneKey／Evaluator／其他 around filters | BIStatusBarForm 動態 modules 選單 | OneKey 已在本 repo 明確移除；其餘不是僅補一個選單即可使用，需各自核對模組與資料契約 |
| 字數統計、今天／本週／總計／清除 | BIAboutPanel 依 WordCount 套件啟用 | 第三批補上可停用的 TSF 成功提交計數與關於頁今日／最近七天／累計／清除；SQLite 跨宿主原子更新，不儲存文字。原 DLL 套件設定尚未遷移 |
| signed plug-in 管理／移除 | PanelMisc 與 PVDLLLoadingSystem | 尚缺，現行核心使用 static packages；不可直接恢復舊 DLL 載入與簽章機制 |
| 自動更新 | PanelUpdate／FormAskDownload／FormDownload | 現行本體／詞庫雙管道已實作；產品發布與下載契約使用千秋，不復用 Yahoo 舊 endpoint |
| 繁中／簡中／英文 UI | zh-TW／zh-CN／default resx | 第四批補上繁中／簡中／英文偏好設定、詞彙編輯器、更新頁、原生選單與核心 locale；字典頁尚未加入，字串裁切與字型仍待 GUI |

## 本批按鍵與設定實作

`FrontendBehavior` 共用同一份 shortcut 分派、選單循環、Caps Lock ASCII case 與舊 Color ARGB
解析，供 TSF callback 與 engine test 使用。快捷鍵同時接到 OnTestKeyDown／OnKeyDown 與
OnPreservedKey，避免只測引擎而漏掉 TSF preserved-key 宿主。

新增設定沿用原版 key 名稱（Windows.plist）：EnablesCapsLockAsAlphanumericModeToggle、
ChineseConverterToggleKey、RepeatLastCommitTextKey、ShouldUseNotifyWindow、SoundFilename。
反查以 ReverseLookupMethod 指定現行 static package 的 identifier。切換反查會改 loader around
filter；只接受已初始化的模組，停用反查保留聯想詞 filter。一般設定選單顯示倉頡、注音、漢語拼音。

自訂顏色沿用 `Color <signed Int32 ARGB>`，GDI 使用 RGB channel，壞值回退預設色。聲音使用
PlaySound 的非同步檔案播放，避免在宿主 UI thread 等待整段音檔。

## 第二批標點螢幕鍵盤

原版 `BaseIMEServer.cpp` 的 PPK 表與 `BIKeyboardForm.cs` 含相同 46 個符號；
`BIKeyboardForm.Designer.cs` 的按鈕矩形、停用的 Tab／Enter／Shift 等鍵與 420×127 client size
作為版面基準。`CustomizedControls/BIKeyboardButton.cs` 的 Arial 6pt 綠色鍵名與 PMingLiU 11pt
黑色符號也沿用。現代系統的字型 fallback／DPI 與 GDI rendering 仍需視覺核對。

Ctrl+Alt+, 透過既有 preserved-key 註冊進入 TSF edit session，候選顯示期間不開啟。
鍵盤視窗不取得宿主焦點；物理選鍵使用原版 DirectText path，可將標點保留在好打句子組字中；
滑鼠點選沿用符號表的送出流程。一次選鍵後隱藏，Esc 關閉且不提交、不送出控制字元；
無效鍵關閉並依提示音設定發聲。切換輸入欄位／應用程式也關閉等待狀態。
新增 KeyboardFormShouldFollowCursor 設定，沿用原版預設 false。

第二批 x64／Win32 完整 CTest 各 5/5 通過（34.35／36.04 秒）。包括以正式詞庫組出「你好」
再送鍵盤逗號，確認留下「你好，」組字且 committedText 為空。這不是 TSF callback 或 GUI 的實測。

## 第三批浮動列、提示與共享狀態

浮動列依原版六操作順序接到現有 TSF 功能：輸入法、中英、簡繁、全半形、符號、設定。
ShouldUseTransparentStatusBar 使用 50% alpha；ShouldUseMiniMode 與 ShouldUseSystemTray
支援雙擊收合／還原，StatusWindow.plist 保留跨螢幕位置。每個前景 TIP 取得共享 owner，
其他宿主撤下浮動列／tray；Explorer tray flyout 不應使自己的 icon 消失。實際切換、DPI 與外觀尚待 GUI。

通知與反查 tooltip 分開，不再用候選窗代替通知。一秒後每 50ms 減少 20% opacity；
第六批改為多視窗堆疊與滑入動畫，詳見下節。安全模式不顯示新浮動 UI、不記錄字數或重送文字。

重送歷史使用按使用者 SID 與登入工作階段隔離的共享記憶體，明確 ACL／medium integrity
可供同一使用者的提升／一般宿主使用；x64 與 Win32 使用固定 layout，不落地文字，也不經系統剪貼簿。
只有實際成功提交才更新歷史；組字轉換的待提交內容延後至 EndComposition 成功。
共享最多 65,536 UTF-16 units，超長內容僅原 instance 能重送，其他 instance 不重送截斷／舊文字。
第七批由 ChiaKeyStateHost 持有工作階段 mapping，讓所有 TIP 退出後的新宿主仍可重送；啟動被 sandbox 阻擋時回退至原有 TIP 持有生命週期。

字數統計沿用原版按 Unicode code point 計數（包括標點與英文），由 TSF 成功提交時更新，
不是在核心尚未成功送進宿主時先加總。使用 WindowsWordCount.db 的 SQLite transaction，
資料只含日期／計數。預設關閉；關於頁提供開關、刷新與確認後清除。
最近七天按本機日曆日期計算，不用固定秒數跨 DST；舊版 YKAFWordCount.plist 未自動匯入。
SQLite 忙碌超過 50ms 會回報診斷而不阻塞打字更久，這種失敗會少計，尚需 GUI／壓力測試評估。

原生兩架構建置成功；完整 CTest 各 5/5（34.37／36.86 秒），最後共享 owner 變更後
兩架構 engine fixture 各 2/2 通過（1.00／1.05 秒）。新增真正子程序重送、Unicode code point、
午夜／七天窗口、並行計數與清除、超長歷史與通知時間測試。這些不等於 GUI 已驗證。

## 驗證邊界與下一步

本批以原生 MSVC x64／Win32 建置；兩架構 CTest 各 5/5 通過，包括正式詞庫的注音／拼音反查、
反查停用與未知 identifier、保留其他 filter，以及快捷鍵設定／循環／Caps Lock case／ARGB／通知
與重送歷史測試。原有更新、core smoke、空白、你好切詞 Tab、候選、Enter／Esc 測試也通過。

桌面仍受 RDP disconnected／locked 限制，沒有把編譯成功當成 GUI 已一致。待桌面可用時應先驗證
新快捷鍵在記事本／Edge 的 preserved-key 分派、Caps Lock 中途組字提交、反查提示、剪貼簿焦點、
設定全部九個頁面的 DPI／捲動／字型與顏色選取，以及標點螢幕鍵盤的滑鼠／一次選鍵／拖曳與跟隨游標。第三批浮動列／tray 已補程式碼，仍待實際 UI 對照。
Server 的成功不替代 Windows 11 Store app／非管理員／提升權限宿主與不同 DPI 的驗證。

本批沿用 windows-tsf／PR #16，以獨立 conventional commit 保留功能補齊與先前 review 修正的邊界。
依目前約定，push 前先提供驗證結果；未發表任何 GitHub comments。

## 第四批三語介面

Windows.plist 的 UiLanguage 可選 zh-TW、zh-CN 或 en；無效值回到繁中。
偏好設定、詞彙編輯器與更新訊息共用翻譯資源，簡中使用 HanConvert 的詞級轉換。
原生選單、浮動列、符號表與通知標題也使用此設定；使用者詞彙、罐頭訊息與自訂表名稱不翻譯。
新建核心 runtime 使用相同 locale，讓反查與核心訊息一致。核心 locale 在建立後固定，
因此變更語言後需重新開啟設定與使用中的打字應用程式。

x64／Win32 完整 CTest 各 5/5 通過（33.76／36.12 秒）。包含 DLL 的簡中轉換、
英文資源、無效 locale 回退與核心 locale 設定；三語畫面的裁切、DPI 與字型尚未 GUI 驗證。

## 第五批字典與搜尋歷史

原版 BIDictionaryForm 保留八筆不重複的 FIFO 搜尋歷史，並提供複製／全選。
新字典由語言列／浮動列設定選單的「字典…」或 ChiaKeySettings.exe /dictionary 開啟，
沿用 SizableToolWindow，可輸入中文／英文、Enter 查詢、重選歷史、複製／全選與瀏覽器開啟。
歷史只在視窗程序記憶體，不另外落地；WebView2 的網頁 profile 則在 LocalAppData/ChiaKey。
查詢由使用者操作才送出；使用目前 Yahoo HTTPS 搜尋頁，而非舊 HTTP XML API／Flash。

WebView2 SDK 1.0.3537.50 自 Microsoft 的 NuGet 下載，CMake 固定 SHA-256 驗證。
SDK 為 net462，沿用系統 C# 5／.NET Framework；組件、對應架構 loader 與授權檔一起打包。
Evergreen Runtime 為另外維護的系統元件；缺少或初始化失敗仍可用「瀏覽器開啟」。
不把 host object、WebMessage 或 SendString callback 暴露給外部網頁；舊版直接送回宿主的
字典功能尚未恢復。沒有擷取／重製第三方詞典內容，網頁內容與版型由 Yahoo 提供。

兩架構完整 CTest 各 5/5（33.23／36.69 秒），包含 Unicode／&／#／? 查詢編碼、
空／過長輸入拒絕、八筆唯一歷史、重查順序與 HTTPS 導覽限制。
本機 headless probe 成功載入兩架構 SDK／loader，均找到 Runtime 151.0.4129.78；
這不代表已建立或目視驗證 WebView2 視窗。安裝 Inno Setup 的指令遭工具政策拒絕，
尚未編譯修改後的安裝包；桌面顯示、網頁載入、複製與原版外觀仍待 GUI。

## 第六批模式通知與通知堆疊

對照 BINotifyForm／BIStatusBarForm.Notify：通知從目前螢幕右上角堆疊、10px 間隔，
以 10ms timer 滑入 10px／淡入，100ms 後等待一秒，再每 50ms 減少 20% opacity。
恢復黑底、兩段紫色漸層標題、白字與矩形邊框。各則訊息保留自己的 timer，最多八則；
小螢幕放不下時回到頂端並移除遮擋的舊通知。這是每個 TIP 內的堆疊，跨宿主集中佇列尚缺。

中英、全半形、簡繁及輸入法切換重新提供原版通知，沿用三語與通知開關。
相同狀態不重複通知，初始化與無 thread focus 不產生通知，安全模式也不顯示。
同批修正已成功 InsertTextAtSelection、後續 caret move 失敗時漏記字數／重送歷史；
組字 SetText 成功後保留待提交內容，只有真正 EndComposition 成功或宿主終止才記錄。

兩架構完整 CTest 各 5/5（37.95／30.41 秒）。新增滑入／等待／淡出邊界、
負座標／小 work area 堆疊定位與三語通知 fixture；真正宿主 caret failure、動畫與焦點需 GUI 驗證。

## 第七批重送歷史的工作階段生命週期

原版 RPC server 在使用者登入期間保留上次提交。新 ChiaKeyStateHost.exe 為無視窗原生程序，
只持有 SID／工作階段隔離的共享記憶體與同步事件，不載入詞庫、初始化輸入引擎或寫入文字檔。
首次成功提交時嘗試啟動；同一工作階段只允許一個，x64／Win32 使用同一固定 mapping layout。
一般 TIP 最多等待 readiness 50ms，啟動失敗後十秒內不重複建立程序；仍保留 TIP 內的共享 mapping。
所有原打字宿主關閉後，新的宿主可讀到最後內容；登出或 /stop 終止後清除記憶體。
安裝包提供對應架構 helper，解除安裝嘗試以 /stop 關閉目前使用者的 helper。
跨使用者解除安裝、AppContainer／低完整性啟動、提升／一般宿主切換與登入登出仍需 Windows 11 實機。

新增 fixture 真的啟動 helper、等待 readiness、關閉所有原 mapping 持有者，再從兩個新生命週期
讀取／更新，最後停止 helper 並確認 mapping 消失；缺少 executable 的失敗也有覆蓋。
兩架構完整 CTest 各 5/5（35.01／34.35 秒），測試 helper 都已退出，沒有留下常駐測試程序。

## 第八批浮動列開關與斷線建置圖示（第九批已移除浮動列選項）

新增「其他 → 顯示浮動狀態列」，對應 Windows.plist 的 ShouldShowStatusBar；預設開啟，
關閉後浮動列與其系統匣圖示一起隱藏，保留模式通知的獨立開關。設定 roundtrip fixture
覆蓋關閉／重新開啟。本機已關閉此設定，實際偏好設定視窗確認未勾選。

EC2 在 RDP 斷線時曾產生所有 alpha 都為零的 ICO，實際設定視窗出現黑色方塊。
圖示產生器改用 WPF SoftwareOnly、拒絕全透明影格，並提供符合 alpha 的 AND mask。
新版設定視窗的標題與關於圖示已目視確認正常；console 移交後重新產生 17 個圖示，105 個 DIB 影格均非全透明且 AND mask 與 alpha 相符。
浮動列原版外觀復原依使用者指示暫停。記事本已擷取中英與全半形通知，確認紫色標題／黑底白字；完整動畫、堆疊與多螢幕仍待驗證。

兩架構完整 CTest 各 5/5（x64 46.24 秒／Win32 63.99 秒）。目前已註冊
build/runtime-20261004/x64/Release 與 x86/Release 的 DLL，避免正在執行的宿主
鎖住舊版檔案。已開啟的應用程式仍需重新開啟才能載入新版。

Administrator session 2 已透過 tscon 移交到 console，RDP 斷線後仍為 Active；
實際以桌面工具啟動設定、擷取畫面、點擊頁籤並操作記事本，沒有 GetCursorPos 權限錯誤。
不需使用者保持 RDP 連線；鎖定／登出或重開機會中斷此條件，尚未驗證登入後自動恢復。

記事本已載入新版 x64 DLL，以逐鍵 su3cl3 組出你好、Left 移至中間、兩次 Tab：
實際 OutputDebugString 記錄 cursor=1、segment=1→2、committedUnits=0，組字保持兩字且
焦點留在編輯區。Enter 正常提交；半形閒置空白 eaten=0。實際記事本儲存的 UTF-8
檔案核對為 U+4F60 U+597D U+0020。閒置 Tab eaten=0、由記事本插入 tab。
Ctrl+Space 與 Shift+Space 顯示對應模式通知。完整候選窗／Esc 設定矩陣、
有效首聲注音完成、Edge、Win32 宿主、Windows 11 仍需後續實測。
## 第九批偏好設定排版與停用浮動列

對照原版 Windows 的 TakaoPreference、PanelGeneral／PanelPhonetic／PanelMisc 與繁體 resx，
以及 macOS 的 MainMenu.xib、TakaoPreference.m／TakaoPreference_Toolbar.m：保留圖示在上、
文字在下的九類工具列、基本功能／快速鍵等分組與 Windows 的確定／取消／套用操作。
原 500×520 視窗與固定座標無法容納新增功能，捲軸再縮窄內容，造成水平捲動、裁切，
關於頁的網站連結與字數統計也曾重疊。現改為可調整大小的視窗、獨立工具列與按鈕列、
以 TableLayoutPanel 自動量測的分組與可換行文字；較小 work area 僅需垂直捲動。
保留泛用字表萬用字元的單字元限制、既有偏好值與互斥選項。

浮動列暫停載入：CMake 不再連結 StatusWindow.cpp，TextService 移除浮動列物件、
初始化／更新及相關操作回呼。偏好設定與翻譯資源移除顯示浮動列、半透明、系統匣三項，
舊 plist 欄位仍保留，但不能啟動新版浮動列。模式提示與 Windows TSF 語言列維持獨立。
兩架構 DLL 均不再包含 ChiaKey.TSF.StatusWindow 類別字串。

新增三語排版 CTest，實際建立偏好控制項但不顯示視窗或保存偏好；保留產品字型，
檢查八個頁面於 600／720／900 邏輯寬度與 100%／150%／200% 字型及尺寸縮放下，
是否有水平溢位、文字裁切、浮動列選項，並驗證單字元限制與工具列快速鍵。
更新頁有非同步網路行為，沿用更新測試並以桌面工具目視檢查。
這些是模擬縮放，不能替代 Windows 11 實際 DPI／多螢幕切換。

完整 CTest：x64 8/8（81.60 秒），Win32 8/8（87.32 秒）；最後 UI 微調後再覆驗各架構三語。
console 桌面已目視檢查一般、注音、其他、關於與更新頁，更新完成後資訊／按鈕仍不重疊。
本機註冊 build/runtime-20261004-layout/x64/Release 與 x86/Release 的新版 DLL；
同步更新舊 runtime 路徑的設定程式，已開啟的打字宿主仍需重開才能載入新版 DLL。
## 發佈前自我檢查與新增 review

偏好工具列的 Enter 明確作為 input key，避免觸發視窗預設「確定」；
Space／Enter 啟用後抑制字元，修飾空白仍交回既有輸入流程。
圖示由資源複製後關閉 stream，隨工具列釋放；偏好 plist 使用獨立暫存檔，
避免另一程序占用 `.tmp` 時存檔失敗，並清理失敗寫入留下的暫存檔。

按鍵入口使用既有節流的設定重新整理。重打 helper 路徑在啟用時取得，
成功後不逐字重新查詢，啟動失敗每十秒重試；字數統計讀取不取得寫入鎖，
新 profile 的讀取不建立資料庫。統計初始化採交易，既有資料不逐字初始化；
設定／測試等待上限 1000ms，TIP 200ms。統計仍有一次同步交易，為可選功能；
磁碟錯誤或超出等待上限會回報失敗並記錄診斷，不宣稱無限等待下保證寫入。
內建 SQLite 3.6.11 不支援 WAL，沒有套用此建議。

狀態位置與計數使用 runtime 已採用的資料路徑，隔離測試不寫入真正使用者偏好；
浮動列依前節維持不載入。英文訊息標題「完成」修正為 Completed。
WebView2 SDK 即使快取損毀也會重新下載，仍要求原先固定的 SHA-256。
這些修正補有讀寫鎖定、隔離路徑、翻譯與工具列回歸測試。
