# 千秋輸入法詞庫 V2 Contract

狀態：設計草案（架構決定已定案，格式細節尚未實作與實測）

最後更新：2026-12-09

這份文件定義 V2 詞庫套件、它的發佈方式，以及 app 下載、驗證、安裝、清理 V2 詞庫的規則。
V1 的規則仍以 [LexiconContract.md](LexiconContract.md) 為準；兩者並行期間互不取代。

文中每一節標示「已決定」或「草案」。「已決定」是專案擁有者明確做出的決定，
修改前需要重新討論；「草案」是設計提案，實作時可依實測結果調整。

## 為什麼需要 V2

V1 的分數是合成刻度，bigram 存在 SQLite 的 `bigrams` 表。量測顯示改用真實機率、
以自有語料計數做線性內插後，正確率明顯提升，但需要 V1 做不到的兩件事：

1. 列數是現在的十倍以上，放在 SQLite 會到 1 GB 級。
2. unigram、bigram、backoff 必須是同一個刻度，舊引擎讀到新刻度會讓使用者加詞
   （-1.0、-0.89）壓過幾乎所有詞。

量測結果（top-1 完全相符，無學習、無上文）：

| 設定 | neutral 1,329 句 | LINE d1 12,011 句 |
|---|---|---|
| V1 現行詞庫 | 76.15% | 74.67% |
| 自有語料計數 ≥ 2，內插 | 80.44% | 79.01% |
| 同上加每詞 backoff | 80.74% | 79.24% |
| 全部詞對（含只出現 1 次） | 82.09% | 79.64% |

這些是原型數字，建置程式尚未進 repo。LINE d1 上相對 V1 是修好 969 句、弄壞 448 句，
弄壞的部分尚未分析（見「發佈前必須完成的工作」）。

## 架構決定（已決定）

1. V2 詞庫由新 repo `ChiaKey-Lexicon-V2` 發佈。
2. V1 與 V2 由同一份來源建置。新 repo 是唯一來源，同一條管線同時產出 V1 資料庫
   與 V2 套件；V1 資料庫發到舊 repo `ChiaKey-Lexicon` 的 release 與舊 CDN 路徑。
3. V1 不凍結，並行維護一段時間。
4. 先發 V2 詞庫，再發讀取 V2 的新版 app。
5. 發佈格式對 macOS 與 Windows 完全對稱，沒有平台專屬欄位或規則。
6. Manifest 要簽章。
7. GitHub release 是主要下載來源，CDN 是備援。
8. 驗證、安裝、啟用、清理的邏輯放在共用 C++（ChiaKeyCore），兩個平台同一份實作。
9. 靜止狀態下使用者電腦只保留一份詞庫。macOS 與 Windows 都不內建永久存在的詞庫。
   舊版本可以延後刪除，但不得長期佔用磁碟。
10. 語料文本不得存入或由 repo 再散布；由語料統計出的結果可以。
11. 目前寫死在引擎內、性質屬於詞庫的資料搬進詞庫（見「搬進詞庫的資料」）。

## 套件內容（草案）

一個 V2 release 是一組檔案：

| 檔名 | 角色 `role` | 內容 |
|---|---|---|
| `manifest.json` | — | 列出其餘檔案與版本資訊 |
| `manifest.json.sig` | — | manifest 的分離式簽章 |
| `lexicon.db` | `lexicon-db` | SQLite：unigram、注音表、聯想詞、標點、罐頭訊息、參數 |
| `bigrams.ckb` | `bigram-store` | 緊湊 bigram 檔 |

`lexicon.db` 不含 `bigrams` 表。兩個資料檔必須來自同一次建置，以 `pairing_id` 配對：
同一個 16 位元組的值寫在 `bigrams.ckb` 檔頭與 `lexicon.db` 的 metadata，
不相符時引擎必須拒用整個套件。

### Manifest

