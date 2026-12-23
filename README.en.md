[繁體中文](README.MD) · English

# ChiaKey (千秋輸入法)

<img width="256" height="256" alt="ChiaKey (千秋輸入法)" src="Docs/images/chiakey-icon.png" />

<img height="400" alt="Image" src="https://github.com/user-attachments/assets/c43697e2-e22e-4c08-95eb-1cfe36028774" />

ChiaKey is a Traditional Chinese Bopomofo input method for macOS and Windows. It is built on the open-sourced code of Yahoo! KeyKey (奇摩輸入法) / OpenVanilla, keeping KeyKey's familiar typing feel, and with a rebuilt lexicon and language model it is an accurate, responsive Bopomofo input method for everyday use. See [Windows](#windows) below for installing on Windows.

Official website: [ChiaKey](https://chiaki.ch/works/chiakey)
Related article: [It's 2026 — why is anyone still writing an input method?](https://chiaki.ch/blog/writing-an-input-method-in-2026)
Media coverage: [free.com.tw — "Yahoo! KeyKey can't run on macOS 27? ChiaKey takes over for free" (in Traditional Chinese)](https://free.com.tw/chiakey/)

This project focuses on the input method itself; the lexicon is maintained separately: [ChiaKey Lexicon V2](https://github.com/chiakich/ChiaKey-Lexicon-V2) from 2.0, [ChiaKey Lexicon](https://github.com/chiakich/ChiaKey-Lexicon) for 1.x. Please report missing phrases or wrong candidates in the matching lexicon repository.

This is not an official Yahoo product. The source code is released under a BSD-style license; see [LICENSE](LICENSE). The Yahoo! name and the names of its contributors may not be used to endorse derivative products without prior written consent.

> If you enjoy ChiaKey and can spare it, sponsorship is welcome! Donations go toward the Apple Developer Program annual fee.

#### For Taiwan credit cards / Apple Pay / ATM / convenience-store payment codes:

[ECPay sponsorship link](https://p.ecpay.com.tw/2A3B186)

#### For everywhere else:

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/A0A21UAIV9)

## Download

- [Download the latest macOS installer (.pkg)](https://cdn.chiaki.ch/chiakey/ChiaKey.pkg)
- [Download the Windows installer (GitHub Releases)](https://github.com/chiakich/ChiaKey/releases/)
- [Browse all releases](https://github.com/chiakich/ChiaKey/releases/)

The macOS installer installs into the current user's `~/Library/Input Methods`.
If the input method isn't active after the first installation, add "ChiaKey" under "System Settings > Keyboard > Text Input". If the system still shows an old version or can't find the input method after installing, signing out and back in usually resolves it.

Note: for a global installation (usable by every account on this Mac) or batch deployment with MDM, use the command line:

```sh
sudo installer -pkg ChiaKey.pkg -target /
```

This installs into `/Library/Input Methods` and requires administrator privileges.

### Migrating from Yahoo! KeyKey

If this Mac still has Yahoo! KeyKey installed, open ChiaKey Preferences, go to the Vocabulary Management (詞彙管理) tab and click "Import Yahoo! KeyKey data…" to bring over your old user phrases, learned selection records, canned messages and .cin tables.

The old lexicon file is encrypted and only the old input method itself can read it, so ChiaKey asks the old program to export the data itself. This means the old program must still be able to run: it has no Apple silicon build, so on M-series Macs it needs Rosetta 2. The export also depends on the running old input method responding — if the button appears to do nothing, switch to Yahoo! KeyKey, type any character to wake it up, then come back and press it again.

Importing never overwrites existing canned messages or table files; duplicate user phrases are skipped.

### Uninstalling

In ChiaKey Preferences, open the Update (更新) tab and click "Remove ChiaKey…". By default your user phrases and settings are kept (so a later reinstall picks up where you left off); tick "Also delete user phrases and settings" to remove everything.

You can also run the uninstall script directly:

```sh
Scripts/uninstall.sh
```

Add `--purge` to delete user phrases, the lexicon and settings as well. A global installation (`/Library/Input Methods`) additionally needs `sudo rm -rf '/Library/Input Methods/ChiaKey.app'`.

## Windows

Starting with `v1.2.7`, macOS and Windows share one version and one [GitHub Release](https://github.com/chiakich/ChiaKey/releases). Download `ChiaKey-Windows-<version>-Setup.exe` and run it. The release’s stable/Beta flag follows the shared version.

- Supports Windows 10 / 11 on x64; both 64-bit and 32-bit apps can type with it. ARM64 is not supported yet.
- After an update, open apps automatically load the new version when input is idle, without switching input methods. Reloading waits for composition, candidate selection and symbol input to finish. The first upgrade from an older version without automatic reload support still requires restarting apps once. If ChiaKey doesn't appear in your input method list, add "Chinese (Traditional, Taiwan)" under "Settings > Time & language > Language & region".
- The current installer is **not yet signed**; signing is in progress. SmartScreen will show a warning on first run — choose "More info > Run anyway". Machines with Smart App Control enabled will block it outright for now.
- To uninstall, use "Settings > Apps > Installed apps" → "ChiaKey". User phrases, learning data and settings live in `%APPDATA%\ChiaKey` and are kept when you uninstall.
- "Preferences > Update" can check for and install app and lexicon updates, each with its own auto-update switch (both on by default; either can be turned off). Automatic updates check daily and only install releases that have been out for three days, including beta releases when "Accept Beta versions" is enabled (off by default); the app update needs a Windows privilege confirmation. The lexicon is switched at composition end after validation, keeping the old one if validation fails. Update settings and external lexicons live in `%APPDATA%\ChiaKeyUpdates`.
- Typing stays on your computer. Only the update helper connects, to ChiaKey's GitHub releases and lexicon CDN, when checking or downloading updates; it never sends typed text, phrases or learning data.

## Who is this for

ChiaKey began as a way to carry on the Yahoo! KeyKey / OpenVanilla lineage, but it is no longer just a tribute: it is a fast, accurate everyday Bopomofo input method. It picks characters accurately from the context of the whole sentence while keeping KeyKey's light, immediate typing rhythm.

It is a good fit if you:

1. Want an everyday Bopomofo input method that gets whole sentences right without going back to fix homophones, using little memory and no network.
2. Miss Yahoo! KeyKey's candidate window, composition and typing rhythm, or are moving off it.
3. Need the same input method on macOS and Windows, with Cangjie, Simplex and custom `.cin` tables.
4. Want to study or continue the KeyKey / OpenVanilla open source engine and its language model.

Other Bopomofo input methods we recommend:

1. [BopoMola (善解輸入法)](https://github.com/Nanako0129/BopoMola): an open source Bopomofo input method that puts picking the right homophone first, re-ranking candidates with a small on-device model, with very high accuracy. ChiaKey 2.0 benefits from BopoMola's technical collaboration.
2. [Project Key](https://koukeneko.github.io/Project-Key/): a cross-platform Bopomofo and Pinyin input method that picks characters by context, re-ranking candidates with an on-device language model, with very high accuracy.
3. The built-in macOS Zhuyin input source: no extra installation and the deepest system integration.
4. [vChewing (唯音輸入法)](https://vchewing.github.io/) and its [macOS repo](https://github.com/vChewing/vChewing-macOS): feature-complete, with support for multiple keyboard layouts, Pinyin, Sandbox, security hardening, output conversion and many advanced preferences.

## The lexicon and the bigram model

Much of Yahoo! KeyKey's famed conversion quality came from a bigram language model — it decided which character makes sense next after the previous word, among homophones. That bigram model was never open-sourced with the code, so it could not be reused.

ChiaKey's bigram is rebuilt from scratch. From 2.0, [ChiaKey Lexicon V2](https://github.com/chiakich/ChiaKey-Lexicon-V2) counts real text — government press releases, the Legislative Yuan gazette, court judgments, the national laws database, PTT, Plurk and Traditional Chinese Wikipedia — so unigrams and bigrams are corpus probabilities, with separate sentence-start and sentence-end priors, and the share of each reading of a polyphonic character comes from g2pW-annotated usage. The 1.x [ChiaKey Lexicon](https://github.com/chiakich/ChiaKey-Lexicon) starts from existing open lexicons, layered with Mozilla Common Voice sentences and a reviewed Taiwan colloquial corpus.

This is the part of the project with the deepest investment. Both are produced by reproducible pipelines with traceable sources; see each lexicon repository.

## Composing a character you cannot read

If you don't know how a character is pronounced, type the readings of its parts in Smart Phonetic (好打注音), press `Ctrl+/` before committing, and pick it from the list. For example, 木木 followed by `Ctrl+/` offers 林, and 女子 offers 好. In Traditional Phonetic (傳統注音), press `Ctrl+/` first and pick each part as usual: the second 木 lists 林, which Enter, `Shift+1` to `Shift+9` or a click accepts, and typing a third 木 lists 森 instead. Esc leaves.

It takes two to four parts and lists the longest combination first in Smart Phonetic; the characters before them are left alone. The top of the list shows how the highlighted character is read, with up to two readings. On a Mac it is the `Control` key too. It only offers characters in the lexicon. The parts data comes from [BabelStone IDS](https://www.babelstone.co.uk/CJK/IDS.HTML).

## Importing custom input methods (.cin tables)

Beyond Bopomofo, Cangjie and Simplex, ChiaKey keeps OpenVanilla's generic table engine and can load `.cin` mapping tables. Code-driven lookup input methods — Cangjie variants, Array, Dayi, Cantonese romanisation, Hakka, Taiwanese Hokkien and more — all come in this format.

The following import instructions are for macOS. Windows stores custom tables in `%APPDATA%\ChiaKey\Tables\Generic\`.

In "ChiaKey Preferences > Custom Input Methods", press **+** and choose a `.cin` file to import. Before importing, it shows the table name, entry count and selection keys for confirmation; legacy Big5-encoded tables are converted to UTF-8 automatically. Once imported, the input method appears in the input menu, and you can untick it in the "General" tab to hide it from the menu.

Select a table in the list and press **−** to remove it. Only tables you imported are listed here; the four built-in input methods are unaffected.

Table files are stored in:

```
~/Library/Application Support/ChiaKey/DataTables/Generic/
```

You can also drop `.cin` files into that folder directly (alphanumeric filenames only), then sign out and back in for them to take effect.
Note: do not put files inside the app bundle — that invalidates the app's code signature, and the files would be overwritten on update.

Tables can be obtained from [chinese-opendesktop/cin-tables](https://github.com/chinese-opendesktop/cin-tables). The repository as a whole is CC0, but individual files may carry their own licensing notices — for example, Cantonese `cantonhk.cin` states GPL in its header, while `jyutping.cin` (Jyutping), `ile.cin` (Cantonese romanisation) and `zyujam.cin` (Cantonese Bopomofo) are marked Public Domain. Check each file's own license statement before use.

## Current status

This fork's upstream lineage comes from the official `YahooArchive/KeyKey`; the current modernization work started from the `vChewing/KeyKey-Boneyard` snapshot.

- Official Yahoo archive: <https://github.com/YahooArchive/KeyKey>
- Earliest GitHub fork root: <https://github.com/Yi-Kai/KeyKey>
- Boneyard snapshot: <https://github.com/vChewing/KeyKey-Boneyard>

Note:

- `ChiaKey` is a homophone pun combining `Chiaki` and `KeyKey`.
- The release mainline maintains macOS InputMethodKit and Windows TSF hosts.
- macOS bundle id / TIS id: `com.chiakey.inputmethod.ChiaKey`.
- User data: `~/Library/Application Support/ChiaKey` on macOS; `%APPDATA%\ChiaKey` on Windows.
- The lexicon is published from separate repositories: `ChiaKey-Lexicon-V2` from 2.0, `ChiaKey-Lexicon` for 1.x.
- `ChiaKeyCore` provides the shared input engine used by Windows TSF and available to standalone iOS hosts.

## Acknowledgements

ChiaKey 2.0's lexicon, [ChiaKey Lexicon V2](https://github.com/chiakich/ChiaKey-Lexicon-V2), is built from these data and projects:

- **libchewing**, **Rime / rime-essay**, **vChewing / KeyKey-Boneyard**, **Mozc** and the **National Academy for Educational Research word frequency list (《通用詞頻表》)**: word lists and readings.
- **Executive Yuan, Mainland Affairs Council, Academia Sinica, Hakka Affairs Council, New Taipei City Government**: press releases under the Open Government Data License.
- **Legislative Yuan gazette / g0v `ly.govapi.tw`**: floor speeches from the Legislative Yuan gazette.
- **Judicial Yuan open data platform**: court judgments under the Open Government Data License v1.0, used for statistics only.
- **Ministry of Justice Laws & Regulations Database**: full texts of laws and regulations (Open Government Data License v1.0).
- **Ministry of Environment, Ministry of Agriculture, Fisheries Agency, National Development Council, National Police Agency, Academia Sinica, Food and Drug Administration, Ministry of Health and Welfare, Workforce Development Agency, Customs Administration, National Science and Technology Council, CPC Corporation**: press releases and announcements on the government open data platform (Open Government Data License v1.0).
- **PTT, Plurk and Chinese Wikipedia**: forum, public post and encyclopedia text; PTT text comes from public datasets on Hugging Face.
- **Ministry of Education Concised and Revised Mandarin Chinese Dictionaries (《國語辭典簡編本》《重編國語辭典修訂本》)**: standard readings of polyphonic words. Attribution: Ministry of Education, R.O.C.
- **g2pW**: polyphonic character reading model.
- **OpenCC**: simplified and variant character mappings.
- **[BopoMola (善解輸入法)](https://github.com/Nanako0129/BopoMola)**: ChiaKey 2.0 benefits from BopoMola's technical collaboration.
- **Attorney 金妤**: legal discussion and advice. This acknowledgement is not a formal legal opinion, legal representation or warranty of any kind for this project, and she bears no liability arising from the project's data, licensing or use.

## Development and contributing

macOS development uses a modern Xcode with Apple silicon support (verified on Xcode 26.5). Windows development uses MSVC, the Windows SDK and CMake 3.21 or later. See [CONTRIBUTING.md](CONTRIBUTING.md) (in Traditional Chinese) for build, test and local installation and registration instructions.

Use **single-line Conventional Commit messages**, such as `fix(win): correct editing lock timestamp epoch`. Use the `win` scope for Windows-only changes and `mac` for macOS-only changes; shared changes can omit the platform scope. See the [commit message rules](CONTRIBUTING.md#commit-message-規則) for types and release-note selection.

## Documentation

- [CONTRIBUTING.md](CONTRIBUTING.md): macOS and Windows development, testing, commit message rules and maintenance boundaries.
- [Architecture](Docs/Architecture.md): product scope, runtime routes, legacy cleanup principles and the test baseline.
- [Project structure](Docs/ProjectStructure.md): source tree layering, host boundaries and the standalone iOS host repo relationship.
- [iOS implementation guide](Docs/iOSImplementation.md): how the iOS keyboard extension wires up the core, repo boundaries and verification entry points.
- [Windows implementation guide](Docs/WindowsImplementation.md): TSF front-end architecture decisions, porting constraints and build instructions.
- [Lexicon contract](Docs/LexiconContract.md): GitHub release assets, required SQLite data, validation rules and fallback behaviour.
- [Release packaging](Docs/ReleasePackaging.md): macOS `.pkg` packaging, signing and notarization, and joint macOS and Windows releases.
- [Modernization roadmap](Docs/ModernizationPlan.md): completed baseline, next steps and deferred items.
- [OneKey removal notes](Docs/LexiconOneKeyRemoval.md): compatibility notes for the lexicon repository.
