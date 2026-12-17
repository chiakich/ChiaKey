# 千秋輸入法詞庫 V2 Contract

狀態：設計草案（架構決定已定案，格式細節尚未實作與實測）

最後更新：2026-12-11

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
2. V1 與 V2 各自建置、互不依賴。V1 照原本的管線發到舊 repo `ChiaKey-Lexicon` 的
   release 與舊 CDN 路徑；V2 不讀 V1 的建置結果，V1 也不從 V2 拿資料。
3. V1 不凍結，並行維護一段時間。
4. 先發 V2 詞庫，再發讀取 V2 的新版 app。
5. 發佈格式對 macOS 與 Windows 完全對稱，沒有平台專屬欄位或規則。
6. Manifest 要簽章。
7. CDN 是主要下載來源，GitHub release 是備援（GitHub 的下載網域在中國大陸常連不上；R2 對外流量不收費）。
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
| `chars.ckc` | `char-pair-store` | 字對分數（只有 format 3） |
| `trigrams.ckt` | `trigram-store` | 詞 trigram 加分（只有 format 3） |

format 3 是 format 2 加上兩個情境檔（見「`chars.ckc` 與 `trigrams.ckt`」），
而且它的 `bigrams.ckb` 是 12 位元分數（檔頭 format 2）；format 2 套件的 `bigrams.ckb`
維持 8 位元（檔頭 format 1），因為已發布的 beta 只讀得懂這種。
兩者的 `bigrams.ckb` 不同，同一個 release 不能同時供應兩種格式，所以 format 3 開始發布後
不再發布 format 2：已發布的 beta 停在最後一個 format 2 版本，更新 app 後改收 format 3。
建置端在 `bigrams.ckb` 為 12 位元時必須拒絕寫出 format 2 的 manifest。

`lexicon.db` 不含 `bigrams` 表。兩個資料檔必須來自同一次建置，以 `pairing_id` 配對：
同一個 16 位元組的值寫在 `bigrams.ckb` 檔頭與 `lexicon.db` 的 metadata
（`chiaki_db_metadata` 的 `pairing_id`，值為 32 個小寫十六進位字元），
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

1. 上列所有欄位都是必填。不認得的欄位忽略，因此新增選填欄位不需要提高 `format`；
   重複的鍵、結尾多餘的位元組、非 UTF-8 字串一律拒絕。檔案上限 64 KB。
2. `format` 是套件格式版本。引擎宣告自己支援的 `format` 集合，不在集合內就拒絕。
   不再使用 app 版號比對（V1 的 `minimum_app_version` 只有 Windows 執行）。
3. 每個 `role` 恰好出現一次；重複或缺少一律拒絕。不認得的 `role` 也拒絕，
   需要新增檔案種類時提高 `format`。format 2 恰好有 `lexicon-db`、`bigram-store`
   兩個角色；format 3 另外恰好多 `char-pair-store`、`trigram-store`。
4. `name` 必須是安全的單一路徑元件：只含 `A-Z a-z 0-9 . _ -`，不以 `.` 或 `-` 開頭、
   不以 `.` 結尾，不得是 `manifest.json`、`manifest.json.sig`、`in-use.lock`，
   且不分大小寫不得互相重複。
5. Manifest 不含 URL。下載位置由用戶端依固定規則組出（見下節），
   因此不需要 URL 白名單，也不會有「manifest 指向別處」的問題。
6. `version` 沿用 `YYYY.MM.N` 的格式，但由 V2 自己編號，與 V1 版號無關。
7. `published_at` 用於發布天數門檻（目前為 3 天）。
8. `probes` 是安裝前用真引擎執行的驗收條件。至少一筆的答案必須取決於上文，
   也就是只有 bigram 檔正確時才會通過；只驗「你好」擋不住分數全壞的 bigram 檔。
9. 遠端 manifest 的 `version` 不得為 `dev`，用戶端一律拒絕。
10. `bigram-store` 的 `name` 必須是 `bigrams.ckb`，`char-pair-store` 必須是
    `chars.ckc`，`trigram-store` 必須是 `trigrams.ckt`：引擎以這些固定檔名在
    `lexicon.db` 旁邊尋找它們。
11. probe 的 `layout` 必須是引擎認得的名稱（`Standard`、`ETen`、`Hsu`、`ETen26`），
    `keys` 只能是可列印的 ASCII，輸入完不得停在未完成的音節。

### 簽章

1. 演算法為 ECDSA P-256，對 `manifest.json` 的原始位元組做 SHA-256 後簽章。
   選它是因為 macOS（Security.framework）與 Windows（CNG）都有系統內建實作。
2. `manifest.json.sig` 是 DER 編碼簽章的 base64 文字。
3. App 內建一組公鑰（未壓縮的 P-256 點，`04 || X || Y`）。內建多把公鑰是為了能輪替。
   驗簽時逐一嘗試所有未撤銷的公鑰，通過後才解析 manifest，並要求 manifest 的 `key_id`
   等於實際驗過的那一把；不相符或沒有任何一把通過都視為驗證失敗。
   這樣未經驗簽的內容不會進到 JSON 解析器。
4. 私鑰只存在新 repo 的 CI 密鑰中。
5. 簽章無法阻擋重放舊版本，所以用戶端必須拒絕 `version` 低於「已安裝過的最高版本」
   的 manifest。這個最高版本另外記在格式子目錄的 `high-water.json`，內容為
   `{"schema": 1, "version": "<版本>", "key_id": "<簽出該版本的金鑰>"}`，
   在啟用套件之前寫入。它不只從 `current.json` 推得，否則 `current.json` 遺失時舊套件
   又能裝回來；實際門檻取這份紀錄與目前已安裝版本兩者較高者，所以紀錄遺失或損毀時
   仍有已安裝版本把關。版本相同不算回退（遺失的套件靠它裝回來）。
   檢查剛取得的 manifest 時，低於門檻視為「沒有更新」（落後的來源，不必改試另一個）；
   安裝時低於門檻則拒絕。
   本機 `dev` 版本不參與比較。
6. App 內建一份已撤銷的 `key_id` 清單，命中即拒絕。金鑰外洩時的處理方式是發新版 app：
   撤銷舊鑰，並重設最高版本紀錄（外洩者可以簽出極大的版號來卡住之後的更新）。
   重設不需要額外機制：`high-water.json` 的 `key_id` 已被撤銷時，整筆紀錄作廢。
   目前套件若由已撤銷的金鑰簽出，安裝者把它當成「沒有可用套件」：不計入門檻、
   不拿它的版本判斷有沒有更新，並立即下載取代（見「沒有可用套件時」）。
   引擎在取代完成前繼續使用它，取代後由清理移除。
7. 簽章驗過之後，資料檔只需比對 manifest 內的 `sha256` 與 `size`。
   V1 的「CDN 與 GitHub 兩邊校驗和交叉比對」在 V2 不再需要。