```json
{
  "format": 2,
  "version": "2027.01.3",
  "published_at": "2027-01-12T03:00:00Z",
  "key_id": "2026a",
  "files": [
    {
      "role": "lexicon-db",
      "name": "lexicon.db",
      "size": 31457280,
      "sha256": "<64 lowercase hex characters>"
    },
    {
      "role": "bigram-store",
      "name": "bigrams.ckb",
      "size": 72980000,
      "sha256": "<64 lowercase hex characters>"
    }
  ],
  "probes": [
    { "layout": "Standard", "keys": "su3cl3", "expect": "你好" }
  ]
}
```

規則，兩個平台一致：

1. 上列所有欄位都是必填。
2. `format` 是套件格式版本。引擎宣告自己支援的 `format` 集合，不在集合內就拒絕。
   不再使用 app 版號比對（V1 的 `minimum_app_version` 只有 Windows 執行）。
3. 每個 `role` 恰好出現一次；重複或缺少一律拒絕。不認得的 `role` 也拒絕，
   需要新增檔案種類時提高 `format`。
4. `name` 必須是安全的單一路徑元件。
5. Manifest 不含 URL。下載位置由用戶端依固定規則組出（見下節），
   因此不需要 URL 白名單，也不會有「manifest 指向別處」的問題。
6. `version` 沿用 `YYYY.MM.N`，與同一次建置產出的 V1 版號相同。
7. `published_at` 用於發布天數門檻（目前為 3 天）。
8. `probes` 是安裝前用真引擎執行的驗收條件。至少一筆的答案必須取決於上文，
   也就是只有 bigram 檔正確時才會通過；只驗「你好」擋不住分數全壞的 bigram 檔。
9. 遠端 manifest 的 `version` 不得為 `dev`，用戶端一律拒絕。

### 簽章

1. 演算法為 ECDSA P-256，對 `manifest.json` 的原始位元組做 SHA-256 後簽章。
   選它是因為 macOS（Security.framework）與 Windows（CNG）都有系統內建實作。
2. `manifest.json.sig` 是 DER 編碼簽章的 base64 文字。
3. App 內建一組公鑰，以 `key_id` 選用；不認得的 `key_id` 視為驗證失敗。
   內建多把公鑰是為了能輪替。
4. 私鑰只存在新 repo 的 CI 密鑰中。
5. 簽章無法阻擋重放舊版本，所以用戶端必須拒絕 `version` 低於「已安裝過的最高版本」
   的 manifest。這個最高版本另外記在根目錄的 `high-water.json`，不從 `current.json`
   推得，否則 `current.json` 遺失時舊套件又能裝回來。本機 `dev` 版本不參與比較。
6. App 內建一份已撤銷的 `key_id` 清單，命中即拒絕。金鑰外洩時的處理方式是發新版 app：
   撤銷舊鑰，並重設最高版本紀錄（外洩者可以簽出極大的版號來卡住之後的更新）。
7. 簽章驗過之後，資料檔只需比對 manifest 內的 `sha256` 與 `size`。
   V1 的「CDN 與 GitHub 兩邊校驗和交叉比對」在 V2 不再需要。

## 發佈位置（草案）

`<F>` 是套件格式版本（目前為 `2`）。每個格式有自己的指標，
這樣格式升級後，只支援舊格式的引擎仍然找得到它讀得懂的最新套件。

主要來源，GitHub：

```text
https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/latest/download/manifest-f<F>.json
https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/download/<version>/<name>
```

備援，CDN：

```text
https://cdn.chiaki.ch/chiakey/lexicon-v2/f<F>/manifest.json
https://cdn.chiaki.ch/chiakey/lexicon-v2/f<F>/<version>/<name>
```

1. Release tag 必須等於 manifest 的 `version`。
2. 兩個來源放的是位元組完全相同的檔案，包含 manifest 與簽章。
3. 取得 manifest：先試 GitHub；連線失敗、HTTP 錯誤或簽章不符才改試 CDN。
   簽章有效但版本不比已安裝的新，視為「沒有更新」，不再試另一個來源。
4. 取得資料檔：每個檔案各自先試 GitHub 再試 CDN，都以同一份已驗簽的 manifest
   比對 `size` 與 `sha256`。不會因為某個檔案下載失敗而改用另一份 manifest。
