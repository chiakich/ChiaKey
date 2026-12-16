// Offline regression tests. Downloads are fixtures; never registers startup or launches installers.
using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Runtime.InteropServices;
using System.Text;
using System.Web.Script.Serialization;

namespace ChiaKey.Settings
{
    internal static class UpdateTests
    {
        private static int checks;
        private static void Check(bool condition, string message)
        {
            ++checks;
            if (!condition) throw new Exception(message);
        }
        private static void Reject(Action action, string message)
        {
            try { action(); } catch (InvalidDataException) { ++checks; return; }
            throw new Exception(message);
        }

        private static void RejectQuery(Action action, string message)
        {
            try { action(); } catch (ArgumentException) { ++checks; return; }
            throw new Exception(message);
        }
        private static int Main(string[] args)
        {
            string root = Path.Combine(args[0], "updates-test-" + Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(root);
            try
            {
                Ui.Language = "zh-TW";
                string preferenceFile = Path.Combine(root, "save.plist");
                Plist saved = new Plist(preferenceFile);
                saved.SetString("UnknownLegacyKey", "preserve");
                using (FileStream busy = new FileStream(preferenceFile + ".tmp", FileMode.CreateNew,
                    FileAccess.Write, FileShare.None))
                {
                    saved.SetBool("Enabled", true);
                    saved.Save();
                    Check(new Plist(preferenceFile).GetBool("Enabled", false), "save avoids another writer's temporary file");
                    saved.SetBool("Enabled", false);
                    saved.Save();
                }
                Check(new Plist(preferenceFile).GetString("UnknownLegacyKey", "") == "preserve",
                    "atomic replacement preserves unknown legacy preference keys");
                Check(Directory.GetFiles(root, "save.plist.*.tmp").Length == 0,
                    "atomic save cleans its own temporary files");
                Check(Ui.Text("詞彙設定") == "詞彙設定", "Traditional UI preserves original captions");
                Check(Ui.Translate("完成", "en") == "Completed", "message box title has no mnemonic ampersand");
                Check(Ui.Translate("詞彙設定", "en") == "User phrase settings", "English resource is embedded");
                Check(Ui.Translate("詞彙設定", "zh-CN") == "词汇设定", "Simplified UI uses the native project conversion table");
                Check(Ui.Translate("Custom table name", "en") == "Custom table name", "user labels stay unchanged");
                Check(Ui.Normalize("unexpected") == "zh-TW", "unknown UI language falls back safely");
                DictionaryQuery dictionary = new DictionaryQuery();
                Uri encoded = dictionary.Search("  A&B #你好?  ");
                Check(encoded.Host == "tw.dictionary.search.yahoo.com" && encoded.Scheme == "https", "dictionary uses official HTTPS search");
                Check(encoded.Query == "?p=A%26B%20%23%E4%BD%A0%E5%A5%BD%3F", "dictionary encodes a query component including Unicode and delimiters");
                dictionary.Search("A&B #你好?");
                Check(dictionary.History.Length == 1, "dictionary history suppresses duplicates");
                for (int i = 0; i < 9; ++i) dictionary.Search("word" + i);
                Check(dictionary.History.Length == 8 && dictionary.History[0] == "word1" && dictionary.History[7] == "word8", "dictionary history preserves original eight-entry FIFO");
                dictionary.Search("word1");
                Check(dictionary.History[0] == "word1", "repeat searches do not reorder original history");
                RejectQuery(delegate { dictionary.Search(" "); }, "empty dictionary query accepted");
                RejectQuery(delegate { dictionary.Search(new string('a', 2049)); }, "oversize dictionary query accepted");
                Check(dictionary.Current == "word1", "rejected query preserves current result");
                Check(DictionaryQuery.IsWebAddress("https://tw.dictionary.search.yahoo.com/search?p=test"), "HTTPS navigation permitted");
                foreach (string address in new[] { "file:///C:/Windows/win.ini", "javascript:alert(1)", "http://example.com", "https://user:secret@example.com", "shell:AppsFolder" })
                    Check(!DictionaryQuery.IsWebAddress(address), "unsafe dictionary navigation blocked");
                Run(root);
                Console.WriteLine("Passed " + checks + " updater checks (offline).");
                return 0;
            }
            catch (Exception error) { Console.Error.WriteLine(error); return 1; }
            finally { Directory.Delete(root, true); }
        }

        private static void Run(string root)
        {
            TestNetworkRetry(root);
            foreach (string bad in new[] { "../escape", "..", "a\\b", "CON.db", "version.", "a:b", "a\nsecond" })
                Reject(delegate { UpdateService.Component(bad); }, "unsafe component accepted: " + bad);
            Check(UpdateService.Component("2026.10.2-abc") == "2026.10.2-abc", "safe component");
            Check(UpdateService.LinkArguments("chiakey-settings:").Length == 0, "a bare link opens settings");
            Check(UpdateService.LinkArguments("chiakey-settings://Phrases/")[0] == "/phrases", "a link opens the phrase editor");
            Check(UpdateService.LinkArguments("chiakey-settings:dictionary")[0] == "/dictionary", "a link opens the dictionary");
            Check(UpdateService.LinkArguments("chiakey-settings:about")[0] == "/about", "a link opens About");
            foreach (string other in new[] { "chiakey-settings:/remove-input-list", "chiakey-settings:\" /update-background",
                "/install-lexicon", "chiakey-settings:update-prompt", null })
                Check(UpdateService.LinkArguments(other).Length == 0, "a link reaches nothing but a page: " + other);
            foreach (string bad in new[] { "http://github.com/chiakich/ChiaKey/releases/download/v1/a", "https://github.com.evil/chiakich/ChiaKey/releases/download/v1/a",
                "https://github.com/chiakich/ChiaKey/releases/download/../evil", "https://github.com/chiakich/ChiaKey/releases/download/%2e%2e/a" })
                Reject(delegate { UpdateService.AllowedUrl(bad, UpdateService.AppRepository); }, "unsafe URL accepted");
            Check(UpdateService.CompareVersions("2026.10.2", "2026.9.30") > 0, "numeric version order");
            Check(UpdateService.CompareVersions("1.2.3", "1.2.3.0") == 0, "padded version equality");
            Reject(delegate { UpdateService.CompareVersions("1.2-beta", "1.2"); }, "unsupported version accepted");
            Check(UpdateService.CompareAppVersions("0.1.0-beta.10", "0.1.0-beta.2") > 0, "numeric beta order");
            Check(UpdateService.CompareAppVersions("0.1.0", "0.1.0-beta.1") > 0, "stable follows beta");
            Check(UpdateService.CompareAppVersions("0.2.0-beta.1", "0.1.0") > 0, "next version beta follows older stable");
            Check(UpdateService.CompareAppVersions("0.1.0-beta.1", "0.1.0-beta.1") == 0, "same beta equality");
            Reject(delegate { UpdateService.CompareAppVersions("0.1.0-beta.0", "0.1.0"); }, "invalid beta accepted");
            string digest = new string('a', 64);
            Check(UpdateService.ListedDigest(digest + "  file.db\r\n", "file.db") == digest, "CRLF checksums");
            Reject(delegate { UpdateService.ListedDigest(digest + "  file.db\n" + digest + "  file.db\n", "file.db"); }, "duplicate checksum accepted");
            Reject(delegate { UpdateService.ListedDigest(digest + "  other.db\n", "file.db"); }, "missing checksum accepted");
            Check(UpdateService.ListedDigest(digest + "  other.db\n", "metadata.json", false) == null, "optional metadata may be absent from checksum list");
            Reject(delegate { UpdateService.ListedDigest(digest + "  metadata.json\n" + digest + "  metadata.json\n", "metadata.json", false); }, "duplicate optional metadata checksum accepted");

            string executable = Path.Combine(root, "ChiaKeySettings.exe");
            int downloads = 0;
            UpdateService service = new UpdateService(Path.Combine(root, "state"), executable, new Version("0.1.0"));
            service.Fetch = delegate(string url, long limit)
            {
                ++downloads;
                throw new Exception("Unexpected URL: " + url);
            };
            var defaults = service.Preferences;
            Check(defaults.GetBool("AutoUpdateApp", true) && defaults.GetBool("AutoUpdateLexicon", true), "automatic updates default on independently");
            defaults.SetBool("AutoUpdateApp", false); defaults.SetBool("AutoUpdateLexicon", false); defaults.Save();
            service.AutomaticPass(); Check(downloads == 0, "disabled updater must stay offline");
            TestRetireV1Lexicon(root);
            TestInputList(root);

            string appName = "ChiaKey-Windows-0.2.0-beta.1-Setup.exe";
            byte[] appBytes = Encoding.ASCII.GetBytes("MZoffline installer fixture");
            string appHash = UpdateService.Hash(appBytes);
            var assets = new[] { new { name = appName, browser_download_url = UpdateService.AppRepository + "win-v0.2.0-beta.1/" + appName },
                new { name = "SHA256SUMS.txt", browser_download_url = UpdateService.AppRepository + "win-v0.2.0-beta.1/SHA256SUMS.txt" } };
            string releases = new JavaScriptSerializer().Serialize(new[] {
                new { tag_name = "v99.0.0", draft = false, prerelease = false, published_at = "2020-01-01T00:00:00Z", assets = assets },
                new { tag_name = "win-v0.2.0-beta.1", draft = true, prerelease = true, published_at = "2020-01-01T00:00:00Z", assets = assets },
                new { tag_name = "win-v0.2.0-beta.1", draft = false, prerelease = true, published_at = "2020-01-01T00:00:00Z", assets = assets }
            });
            service.Fetch = delegate(string url, long limit)
            {
                if (url == UpdateService.AppCdn + "appcast.json") throw new WebException("fixture CDN unavailable");
                if (url.StartsWith("https://api.github.com/")) return Encoding.UTF8.GetBytes(releases);
                if (url.EndsWith("SHA256SUMS.txt")) return Encoding.UTF8.GetBytes(appHash + "  " + appName + "\n");
                if (url.EndsWith(".exe")) return appBytes;
                throw new Exception("Unexpected app URL");
            };
            Check(service.CheckApp() == null, "beta releases excluded by default");
            UpdateOffer app = service.CheckApp(true);
            Check(app != null && app.Version == "0.2.0-beta.1", "Windows prerelease selected, Mac and drafts ignored");
            string installer = service.DownloadApp(app);
            string oldInstaller = installer;
            installer = service.DownloadApp(app);
            Check(!Directory.Exists(Path.GetDirectoryName(oldInstaller)) &&
                Directory.GetDirectories(Path.Combine(service.Root, "Downloads")).Length == 1,
                "new installer download prunes old download directories");
            File.AppendAllText(installer, "tamper");
            Reject(delegate { UpdateService.InstallApp(installer, app.Sha256); }, "modified cached installer executed");
            File.WriteAllBytes(installer, appBytes);
            string replacement = Path.Combine(root, "replacement.exe");
            File.WriteAllBytes(replacement, Encoding.ASCII.GetBytes("MZreplacement fixture"));
            bool launched = false;
            UpdateService.InstallApp(installer, appHash, delegate(System.Diagnostics.ProcessStartInfo start)
            {
                launched = true;
                Check(string.IsNullOrEmpty(start.Verb) && start.UseShellExecute && start.FileName == installer,
                    "verified installer is started unelevated and elevates itself, keeping the original user");
                try { File.WriteAllBytes(installer, appBytes); throw new Exception("installer write allowed during launch"); }
                catch (IOException) { ++checks; }
                try { File.Replace(replacement, installer, null); throw new Exception("installer replacement allowed during launch"); }
                catch (IOException) { ++checks; }
            });
            Check(launched && UpdateService.Hash(File.ReadAllBytes(installer)) == appHash,
                "locked handoff preserves verified bytes without launching a real installer");
            UpdateService.InstallApp(installer, appHash, delegate(System.Diagnostics.ProcessStartInfo start)
            {
                Check(start.Arguments.Contains("/VERYSILENT") && start.Arguments.Contains("/SUPPRESSMSGBOXES"),
                    "automatic install hides the installer's pages and message boxes");
            }, true);
            try
            {
                UpdateService.InstallApp(installer, appHash, delegate { throw new System.ComponentModel.Win32Exception(1223); });
                throw new Exception("fixture cancellation was swallowed");
            }
            catch (System.ComponentModel.Win32Exception) { ++checks; }
            File.WriteAllBytes(installer, appBytes);
            Check(UpdateService.Hash(File.ReadAllBytes(installer)) == appHash,
                "cancelled elevation releases the installer handle");
            app.Sha256 = new string('0', 64);
            Reject(delegate { service.DownloadApp(app); }, "app checksum ignored");

            string stableName = "ChiaKey-Windows-0.1.1-Setup.exe";
            var stableAssets = new[] {
                new { name = stableName, browser_download_url = UpdateService.AppRepository + "win-v0.1.1/" + stableName },
                new { name = "SHA256SUMS.txt", browser_download_url = UpdateService.AppRepository + "win-v0.1.1/SHA256SUMS.txt" }
            };
            releases = new JavaScriptSerializer().Serialize(new[] {
                new { tag_name = "win-v0.1.1", draft = false, prerelease = false, published_at = "2020-01-01T00:00:00Z", assets = stableAssets },
                new { tag_name = "win-v0.2.0-beta.1", draft = false, prerelease = false, published_at = "2020-01-01T00:00:00Z", assets = assets }
            });
            service.Fetch = delegate(string url, long limit)
            {
                if (url == UpdateService.AppCdn + "appcast.json") throw new WebException("fixture CDN unavailable");
                if (url.StartsWith("https://api.github.com/")) return Encoding.UTF8.GetBytes(releases);
                if (url.EndsWith("SHA256SUMS.txt")) return Encoding.UTF8.GetBytes(appHash + "  " + appName + "\n" + appHash + "  " + stableName + "\n");
                throw new Exception("Unexpected channel URL");
            };
            Check(service.CheckApp(false).Version == "0.1.1", "stable selected when beta channel disabled even if beta tag is not marked prerelease");
            Check(service.CheckApp(true).Version == "0.2.0-beta.1", "beta channel includes newer beta alongside stable");
            var channels = service.Preferences; channels.SetBool("IncludeBetaReleases", true); channels.Save();
            Check(service.CheckApp().Version == "0.2.0-beta.1", "background check honors saved beta option");
            channels.SetBool("IncludeBetaReleases", false); channels.Save();
            Check(service.CheckApp().Version == "0.1.1", "saved beta opt-out restores stable channel");

            // A shared v* release is stable for Mac and still carries the Windows preview.
            string jointName = "ChiaKey-Windows-1.2.7-Setup.exe";
            var jointAssets = new[] {
                new { name = jointName, browser_download_url = UpdateService.AppRepository + "v1.2.7/" + jointName },
                new { name = "ChiaKey-1.2.7.pkg", browser_download_url = UpdateService.AppRepository + "v1.2.7/ChiaKey-1.2.7.pkg" },
                new { name = "SHA256SUMS.txt", browser_download_url = UpdateService.AppRepository + "v1.2.7/SHA256SUMS.txt" },
                new { name = UpdateService.NotesFilename, browser_download_url = UpdateService.AppRepository + "v1.2.7/" + UpdateService.NotesFilename }
            };
            releases = new JavaScriptSerializer().Serialize(new[] {
                new { tag_name = "v1.2.7", draft = false, prerelease = false, published_at = "2020-01-01T00:00:00Z", assets = jointAssets },
                new { tag_name = "v99.0.0", draft = false, prerelease = false, published_at = "2020-01-01T00:00:00Z", assets = new[] {
                    new { name = "ChiaKey-99.0.0.pkg", browser_download_url = UpdateService.AppRepository + "v99.0.0/ChiaKey-99.0.0.pkg" }
                } }
            });
            string jointList = appHash + "  " + jointName + "\n";
            string notesMarkdown = "- 新增 **更新內容**\n- 修正 `Enter`\n\n<details>\n<summary>完整變更</summary>\n\n- fix: raw\n\n</details>\n\n未簽章提醒";
            int apiRequests = 0, notesRequests = 0;
            string appFeed = null;
            service.Fetch = delegate(string url, long limit)
            {
                if (url == UpdateService.AppCdn + "appcast.json") {
                    if (appFeed == null) throw new WebException("fixture CDN unavailable");
                    return Encoding.UTF8.GetBytes(appFeed);
                }
                if (url.StartsWith("https://api.github.com/")) { ++apiRequests; return Encoding.UTF8.GetBytes(releases); }
                if (url.EndsWith("SHA256SUMS.txt")) return Encoding.UTF8.GetBytes(jointList);
                if (url.EndsWith(UpdateService.NotesFilename))
                {
                    ++notesRequests;
                    if (notesMarkdown == null) throw new WebException("fixture notes unavailable");
                    return Encoding.UTF8.GetBytes(notesMarkdown);
                }
                throw new Exception("Unexpected joint release URL: " + url);
            };
            UpdateOffer githubOffer = service.CheckApp(false);
            Check(githubOffer.Version == "1.2.7", "joint stable selected; Mac-only release ignored");
            Check(githubOffer.NotesUrl == UpdateService.AppRepository + "v1.2.7/" + UpdateService.NotesFilename,
                "GitHub fallback reads the Windows notes asset");
            Check(notesRequests == 0, "checking for an update does not download its notes");
            string notesUrl = UpdateService.AppCdn + "releases/v1.2.7/" + UpdateService.NotesFilename;
            var jointEntry = new { tag = "v1.2.7", prerelease = false, package_name = jointName,
                package_url = UpdateService.AppCdn + "releases/v1.2.7/" + jointName,
                sha256 = appHash, published_at = "2020-01-01T00:00:00Z",
                notes_url = notesUrl, release_url = UpdateService.AppReleasePage + "v1.2.7" };
            appFeed = new JavaScriptSerializer().Serialize(new { schema = 1, platform = "windows", stable = jointEntry, beta = jointEntry });
            apiRequests = 0;
            Check(service.CheckApp(false).Url.StartsWith(UpdateService.AppCdn), "platform CDN selected");
            Check(apiRequests == 0, "healthy CDN does not query GitHub release list");
            Check(service.CheckApp(true).Version == "1.2.7", "Beta followers also receive newer stable");
            UpdateOffer cdnOffer = service.CheckApp(false);
            Check(cdnOffer.NotesUrl == notesUrl && cdnOffer.ReleaseUrl == UpdateService.AppReleasePage + "v1.2.7",
                "CDN entry carries the notes and release page links");
            string shown = service.FetchReleaseNotes(cdnOffer);
            Check(shown == "• 新增 更新內容\n• 修正 Enter\n\n未簽章提醒",
                "notes drop the raw commit block and Markdown but keep text after it: " + shown);
            notesMarkdown = null;
            Check(service.FetchReleaseNotes(cdnOffer) == null, "unreachable notes leave the prompt without notes");
            Check(UpdateService.ReleaseNotesText("- a<br>b\n\n* * *\n- c\n<details>\n- unclosed raw") == "• a\nb\n\n• c",
                "line breaks, rules and an unclosed raw block are cleaned up");
            Check(UpdateService.ReleasePage(UpdateService.AppReleasePage + "v1.2.70", "v1.2.7") == null &&
                UpdateService.ReleasePage(UpdateService.AppReleasePage + "v1.2.7", "v1.2.7") != null,
                "the release page link must name exactly this release");
            string validAppFeed = appFeed;
            appFeed = validAppFeed.Replace(notesUrl, "https://evil.example/notes.md");
            cdnOffer = service.CheckApp(false);
            Check(cdnOffer != null && cdnOffer.Url.StartsWith(UpdateService.AppCdn) && cdnOffer.NotesUrl == null,
                "a foreign notes link is dropped without rejecting the update");
            appFeed = validAppFeed.Replace("\"windows\"", "\"macos\"");
            Check(service.CheckApp(false).Version == "1.2.7" && apiRequests > 0, "wrong platform falls back to filtered GitHub");
            appFeed = validAppFeed.Replace(appHash, new string('0', 64));
            Check(service.CheckApp(false).Url.StartsWith(UpdateService.AppRepository), "CDN checksum disagreement falls back to GitHub verified offer");
            appFeed = validAppFeed;
            var currentService = new UpdateService(Path.Combine(root, "current-state"), executable, new Version("1.2.7"));
            currentService.Fetch = service.Fetch;
            apiRequests = 0;
            Check(currentService.CheckApp(false) == null && apiRequests == 0, "up-to-date CDN avoids GitHub fallback");
            Check(currentService.CheckApp(false, false).Version == "1.2.7", "latest app remains visible when already installed");
            var localService = new UpdateService(Path.Combine(root, "local-state"), executable,
                new Version("0.1.0"), "0.1.0-beta.2.pr18.20261005");
            localService.Fetch = service.Fetch;
            Check(localService.AppReleaseVersion == "0.1.0-beta.2.pr18.20261005" &&
                localService.AppUpdateVersion == "0.1.0-beta.2", "local build keeps its display label and canonical comparison version");
            Check(localService.CheckApp(false).Version == "1.2.7", "local build label does not break CDN update checks");
            appFeed = null;
            Check(localService.CheckApp(false).Version == "1.2.7", "local build label does not break GitHub update checks");
            appFeed = validAppFeed;
            var aheadService = new UpdateService(Path.Combine(root, "ahead-state"), executable,
                new Version("2.0.0"), "2.0.0-beta.1");
            aheadService.Fetch = service.Fetch;
            Check(aheadService.CheckApp(false) == null, "newer installed beta must not be downgraded");
            Check(aheadService.CheckApp(false, false).Version == "1.2.7", "latest stable displays the feed version rather than installed beta");
            appFeed = null;
            Check(aheadService.CheckApp(false, false).Version == "1.2.7", "GitHub fallback also reports the actual latest release");
            appFeed = validAppFeed;

            // An automatic pass asks before the installer is downloaded; a skipped version stays quiet.
            var promptService = new UpdateService(Path.Combine(root, "prompt-state"), executable, new Version("0.1.0"));
            Func<string, long, byte[]> feed = service.Fetch;
            promptService.Fetch = delegate(string url, long limit)
            {
                if (url.EndsWith(".exe")) throw new Exception("automatic update downloaded before the user agreed");
                return feed(url, limit);
            };
            List<string> prompted = new List<string>();
            promptService.PromptApp = delegate(UpdateOffer asked) { prompted.Add(asked.Version); };
            var promptOptions = promptService.Preferences;
            promptOptions.SetBool("AutoUpdateLexicon", false); promptOptions.Save();
            promptService.AutomaticPass();
            Check(prompted.Count == 1 && prompted[0] == "1.2.7", "automatic pass asks about the app update without downloading it");
            promptService.AutomaticPass();
            Check(prompted.Count == 1, "the prompt counts as the day's automatic check");
            promptService.RetryAutomaticCheck();
            promptService.AutomaticPass();
            Check(prompted.Count == 2, "a prompt that could not confirm the update is retried on the next tick");
            promptOptions = promptService.Preferences;
            promptOptions.SetString("SkippedAppVersion", "1.2.7"); promptOptions.Save();
            promptService.RetryAutomaticCheck();
            promptService.AutomaticPass();
            Check(prompted.Count == 2, "a skipped app version is not asked about again");

        }

        private static void TestNetworkRetry(string root)
        {
            // the app channel is the only one left here: the lexicon is LexiconPackageTool's
            {
                bool failApp = true;
                int requests = 0;
                var service = new UpdateService(Path.Combine(root, "network-retry"),
                    Path.Combine(root, "ChiaKeySettings.exe"), new Version("0.1.0"));
                service.Fetch = delegate(string url, long limit)
                {
                    ++requests;
                    if (url == UpdateService.AppCdn + "appcast.json") throw new WebException("fixture CDN offline");
                    if (url.StartsWith("https://api.github.com/"))
                    {
                        if (failApp) throw new WebException("fixture app offline");
                        return Encoding.UTF8.GetBytes("[]");
                    }
                    throw new Exception("Unexpected retry URL: " + url);
                };
                service.AutomaticPass();
                string stamp = Path.Combine(service.Root, "last-check.txt");
                Check(!File.Exists(stamp), "network failure does not consume the daily check");
                Check(File.ReadAllText(Path.Combine(service.Root, "status.txt")).Contains("失敗"),
                    "network failure remains visible in status");
                string expired = DateTime.UtcNow.AddDays(-2).ToString("o");
                File.WriteAllText(stamp, expired);
                int before = requests;
                service.AutomaticPass();
                Check(requests > before && File.ReadAllText(stamp) == expired,
                    "failed retry preserves an expired daily timestamp");
                failApp = false;
                before = requests;
                service.AutomaticPass();
                Check(requests > before && File.ReadAllText(stamp) != expired,
                    "next tick retries and records successful checks, including CDN fallback");
                before = requests;
                service.AutomaticPass();
                Check(requests == before, "successful retry restores daily throttling");
            }
        }

        private static void TestInputList(string root)
        {
            var service = new UpdateService(Path.Combine(root, "input-list", "ChiaKeyUpdates"),
                Path.Combine(root, "ChiaKeySettings.exe"), new Version("2.0.0"));
            const string bopomofo = "0404:{B115690A-EA02-48D5-A231-E3578D2FDF80}{B2F9C502-1742-11D4-9790-0080C882687E}";
            // the account: its input list, and its own TSF switch for ChiaKey
            var taiwan = new List<string> { bopomofo };
            var list = new Dictionary<string, List<string>> { { "zh-Hant-TW", taiwan } };
            bool enabled = true;
            int enables = 0;
            var calls = new List<string>();
            bool succeed = false;
            service.ChangeInputList = delegate(string profile, bool removing)
            {
                calls.Add((removing ? "-" : "+") + profile);
                if (succeed && removing) taiwan.Remove(profile);
                if (succeed && !removing && !taiwan.Contains(profile)) taiwan.Add(profile);
                return succeed;
            };
            service.ReadInputList = delegate { return list; };
            service.ProfileEnabled = delegate { return enabled; };
            service.EnableProfile = delegate { ++enables; enabled = true; };
            string add = "+" + UpdateService.InputProfile, remove = "-" + UpdateService.InputProfile;

            enabled = false;
            service.AddToInputListOnce();
            service.AddToInputListOnce();
            Check(calls.Count == 2 && calls[0] == add && calls[1] == add, "a failed add is tried again");
            Check(enables == 0, "a profile outside the input list is left switched off");

            succeed = true;
            calls.Clear();
            service.AddToInputListOnce();
            service.AddToInputListOnce();
            Check(calls.Count == 1 && calls[0] == add, "the input list is changed once per account");
            Check(enables == 1 && enabled, "an add switches on a profile an earlier removal turned off");

            // Settings removed it (switching it off), then the user put it back in the list
            taiwan.Remove(UpdateService.InputProfile);
            enabled = false;
            service.AddToInputListOnce();
            Check(enables == 1 && calls.Count == 1, "a removal in Settings stays removed");
            taiwan.Add(UpdateService.InputProfile.ToLowerInvariant());
            service.AddToInputListOnce();
            Check(enables == 2 && enabled, "a profile listed but switched off is switched on at the next sign-in");
            taiwan.Remove(UpdateService.InputProfile.ToLowerInvariant());
            taiwan.Add(UpdateService.InputProfile);

            calls.Clear();
            service.RemoveFromInputList();
            service.AddToInputListOnce();
            Check(calls.Count == 2 && calls[0] == remove && calls[1] == add, "uninstall removes it and a reinstall adds it again");

            // the only input method of its language: removing it would take Chinese (Taiwan) out too
            taiwan.Remove(bopomofo);
            calls.Clear();
            service.RemoveFromInputList();
            Check(calls.Count == 0 && taiwan.Contains(UpdateService.InputProfile), "the language's last input method stays");
            service.AddToInputListOnce();
            Check(calls.Count == 1 && calls[0] == add, "the marker still goes, so a reinstall adds again");

            taiwan.Add(bopomofo);
            list["ja"] = new List<string> { "0411:{03B5835F-F03C-411B-9CE2-AA23E1171E36}{A76C93D9-5523-4E90-AAFA-4DB112F9AC76}" };
            calls.Clear();
            service.RemoveFromInputList();
            Check(calls.Count == 1 && calls[0] == remove, "other languages' input methods do not matter");

            // listed in two languages, alone in one of them: removal would take that one out
            list.Remove("ja");
            taiwan.Add(UpdateService.InputProfile);
            list["zh-Hant-HK"] = new List<string> { UpdateService.InputProfile };
            calls.Clear();
            service.RemoveFromInputList();
            Check(calls.Count == 0, "a language where ChiaKey is alone keeps it, wherever else it is listed");
            list.Remove("zh-Hant-HK");

            // the add fails (marker gone) but ChiaKey is listed and switched off: it is still switched on
            succeed = false;
            enabled = false;
            enables = 0;
            service.AddToInputListOnce();
            Check(enables == 1 && enabled, "a failed add still switches on a listed profile");

            service.ProfileEnabled = delegate { throw new COMException("fixture", unchecked((int)0x80004005)); };
            service.AddToInputListOnce();
            service.ProfileEnabled = delegate { return false; };
            service.EnableProfile = delegate { throw new COMException("fixture", unchecked((int)0x80004005)); };
            service.AddToInputListOnce();

            service.ChangeInputList = delegate(string profile, bool removing) { throw new EntryPointNotFoundException(); };
            service.ReadInputList = delegate { throw new UnauthorizedAccessException(); };
            service.RemoveFromInputList();
            service.AddToInputListOnce();
        }

        private static void TestRetireV1Lexicon(string root)
        {
            string appData = Path.Combine(root, "retire-v1");
            var service = new UpdateService(Path.Combine(appData, "ChiaKeyUpdates"),
                Path.Combine(root, "ChiaKeySettings.exe"), new Version("2.0.0"));
            string lexicons = Path.Combine(service.Root, "Lexicons");
            string version = Path.Combine(lexicons, "versions", "2026.12.1-abc");
            Directory.CreateDirectory(version);
            File.WriteAllText(Path.Combine(version, "ChiaKeySource.db"), "v1");
            File.WriteAllText(Path.Combine(lexicons, "active.txt"), "2026.12.1-abc\n\n");
            string package = Path.Combine(service.Root, "LexiconV2");
            Directory.CreateDirectory(package);

            service.RetireV1Lexicon();
            Check(Directory.Exists(lexicons), "V1 lexicon kept until V2 has typed");

            Directory.CreateDirectory(Path.GetDirectoryName(service.V2TypedMarker));
            File.WriteAllText(service.V2TypedMarker, "");
            using (new FileStream(Path.Combine(version, "ChiaKeySource.db"), FileMode.Open, FileAccess.Read, FileShare.Read))
                service.RetireV1Lexicon();
            Check(File.Exists(Path.Combine(version, "ChiaKeySource.db")), "a database a 1.x DLL holds open survives");

            service.RetireV1Lexicon();
            Check(!Directory.Exists(lexicons), "V1 lexicon removed once V2 has typed");
            Check(Directory.Exists(package), "the V2 packages stay");
        }
    }
}