8. 橢圓曲線運算使用系統實作（macOS 為 `SecKeyVerifySignature`，Windows 為 CNG 的
   `BCryptVerifySignature`），不引入第三方函式庫。base64 與 DER 由共用程式嚴格解析
   （每個簽章只有一種合法編碼）後才交給系統，因此兩個平台接受的輸入集合相同。
   SHA-256 是共用的可攜實作。

## 發佈位置（草案）

`<F>` 是套件格式版本（目前為 `2` 與 `3`）。每個格式有自己的指標，
這樣格式升級後，只支援舊格式的引擎仍然找得到它讀得懂的最新套件。

GitHub（manifest 與資料檔的備援）：

```text
https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/latest/download/manifest-f<F>.json
https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/latest/download/manifest-f<F>.json.sig
https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/download/<version>/<name>
```

CDN（manifest 與資料檔的主要來源；Cloudflare R2）：

```text
https://cdn.chiaki.ch/chiakey/lexicon-v2/f<F>/manifest.json
https://cdn.chiaki.ch/chiakey/lexicon-v2/f<F>/manifest.json.sig
https://cdn.chiaki.ch/chiakey/lexicon-v2/f<F>/<version>/<name>
```

一個詞庫套件 release 的 asset：

| Asset | 內容 |
|---|---|
| `manifest.json`、`manifest.json.sig` | 這個版本最新格式的 manifest 與簽章 |
| `lexicon.db`、`bigrams.ckb`，format 3 另有 `chars.ckc`、`trigrams.ckt` | manifest 列出的資料檔，每個檔名只放一份 |
| `manifest-f<F>.json`、`manifest-f<F>.json.sig` | 指標，每個仍在供應的格式各一組 |

1. Release tag 必須等於 manifest 的 `version`（`YYYY.MM.N`，不加前綴）。
   資料檔的網址由 manifest 的 `version` 組出，所以 tag 不符時檔案會找不到。
2. 兩個來源放的是位元組完全相同的檔案，包含 manifest 與簽章。
3. 取得 manifest：先試 CDN；連線失敗、HTTP 錯誤或簽章不符才改試 GitHub。
   簽章有效但版本不比已安裝的新，視為「沒有更新」，不再試另一個來源。
   CDN 在前，是為了讓 Cloudflare 的請求統計能看出大約有多少安裝在用（見第 17 條）。
   因此 CDN 指標成為實際的依據：它若落後（上傳失敗、邊緣快取），用戶端拿到
   「簽章有效但不比較新」就不會再問 GitHub。發佈流程上傳後必須確認 CDN 的
   `f<F>/manifest.json` 與 GitHub 指標位元組相同，不同就讓流程失敗；
   這兩個物件不可被邊緣快取（例如上傳時設 `Cache-Control: no-cache`）。
4. 取得資料檔：每個檔案各自先試 CDN 再試 GitHub，都以同一份已驗簽的 manifest
   比對 `size` 與 `sha256`。不會因為某個檔案下載失敗而改用另一份 manifest。
5. CDN 上只有各格式的 `manifest.json` 與 `manifest.json.sig` 是可變物件，且最後才更新。
6. 格式升級後，舊格式的指標繼續存在並停在最後一版；repo 中仍須保留該版 release。
7. 新 repo 裡不是詞庫套件的 release（例如統計包 `stats-2026.12.11`）必須標成非 latest，
   否則 `releases/latest/download/` 會對所有用戶端回 404。
   做法是標成 pre-release：`--latest=false` 在 repo 只有這一個 release 時無效，
   GitHub 仍把它當 latest（2026-12-11 在 `stats-2026.12.11` 實測，已改為 pre-release）。
8. V2 不得寫入 V1 的 CDN 路徑 `/chiakey/lexicon/`，也不得發到舊 repo。
9. 指標是位元組完全相同的副本：release 最新格式的 `manifest-f<F>.json` 與 `.sig` 等於同一個
   release 的 `manifest.json` 與 `.sig`。同一版建出的其他格式各有自己的指標，指向同一個
   release 的資料檔。最新 release 也要帶著每個舊格式的指標，
   內容是該格式最後一版的 manifest 與簽章；它指向的資料檔留在原本那個 release。
10. Release 先以草稿建立，所有 asset 上傳完才發佈並標成 latest，
    因此 latest 不會指向缺檔的 release。被任何指標指到的 release 不得刪除。
11. CDN 上 manifest 與簽章無法同時替換：用戶端若剛好拿到新舊不一的一組，
    驗簽失敗，這一輪視為失敗，下一輪重試。所以先換簽章或先換 manifest 都可以，
    但兩者之間不要隔太久。
12. 用戶端只走 https（轉址也是），manifest 上限 64 KB、簽章上限 1 KB（與安裝檢查相同），
    資料檔的上限是 manifest 的 `size`；超過立即中斷。資料檔邊下載邊算 SHA-256。
13. 用戶端從不列舉 release，也不讀 GitHub API，只用上面固定的網址；
    非套件的 release（例如 `stats-*`）因此不會被當成套件。
14. CDN 的 manifest 以條件式請求取得：用戶端把最後一次從 CDN 拿到並驗簽通過的
    manifest、簽章與回應的 `ETag`／`Last-Modified` 存在根目錄的 `update-state/f<F>/`，
    下次只對同一個網址帶 `If-None-Match`／`If-Modified-Since`（驗證值檔記著網址，
    換了 CDN 位置就改為無條件請求）。回 304 時用存下的那一份重新驗簽與判斷
    （所以「簽章有效但不比較新」仍是「沒有更新」，損壞的安裝也照樣修復），不抓簽章；
    回 200 才抓簽章。這一份驗簽失敗就丟掉驗證值，下次改為無條件請求。
    R2 會回 `ETag` 與 `Last-Modified`，也會回 304。
15. 一輪裡每個來源最多問一次，不重試：CDN 失敗後改問 GitHub 可以，但不會再問一次 CDN。
16. 檢查只由排程執行的 `LexiconPackageTool update --min-interval 秒 --max-delay 秒`
    發出，輸入法行程（包括 Windows 上載入每個 App 的 TSF DLL）從不自己檢查，
    否則請求數會隨開啟的 App 數膨脹。`--min-interval`（建議 72000，20 小時）內
    已完成過一次檢查就不送任何請求；完成指的是得到「已安裝／沒有更新／還太新」。
    失敗的一輪不算完成，但送出過請求的任何一輪都會讓下一輪至少等 `--min-interval`
    的四分之一（`update-state/last-attempt`，送出請求前就寫入，中途被關掉的一輪也算），所以一個在所有機器上都裝不起來的版本
    不會在每次排程都被重新下載。時鐘倒退時照常檢查。數值不是純數字時工具拒絕執行，
    以免排程打錯字等於關掉節流。`--max-delay`
    （建議 3600）是送出前隨機等待的上限，讓同時登入或同一整點觸發的機器錯開；
    節流檢查在等待之前，所以沒到期時不等。最後檢查時間存在 `update-state/last-check`。
    `--due-only` 讓呼叫端自己等：到期時不送請求、立刻以 5 結束，呼叫端等完再執行一次
    不帶這個旗標的 `update`，等待期間就沒有工具行程佔著記憶體。