5. CDN 上只有各格式的 `manifest.json` 與 `manifest.json.sig` 是可變物件，且最後才更新。
6. 格式升級後，舊格式的指標繼續存在並停在最後一版；repo 中仍須保留該版 release。
7. 新 repo 裡不是詞庫套件的 release（例如機率表）必須標成非 latest，
   否則 `releases/latest/download/` 會對所有用戶端回 404。
8. V2 不得寫入 V1 的 CDN 路徑 `/chiakey/lexicon/`，也不得發到舊 repo。

## 本機安裝（草案）

根目錄與 V1 分開，新舊引擎同機時互不可見：

```text
macOS    ~/Library/Application Support/ChiaKey/LexiconV2
Windows  %APPDATA%\ChiaKeyUpdates\LexiconV2
```

兩個平台結構相同：

```text
LexiconV2/
  f2/
    packages/
      2027.01.3-1a2b3c4d5e6f/
        manifest.json
        manifest.json.sig
        lexicon.db
        bigrams.ckb
        in-use.lock
    current.json
    high-water.json
    last-used
    staging/
      <每次安裝一個隨機名稱的子目錄>
  install.lock
```

1. 每個格式一個子目錄 `f<F>`。引擎只讀寫自己支援的格式，同時支援多個時用最高的。
   新舊引擎同機（開發版與正式版並存、Windows 尚未結束的舊 DLL）因此不會互相刪掉對方的詞庫。
2. 套件目錄名是 `<version>-<manifest sha256 前 12 碼>`。
3. `current.json` 是唯一真相，內容為 `{"schema": 1, "package": "<目錄名>"}`，
   以寫入暫存檔再原子改名的方式更新。不使用 symlink。
   Windows 上讀取它時必須允許共用刪除，否則原子替換會失敗。
4. 偏好設定顯示的版本、更新比對的版本、引擎實際使用的套件，都必須由
   `current.json` 得出。
5. 引擎每天更新一次 `last-used` 的時間。格式子目錄超過 30 天沒有引擎使用時，
   由任何一個安裝者整個刪除。這是格式升級後回收舊格式詞庫的唯一途徑。

### 誰可以安裝與清理

只有「安裝者」可以下載、安裝、清理：macOS 是輸入法行程與偏好設定 app，
Windows 是背景更新程式（`ChiaKeySettings.exe`）。Windows 上載入引擎的各個宿主行程
（包含沒有寫入權的 AppContainer）只讀取，永遠不下載、不安裝、不清理。

1. 安裝與清理全程持有 `install.lock` 的獨佔鎖；拿不到就放棄這一輪。
2. 每次安裝使用 `staging/` 下自己的隨機子目錄，失敗時只刪自己的。
3. 引擎載入套件後，在整個使用期間持有該套件 `in-use.lock` 的共享鎖
   （macOS 用 `flock`，不用會被 SQLite 關檔連帶釋放的 `fcntl` 鎖；
   Windows 用不允許共用刪除的開啟控制代碼）。這個鎖獨立於資料檔，
   因為 mmap 之後關掉檔案描述元的檔案本身不帶任何鎖。

### 安裝流程

1. 下載 manifest 與簽章，驗簽，檢查 `format`、`version`、發布天數。
2. 下載資料檔到 `staging/`，比對 `size` 與 `sha256`。
3. 結構檢查：SQLite integrity、必要資料表與 metadata、`pairing_id` 相符、
   `bigrams.ckb` 檔頭與長度一致。
4. 用真引擎載入 staging 中的套件並執行所有 `probes`。
5. 全部通過才把目錄移入 `packages/`，更新 `current.json` 與 `high-water.json`。
6. 通知執行中的引擎重新載入。

引擎必須以唯讀方式開啟套件內的檔案，套件目錄內不得出現 journal 或其他寫入。
（V1 目前為了 ATTACH 學習資料庫而以可寫方式開啟詞庫；V2 需改成把詞庫 ATTACH 到
學習資料庫的連線上，或其他等價做法，這項尚未驗證。）

任何一步失敗都不得改動 `current.json`，並清掉 `staging/`。
因為驗證發生在啟用之前，V2 不保留「上一版」作為回退用途。

### 清理

1. 清理對象是 `packages/` 底下所有不是 `current.json` 所指的目錄，
   而不是「上一次安裝留下的那一個」。
