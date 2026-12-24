# 專案目錄結構

最後更新：2026-12-24

這份文件固定 ChiaKey repo 的資料夾分工。整理原則是：現有 macOS
InputMethodKit target 先不做破壞性搬移；共用輸入核心、Windows TSF host 與獨立 iOS repo
放在清楚的邊界裡，讓後續 Xcode target、Swift Package 或 submodule 可以逐步接上。

## Top Level

```text
.
├── ChiaKey-Source/      # 主要 source tree
├── Docs/                # 架構、Windows / iOS 實作、詞庫 contract、roadmap、目錄結構
├── Scripts/             # 本機 build、install、驗證與維護 scripts
├── Packaging/           # macOS / Windows 安裝程式、內附詞庫釘版、部件組字資料
├── CONTRIBUTING.md      # macOS / Windows 開發與 commit message 規則
├── KeyKey.xcworkspace   # workspace 入口
├── README.MD
└── LICENSE
```

## Source Tree

```text
ChiaKey-Source/
├── Frameworks/          # 可被 host 或 module 共用的 library/framework source
├── ModulePackages/      # OpenVanilla input methods、filters、工具 modules
├── Loaders/             # 平台 host / loader integration
├── PreferenceApplications/
├── Utilities/
├── Distributions/
├── DataTables/
└── ExternalLibraries/
```

## Runtime Layers

Runtime 分成四層。Windows 經過 `ChiaKeyCore`，macOS 則由 `OpenVanillaLoader` 自己組裝：

```text
Platform host
  -> ChiaKeyCore / OpenVanilla loader boundary
  -> OVIMMandarin module
  -> Formosa + Senshu + SQLite lexicon
```

### `Frameworks/ChiaKeyCore`

`ChiaKeyCore` 是 host-neutral engine facade，分 `Runtime`（每個 process 一份，
開 DB、建 `PVLoader`、持有設定）與 `Engine`（每個文字欄位一份，包
`PVLoaderContext`）兩層。它不應依賴 AppKit、InputMethodKit、UIKit 或 SwiftUI。

```text
ChiaKey-Source/Frameworks/ChiaKeyCore/
├── Headers/ChiaKeyCore/ # 公開 C++ facade（Runtime / Engine）與 C ABI bridge
├── Source/              # facade implementation
└── Tests/               # core-level smoke tests
```

編譯時需要的 source 清單與 module identifier 定義在 `Scripts/core-build-settings.sh`
的 `CORE_SOURCES` / `CORE_DEFINES`（腳本共用）與 `ChiaKeyCore/CMakeLists.txt`
（Windows、Linux），兩份要一起改；`Takao.xcodeproj` 另有自己的清單。plist 走 `PVPropertyListExpat.cpp`，需要 expat。

`Frameworks/HeaderShims/` 提供 framework-style include symlink，讓
`ChiaKeyCore` 與 iOS syntax checks 可以解析 `<OpenVanilla/...>`、
`<PlainVanilla/...>`、`<Formosa/...>`、`<Senshu/...>` 與
`<ChiaKeyCore/...>`。

可以放在這裡：

1. 跨平台 engine facade。
2. host-neutral state snapshot。
3. Swift/ObjC++ 可接的 C ABI bridge。
4. macOS / Windows / iOS 都能使用的 C++ tests。

不要放在這裡：

1. AppKit / UIKit UI。
2. `UIInputViewController` 或 InputMethodKit controller。
3. app-specific settings screen。
4. package/install/release scripts。

### `ModulePackages/OVIMMandarin`

智慧注音 module 仍維持在 OpenVanilla module package 位置。短期內不要搬動；
`ChiaKeyCore` 應包住它，而不是把 module source 併進 core。

### `Utilities/PhraseEditor`