17. User-Agent 是 `ChiaKey/<App 版本> (<macOS|Windows>; f<F>)`，F 是支援的最高格式。
    不送機器 ID、使用者 ID 或任何能區分機器的值，也沒有計數端點、Worker 或遙測：
    安裝數只能從 Cloudflare 對 `f<F>/manifest.json` 的請求統計（200 加 304）粗估，
    約等於每天有在檢查的安裝數。注意：根目錄是每個使用者一份，所以數的是使用者帳號
    而非機器；支援尚未發佈格式的版本會對那個格式的路徑多送一個 404，統計要按路徑與
    狀態碼篩選。`ETag` 會被送回同一個 CDN，這是條件式請求本身的性質，不額外帶任何識別值。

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
  update-state/
    last-check
    latest-version
    f2/
      manifest.json
      manifest.json.sig
      validators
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
5. `last-used` 的內容是最後使用時間（epoch 秒數）。它由安裝者在每次安裝或清理時
   替自己支援的格式更新，一天最多寫一次；不由引擎寫，因為 Windows 的宿主行程
   （含 AppContainer）對這個目錄只有讀取權。格式子目錄超過 30 天沒有更新時，
   由任何一個安裝者整個刪除（仍有引擎持有其中套件的鎖時跳過）；沒有 `last-used`
   的舊格式目錄先補寫一筆、從當下起算，不會一見到就刪。
   這是格式升級後回收舊格式詞庫的唯一途徑。
   引擎自己也支援的較舊格式，一旦較新的格式有可用的目前套件，就和不支援的格式
   一樣處理：清理時不再更新它的 `last-used`，30 天後整個刪除。否則裝了 format 3 之後，
   format 2 的套件會一直留著。對這個舊格式的一次安裝仍算一次使用，會更新它的
   `last-used`，所以剛裝好的套件不會在同一次清理中被刪掉。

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
2. 下載資料檔到 `staging/`，比對 `size` 與 `sha256`。staging 目錄內除了 manifest、
   簽章與 manifest 列出的檔案之外不得有任何東西（包含 `in-use.lock`，它由安裝流程
   在搬移前建立），而且每一個都必須是一般檔案，符號連結與目錄一律拒絕。
   安裝只接受同一個安裝者自己建立的 staging 目錄，不接受任意路徑。
3. 結構檢查：`bigrams.ckb` 完整檢查（`BigramStore::verify()`）；`lexicon.db` 檔頭的
   檔案格式位元組必須是 rollback journal（WAL 會被拒絕）、`PRAGMA quick_check`、
   必要資料表（`cooked_information`、`prepopulated_service_data`、`unigrams`、
   `chiaki_db_metadata`、`parameters`）、不得有 `bigrams` 表、`schema_version` 為 `2`、
   `unigrams` 非空、`pairing_id` 相符。
4. 把資料檔寫回磁碟後設為唯讀（POSIX 0444、Windows 的唯讀屬性），再用真引擎載入
   staging 中的套件並執行所有 `probes`，所以 probe 看到的檔案和引擎日後看到的相同。
   執行後再檢查一次目錄內容，
   引擎若在套件內留下 journal 或其他檔案即拒絕。
5. 全部通過才依序寫入 `high-water.json`、把目錄移入 `packages/`、更新 `current.json`。
6. 通知執行中的引擎重新載入。

安裝時會從 staging 內的檔案把第 1 步的簽章與回退檢查重做一次，不信任先前的檢查結果。
同名套件已是目前套件且完好時視為已安裝；已存在但損毀時先移除再安裝。

本機 `dev` 套件走同一個流程的另一個入口：只接受本機目錄、manifest 的 `version`
必須是 `dev`、不驗簽、不寫 `high-water.json`，其餘檢查相同。檢查遠端 manifest 時
預設不建議覆蓋目前的 `dev` 套件；這裡的目前套件指引擎實際會用的那一份，也就是最高
格式的目前套件，所以較新格式的正式版也不會蓋過正在使用的 format 2 `dev`。

引擎不得寫入套件內的檔案，套件目錄內不得出現 journal 或其他寫入。
詞庫連線本身無法以唯讀開啟（學習資料庫 ATTACH 在它上面，會繼承唯讀旗標），
所以引擎在 V2 詞庫的連線上裝一個 SQLite authorizer，拒絕所有對主資料庫的寫入
（`MJSRLexiconPairing.h` 的 `ProtectLexiconFromWrites`）；ATTACH 的學習資料庫不受影響。
載入器在開啟套件連線時就裝上，早於任何模組拿到連線。它擋不到 `VACUUM`、`ANALYZE`
與部分 `PRAGMA`，目前沒有任何程式在詞庫連線上執行這些。
此外安裝者把套件的資料檔設為唯讀，SQLite 以讀寫要求開啟唯讀檔案時會自動改為唯讀，
所以主資料庫在檔案層級就無法寫入，而 ATTACH 的學習資料庫依連線要求的旗標開啟，仍可寫入。
以 root 執行時檔案權限不生效，此時只剩 authorizer 一道保護；安裝者與引擎都不應以 root 執行。
這和 V1 詞庫放在 Program Files 時的情況相同。移除套件時，Windows 先清掉唯讀屬性再刪除。
V1 的「降級模式」（缺表時建立空表）對 V2 詞庫不啟動。
核心冒煙測試會比對使用前後的 `lexicon.db` 位元組、確認沒有留下 journal、
確認安裝後的檔案是唯讀，並確認在唯讀套件上選字後學習資料確實寫入。

### 載入與退回