2. 引擎確認已載入目前套件後執行清理；之後每次定時更新檢查都再執行一次。
3. 刪除前先對該套件的 `in-use.lock` 嘗試取得獨佔鎖；拿不到表示還有引擎在用，
   這一輪跳過，留待下一輪。
4. `staging/` 內超過一天的殘留一併刪除。
5. Manifest `version` 為 `dev` 的本機建置不刪。

結果是靜止狀態只有一份套件；兩份並存只發生在切換後到舊行程釋放檔案之間。

### 沒有可用套件時

`current.json` 不存在、所指套件缺檔或無法載入時，引擎先重讀一次 `current.json`
（可能剛好遇到切換），仍然不行才視為沒有詞庫。此時安裝者跳過每日節流與發布天數門檻，
立即下載最新版本；下載失敗時依 V1 現行的短間隔重試，不得連續重試。
唯讀的宿主行程只回報沒有詞庫，等安裝者處理。

### 安裝程式附帶的詞庫

macOS 的 .pkg 與 Windows 的安裝程式都附帶一份 V2 套件，安裝時以實際使用者的身分
走同一條安裝流程裝進使用者目錄，安裝程式的暫存檔隨後移除。
App 本體與系統目錄內不留詞庫。同一台機器的其他使用者第一次使用時走上一節的下載路徑。

共同發版時兩個平台必須附帶同一個詞庫版本，版本號記錄在 release 中。
（Windows 以原使用者身分執行安裝後步驟的做法尚未實測。）

## `lexicon.db`（草案）

### 分數刻度

所有分數都是真實機率的 log10。

1. `unigrams.probability` 是該讀音與該文字的 unigram 機率。
2. `unigrams.backoff` 是該詞作為前詞時的 backoff 權重的 log10。
3. Bigram 列的分數是已經內插完成的最終值，
   `log10(0.7 × P(後詞|前詞) × 讀音占比 + λ × P(後詞))`，由建置端算好。
4. 引擎的取分規則不變：節點分數取 `max(bigram 列, unigram + 前詞 backoff)`，
   再加詞長加分。這是 `max` 而不是標準 backoff 模型的「有列就只用列」，
   所以建置端必須保證每一列都不低於同一詞對的 `unigram + backoff`。
   上式的第二項正好等於 `unigram + backoff`，因此只要列與 backoff 用同一個 λ 就成立。
5. 第一版所有詞條使用同一個 λ（0.3）。引擎的 backoff 是以前詞「文字」為鍵，
   不分讀音，每詞各自的 λ 會在多音字上互相覆蓋；而量測顯示每詞 λ 只多 0.2 點。
6. 原型的正確率數字就是用這個未修改的 walker 量出來的。

### 資料表

沿用 V1 的表與特殊 qstring 慣例（`_punctuation_*`、`_passthru_*`、`_ctrl_*`、
`!`、`$`、`*`），差異如下：

1. 沒有 `bigrams` 表。
2. `chiaki_db_metadata.schema_version` 為 `2`，並新增 `pairing_id`。
3. 新增 `parameters` 表（key、value）。
4. 檔案必須能被引擎內建的 SQLite 3.6.11 開啟：不得使用 WAL 模式、
   `WITHOUT ROWID`、`STRICT` 資料表或該版本之後才有的功能。
   建置端的 CI 必須用 3.6.11 實際開啟一次作為檢查。

### 參數

引擎對每個參數都有內建預設值與允許範圍；缺少或超出範圍時使用內建值並記錄。
這是必要的，因為參數進了詞庫之後，詞庫更新就能在不發 app 的情況下改變引擎行為。

| key | 意義 | V1 寫死的位置 |
|---|---|---|
| `phrase_length_bonus` | 每多一個音節的加分 | `Node.cpp` `c_phraseLengthBonus` |
| `learned_bigram_score` | 學習到的 bigram 分數 | `LanguageModel.h` `LearnedBigramScore()` |
| `unigram_promotion` | 選字後的提升量 | `Node.h` `UnigramPromotion()` |
| `user_phrase_prior` | 使用者加詞的先驗分數 | 執行時取第 99 百分位 |
| `max_phrase_syllables` | 組詞最長音節數 | `Graph.h`、補全查詢、前綴上限三處 |