詞彙編輯器（PhraseEditor），2026-07 改寫為直連使用者詞庫 SQLite（`SmartMandarinUserData.db`），不再透過 XPC 跟執行中的 IME 要資料。跟 IME 之間只剩兩件事要協調（開始編輯先暫停 IME 寫入、改完通知 IME 重讀），走檔案 + distributed notification。前因後果與地雷（rowid 穩定性、WAL、`user_unigrams` 欄位限制）記在 [PhraseEditorRewrite.md](PhraseEditorRewrite.md)。

### `Loaders`

`Loaders` 放平台 host，而不是 engine business logic。

```text
ChiaKey-Source/Loaders/
├── CrossPlatform/       # macOS host 目前仍使用的 shared loader helpers
├── OSX-IMK/             # 目前發佈中的 macOS InputMethodKit host
├── Windows-TSF/         # Windows TSF host、設定程式與更新 helper
└── iOS-Keyboard/        # iOS host placeholder; implementation can live in a separate repo
```

`OSX-IMK` 已被 `Takao.xcodeproj` 大量引用。除非一起做 Xcode project
migration，否則不要直接更名或搬動這個資料夾。

`Windows-TSF` 透過 `ChiaKeyEngine` 接入 `ChiaKeyCore`，使用 CMake / MSVC 建置。
開發流程見 [CONTRIBUTING.md](../CONTRIBUTING.md#windows-開發)，平台架構與限制見
[WindowsImplementation.md](WindowsImplementation.md)。

`iOS-Keyboard` 目前只保留平台位置；實際 iOS app / keyboard extension 可放在
獨立 repo。iOS repo 應只透過 `ChiaKeyCore` 接主 repo，不直接把 host code
寫回 `OVIMSmartMandarin` internals。

## iOS Host Placeholder

```text
ChiaKey-Source/Loaders/iOS-Keyboard/
└── Resources/           # reserved for future neutral fixtures if needed
```

若 iOS host 放在獨立 repo，建議維持下列結構：

```text
ChiaKey-iOS/
├── App/
├── KeyboardExtension/
├── Shared/
├── Resources/
├── Support/HeaderShims/
└── ChiaKey-iOS.xcodeproj
```

正式維護時，優先保持 `App/`、`KeyboardExtension/`、`Shared/`、`Resources/`
這個 shape，再決定 `ChiaKeyCore` 要用 submodule、Swift Package 或 vendored
source。

iOS host 的資料流應是：

```text
Keyboard tap
  -> Swift/ObjC++ bridge
  -> ChiaKey::Engine::handleKey
  -> ChiaKey::EngineState snapshot
  -> textDocumentProxy + keyboard UI
```

iOS 實作細節集中在 `Docs/iOSImplementation.md`，不要在 scaffold 子目錄散放短
README。

## Scripts

目前 script 仍維持 flat layout，因為 README 與開發流程已引用這些路徑。
新 script 命名請用動詞和 scope：

```text
Scripts/test-core-smoke.sh
Scripts/test-ios-core-syntax.sh
Scripts/test-lexicon-smoke.sh
Scripts/dev-install-local.sh
```

如果 scripts 繼續增加，再一次性整理成 `Scripts/dev/`、`Scripts/test/`、
`Scripts/lexicon/`，並同步更新文件。

## Resources

App 內附的詞庫是 V2 套件，版本釘在 `Packaging/LexiconV2/bundled-package.env`，
macOS 與 Windows 同一次發佈使用同一份。macOS 由 `Scripts/fetch-lexicon-v2.sh` 下載，
Windows 由 `release-windows.yml` 依同一份釘版下載。
格式與安裝規則見 [LexiconV2Contract.md](LexiconV2Contract.md)。

V1 的 `ChiaKey-Source/Distributions/Takao/CookedDatabase/ChiaKeySource.db`
不進 git，也不會被 app 載入，但仍是測試資料：CI 與 Windows 發版流程會從
`ChiaKey-Lexicon` 下載它，`test-core-smoke.sh` 在本機找不到時也會下載。