兩個平台規則相同：有可用的已安裝套件就用，否則用 app 內附的套件；2.0 起不再載入 V1 詞庫。
「可用」指 `ActivePackage::Open` 成功、`lexicon.db` 具備 V2 必要資料表、
`bigrams.ckb` 開得起來且 `pairing_id` 相符。內附套件（macOS
`ChiaKey.app/Contents/Resources/LexiconV2/`，Windows `{app}\{版本}\LexiconV2\`）
跟著 app 一起簽章，以唯讀開啟、不取鎖，但檢查項目相同。兩者都不可用時
Smart Mandarin 沒有詞庫，這只會發生在 app 本身損毀時。套件通過檢查但引擎仍起不來時，
共用核心會不帶已安裝套件再試一次，也就是改用內附套件。
`RuntimePaths::lexiconDatabasePath` 是內附套件的 `lexicon.db`；放 V1 詞庫會被拒絕。
引擎在使用期間持有 `ActivePackage`（也就是共享鎖），並且比資料庫連線晚釋放。

### 清掉 1.x 留下的 V1 詞庫

從 1.x 升上來的使用者，`Application Support/ChiaKey/Lexicons/` 還留著 V1 詞庫（約 50 MB）。
2.0 確認 V2 真的能用之後才刪：同一個行程裡，Smart Mandarin 在 V2 詞庫（已安裝或內附）上
送出含有漢字的文字，才在背景刪除整個 `Lexicons/` 並清掉 V1 更新器的設定值。
每個行程只試一次。只要這台電腦上還有 2.0 以前的 ChiaKey（安裝在使用者或系統的
Input Methods 目錄，或正在執行），就保留不刪：它還在讀那個目錄，
刪掉正在使用的 SQLite 檔會讓它停止組字。版本讀 `CFBundleVersion`，讀不到就當作 1.x。

- macOS：`OpenVanillaLoader.mm` 的 `createDatabaseServices`；顯示的版本取自 manifest。
  清除 V1 詞庫在 `CVApplicationController` 的 `smartMandarinDidCommitText:`。
  開啟前記下 `CurrentPackageState`；之後在輸入 session 啟用時，以及收到分散式通知
  `org.chiakey.inputmethod.LexiconPackageDidChange` 時比對。有變動時不立刻 reload：
  reload 期間按鍵會以原始英數送進應用程式，所以要等到沒有未送出的組字、且鍵盤
  安靜滿 5 秒才走既有的 reload，條件不成立就每 5 秒再問一次，只在有切換待處理時才問。
  安裝者切換 `current.json` 後應發出該通知（目前還沒有任何安裝者會發）。這段尚未在實機上實測。
- Windows：`RuntimePaths::lexiconPackageRoot` 交給 `Runtime::Create` 處理；
  TSF 每次刷新時比對 `CurrentPackageState`，有變動就重建 runtime。
  2026-12-10 已用 MSVC 編譯並通過 CTest（那台機器沒有安裝套件，走的是 V1 路徑）；
  套件用 `chiakey_keystroke_bench --package-root` 載入過，TSF 內的切換尚未實測。
- 片語編輯器（macOS 的片語編輯器與偏好設定、Windows 設定程式）：同一條規則，集中在
  `ChiaKeyCore/EditorLexicon.h`，以唯讀連線開啟，共享鎖只在連線開著時持有。
  macOS 的 `PEUserPhraseStore` 在編輯階段結束時關閉詞庫，偏好設定因此不會長期佔住套件。
  編輯器退回的內附套件與引擎相同，不讀 V1 詞庫。測試為 `Scripts/test-editor-lexicon.sh`
  與 CTest `chiakey_editor_lexicon`；Windows 這段尚未編譯。

任何一步失敗都不得改動 `current.json`，並清掉 `staging/`。
因為驗證發生在啟用之前，V2 不保留「上一版」作為回退用途。

### 清理

1. 清理對象是 `packages/` 底下所有不是 `current.json` 所指的目錄，
   而不是「上一次安裝留下的那一個」。前提是 `current.json` 所指的套件確實載得起來；
   指標讀不到、損毀或指向不完整的套件時，沒有依據判斷哪一份是使用中的，
   而且讀取失敗可能只是暫時的，這一輪不動任何套件。
2. 引擎確認已載入目前套件後執行清理；之後每次定時更新檢查都再執行一次。
3. 刪除前先對該套件的 `in-use.lock` 嘗試取得獨佔鎖；拿不到表示還有引擎在用，
   這一輪跳過，留待下一輪。刪除的做法是先把整個目錄原子改名到 `staging/trash-*`
   再刪，所以 `packages/` 底下不會出現刪到一半的套件。
4. `staging/` 內的殘留一併刪除：清理時持有 `install.lock`，所以不是這個安裝者自己建立的
   目錄都是中途結束的安裝留下的。原子寫入留下的暫存檔超過一天才清。每一輪下載前後各清理一次。
5. Manifest `version` 為 `dev` 的本機建置不因為安裝正式版而被刪；
   只有新的 `dev` 建置成為目前套件時，舊的 `dev` 才會被清掉。

結果是靜止狀態只有一份套件；兩份並存只發生在切換後到舊行程釋放檔案之間。

### 沒有可用套件時

`current.json` 不存在、所指套件缺檔或無法載入時，引擎先重讀一次 `current.json`
（可能剛好遇到切換），仍然不行才視為沒有詞庫。此時安裝者跳過每日節流與發布天數門檻，
立即下載最新版本；下載失敗時依 V1 現行的短間隔重試，不得連續重試。
唯讀的宿主行程只回報沒有詞庫，等安裝者處理。

### 實作狀態

共用 C++ 已完成：公開介面 `ChiaKeyCore/LexiconPackage.h` 只有兩個類別，
`ActivePackage` 供引擎唯讀載入、`Installer` 供安裝者檢查 manifest、安裝與清理；
manifest 解析、簽章與套件驗證是內部實作。測試為
`Scripts/test-lexicon-package.sh`，並註冊為 CTest `chiakey_lexicon_package`。
尚未完成、因此還不能上線的部分：

1. 內建公鑰表只有 `2026a`（2026-12-11 加入；私鑰在 ChiaKey-Lexicon-V2 的
   `LEXICON_SIGNING_KEY` secret，公鑰也在該 repo 的 `keys/2026a.pub`）。還沒有備用金鑰：
   `2026a` 一旦撤銷，要等發新版 app 才能再收到新套件。
2. 下載程式已有：`ChiaKeyCore/LexiconDownload.h` 的 `UpdateLexiconPackage` 依上面
   「發佈位置」跑完一輪（manifest 與資料檔都先 CDN，驗簽、下載、安裝、清理），網路層由
   `CreatePlatformFetcher` 提供（Windows 為 WinHTTP，其他平台為系統的 libcurl），
   放在 `chiakey_lexicon_download`，引擎不連結它。命令列入口是
   `LexiconPackageTool update --root DIR --resources DIR --scratch DIR`
   （CMake 目標 `chiakey_lexicon_package_tool`）：裝好回 0，沒有更新或還太新回 3，
   另一個安裝者在跑回 4，失敗回 1；在 macOS 上裝好後發出 `LexiconPackageDidChange`。
   流程測試在 `Scripts/test-lexicon-package.sh`，以假的網路層涵蓋兩個來源的各種失敗、
   條件式請求與節流。工具本身已有每日節流與隨機延遲（第 16 條）。
   排程（只有安裝者執行，引擎與 TSF 宿主行程從不執行）：
   - macOS：輸入法在啟動時與每小時的更新計時器執行
     `update --min-interval 72000 --due-only --bundled <app>/Contents/Resources/LexiconV2`，
     回 5 時由輸入法隨機等待最多 3600 秒，再執行一次不帶 `--due-only` 的 `update`，
     同一時間只跑一個；偏好設定的「立即檢查」以 `--min-interval 0 --max-delay 0` 執行，
     開啟面板時的自動檢查仍用 72000。
   - Windows：背景更新程式（`ChiaKeySettings.exe /update-background`，每位使用者一個）
     每小時執行一次附帶的 `LexiconPackageTool.exe`，帶 `--min-interval 72000 --max-delay 3600`。
   - 兩者都傳 `--app-version`；使用者關掉詞庫自動更新時改跑 `install-bundled`，不連網。
   - 節流狀態在 `LexiconV2/update-state/`，所以同一使用者的正式版與開發版合起來一天一次。
   - 2.0 不再有 V1 詞庫的更新、回退與清理；`Lexicons/` 只在上一節的條件下整個刪除。
   probe 執行器已有（`ChiaKeyCore/LexiconProbes.h` 的
   `CreateEngineProbeRunner`）：以 `RuntimePaths::stagedPackageLexiconPath` 讓真引擎
   直接載入 staging 中的套件，逐筆輸入 `keys` 並比對組字結果；沒有任何 probe 的
   manifest 視為失敗。它使用獨立的暫存目錄，不碰使用者的學習資料。
   詞庫參數是整個行程共用的，所以它必須在沒有引擎正在使用的行程裡執行：
   macOS 上由 app 內的 `Contents/MacOS/LexiconPackageTool` 執行，不在輸入法行程內。
3. 引擎已使用 `ActivePackage`（見「載入與退回」），macOS 與 Windows 都以比對
   `CurrentPackageState` 的方式察覺切換並重新載入。
   開發時可用 `Scripts/make-dev-lexicon-v2.sh` 產生 `dev` 套件，再用
   `Scripts/install-dev-lexicon-v2.sh` 經由同一套檢查與 probe 安裝。
4. Windows 分支（CNG 驗簽、檔案鎖、`current.json` 的共用刪除讀取）2026-12-10 已用 MSVC
   編譯並通過測試。「讀取端開著 `current.json` 時能否原子替換」實測結果：`MoveFileExW`
   在讀取端開著時回 `ERROR_ACCESS_DENIED`，靠重試才成功（500 次全成功，平均 2.4 次、
   最差約 150 ms）；POSIX 語意的改名（`FILE_RENAME_FLAG_POSIX_SEMANTICS`）500 次都不必重試。
   現行重試對引擎自己的短暫讀取足夠，對長時間開檔的防毒或索引程式沒有餘裕，應改用後者。Windows 的設定程式是 C#，還需要 `ChiaKeyCoreC` 的 C 介面。
5. macOS 的 `Takao.xcodeproj` 已把套件管理的三個 `.cpp` 編進輸入法、片語編輯器與偏好設定。
   安裝工具不由 Xcode 建置：`Scripts/bundle-lexicon-v2.sh`（`build-release-package.sh
   --bundle-lexicon-v2`）以 CMake 建出 x86_64 + arm64 的工具，連同附帶的套件放進 app，
   簽章前先以同一個工具把套件裝進空的根目錄並跑 probe。Windows 由 TSF 的 CMake 一併建出
   `LexiconPackageTool.exe`。
6. 回退演練：`Scripts/drill-lexicon-v2-rollback.sh DATA_DIR` 以 `CHIAKEY_LEXICON_DRILL`
   建出的工具（多了一把本次產生的簽章金鑰與從本機目錄供應網址的網路層；正式建置不含這些）
   跑過壞簽章、檔案雜湊不符、檔案不完整、缺資料表、probe 不符、中斷的下載、已安裝套件損毀
   （離線與恢復連線）、套件被整個刪除、另一個行程仍在使用舊套件、節流，每一步都以真引擎
   載入目前的套件並跑 probe。正式金鑰從不簽演練用的 manifest。

### 安裝程式附帶的詞庫

App 本體附帶一份 V2 套件：macOS 在 `ChiaKey.app/Contents/Resources/LexiconV2/`，
Windows 在 `{app}\<版本>\LexiconV2\`，內容只有 manifest、簽章與 manifest 列出的檔案。
它留在 app 裡而不是只在安裝時裝一次，因為兩種情況都需要它：第一個正式 release 發佈前
沒有任何可下載的套件；已安裝的套件損毀而網路又不通時，也要有東西可退。

1. 附帶哪一版由 `Packaging/LexiconV2/bundled-package.env` 決定（tag 加 manifest 的
   SHA-256），建置時對不上就失敗。兩個平台同一次發版附帶同一版。
2. 安裝者在「沒有可用的已安裝套件」或「已安裝的版本比附帶的舊」時把它裝進使用者目錄
   （`InstallBundledPackage`），所以每次更新 app 都一併更新詞庫，關掉詞庫自動更新也一樣：
   每次執行先做便宜的檢查（`ActivePackage::Open`），到期的那一輪在連網前再比對雜湊，
   所以同大小的損毀不必等網路也能修復。走的是同一條安裝流程：驗簽、檔案、結構、probe。
3. 附帶的套件可以低於 `high-water.json`（`Installer::installBundled`），因為它來自已簽章的
   app 而不是網路，而且「有詞庫」比「停在 V1」好；這時不改寫 `high-water.json`，
   網路上的舊版仍然被擋，恢復連線後照常裝回較新的版本。
4. 已有可用、且版本不比附帶的舊的套件時完全不動；`dev` 套件一律不動。

`Scripts/drill-lexicon-v2-rollback.sh` 的第 1、9、10、11 步驗證以上行為。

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
   建置端的 CI 必須用 3.6.11 實際開啟一次，並跑完整的 `PRAGMA integrity_check`。
   用戶端安裝時只跑 `quick_check`：位元組已由簽章過的雜湊固定，完整檢查在 Windows 上
   佔安裝時間 44%（133 MB 套件）。
5. 選用的 `single_char_order` 表（qstring、current、rank，主鍵 qstring + current）：
   傳統注音模式下單一讀音的候選字順序，rank 0 在最前，目標是接近微軟注音。
   qstring 與 `unigrams` 相同，是 absolute order 的讀音鍵。
   選單順序為：使用者加的單字詞（`userdb.user_unigrams`，依機率）、表中有列的字、
   其餘字依 `Mandarin-bpmf-cin` 原本順序。好打注音不讀這張表，選字與組句都不變。
   不認得這張表的引擎直接忽略它，安裝檢查也不要求它存在。

### 參數

引擎對每個參數都有內建預設值與允許範圍；缺少或超出範圍時使用內建值並記錄。
這是必要的，因為參數進了詞庫之後，詞庫更新就能在不發 app 的情況下改變引擎行為。

| key | 意義 | V1 寫死的位置 |
|---|---|---|
| `phrase_length_bonus` | 每多一個音節的加分 | `Node.cpp` `c_phraseLengthBonus` |
| `learned_bigram_score` | 學習到的 bigram 分數 | `LanguageModel.h` `LearnedBigramScore()` |
| `unigram_promotion` | 選字後的提升量 | `Node.h` `UnigramPromotion()` |
| `user_phrase_prior` | 使用者加詞的先驗分數 | 執行時取第 99 百分位 |
| `max_phrase_syllables` | 組詞最長音節數（整數） | `Graph.h`、補全查詢、前綴上限三處 |
| `backoff_weight` | 全域 backoff 權重的 log10（λ），使用者加詞讀取時代入 | 無（V1 存在每一列） |
| `char_pair_weight` | `chars.ckc` 分數的權重；0 表示不用 | 無（新增） |
| `char_pair_unseen` | `chars.ckc` 沒有的字對所用的分數 | 無（新增） |
| `trigram_weight` | `trigrams.ckt` 加分的權重；0 表示不用 | 無（新增） |

`user_phrase_prior` 改由建置端算好寫入，引擎不再於執行時掃描 unigram 表。

允許範圍：`phrase_length_bonus` 0 到 3、`learned_bigram_score` -3 到 0、
`unigram_promotion` 0 到 1、`user_phrase_prior` -8 到 -2、`backoff_weight` -3 到 0、
`char_pair_weight` 0 到 1（預設 0）、`char_pair_unseen` -3 到 0（預設 -1.5）、
`trigram_weight` 0 到 2（預設 0）、
`max_phrase_syllables` 4 到 12 的整數（預設 8，與 V1 相同）
（`MJSRLexiconParameters.h`）。引擎以 `parameters` 表是否存在判定 V2。
`max_phrase_syllables` 同時決定組詞圖的最長詞、補全查詢的最長詞，
以及補全前綴的最長長度（上限減一，因為補全至少要多一個音節）。
設成小於 8 時，使用者既有的較長加詞會從組詞與補全中消失（編輯器不限長度，仍可加入），
所以只應往上調。

引擎開啟 V2 詞庫時，在 `lexicon.db` 同一個目錄尋找 `bigrams.ckb`，
並比對兩邊的 `pairing_id`。不相符或檔案不存在時，選字引擎不開啟該檔並記錄，
此時沒有任何 bigram 可用。這只是最後一道防線：拒用整個套件並退回 V1 是載入器的責任，
在把詞庫交給引擎之前完成（見「載入與退回」）。
被忽略的參數（非數字或超出範圍）會記錄其 key。

已實測（LINE d1 前 3,000 句、重播兩輪）：學習分數維持 0.0 最好，第二輪手動選字 167 次；
-1 為 178 次、-2 為 227 次。同一批句子在 V1 詞庫上是 977 次與 330 次，V2 是 709 次與 167 次。
覆寫分數（100）與 UNK 列（-99）是刻度以外的極端值，兩種刻度下的行為相同，維持不變。

## `bigrams.ckb`（草案）

唯讀、以 mmap 使用、全部 little-endian。

名詞：一個「詞條」是 `lexicon.db` 的一列 unigram（qstring 與文字）。
詞條依 qstring、再依文字的位元組順序排序後從 0 編號，
因此同一讀音的同音詞編號連續。

```text
檔頭（64 bytes）
   0  magic              4 bytes   "CKB2"
   4  format             u32       2（format 3 套件）；1（format 2 套件），引擎兩種都讀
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
列                u32 × R       format 2：高 20 位元為後詞條編號，低 12 位元為量化分數
                                format 1：高 24 位元為後詞條編號，低 8 位元為量化分數
