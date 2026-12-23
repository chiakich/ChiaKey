繁體中文 · [English](README.en.md)

# 千秋輸入法 ChiaKey

<img width="256" height="256" alt="千秋輸入法 ChiaKey" src="Docs/images/chiakey-icon.png" />

<img height="400" alt="Image" src="https://github.com/user-attachments/assets/c43697e2-e22e-4c08-95eb-1cfe36028774" />

千秋輸入法（ChiaKey）是一套支援 macOS 與 Windows 的繁體中文注音輸入法。它以 Yahoo! 奇摩輸入法 / KeyKey / OpenVanilla 的開源程式碼為基礎，保留 KeyKey 熟悉的輸入手感，並以重新建構的詞庫與語言模型，成為一套選字準確、反應迅速、可以每天使用的注音輸入法。Windows 版的安裝方式見下方〈Windows〉。

官方網站：[千秋輸入法 ChiaKey](https://chiaki.ch/works/chiakey)  
相關文章：[都 2026 年了，怎麼還有人在寫輸入法？](https://chiaki.ch/blog/writing-an-input-method-in-2026)  
媒體報導：[免費資源網路社群：Yahoo 奇摩輸入法 macOS 27 不能用？千秋輸入法免費接棒](https://free.com.tw/chiakey/)  

本專案專注於輸入法本體，詞庫在獨立的專案維護：v2.0 起使用 [千秋輸入法綜合詞庫 V2](https://github.com/chiakich/ChiaKey-Lexicon-V2)，v1.x 使用 [千秋輸入法綜合詞庫](https://github.com/chiakich/ChiaKey-Lexicon)。遇到缺詞、選字錯誤問題，請至對應的詞庫專案反應。

這不是 Yahoo 官方產品。原始碼依 BSD-style 授權釋出；詳見 [LICENSE](LICENSE)。Yahoo! 名稱與貢獻者姓名不得在未取得書面同意的情況下用於背書衍生產品。

> 感謝您的喜愛，若有餘力歡迎贊助與支持！贊助將用於支付蘋果開發者認證年費

#### 適用台灣信用卡 / Apple Pay / ATM / 超商代碼，亦可小額贊助：

[綠界贊助連結](https://p.ecpay.com.tw/2A3B186)

#### 適用台灣以外的贊助連結：

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/A0A21UAIV9)

## 下載

- [下載最新版 macOS 安裝包（.pkg）](https://cdn.chiaki.ch/chiakey/ChiaKey.pkg)
- [下載 Windows 版安裝檔（GitHub Releases）](https://github.com/chiakich/ChiaKey/releases/)
- [查看所有歷史版本](https://github.com/chiakich/ChiaKey/releases/)

macOS 安裝包會裝到目前使用者的 `~/Library/Input Methods`。
第一次安裝後若未自動啟動，請到「系統設定 > 鍵盤 > 文字輸入」新增「千秋輸入法」。若安裝後系統仍顯示舊版本或找不到輸入法，登出再登入一次通常可以解決。

備註：若需要全域安裝（讓同一台 Mac 上所有帳號都能使用），或用 MDM 批次部署，請使用命令列：

```sh
sudo installer -pkg ChiaKey.pkg -target /
```

此命令將會安裝到 `/Library/Input Methods`，需要管理員權限。

### 從 Yahoo! 奇摩輸入法搬家

如果這台 Mac 上還留著 Yahoo! 奇摩輸入法，可以在「千秋輸入法偏好設定」的「詞彙管理」分頁按「匯入 Yahoo! 奇摩輸入法資料…」，把當年的自訂詞、學習過的選字記錄，以及自訂訊息與 .cin 表格一併帶過來。

舊版的詞庫檔是加密的，只有那套輸入法本身讀得開，所以千秋輸入法是請它自己匯出。這代表舊版程式必須還能執行：它沒有 Apple Silicon 版本，在 M 系列晶片上需要安裝 Rosetta 2；而且匯出指令要靠執行中的舊輸入法回應，若按下按鈕後顯示沒有回應，請先切換到 Yahoo! 奇摩輸入法隨便打一個字把它喚醒，再回來按一次。

匯入不會覆蓋現有的自訂訊息或表格檔，重複的自訂詞會略過。

### 解除安裝

在「千秋輸入法偏好設定」的「更新」分頁按「移除 ChiaKey…」即可。預設會保留使用者自訂詞與設定（之後重新安裝可以直接接續使用）；勾選「同時刪除使用者自訂詞與設定」則會徹底移除。

也可以直接執行解除安裝 script：

```sh
Scripts/uninstall.sh
```

加上 `--purge` 會一併刪除自訂詞、詞庫與設定。全域安裝（`/Library/Input Methods`）需要另外以 `sudo rm -rf '/Library/Input Methods/ChiaKey.app'` 移除。

## Windows

自 `v1.2.7` 起，Windows 版與 macOS 使用同一版號共同發佈。在 [GitHub Releases](https://github.com/chiakich/ChiaKey/releases) 下載 `ChiaKey-Windows-<版本>-Setup.exe` 執行即可。GitHub release 的正式／Beta 標記依共同版本決定。

- 支援 Windows 10 / 11 的 x64 版，64 位元與 32 位元程式都能打字；Windows 11 ARM64 也可安裝（尚未在實機上測試）。
- 更新後，已開啟的程式會在輸入閒置時自動載入新版，不必切換輸入法。正在組字、操作候選字或符號窗時會延後，直到操作完成。首次從不支援自動重新載入的舊版升級，仍需重開程式一次。若輸入法清單裡沒有千秋輸入法，請到「設定 > 時間與語言 > 語言與地區」加入「中文 (繁體，台灣)」。
- 目前的安裝檔**尚未簽章**，簽章還在處理中。下載後執行時 SmartScreen 會跳出警告，按「其他資訊 > 仍要執行」即可；開啟了「智慧型應用程式控制」（Smart App Control）的電腦則會直接擋下，暫時無法使用。
- 解除安裝：「設定 > 應用程式 > 已安裝的應用程式」中的「千秋輸入法」。自訂詞、學習記錄與設定存在 `%APPDATA%\ChiaKey`，解除安裝時會保留。
- 「偏好設定 > 更新」可檢查並安裝本體與詞庫更新，本體與詞庫的自動更新各有獨立開關（預設皆開啟），可分別關閉；「接受 Beta 版」預設關閉。自動更新每天檢查一次，發布滿三天才自動更新；本體安裝需要 Windows 權限確認。詞庫驗證通過後於組字結束時切換，失敗則保留舊版。更新設定與外部詞庫存於 `%APPDATA%\ChiaKeyUpdates`。
- 打字完全在本機處理。只有更新程式會在檢查或下載更新時連線到 ChiaKey 的 GitHub releases 與詞庫 CDN，不會傳送任何輸入內容、自訂詞或學習記錄。

## 適合誰使用

千秋輸入法起步於延續 Yahoo! 奇摩輸入法 / KeyKey / OpenVanilla 的歷史脈絡，但現在它不只是紀念，而是一套實打實的高效注音輸入法：整句輸入時依前後文選字，選字準確，同時保有 KeyKey 輕巧、即時的輸入節奏。

它適合下列使用者：

1. 想要一套打完整句、不必回頭改同音字，又不吃記憶體、不必連網的日常注音輸入法。
2. 懷念 Yahoo! 奇摩輸入法的候選窗、組字與輸入節奏，或正從它搬家。
3. 需要同一套輸入法在 macOS 與 Windows 上都能使用，並保留倉頡、簡易與自訂 `.cin` 表格。
4. 想研究或延續 KeyKey / OpenVanilla 這套開源輸入法引擎與語言模型。

如果你想試試其他注音輸入法，也推薦：

1. [善解輸入法（BopoMola）](https://github.com/Nanako0129/BopoMola)：以選對同音字為第一優先的開源注音輸入法，在本機以小型模型重排候選，正確率極高。千秋輸入法 v2.0 受益於善解輸入法的技術協力。
2. [Project Key](https://koukeneko.github.io/Project-Key/)：依上下文選字的跨平台注音與拼音輸入法，以本機語言模型重排候選，正確率極高。
3. macOS 內建注音輸入方式：不需要額外安裝，和系統整合度最高。
4. [vChewing 唯音輸入法](https://vchewing.github.io/) 與其 [macOS repo](https://github.com/vChewing/vChewing-macOS)：功能面完整，支援多種鍵盤、拼音輸入、Sandbox、安全防護、輸出轉換與許多進階偏好設定。

## 關於詞庫與 bigram

Yahoo! 奇摩輸入法當年為人稱道的選字品質，很大一部分來自一套 bigram 語言模型。它決定了同音時「打完前一個詞，接哪個字才合理」。但這套 bigram 模型當年並未隨程式碼一起開源，因此無法沿用。

千秋輸入法的 bigram 是重新建構的。v2.0 的 [千秋輸入法綜合詞庫 V2](https://github.com/chiakich/ChiaKey-Lexicon-V2) 從真實文本計數：政府新聞稿、立法院公報、司法院裁判書、全國法規資料庫、PTT、噗浪與正體中文維基，unigram 與 bigram 都是語料中的機率，句首與句尾另有獨立的先驗，多音字各讀音的比例則取自 g2pW 標注的實際用法。v1.x 的 [千秋輸入法綜合詞庫](https://github.com/chiakich/ChiaKey-Lexicon) 則以既有開源詞庫為基底，疊加 Mozilla Common Voice 句料與經審核的台灣口語語料。

這是本專案投入最深的部分，兩者都透過可重現、來源可追蹤的 pipeline 產生，詳見各詞庫專案。

## 用部件組出不會念的字

遇到不知道讀音的字，可以用部件組出來。在好打注音依序打出各個部件的讀音，在還沒送出時按 `Ctrl+/`，再從候選字裡選。例如打「木木」按 `Ctrl+/` 會出現「林」，打「女子」會出現「好」。

在傳統注音則先按 `Ctrl+/`，再照平常的方式逐一選出部件；選到第二個「木」就會列出「林」，按 Enter、`Shift+1`～`Shift+9` 或滑鼠選取。繼續打第三個「木」則會改列「森」，按 Esc 離開。

一次可以用二到四個部件，好打注音會從最多部件的組合開始列；`Ctrl+/` 前面其他的字不受影響。清單最上面會顯示目前選到的字怎麼念，破音字最多列兩個讀音。Mac 也是按 `Control` 鍵。字的範圍以詞庫收錄的為限。部件資料來自 [BabelStone IDS](https://www.babelstone.co.uk/CJK/IDS.HTML)。

## 匯入自訂輸入法（cin 表格）

除了注音、倉頡與速成之外，千秋輸入法也保留了 OpenVanilla 的通用表格引擎，可以載入 `.cin` 對照表。倉頡、行列、大易、粵語拼音、客語、台語等以「打碼查字」為主的輸入法，都是這種格式。

以下為 macOS 的匯入方式；Windows 自訂表格存放於 `%APPDATA%\ChiaKey\Tables\Generic\`。

在「千秋輸入法偏好設定 > 自訂輸入法」按 **+** 選擇 `.cin` 檔即可匯入。匯入前會先顯示表格名稱、字詞數與選字鍵讓你確認；Big5 編碼的舊表格會自動轉成 UTF-8。匯入完成後，該輸入法就會出現在輸入選單中，也可以在「一般」分頁取消勾選，讓它不顯示在選單上。

選取清單中的表格再按 **−** 即可移除。只有你自己匯入的表格會列在這裡，內建的四個輸入法不受影響。

表格檔會存放在：

```
~/Library/Application Support/ChiaKey/DataTables/Generic/
```

也可以直接把 `.cin` 檔放進這個資料夾（檔名請使用英數字），登出再登入即可生效。
注意：請不要把檔案放進 app bundle 內部，那會讓程式安全性簽章失效，並且更新時會被覆蓋。

表格檔可以從 [chinese-opendesktop/cin-tables](https://github.com/chinese-opendesktop/cin-tables) 取得。該倉庫整體採用 CC0，但個別檔案可能另外標註授權，例如廣東話的 `cantonhk.cin` 在檔頭寫明是 GPL，而 `jyutping.cin`（粵拼）、`ile.cin`（廣東拼音）、`zyujam.cin`（粵語注音）則標為 Public Domain。使用前請自行確認檔案本身的授權說明。

## 目前狀態

這個 fork 的上游脈絡來自官方封存的 `YahooArchive/KeyKey`，目前的現代化工作則起始於 `vChewing/KeyKey-Boneyard` snapshot。

- 官方 Yahoo 封存: <https://github.com/YahooArchive/KeyKey>
- 最早 GitHub fork root: <https://github.com/Yi-Kai/KeyKey>
- Boneyard snapshot: <https://github.com/vChewing/KeyKey-Boneyard>

Note:

- `ChiaKey` 是 `Chiaki` 與 `KeyKey` 結合的諧音哏。
- 目前發佈主線維護 macOS InputMethodKit 與 Windows TSF 版本。
- macOS bundle id / TIS id 使用 `com.chiakey.inputmethod.ChiaKey`。
- macOS 使用者資料位於 `~/Library/Application Support/ChiaKey`；Windows 位於 `%APPDATA%\ChiaKey`。
- 詞庫由獨立 repo 發佈：v2.0 起為 `ChiaKey-Lexicon-V2`，v1.x 為 `ChiaKey-Lexicon`。
- `ChiaKeyCore` 提供共用輸入核心，Windows TSF 已接入，獨立 iOS host repo 也可透過此介面整合。

## 致謝

千秋輸入法 v2.0 的詞庫 [千秋輸入法綜合詞庫 V2](https://github.com/chiakich/ChiaKey-Lexicon-V2) 由以下資料與專案建成：

- **新酷音 / libchewing**、**Rime / rime-essay**、**唯音輸入法 / KeyKey-Boneyard**、**Mozc**、**國家教育研究院《通用詞頻表》**：詞表與讀音的來源。
- **行政院、大陸委員會、中央研究院、客家委員會、新北市政府**：依政府資料開放授權條款釋出的新聞稿。
- **立法院議事暨公報資訊網 / g0v `ly.govapi.tw`**：立法院公報發言。
- **司法院資料開放平臺**：依政府資料開放授權條款第 1 版釋出的裁判書，只用來計算統計。
- **法務部全國法規資料庫**：法律與命令全文（政府資料開放授權條款第 1 版）。
- **環境部、農業部、漁業署、國家發展委員會、內政部警政署、中央研究院、食品藥物管理署、衛生福利部、勞動部勞動力發展署、財政部關務署、國家科學及技術委員會、台灣中油**：政府資料開放平臺上的新聞稿與公告（政府資料開放授權條款第 1 版）。
- **PTT、噗浪與中文維基百科**：論壇、公開貼文與百科文本；PTT 文本取自 Hugging Face 上的公開資料集。
- **教育部《國語辭典簡編本》《重編國語辭典修訂本》**：多音詞的標準讀音。姓名標示：中華民國教育部。
- **g2pW**：多音字讀音標注模型。
- **OpenCC**：簡體字與異體字對照。
- **[善解輸入法（BopoMola）](https://github.com/Nanako0129/BopoMola)**：千秋輸入法 v2.0 受益於善解輸入法的技術協力。
- **金妤律師**：提供法律交流與意見。惟本致謝不構成其對本專案的正式法律意見、法律代理或任何擔保；本專案資料、授權與使用所生責任均不由其承擔。

## 開發與貢獻

macOS 使用支援 Apple Silicon 的現代 Xcode（已在 Xcode 26.5 驗證）；Windows 使用 MSVC、Windows SDK 與 CMake 3.21 以上。完整建置、測試與本機安裝／註冊流程見 [CONTRIBUTING.md](CONTRIBUTING.md)。

Commit message 請使用**單行 Conventional Commit**，例如 `fix(win): correct editing lock timestamp epoch`。Windows 專屬變更用 `win` scope，macOS 專屬變更用 `mac`；共用變更可省略平台 scope。Type 與 release notes 收錄規則見 [Commit message 規則](CONTRIBUTING.md#commit-message-規則)。

## 文件

- [CONTRIBUTING.md](CONTRIBUTING.md)：macOS／Windows 開發流程、測試、commit message 規則與維護邊界。
- [架構](Docs/Architecture.md)：產品範圍、runtime 路線、legacy cleanup 原則與測試基線。
- [專案目錄結構](Docs/ProjectStructure.md)：source tree 分層、host 邊界與獨立 iOS host repo 關係。
- [iOS 實作指南](Docs/iOSImplementation.md)：iOS keyboard extension 的 core 接法、repo 邊界與驗證入口。
- [Windows 實作指南](Docs/WindowsImplementation.md)：TSF 前端的架構決定、移植時必須遵守的事項與建置方式。
- [詞庫 contract](Docs/LexiconContract.md)：GitHub Release assets、SQLite 必要資料、驗證規則與 fallback 行為。
- [Release packaging](Docs/ReleasePackaging.md)：macOS `.pkg` 打包、簽章與 notarization，以及 macOS／Windows 共同發佈流程。
- [現代化 roadmap](Docs/ModernizationPlan.md)：已完成基線、下一步與延後事項。
- [OneKey 移除說明](Docs/LexiconOneKeyRemoval.md)：給詞庫 repo 的相容性說明。
