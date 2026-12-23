# 部件組字的資料

`ids_babelstone.txt` 記錄每個漢字由哪些部件組成（IDS）。`Scripts/build-component-compositions.py` 用它和隨附的詞庫產生 `ComponentCompositions.db`，也就是好打注音和傳統注音 `Ctrl+/` 查的表。兩個平台都在打包時產生，產生不出來就停止打包。擴充 B 區的字取自詞庫的 `ExtensionB-bpmf` 表，只當組出來的字，排在候選最後，不當部件。

- 來源：[BabelStone IDS](https://www.babelstone.co.uk/CJK/IDS.HTML)，Andrew West 維護。這份是 [kumiko-font-editor](https://github.com/chiakich/kumiko-font-editor) 整理過的版本，取自 commit `70e7ea635e9952745693017b6073ff998b22d299` 的 `public/ids/ids_babelstone.txt`。
- 使用條件：沒有正式授權條款。作者在 [`IDS.TXT`](https://www.babelstone.co.uk/CJK/IDS.TXT) 開頭說明，IDS 屬於事實資料，任何人都可以使用（含商業用途）或改作成新的資料集，不需徵求同意或署名。該檔另註明資料取材自 Kawabata Taichi、John Knightley 與 IRG 各會員提交的資料，沒有說明這些來源的條件。
- SHA-256：`fda878922a2f4c77221c8da27d9d81df4e3a3ef63fee3167434e83dc914d35be`