```

各區段依上列順序緊接排列，只有字串區之後有對齊填補，
所以給定 N、R 與字串區長度時只有一種合法排列。檔案最大 4 GB。

1. 每個前詞條的列依後詞條編號遞增排列。
2. 分數還原為 `score_min + q × (score_max − score_min) / L`，format 2 的 L 為 4095，
   format 1 為 255。建置端先把分數截到 `[score_min, score_max]` 再量化。
   format 1 的一格約 0.047，兩條路徑只要真實分數差不到約 0.05 就可能變成同分，
   由浮點捨入決定勝者；同一份詞庫在 6 組 gold 上，format 2 比 format 1 多對 32 句。
3. 詞條數上限為 2^20（format 1 為 2^24），列數上限為 2^32 − 1。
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
能用 `--bigram-store` 載入。Windows 的 mmap 路徑 2026-12-10 已編譯，並以 `chiakey_keystroke_bench` 載入套件實測。

原型量測，1,641 萬列（計數 ≥ 2）：

| 項目 | 結果 |
|---|---|
| 檔案大小 | 69.6 MB（同樣資料在 SQLite 為 973 MB） |
| 8 位元量化 | 正確率與未量化相同（後來 2,594 萬列的詞庫在 6 組 gold 上少 32 句，改為 12 位元） |
| 6 位元量化 | LINE d1 下降 0.24 點，不採用 |
| 查詢 | 每次約 0.26 微秒，與 SQLite 比對 4,004 個鍵 0 筆不一致 |

差值變長編碼可把列區段再縮約四成，第一版不做；需要時提高檔頭 `format`。

## `chars.ckc` 與 `trigrams.ckt`

format 3 套件的兩個情境檔。和 `bigrams.ckb` 一樣唯讀、以 mmap 使用、全部 little-endian，
檔頭帶同一個 `pairing_id`；安裝前以 `verify()` 完整檢查並比對配對，
引擎載入時只檢查檔頭。任一檔不存在、損毀或不配對時，引擎就不用那一檔，
選字退回只有 unigram 與 bigram 的算法；它們不是載入詞庫的必要條件。
已安裝套件少了這兩檔時，引擎照樣載入它；安裝者則把它視為損壞，下次更新重新下載。

走字時兩者加在 bigram 分數之上（`Node::scoredCandidates`、`Graph::fastWalkMemoized`）：

1. 字對：某個詞接在前一個詞後面、而這一步的分數**不是**來自已存的 bigram 時，
   加上 `char_pair_weight ×`（前詞最後一字、此詞第一字）的分數；
   字對不在檔內時用 `char_pair_unseen`。分數來自已存 bigram 的邊不加，
   因為字對只是用來補沒有詞 bigram 的地方。帶有使用者修正、學習選字的節點不加。
   句首 `!` 與句尾 `$` 也是一般的字，表裡沒有它們，所以這兩種邊拿到的是
   `char_pair_unseen`；這是量測時的行為，保留不改。
2. trigram：詞 t 前面兩個詞是 (q, p) 時，加上 `trigram_weight × bonus(q, p, t)`。
   走字的記憶化狀態原本是（位置、前一個詞），只有當 (前一個詞, 此詞) 是某個
   trigram 的前綴時，才把前一個詞帶進下一步的狀態，所以狀態數接近原本的大小。

建置端以文字計分：字對以 Unicode 碼位為鍵，trigram 以詞的文字為鍵（不含讀音）。

```text
chars.ckc 檔頭（64 bytes）
   0  magic              4 bytes   "CKC1"
   4  format             u32       1
   8  pairing_id         16 bytes
  24  pair_count         u32       N
  28  score_min          f32       目前 -3.0
  32  score_max          f32       目前 3.0
  36  file_size          u32       64 + 9N
  40  保留，填 0