`user_phrase_prior` 改由建置端算好寫入，引擎不再於執行時掃描 unigram 表。

V1 的覆寫分數（100）、UNK 列（`*`，-99）在新刻度下是否仍然合適尚未檢查，
列入「發佈前必須完成的工作」。

## `bigrams.ckb`（草案）

唯讀、以 mmap 使用、全部 little-endian。

名詞：一個「詞條」是 `lexicon.db` 的一列 unigram（qstring 與文字）。
詞條依 qstring、再依文字的位元組順序排序後從 0 編號，
因此同一讀音的同音詞編號連續。

```text
檔頭（64 bytes）
   0  magic              4 bytes   "CKB2"
   4  format             u32       1
   8  pairing_id         16 bytes
  24  entry_count        u32       N
  28  row_count          u32       R
  32  score_min          f32       量化下界，目前 -12.0
  36  score_max          f32       量化上界，目前 0.0
  40  entry_offsets_at   u32       固定為 64
  44  strings_at         u32
  48  strings_length     u32
  52  row_offsets_at     u32
  56  rows_at            u32
  60  file_size          u32
詞條字串位移      u32 × (N+1)   相對於詞條字串區起點
詞條字串區        每個詞條為 qstring、0x00、文字、0x00
（補 0 對齊到 4 位元組）
列位移            u32 × (N+1)   前詞條 i 的列是 [列位移[i], 列位移[i+1])
列                u32 × R       高 24 位元為後詞條編號，低 8 位元為量化分數
```

各區段依上列順序緊接排列，只有字串區之後有對齊填補，
所以給定 N、R 與字串區長度時只有一種合法排列。檔案最大 4 GB。

1. 每個前詞條的列依後詞條編號遞增排列。
2. 分數還原為 `score_min + q × (score_max − score_min) / 255`。
   建置端先把分數截到 `[score_min, score_max]` 再量化。
3. 詞條數上限為 2^24，列數上限為 2^32 − 1。
4. 每個區段的起點對齊到 4 位元組，區段之間以 0 填補。
5. 排序一律是位元組順序，與 SQLite 的 collation 無關；編號由建置端決定並寫入本檔，
   引擎不自行從資料庫推算。
6. 句首 `!` 與句尾 `$` 必須是詞條，句首的 bigram 就是以 `!` 為前詞條的列。
7. 建置端（Rust）寫出的檔案必須通過引擎端 `BigramStore::verify()`；
   引擎的參考寫入器是 `BigramStoreWriter.h`。

檢查分兩層，因為完整檢查要讀過整個檔案，不適合每個宿主行程每次載入都做：

開啟時（每次載入，只讀檔頭）：
1. magic、format、`entry_count` 上限。
2. `score_min` 與 `score_max` 是有限值且前者小於後者。
3. 各區段位置等於唯一合法排列，`file_size` 等於實際檔案長度。
4. 字串區最後一個位元組是 0x00。

完整檢查（安裝前必做，`BigramStore::verify()`）：
1. 兩個位移陣列從 0 開始、單調不減、結尾等於所屬區段長度。
2. 每個詞條恰好兩個 0x00；詞條嚴格遞增且不重複。
3. 每個前詞條的列中，後詞條編號小於 N 且嚴格遞增。

查詢本身對越界的位移與編號有防護，通過開啟檢查但內容損毀的檔案只會查不到結果，
不會讀到檔案範圍之外。

查詢「前讀音、後讀音」：在詞條字串區二分搜尋得到兩個編號區間，
對每個前詞條在它的列區間內二分搜尋落在後讀音區間的列。
回傳內容與 V1 的 `LanguageModel::findBigrams` 相同（前詞文字、後詞文字、分數）。

V1 的 `findBigrams` 收到的是已經接成「前讀音 空白 後讀音」的單一字串，
而 `_passthru_*` 類的讀音本身以空白結尾，無法可靠地拆回兩段。
因此引擎新增 `LanguageModel::findBigramsForReadings(前讀音, 後讀音)`，`Graph.h` 改用它。
`LanguageModel::openBigramStore()` 開啟檔案後，詞庫的 `bigrams` 表不再被查詢。