鍵                u64 × N   (第一字碼位 << 32) | 第二字碼位，嚴格遞增
分數              u8 × N    量化方式同 bigrams.ckb
```

```text
trigrams.ckt 檔頭（64 bytes）
   0  magic              4 bytes   "CKT1"
   4  format             u32       1
   8  pairing_id         16 bytes
  24  word_count         u32       W（上限 2^24）
  28  prefix_count       u32       P
  32  row_count          u32       R
  36  score_min          f32       目前 -2.0
  40  score_max          f32       目前 2.0
  44  strings_length     u32
  48  file_size          u32
  52  保留，填 0
詞位移            u32 × (W+1)   相對於詞字串區起點
詞字串區          每個詞為文字、0x00，依位元組順序嚴格遞增
（補 0 對齊到 4 位元組）
前綴起點          u32 × (W+1)   q 的前綴是 [前綴起點[q], 前綴起點[q+1])
前綴的 p          u32 × P       同一個 q 內嚴格遞增
列起點            u32 × (P+1)   前綴 i 的列是 [列起點[i], 列起點[i+1])
列                u32 × R       高 24 位元為 t，低 8 位元為量化分數；同一前綴內 t 嚴格遞增
```

各區段依上列順序緊接排列，只有字串區之後有對齊填補，所以由檔頭的計數就能算出唯一合法排列。

參考寫入器是 `ContextStoreWriter.h`，由 TSV 轉檔與檢查的工具是 `ContextStoreTool`。

量測（2026-12-14，dev 一半的金標集，fold2 詞庫，權重 0.15 / -1.5 / 0.75）：

| 項目 | 結果 |
|---|---|
| 檔案大小 | `chars.ckc` 27.9 MB（310 萬字對）、`trigrams.ckt` 26.9 MB（297 萬條） |
| 與未量化的實驗版相比 | 差 5 句；把實驗版的表先量化到同樣刻度後完全相同 |
| 正確率（相對 fold2） | 修好 263、改壞 88；chat +53、news +54、PK +13、judicial +55 |
| 權重開著但沒有這兩檔 | 與 fold2 相同（0 修好、0 改壞），所以 format 2 套件不受新參數影響 |
| 學習重播（LINE d1 兩輪） | 手動選字 1090 → 1052、226 → 223 |

每鍵成本（`chiakey_keystroke_bench`，LINE d1 5,972 句、12.4 萬鍵，M 系列 Mac）：

| 套件 | 平均 | p95 | p99 | resident |
|---|---|---|---|---|
| format 2 | 0.090 ms | 0.43 ms | 0.63 ms | 101 MB |
| 只開字對 | 0.103 ms | 0.50 ms | 0.74 ms | 128 MB |
| 只開 trigram | 0.114 ms | 0.57 ms | 0.86 ms | 126 MB |
| 兩者都開 | 0.131 ms | 0.65 ms | 0.98 ms | 150 MB |

多出的 resident 是兩檔被讀到的頁面，屬於檔案對應、可由系統收回；private 記憶體不變（約 9.5 MB）。

## 建置（草案）

```text
本機：語料 ──統計──▶ 統計包（V2 repo 的 release 資產，repo 只記版本與雜湊）

CI：  V2 來源表 + 統計包 ──建置──▶ V2 套件 ──▶ 發到 ChiaKey-Lexicon-V2
      V1 來源資料 ──現有管線──▶ V1 資料庫 ──▶ 發到 ChiaKey-Lexicon 與 V1 CDN 路徑
```

1. 語料文本只在本機，統計層只在本機執行，語料更新時才重算。
2. 統計包是統計後的結果，存為 V2 repo 的 release 資產供 CI 下載
   （目前為 tag `stats-2026.12.11b`，V2 repo 的 `stats.lock` 記 tag、資產名稱與 sha256）。
3. V1 與 V2 各自建置、互不依賴。V2 的詞彙與讀音在自己的來源表，
   熱詞與回報補詞在兩邊各自維護。
4. 舊 repo 繼續建置並發佈 V1。它的 release tag 必須等於版本號、資產檔名不變、
   `releases/latest` 指向最新 V1，因為已出貨的 v1.2.x 安裝器寫死了這些。
5. 統計包中沒有的新詞只有 unigram 分數，直到下次重算。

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
     V2 不需要這份清單。unigram 排除清單在原型中隨 V1 建置結果生效；V2 的來源表在
     2026-12-11 從 V1 `53ffead` 匯出時已套用排除清單，被排除的列不在表中。之後的排除
     預計用來源表的 `remove` 列（V2 Design 已定義，來源表尚未加 `kind` 欄）。
   - 詞頻順序翻轉（23%）與上下文不同（34%）：換語料模型的正常進出，同類型修好的句子更多
     （修好 967、弄壞 444）。其中「稅＞睡」「逝世＞試試」顯示語料偏正式文體，
     是否調整各來源權重尚未實驗。
2. 熱詞、使用者加詞在新刻度下的值。已實測：取 400 個罕見詞、拿掉它們的上下文列，
   掃描給分。需要這些詞的 764 句答對率：沒有該詞 54.1%、−8 時 63.5%、−6 時 77.2%、
   −5 時 80.6%、−4.5 時 81.2%、−4 時 81.8%，再高不再上升；誤插入從 8 句升到
   −4.5 的 20 句、−3 的 36 句。`user_phrase_prior` 取 −4.5。
   熱詞同樣沒有語料計數，由 V2 自己維護，沿用 V1 的六個狀態但改用新刻度的分數：
   `strong30` −4.0、`strong14` −4.3、`active` −4.5、`decay` −6、`cooling` −7、
   `dormant` −8（語料計數較高時用語料的值）。已實測：1,769 個熱詞單獨輸入，
   一律 −8 時打對 1,641 個，依狀態分級時 1,694 個；11 組一般題庫合計淨變化 −6 句。
   全部給 −4 單打最多（1,752），但一般題庫淨 −16，所以採分級。
   人工覆寫列已由「人工審查列優先」處理；學習分數尚未檢查。
3. 語料中沒出現過的 10 萬個詞條：把底分從 −8 提高到 −6.5 或 −6 沒有幫助
   （LINE d1 −4 與 −10 句），維持 −8。這和使用者加詞不同：使用者是刻意加的。
4. 語料來源權重。已實測（新聞、立院、PTT、維基、Plurk 的倍率；neutral／consensus／LINE d1）：
   全部 1 為 81.19／75.87／79.98%；0.1、0.1、1、0.1、3 為 81.64／77.13／80.68%；
   0.03、0.03、1、0.03、3 為 81.79／76.94／80.72%；只留 PTT 與 Plurk 為 82.02／76.45／80.63%。
   降到 0.1 左右即到平台，完全拿掉正式語料沒有更好。
   注意三份題庫都偏口語，正式文體的損失沒有量到；定案前需要一份不在訓練語料內的正式文體題庫。
   詞頻必須用實際 token 計數，不能用詞對的前詞加總（會漏掉句尾的詞）。
5. 推文語料。已實測（正式語料 0.1、PTT 內文 1、Plurk 3 為底）：把現有 PTT 資料集裡的推文
   （16.6 萬則、269 萬詞）拆成獨立來源，權重 1 為 82.24／78.00／80.78%，乘 5 為
   82.24／78.10／80.83%，乘 20 為 82.32／77.91／80.54%。另加 2024 年八卦板標題與推文
   （18.2 萬則、105 萬詞）乘 5 為 82.54／78.39／80.91%，乘 20 回落。
   推文加權的效益在誤差範圍內，不值得為它引進新來源；2024 那份的小幅提升較可能來自年代較新。
   底線比第 4 項高，是因為這次從原始資料重抽的 PTT 內文比舊檔多 16%（1.02 億詞對 0.88 億詞），
   且推文不再和內文黏成同一行；兩個因素沒有分開量。
6. 正式文體題庫與權重平衡。已建兩份不在訓練語料內的題庫：維基百科未抽樣條目 1,762 句、
   行政院公報（115 年 12 週、807 則）2,959 句。V1 為 59.65／70.50%。
   正式語料全部 1 為 67.20／81.07%，全降 0.3 為 66.23／78.95%，全降 0.1 為 64.98／77.90%，
   只留 PTT 與 Plurk 為 57.21／72.69%。只降維基到 0.2 則為 66.17／80.80%。
   公文寫法接近立院與新聞，三者不應一起降。
7. 噗浪擴充（進行中，以下為約 5% 種子使用者的初步資料）：每位作者的行去重後上限 1,000 行，
   詞對須有 2 位以上作者；新舊噗浪各乘 30。在此之上比較正式語料權重
   （neutral／consensus／LINE d1／維基／公文）：
   新聞 0.1、立院 0.1、維基 0.1 為 83.60／79.94／81.62／65.32／77.32%；
   0.3、0.3、0.1 為 83.67／79.65／81.58／64.98／78.34%；
   0.5、0.5、0.2 為 83.52／79.94／81.53／65.72／78.95%；
   1、1、0.2 為 83.82／79.65／81.43／65.38／79.86%。
   噗浪夠多之後，口語題庫幾乎不再受正式語料權重影響，故暫定新聞 1、立院 1、維基 0.2。
   抓取完成後需重跑確認。
5. 以 v1.2.x 的實際安裝器確認它們對 V2 的網址與 manifest 一律拒絕。已確認（2026-12-11）：
   - 網址：v1.2.0 到 v1.2.10 與 Windows win-v0.1.0-beta.1 到 beta.5 的原始碼中，詞庫相關的網址
     只有 `chiakich/ChiaKey-Lexicon` 的 release 與 CDN 的 `/chiakey/lexicon/`；
     macOS 的腳本把 repo 寫死、只換 tag（各 app 都不傳 `--repo` 或 `--manifest-url`），
     Windows 另有網址白名單。v1.2.0 到 v1.2.3 不檢查資料檔網址，下載 manifest 指定的位址，
     但 manifest 本身只從寫死的 repo 取得。所以只要 V2 遵守
     「不寫入 V1 的 CDN 路徑、不發到舊 repo」，舊版根本不會連到 V2。
     `ChiaKey-Lexicon-V2` 是新 repo 而非改名，舊網址不會被 GitHub 轉址過去。
   - Manifest：V2 manifest 沒有 `artifacts` 與 `database_schema_version`。macOS 腳本在
     `manifest.fetch("artifacts")` 中止；Windows 的 `CheckLexicon` 在讀
     `database_schema_version` 時拋出例外。
   - 實際執行：本機已安裝的 v1.2.9 app 內附的 `install-lexicon-release.sh` 與 tag v1.2.9
     逐位元組相同，偏好設定程式內的網址字串也只有上述兩個。以它和 tag v1.2.0、v1.2.5、
     v1.2.10 的腳本分別讀取本文件的 manifest 範例（`--dry-run`，`HOME` 指到暫存目錄），
     全部在讀取 `artifacts` 時中止，沒有寫入任何檔案。
   - 未實際執行：Windows 的設定程式（C#）只查了原始碼；其餘 macOS 版本的 app 本體未逐一下載比對。
6. 檢查詞長加分、學習 bigram 分數（0.0）、覆寫分數（100）與 UNK 列在真實機率刻度下
   的相對強度。已完成（2026-12-11，k10s3）：
   - 詞長加分：八份題庫共 24,128 句（neutral／consensus／LINE d1／line-poly／wiki／公報／
     fair-a／fair-b），答對句數合計為 0 時 21,206、0.25 時 21,307、0.5 時 21,320、0.75 時 21,348、
     1.0 時 21,326、1.25 時 21,317、1.5 時 21,289、2.0 時 21,195。0.5 到 1.25 是平台，
     0.75 比 1.0 多 22 句（19 句來自 LINE d1），在誤差範圍內，且題庫方向不一（wiki 在 1.5
     最好，口語題庫在 0.75）。以打包後的 `lexicon.db` 加 `bigrams.ckb`（量化、`user_phrase_prior`
     −4.5）重跑 0.5 到 1.25，合計 21,313／21,337／21,323／21,314，結論相同。`phrase_length_bonus`
     維持 1.0。整個拿掉也只少 0.5%，真實刻度下詞長加分是次要因素，選字主要由 bigram 決定。
   - 學習 bigram 分數：見上方「參數」一節的重播實測，維持 0.0。
   - 覆寫（100）與 UNK（−99）：依程式碼推導，未另外實測。覆寫的 100 取代節點分數
     （`Node.h`），被覆寫的節點不加詞長加分。同一起點的其他節點在走圖時直接被丟掉，
     所以那裡覆寫一定勝出。從更前面開始、涵蓋被覆寫位置的較長詞不會被丟掉，仍以路徑總分競爭：
     覆寫側是 100 加上同一段其他節點（每個約 −12 到 0），對手最多拿到詞長加分 3 × 7 = 21
     （組詞最長 8 音節；#64 之後由 `max_phrase_syllables` 決定，上限 12 時為 33）。
     只有在其他節點都接近底分的極端情況下，覆寫才可能在理論上輸掉，這和 V1 刻度的結構相同。
     UNK 列與外部字表、passthru 候選都拿 −99，實務上一定輸給任何真實候選。
7. 驗證詞庫可以改為唯讀開啟，以及 Windows 上已 mmap 但沒有開啟控制代碼的檔案
   能否被刪除。
   唯讀部分已完成：連線本身仍不能用 `SQLITE_OPEN_READONLY`（學習資料庫會繼承），
   改由安裝者把檔案設為唯讀，見「本機安裝」。Windows 上的唯讀檔案刪除尚未實測。
   mmap 部分已實測（`chiakey_lexicon_package` 的 `TestCleanupWhileMapped`，模擬引擎先放掉
   `in-use.lock` 才解除對應）：Windows 上 `BigramStore` 仍開著檔案控制代碼時，目錄改名失敗，
   舊套件完整留在 `packages/`，下一輪再清；只剩對應、控制代碼都已關閉時，改名與刪除都成功，
   `staging/` 沒有殘留。macOS 兩種情況都立即刪除。所以清理即使遇到沒依序釋放的宿主，
   最壞只是延後，不會留下刪到一半的套件。

## 上線順序

1. 引擎在分支實作 `bigrams.ckb` 讀取與新刻度（V2 的 CI 需要真引擎跑 probes）。
2. 完成上節的工作。
3. `ChiaKey-Lexicon-V2` 的 CI 產出 V2 套件；V1 繼續由 `ChiaKey-Lexicon` 照原本方式發佈。
4. 發出第一版 V2。此時沒有 app 讀它。
5. 發新版 app：共用 C++ 安裝邏輯、V2 讀取、兩個平台都不留內建詞庫。
6. 並行一段時間後停發 V1。