實作狀態：讀取器、寫入器、轉檔與比對工具、測試已完成（`Scripts/test-bigram-store.sh`）。
把現行詞庫的 117.7 萬列轉檔後逐列讀回 0 筆遺失；gold set 上從 SQLite 讀與從檔案讀的
結果完全相同。尚未接到輸入法執行時（套件安裝流程還不存在），目前只有 gold-set 工具
能用 `--bigram-store` 載入。Windows 的 mmap 路徑已寫但尚未編譯驗證。

原型量測，1,641 萬列（計數 ≥ 2）：

| 項目 | 結果 |
|---|---|
| 檔案大小 | 69.6 MB（同樣資料在 SQLite 為 973 MB） |
| 8 位元量化 | 正確率與未量化相同 |
| 6 位元量化 | LINE d1 下降 0.24 點，不採用 |
| 查詢 | 每次約 0.26 微秒，與 SQLite 比對 4,004 個鍵 0 筆不一致 |

差值變長編碼可把列區段再縮約四成，第一版不做；需要時提高檔頭 `format`。

## 建置與同源（草案）

```text
本機：語料 ──統計──▶ 機率表（release 資產，repo 只記版本與雜湊）

CI：  來源資料 ──現有管線──▶ V1 資料庫 ──▶ 發到 ChiaKey-Lexicon 與 V1 CDN 路徑
                                 │
                 機率表 ─────────┴─重新計分──▶ V2 套件 ──▶ 發到 ChiaKey-Lexicon-V2
```

1. 語料文本只在本機，統計層只在本機執行，語料更新時才重算。
2. 機率表是統計後的結果，存為新 repo 的 release 資產供 CI 下載。
3. V2 的詞彙、讀音與多音字各讀音的比重取自同一次建置的 V1 資料庫，
   所以新增詞、排除詞、熱詞與 issue 流程只維護一次。
4. V1 停發後，V1 資料庫保留為內部中間產物。
5. 舊 repo 只剩發佈用途。它的 release tag 必須等於版本號、資產檔名不變、
   `releases/latest` 指向最新 V1，因為已出貨的 v1.2.x 安裝器寫死了這些。
6. 機率表中沒有的新詞只有 unigram 分數，直到下次重算。

## 與舊引擎、使用者資料的關係（草案）

1. 舊引擎看不到 V2：repo、CDN 路徑、本機目錄都不同，
   而且每個已出貨的安裝器只接受舊 repo 與 `/chiakey/lexicon/` 底下的網址。
2. 使用者資料庫（`SmartMandarinUserData.db`）仍由新舊引擎共用，
   裡面使用者加詞的分數永遠是 V1 刻度。學習表不得新增欄位。
   - 讀取：使用 V2 詞庫的引擎忽略 `user_unigrams` 裡存的分數與 backoff，
     查詢時一律代入 `user_phrase_prior` 與全域 backoff。存的值是各版 V1 詞庫當時算出的
     百分位，彼此無法區分，所以不做換算。
   - 寫入：使用 V2 詞庫時，所有寫入點（引擎加詞、啟動時的先驗遷移、macOS 片語編輯器、
     ChiaKeyCore 的 `UserPhraseStore`）一律寫入 -1.0，不得寫入由 V2 詞庫算出的值。
     -1.0 正是 V1 遷移程式會自動改寫成 V1 先驗的值，所以舊引擎讀到後行為正確。
   - 學習到的 bigram 讀取時本來就不採用儲存的分數，不受刻度影響。
3. 新引擎應保留讀取 V1 詞庫的能力，作為 V2 出問題時的退路。

## 搬進詞庫的資料

第一階段，與新計分一起上線：上節「參數」表列出的項目。

第二階段，各自獨立進行：

1. 繁體轉簡體對照表（6,439 筆，目前編譯進程式）。
2. 全形符號對照。macOS 與 Windows 目前對 `"`、`'`、`[`、`]`、`` ` `` 的輸出不同。
3. macOS 的 `DataTables/*.cin`，內容與資料庫重複，Windows 已改讀資料庫。

留在引擎：注音鍵盤配置、拼音規則、Windows 標點鍵盤版面、介面文字。

## 發佈前必須完成的工作

1. 處理新計分在 LINE d1 弄壞的句子。已分析（444 句、451 處），成因與狀態：
   - 單字次要讀音占比過高（13%，例如 ㄎㄨㄞˋ 的「會」贏過「快」）：讀音占比沿用 V1 的合成分數差，
     不是真實比例。把單字的次要讀音占比上限設為 1% 後，neutral +0.5 點、LINE d1 +0.6 點。
     建置端必須採用，或改成由語料估計。
   - 性別／人稱異體字（6%，他→她／它、你→妳）：在統計階段把異體字（含「她們」等 511 個詞）
     併入基本字，異體字作為前詞時沿用基本字的列。27 處全部消失，LINE d1 再 +0.2 點，
     其他題庫不變。建置端必須採用。
   - 題庫讀音與詞典不符（14%，例如「車子」的題庫讀音是 ㄗˇ 而詞典是 ˙ㄗ）：題庫的讀音是推測的，
     屬於題庫問題。只看沒有推測讀音的 1,350 句時，V1 75.7%、V2 79.9%。
   - 詞庫本來就沒有的詞（7%，例如「營位」）：新舊都靠單字拼湊，屬於缺詞。
   - 沿用 V1 既有政策的實測（疊在上面兩項之上）：
     「人工審查列優先」（overlay 的 11,226 列一律排在同組統計列之前）三個題庫 +1／0／+4 句，
     無害，採用。「不拆整詞」（詞對讀音相連等於某個詞的讀音就不產生）在 LINE d1 −37 句、
     consensus +4 句，內插模型下不宜原樣沿用。
   - 其餘既有政策的實測（再疊上「人工審查列優先」，基準 81.04／75.58／79.86%）：
     異體字正規化（OpenCC 臺灣用字加 rime 轉換表，411 個詞併入標準寫法）80.96／75.58／79.83%，
     差異全是「臺灣／台灣」這類用字慣例，正確率上沒有訊號，依用字政策決定即可。
     碎片降權清單（277 個碎片不算詞）81.04／75.58／79.85%，沒有幫助；
     該清單自帶的兩份回歸題庫在不套用清單時已是 24/25 與 15/15（V1 為 22/25 與 15/15），
     V2 不需要這份清單。unigram 排除清單已隨 V1 建置結果生效，不需另外處理。
   - 詞頻順序翻轉（23%）與上下文不同（34%）：換語料模型的正常進出，同類型修好的句子更多
     （修好 967、弄壞 444）。其中「稅＞睡」「逝世＞試試」顯示語料偏正式文體，
     是否調整各來源權重尚未實驗。
2. 重新推導熱詞、人工覆寫、使用者加詞與學習分數在新刻度下的值。
3. 處理 10 萬個自有語料中沒出現過的詞條（原型以 1e-8 墊底）。
4. 在聊天以外的文體上量測；目前的題庫都偏口語。
5. 以 v1.2.x 的實際安裝器確認它們對 V2 的網址與 manifest 一律拒絕。
   （程式碼中的網址白名單已查證；各版 app 內實際附帶的腳本尚未逐一確認。）
6. 檢查詞長加分、學習 bigram 分數（0.0）、覆寫分數（100）與 UNK 列在真實機率刻度下
   的相對強度。
7. 驗證詞庫可以改為唯讀開啟，以及 Windows 上已 mmap 但沒有開啟控制代碼的檔案
   能否被刪除。

## 上線順序

1. 引擎在分支實作 `bigrams.ckb` 讀取與新刻度（V2 的 CI 需要真引擎跑 probes）。
2. 完成上節的工作。
3. 建立 `ChiaKey-Lexicon-V2`，搬移完整 git 歷史，CI 同時產出 V1 與 V2。
4. 發出第一版 V2。此時沒有 app 讀它。
5. 發新版 app：共用 C++ 安裝邏輯、V2 讀取、兩個平台都不留內建詞庫。
6. 並行一段時間後停發 V1。
