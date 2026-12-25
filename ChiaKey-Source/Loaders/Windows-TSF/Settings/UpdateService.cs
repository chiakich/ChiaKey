// Updates run in a desktop helper, never in a host application's TSF/key thread.
using System;
using System.Collections;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Net;
using System.Reflection;
using System.Runtime;
using System.Runtime.InteropServices;
using System.Security.AccessControl;
using System.Security.Cryptography;
using System.Security.Principal;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading;
using System.Threading.Tasks;
using System.Web.Script.Serialization;
using System.Windows.Forms;
using System.Xml;
using Microsoft.Win32;

namespace ChiaKey.Settings
{
    internal sealed class UpdateOffer
    {
        public string Version, Url, Filename, Sha256, Manifest;
        // Optional: a bad or missing notes link must never block the update itself.
        public string NotesUrl, ReleaseUrl;
        public DateTime Published;
    }

    // What has arrived of one file so far, so a dropped connection can carry on from there.
    internal sealed class PartialDownload
    {
        internal readonly long Limit;
        internal readonly MemoryStream Data = new MemoryStream();
        internal bool Resumed;
        // told the percentage each time it changes, on the downloading thread
        internal Action<int> Progress;
        private int percent = -1;

        internal PartialDownload(long limit) { Limit = limit; }

        internal void Restart() { Data.SetLength(0); Resumed = false; }

        internal void Report(long expected)
        {
            if (Progress == null || expected <= 0) return;
            int now = (int)(Data.Length * 100 / expected);
            if (now == percent) return;
            percent = now;
            Progress(now);
        }

        internal byte[] Bytes()
        {
            // GetBuffer spares a second copy of a 100 MB installer
            return Data.Length == Data.Capacity ? Data.GetBuffer() : Data.ToArray();
        }
    }

    internal sealed class UpdateService
    {
        internal const string AppRepository = "https://github.com/chiakich/ChiaKey/releases/download/";
        internal const string AppCdn = "https://cdn.chiaki.ch/chiakey/updates/windows/";
        internal const string AppReleasePage = "https://github.com/chiakich/ChiaKey/releases/tag/";
        internal const string NotesFilename = "release-notes-windows.md";
        internal const long NotesLimit = 64 * 1024;
        internal const string ChecksumsFilename = "SHA256SUMS.txt";
        internal const string SignatureFilename = "SHA256SUMS.txt.sig";
        // Public halves of Scripts/app-update-keys/*.pub. The release signs SHA256SUMS.txt with one
        // of them, so the CDN alone can vouch for an installer where GitHub is unreachable.
        // A key is revoked by shipping a version without it, signed with another.
        internal static readonly Dictionary<string, string> ReleaseSigningKeys = new Dictionary<string, string>
        {
            // signs releases from CI (the app-update-signing environment)
            { "app-2026a", "04c2c1a7893952b4bca768377c633f00f4e405eafa276b2c7c176734b3af616ddb1383e0b61bec105236353f06954d7cde2b621a92f6ad7635fa939b98e4edab3a" },
            // offline backup, for when app-2026a is lost or must be revoked
            { "app-2026b", "0420176a4916d59ed8fb410664f105a59de9da4fcfe1af68a4ca8d7fbe9c9f0c62834d49a4247cb989f2df9a73ff9329fa2c0953408ea81f8a6f9e1f75e87d33d5" },
        };
        internal IDictionary<string, string> TrustedKeys = ReleaseSigningKeys;
        internal static readonly TimeSpan CheckInterval = TimeSpan.FromDays(1);
        // no automatic check comes sooner than this after another, whatever failed
        internal static readonly TimeSpan MinimumCheckInterval = TimeSpan.FromHours(1);
        internal Func<DateTime> Clock = delegate { return DateTime.UtcNow; };
        internal Func<double> Jitter = NextJitter;
        internal readonly string Root, Executable;
        internal readonly Version AppVersion;
        internal readonly string AppReleaseVersion;
        internal readonly string AppUpdateVersion;
        internal Func<string, long, byte[]> Fetch;
        // appends the rest of the file to what the partial download already holds
        internal Action<string, PartialDownload> FetchPart;
        internal Action<int> Pause = Thread.Sleep;
        internal Func<string> InstalledVersion = ReadInstalledVersion;
        // an attempt that brought at least DownloadProgress does not count
        internal const int DownloadAttempts = 20;
        internal const long DownloadProgress = 1024 * 1024;
        // failures in a row that brought nothing new: each source three times, over
        // about a minute, to outlast a change of network
        internal const int StalledAttempts = 6;
        // whole files of any kind that fail the hash
        internal const int Mismatches = 4;
        // asks the desktop user about an app update the automatic pass found
        internal Action<UpdateOffer> PromptApp;
        // The TSF profile as Windows' input list names it: the language, then the text service
        // CLSID and profile GUID from Guids.h.
        internal const string InputProfile =
            "0404:{25CF860B-9F43-4247-BF94-1077848E5D84}{6B099DE6-58BA-4E93-AE22-6483738FA15A}";
        // adds (or with remove, takes out) a profile in the current user's input list
        internal Func<string, bool, bool> ChangeInputList;
        // the current user's input list: language tag to input method names
        internal Func<Dictionary<string, List<string>>> ReadInputList = ReadUserInputList;
        // the current user's TSF switch for ChiaKey's profile
        internal Func<bool> ProfileEnabled = IsProfileEnabled;
        internal Action EnableProfile = EnableUserProfile;
        private static readonly UTF8Encoding Utf8 = new UTF8Encoding(false, true);
        private static readonly JavaScriptSerializer Json = new JavaScriptSerializer { MaxJsonLength = 8 * 1024 * 1024 };

        internal UpdateService(string root, string executable, Version version, string releaseVersion = null)
        {
            Root = root; Executable = executable; AppVersion = version;
            AppReleaseVersion = releaseVersion ?? version.ToString(3);
            // Local builds retain their full display label (e.g. beta.2.pr18.20261005),
            // but compare updates against the underlying release. Remote tags stay strict.
            Match installed = Regex.Match(AppReleaseVersion,
                @"\A(\d+\.\d+\.\d+(?:-beta\.[1-9][0-9]*)?)(?=$|[.+-])");
            AppUpdateVersion = installed.Success ? installed.Groups[1].Value : version.ToString(3);
            // the version tells old clients apart in the CDN's request log
            string agent = "ChiaKey-Windows-Updater/" + AppReleaseVersion;
            Fetch = delegate(string url, long limit)
            {
                PartialDownload whole = new PartialDownload(limit);
                // callers retry or change source only for a network error
                try { Download(url, whole, agent); }
                catch (IOException error) { throw new WebException(error.Message, error); }
                return whole.Bytes();
            };
            FetchPart = delegate(string url, PartialDownload part) { Download(url, part, agent); };
            ChangeInputList = delegate(string profile, bool remove)
            {
                return InstallLayoutOrTip(profile, remove ? InstallLayoutOrTipUninstall : 0u);
            };
            PromptApp = delegate(UpdateOffer offer) { StartUpdatePrompt(Executable, offer.Version); };
        }

        internal static UpdateService Default()
        {
            // ChiaKey itself is low integrity and writable by Store apps. Executable downloads
            // and the activation pointer must live in a separate, medium-integrity directory.
            Assembly assembly = Assembly.GetExecutingAssembly();
            var release = (AssemblyInformationalVersionAttribute)Attribute.GetCustomAttribute(
                assembly, typeof(AssemblyInformationalVersionAttribute));
            return new UpdateService(Path.Combine(Environment.GetFolderPath(
                Environment.SpecialFolder.ApplicationData), "ChiaKeyUpdates"),
                Application.ExecutablePath, assembly.GetName().Version,
                release != null ? release.InformationalVersion : null);
        }

        internal Plist Preferences { get { return new Plist(Path.Combine(Root, "Updates.plist")); } }

        internal static string Component(string value)
        {
            if (value == null || value.Length > 150 ||
                !Regex.IsMatch(value, @"\A[A-Za-z0-9][A-Za-z0-9._-]*\z") || value.Contains("..") ||
                Regex.IsMatch(value, @"\A(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)", RegexOptions.IgnoreCase) ||
                value.EndsWith("."))
                throw new InvalidDataException("更新資料包含不合法的檔名或版本。");
            return value;
        }

        internal static string AllowedUrl(string value, params string[] prefixes)
        {
            Uri uri;
            if (!Uri.TryCreate(value, UriKind.Absolute, out uri) || uri.Scheme != "https" ||
                !string.IsNullOrEmpty(uri.UserInfo) || !uri.IsDefaultPort ||
                !string.IsNullOrEmpty(uri.Query) || !string.IsNullOrEmpty(uri.Fragment) ||
                value.Contains("..") || value.Contains("%") || value.Contains("\\"))
                throw new InvalidDataException("更新下載網址不合法。");
            foreach (string prefix in prefixes)
                if (value.StartsWith(prefix, StringComparison.Ordinal)) return value;
            throw new InvalidDataException("更新來源不在允許的發布位置。");
        }

        internal static string ReleasePage(string value, string tag)
        {
            return value == AppReleasePage + tag ? value : null;
        }

        internal static string OptionalUrl(string value, params string[] prefixes)
        {
            if (string.IsNullOrEmpty(value)) return null;
            try { return AllowedUrl(value, prefixes); }
            catch (InvalidDataException) { return null; }
        }

        // Drops the raw-commit <details> block meant for GitHub readers.
        internal static string ReleaseNotesText(string markdown)
        {
            if (markdown == null) return null;
            string text = markdown.Replace("\r\n", "\n");
            text = Regex.Replace(text, @"<details>[\s\S]*?(</details>|$)", "");
            text = Regex.Replace(text, @"(?i)<br\s*/?>", "\n");
            text = Regex.Replace(text, @"(?m)^[ \t]*([-*_])([ \t]*\1){2,}[ \t]*$", "");
            text = Regex.Replace(text, @"(?m)^[ \t]*[-*+][ \t]+", "• ");
            text = Regex.Replace(text, @"(?m)^#{1,6}[ \t]+", "");
            text = Regex.Replace(text, @"(?m)^>[ \t]?", "");
            text = Regex.Replace(text, @"\[([^\]]+)\]\([^)]*\)", "$1");
            text = Regex.Replace(text, @"\*\*([^*]+)\*\*", "$1");
            text = Regex.Replace(text, @"`([^`]+)`", "$1");
            text = Regex.Replace(text, @"\n{3,}", "\n\n").Trim();
            return text.Length > 0 ? text : null;
        }

        internal string FetchReleaseNotes(UpdateOffer offer)
        {
            if (offer == null || offer.NotesUrl == null) return null;
            // Notes are optional; any failure just leaves the prompt without them.
            try { return ReleaseNotesText(Utf8.GetString(Fetch(offer.NotesUrl, NotesLimit))); }
            catch (Exception) { return null; }
        }

        internal static string Digest(string value)
        {
            if (value == null || !Regex.IsMatch(value, @"\A[0-9a-fA-F]{64}\z"))
                throw new InvalidDataException("更新資料缺少有效的 SHA-256。");
            return value.ToLowerInvariant();
        }

        internal static string Hash(byte[] bytes)
        {
            using (SHA256 sha = SHA256.Create())
                return BitConverter.ToString(sha.ComputeHash(bytes)).Replace("-", "").ToLowerInvariant();
        }

        internal static string ListedDigest(string checksums, string filename, bool required = true)
        {
            string found = null;
            foreach (string line in checksums.Split('\n'))
            {
                Match match = Regex.Match(line.TrimEnd('\r'), @"\A([0-9a-fA-F]{64})[ \t]+\*?([^\r\n]+)\z");
                if (!match.Success || match.Groups[2].Value != filename) continue;
                if (found != null) throw new InvalidDataException("校驗清單中有重複的檔名。");
                found = Digest(match.Groups[1].Value);
            }
            if (found == null && required) throw new InvalidDataException("校驗清單沒有這個更新檔案。");
            return found;
        }

        // SHA256SUMS.txt.sig is one line, "<key id> <base64 DER ECDSA P-256 / SHA-256 signature>",
        // as Scripts/release-checksums-signature.sh writes it.
        internal static void VerifyChecksums(byte[] checksums, byte[] signature, IDictionary<string, string> keys)
        {
            Match line = Regex.Match(Encoding.ASCII.GetString(signature), @"\A([A-Za-z0-9._-]{1,32}) ([A-Za-z0-9+/]{1,128}={0,2})\n?\z");
            if (!line.Success) throw new InvalidDataException("校驗清單簽章格式不正確。");
            string point;
            if (!keys.TryGetValue(line.Groups[1].Value, out point))
                throw new InvalidDataException("校驗清單簽章使用未知的金鑰。");
            byte[] raw;
            try { raw = SignatureFromDer(Convert.FromBase64String(line.Groups[2].Value)); }
            catch (FormatException) { throw new InvalidDataException("校驗清單簽章格式不正確。"); }
            using (CngKey key = CngKey.Import(PublicKeyBlob(point), CngKeyBlobFormat.EccPublicBlob))
            using (ECDsaCng verifier = new ECDsaCng(key))
            {
                verifier.HashAlgorithm = CngAlgorithm.Sha256;
                if (!verifier.VerifyData(checksums, raw)) throw new InvalidDataException("校驗清單簽章不符。");
            }
        }

        // DER SEQUENCE { INTEGER r, INTEGER s } to the r || s that CNG verifies.
        internal static byte[] SignatureFromDer(byte[] der)
        {
            const string bad = "校驗清單簽章格式不正確。";
            if (der.Length < 8 || der.Length > 72 || der[0] != 0x30 || der[1] != der.Length - 2)
                throw new InvalidDataException(bad);
            byte[] raw = new byte[64];
            int at = 2;
            for (int part = 0; part < 2; ++part)
            {
                if (at + 2 > der.Length || der[at] != 0x02) throw new InvalidDataException(bad);
                int length = der[at + 1];
                at += 2;
                if (length < 1 || length > 33 || at + length > der.Length) throw new InvalidDataException(bad);
                // positive, minimal, and at most 256 bits
                if ((der[at] & 0x80) != 0 || (length > 1 && der[at] == 0 && (der[at + 1] & 0x80) == 0) ||
                    (length == 33 && der[at] != 0)) throw new InvalidDataException(bad);
                int skip = length == 33 ? 1 : 0;
                Buffer.BlockCopy(der, at + skip, raw, part * 32 + 32 - (length - skip), length - skip);
                at += length;
            }
            if (at != der.Length) throw new InvalidDataException(bad);
            return raw;
        }

        // an uncompressed point, 04 || X || Y in hex, as a BCRYPT_ECCPUBLIC_BLOB
        internal static byte[] PublicKeyBlob(string point)
        {
            if (!Regex.IsMatch(point, @"\A04[0-9a-f]{128}\z")) throw new InvalidDataException("更新簽章公鑰格式不正確。");
            byte[] blob = new byte[8 + 64];
            BitConverter.GetBytes(0x31534345).CopyTo(blob, 0); // BCRYPT_ECDSA_PUBLIC_P256_MAGIC
            BitConverter.GetBytes(32).CopyTo(blob, 4);
            for (int i = 0; i < 64; ++i)
                blob[8 + i] = byte.Parse(point.Substring(2 + 2 * i, 2), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
            return blob;
        }

        // The CDN first, then GitHub as a mirror of the same files: neither is believed without
        // the signature, so a network that cannot reach GitHub still verifies an update.
        internal string SignedChecksums(string tag)
        {
            WebException unreachable = null;
            foreach (string prefix in new[] { AppCdn + "releases/" + tag + "/", AppRepository + tag + "/" })
            {
                byte[] list, signature;
                try
                {
                    list = Fetch(prefix + ChecksumsFilename, 1024 * 1024);
                    signature = Fetch(prefix + SignatureFilename, 4096);
                }
                catch (WebException error) { unreachable = error; continue; }
                VerifyChecksums(list, signature, TrustedKeys);
                return Utf8.GetString(list);
            }
            throw unreachable;
        }

        private static void Download(string url, PartialDownload part, string agent)
        {
            ServicePointManager.SecurityProtocol = SecurityProtocolType.Tls12;
            Uri current = new Uri(url);
            for (int redirects = 0; redirects < 6; ++redirects)
            {
                HttpWebRequest request = (HttpWebRequest)WebRequest.Create(current);
                request.UserAgent = agent;
                request.Accept = "application/vnd.github+json";
                request.AllowAutoRedirect = false;
                // a host that drops packets (GitHub on some networks) costs 10 s, not 30
                request.Timeout = 10000; request.ReadWriteTimeout = 30000;
                if (part.Data.Length > 0) request.AddRange(part.Data.Length);
                using (HttpWebResponse response = (HttpWebResponse)request.GetResponse())
                {
                    if ((int)response.StatusCode >= 300 && (int)response.StatusCode < 400)
                    {
                        Uri next = new Uri(current, response.Headers["Location"]);
                        if (next.Scheme != "https" || !next.IsDefaultPort || !string.IsNullOrEmpty(next.UserInfo) ||
                            !(next.Host == "github.com" || next.Host == "cdn.chiaki.ch" ||
                              next.Host == "release-assets.githubusercontent.com" || next.Host == "objects.githubusercontent.com"))
                            throw new InvalidDataException("更新下載重新導向至不允許的位置。");
                        current = next; continue;
                    }
                    long expected = response.ContentLength;
                    if (part.Data.Length > 0)
                    {
                        string range = response.Headers["Content-Range"] ?? "";
                        if (response.StatusCode == HttpStatusCode.PartialContent &&
                            range.StartsWith("bytes " + part.Data.Length.ToString(CultureInfo.InvariantCulture) + "-", StringComparison.Ordinal))
                        {
                            part.Resumed = true;
                            if (expected >= 0) expected += part.Data.Length;
                            // a server may send less than the rest of the file
                            long total;
                            if (long.TryParse(range.Substring(range.IndexOf('/') + 1), NumberStyles.None,
                                CultureInfo.InvariantCulture, out total)) expected = total;
                        }
                        else if (response.StatusCode == HttpStatusCode.OK) part.Restart();
                        else { part.Restart(); throw new IOException("Unexpected range: " + range); }
                    }
                    if (expected > part.Limit) throw new InvalidDataException("更新檔案超過大小限制。");
                    // sized up front: growing by doubling held up to twice the file
                    if (expected > part.Data.Capacity) part.Data.Capacity = (int)expected;
                    using (Stream input = response.GetResponseStream())
                    {
                        byte[] buffer = new byte[65536]; int count;
                        while ((count = input.Read(buffer, 0, buffer.Length)) != 0)
                        {
                            if (part.Data.Length + count > part.Limit) throw new InvalidDataException("更新檔案超過大小限制。");
                            part.Data.Write(buffer, 0, count);
                            part.Report(expected);
                        }
                    }
                    // a connection closed early can read as a normal end
                    if (expected >= 0 && part.Data.Length < expected) throw new IOException("The connection closed early.");
                    return;
                }
            }
            throw new InvalidDataException("更新下載重新導向次數過多。");
        }

        private static Dictionary<string, object> Object(object value)
        {
            Dictionary<string, object> result = value as Dictionary<string, object>;
            if (result == null) throw new InvalidDataException("更新資料格式不正確。");
            return result;
        }
        private static string Text(Dictionary<string, object> value, string key)
        {
            object result;
            if (!value.TryGetValue(key, out result) || !(result is string))
                throw new InvalidDataException("更新資料缺少 " + key + "。");
            return (string)result;
        }
        private static string OptionalText(Dictionary<string, object> value, string key)
        {
            object result; return value.TryGetValue(key, out result) && result is string ? (string)result : "";
        }
        private static DateTime Date(string text)
        {
            DateTime result;
            if (!DateTime.TryParse(text, CultureInfo.InvariantCulture, DateTimeStyles.AdjustToUniversal |
                DateTimeStyles.AssumeUniversal, out result)) throw new InvalidDataException("更新日期不正確。");
            return result;
        }
        private static IEnumerable<Dictionary<string, object>> Items(object value)
        {
            IEnumerable list = value as IEnumerable;
            if (list == null || value is string || value is Dictionary<string, object>)
                throw new InvalidDataException("更新清單格式不正確。");
            foreach (object item in list) yield return Object(item);
        }
        private static Dictionary<string, object> Artifact(Dictionary<string, object> manifest, string kind, bool required)
        {
            Dictionary<string, object> result = null;
            foreach (var item in Items(manifest["artifacts"]))
                if (Text(item, "kind") == kind)
                {
                    if (result != null) throw new InvalidDataException("更新資料有重複的 artifact。");
                    result = item;
                }
            if (required && result == null) throw new InvalidDataException("更新資料缺少 " + kind + "。");
            return result;
        }

        internal static int CompareVersions(string a, string b)
        {
            if (!Regex.IsMatch(a ?? "", @"\A\d+(\.\d+)*\z") || !Regex.IsMatch(b ?? "", @"\A\d+(\.\d+)*\z"))
                throw new InvalidDataException("更新版本格式不正確。");
            string[] left = a.Split('.'), right = b.Split('.');
            for (int i = 0; i < Math.Max(left.Length, right.Length); ++i)
            {
                long x = i < left.Length ? long.Parse(left[i], CultureInfo.InvariantCulture) : 0;
                long y = i < right.Length ? long.Parse(right[i], CultureInfo.InvariantCulture) : 0;
                int result = x.CompareTo(y); if (result != 0) return result;
            }
            return 0;
        }

        internal static int CompareAppVersions(string a, string b)
        {
            Match left = Regex.Match(a ?? "", @"\A(\d+\.\d+\.\d+)(?:-beta\.([1-9][0-9]*))?\z");
            Match right = Regex.Match(b ?? "", @"\A(\d+\.\d+\.\d+)(?:-beta\.([1-9][0-9]*))?\z");
            if (!left.Success || !right.Success) throw new InvalidDataException("更新版本格式不正確。");
            int result = CompareVersions(left.Groups[1].Value, right.Groups[1].Value);
            if (result != 0) return result;
            bool leftBeta = left.Groups[2].Success, rightBeta = right.Groups[2].Success;
            if (leftBeta != rightBeta) return leftBeta ? -1 : 1;
            return leftBeta ? CompareVersions(left.Groups[2].Value, right.Groups[2].Value) : 0;
        }

        internal string CurrentLexiconVersion()
        {
            return HasLexiconPackageTool ? LexiconPackageVersion() : "0";
        }

        internal UpdateOffer CheckApp()
        {
            return CheckApp(Preferences.GetBool("IncludeBetaReleases", false));
        }

        internal UpdateOffer CheckApp(bool includeBeta, bool onlyNewer = true)
        {
            UpdateOffer cdnOffer;
            if (TryCheckAppCdn(includeBeta, onlyNewer, out cdnOffer))
                return cdnOffer != null && (!onlyNewer || CompareAppVersions(cdnOffer.Version, AppUpdateVersion) > 0)
                    ? cdnOffer : null;
            // Joint v* releases carry both platforms; legacy win-v* remains readable.
            UpdateOffer newest = null;
            for (int page = 1; page <= 5; ++page)
            {
                var releases = Items(Json.DeserializeObject(Utf8.GetString(Fetch(
                    "https://api.github.com/repos/chiakich/ChiaKey/releases?per_page=100&page=" + page, 8 * 1024 * 1024))));
                int count = 0;
                foreach (var release in releases)
                {
                    ++count;
                    if (Convert.ToBoolean(release["draft"], CultureInfo.InvariantCulture)) continue;
                    string tag = Text(release, "tag_name");
                    if (!Regex.IsMatch(tag, @"\A(?:win-)?v\d+\.\d+\.\d+(?:-beta\.[1-9][0-9]*)?\z")) continue;
                    string version = tag.Substring(tag.StartsWith("win-v", StringComparison.Ordinal) ? 5 : 1);
                    if (!includeBeta && (version.Contains("-beta.") ||
                        Convert.ToBoolean(release["prerelease"], CultureInfo.InvariantCulture))) continue;
                    if ((onlyNewer && CompareAppVersions(version, AppUpdateVersion) <= 0) ||
                        (newest != null && CompareAppVersions(version, newest.Version) <= 0)) continue;
                    string name = "ChiaKey-Windows-" + version + "-Setup.exe";
                    string url = null, checksum = null, signature = null, notes = null;
                    foreach (var asset in Items(release["assets"]))
                    {
                        if (Text(asset, "name") == name) url = Text(asset, "browser_download_url");
                        if (Text(asset, "name") == ChecksumsFilename) checksum = Text(asset, "browser_download_url");
                        if (Text(asset, "name") == SignatureFilename) signature = Text(asset, "browser_download_url");
                        if (Text(asset, "name") == NotesFilename) notes = Text(asset, "browser_download_url");
                    }
                    // releases from before signing cannot be verified, so they are not offered
                    if (url == null || checksum == null || signature == null) continue;
                    url = AllowedUrl(url, AppRepository + tag + "/");
                    byte[] list = Fetch(AllowedUrl(checksum, AppRepository + tag + "/"), 1024 * 1024);
                    VerifyChecksums(list, Fetch(AllowedUrl(signature, AppRepository + tag + "/"), 4096), TrustedKeys);
                    newest = new UpdateOffer { Version = version, Filename = name, Url = url,
                        Sha256 = ListedDigest(Utf8.GetString(list), name),
                        Published = Date(Text(release, "published_at")),
                        NotesUrl = OptionalUrl(notes, AppRepository + tag + "/"),
                        ReleaseUrl = ReleasePage(OptionalText(release, "html_url"), tag) };
                }
                if (count < 100) break;
            }
            return newest != null && (!onlyNewer || CompareAppVersions(newest.Version, AppUpdateVersion) > 0)
                ? newest : null;
        }

        private bool TryCheckAppCdn(bool includeBeta, bool onlyNewer, out UpdateOffer offer)
        {
            offer = null;
            try
            {
                var feed = Object(Json.DeserializeObject(Utf8.GetString(Fetch(AppCdn + "appcast.json", 1024 * 1024))));
                if (Convert.ToInt32(feed["schema"], CultureInfo.InvariantCulture) != 1 || Text(feed, "platform") != "windows")
                    throw new InvalidDataException("本體 manifest 平台或格式不符。");
                string chosenTag = null;
                foreach (string channel in new[] { "stable", "beta" })
                {
                    object value;
                    if (!feed.TryGetValue(channel, out value) || value == null) continue;
                    var entry = Object(value);
                    string tag = Text(entry, "tag");
                    if (!Regex.IsMatch(tag, @"\A(?:win-)?v\d+\.\d+\.\d+(?:-beta\.[1-9][0-9]*)?\z"))
                        throw new InvalidDataException("本體 manifest 版號不合法。");
                    string version = tag.Substring(tag.StartsWith("win-v", StringComparison.Ordinal) ? 5 : 1);
                    bool prerelease = Convert.ToBoolean(entry["prerelease"], CultureInfo.InvariantCulture);
                    if (prerelease != version.Contains("-beta.")) throw new InvalidDataException("Beta 標記與版號不符。");
                    if (channel == "stable" && prerelease) throw new InvalidDataException("正式頻道含 Beta 版。");
                    string name = "ChiaKey-Windows-" + version + "-Setup.exe";
                    if (Text(entry, "package_name") != name) throw new InvalidDataException("本體檔名與版號不符。");
                    string url = AllowedUrl(Text(entry, "package_url"), AppCdn + "releases/" + tag + "/", AppRepository + tag + "/");
                    string digest = Digest(Text(entry, "sha256"));
                    if (!includeBeta && prerelease) continue;
                    if ((onlyNewer && CompareAppVersions(version, AppUpdateVersion) <= 0) ||
                        (offer != null && CompareAppVersions(version, offer.Version) <= 0)) continue;
                    offer = new UpdateOffer { Version = version, Filename = name, Url = url,
                        Sha256 = digest, Published = Date(Text(entry, "published_at")),
                        NotesUrl = OptionalUrl(OptionalText(entry, "notes_url"), AppCdn + "releases/" + tag + "/",
                            AppRepository + tag + "/"),
                        ReleaseUrl = ReleasePage(OptionalText(entry, "release_url"), tag) };
                    chosenTag = tag;
                }
                if (offer != null && ListedDigest(SignedChecksums(chosenTag), offer.Filename) != offer.Sha256)
                    throw new InvalidDataException("本體 manifest 與簽章校驗清單不一致。");
                return true;
            }
            catch (Exception error)
            {
                if (!(error is WebException || error is IOException || error is InvalidDataException || error is ArgumentException ||
                      error is FormatException || error is InvalidCastException || error is KeyNotFoundException)) throw;
                offer = null;
                return false;
            }
        }

        internal static void AtomicText(string path, string contents)
        {
            Directory.CreateDirectory(Path.GetDirectoryName(path));
            string temporary = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
            try
            {
                using (FileStream stream = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                {
                    byte[] bytes = Utf8.GetBytes(contents); stream.Write(bytes, 0, bytes.Length); stream.Flush(true);
                }
                if (File.Exists(path)) File.Replace(temporary, path, null);
                else File.Move(temporary, path);
            }
            finally { if (File.Exists(temporary)) File.Delete(temporary); }
        }

        private void PrepareRoot()
        {
            Directory.CreateDirectory(Root);
            // Read-only access for AppContainers; unlike the learning folder this is not low integrity.
            DirectorySecurity acl = Directory.GetAccessControl(Root);
            acl.AddAccessRule(new FileSystemAccessRule(new SecurityIdentifier("S-1-15-2-1"),
                FileSystemRights.ReadAndExecute, InheritanceFlags.ContainerInherit | InheritanceFlags.ObjectInherit,
                PropagationFlags.None, AccessControlType.Allow));
            Directory.SetAccessControl(Root, acl);
        }

        // A recent download may still be waiting for its installer in another window.
        private static void PruneDirectories(string root)
        {
            try
            {
                foreach (string directory in Directory.GetDirectories(root))
                {
                    try
                    {
                        if (DateTime.UtcNow - Directory.GetLastWriteTimeUtc(directory) > TimeSpan.FromDays(1))
                            Directory.Delete(directory, true);
                    }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                }
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        // The CDN and GitHub carry the same files under the same tag.
        internal static string MirrorUrl(string url)
        {
            string cdn = AppCdn + "releases/";
            if (url.StartsWith(cdn, StringComparison.Ordinal)) return AppRepository + url.Substring(cdn.Length);
            if (url.StartsWith(AppRepository, StringComparison.Ordinal)) return cdn + url.Substring(AppRepository.Length);
            return url;
        }

        // The signed hash vouches for the whole file, so its parts may come from either source.
        private byte[] FetchInstaller(UpdateOffer offer, Action<int> progress)
        {
            PartialDownload part = new PartialDownload(256L * 1024 * 1024) { Progress = progress };
            string url = offer.Url;
            Exception failure = null;
            int attempts = 0, stalled = 0, wrong = 0, mismatched = 0;
            while (attempts < DownloadAttempts && stalled < StalledAttempts)
            {
                if (failure != null) Pause(1000 << stalled);
                long before = part.Data.Length;
                try
                {
                    FetchPart(url, part);
                    byte[] bytes = part.Bytes();
                    if (Hash(bytes) == offer.Sha256 && bytes.Length >= 2 && bytes[0] == 'M' && bytes[1] == 'Z') return bytes;
                    failure = new InvalidDataException("本體更新校驗失敗，未執行安裝器。");
                    // joined parts may just not fit together; only clean copies tell a bad file
                    if ((!part.Resumed && ++wrong == 2) || ++mismatched == Mismatches) throw failure;
                    part.Restart();
                    attempts = stalled = 0; // the other source still gets its turn
                }
                catch (WebException error)
                {
                    failure = error;
                    HttpWebResponse response = error.Response as HttpWebResponse;
                    if (response != null && response.StatusCode == HttpStatusCode.RequestedRangeNotSatisfiable) part.Restart();
                    if (response != null) response.Close();
                }
                catch (IOException error) { failure = error; }
                long gained = part.Data.Length - before;
                if (gained < DownloadProgress) ++attempts;
                if (gained > 0) { stalled = 0; continue; }
                ++stalled;
                url = MirrorUrl(url);
            }
            if (failure is InvalidDataException) throw failure;
            throw new IOException(Ui.Text("下載一直中斷，請檢查網路連線後再試一次。") + " (" + failure.Message + ")", failure);
        }

        internal string DownloadApp(UpdateOffer offer, Action<int> progress = null)
        {
            PrepareRoot();
            byte[] bytes = FetchInstaller(offer, progress);
            string downloads = Path.Combine(Root, "Downloads");
            Directory.CreateDirectory(downloads);
            PruneDirectories(downloads);
            string directory = Path.Combine(downloads, Guid.NewGuid().ToString("N"));
            Directory.CreateDirectory(directory);
            string path = Path.Combine(directory, Component(offer.Filename));
            File.WriteAllBytes(path, bytes);
            return path;
        }

        // The installer publishes its version folder last, so this is what new apps already load.
        private static string ReadInstalledVersion()
        {
            using (RegistryKey key = Registry.LocalMachine.OpenSubKey(@"Software\ChiaKey\Tsf"))
                return key == null ? null : VersionOfBackend(key.GetValue("BackendPathV1") as string);
        }

        internal static string VersionOfBackend(string path)
        {
            Match folder = Regex.Match(path ?? "",
                @"\\(\d+\.\d+\.\d+(?:-beta\.[1-9][0-9]*)?)\\(?:x86\\)?ChiaKeyTsf\.dll\z", RegexOptions.IgnoreCase);
            return folder.Success ? folder.Groups[1].Value : null;
        }

        // Another window can install a newer version while a download waits to retry. The same version
        // installs again: its setup may be unfinished, or belong to another account.
        internal bool NewerInstalled(UpdateOffer offer)
        {
            string installed = InstalledVersion();
            return installed != null && CompareAppVersions(installed, offer.Version) > 0;
        }

        // A silent install shows only the UAC prompt; the installer's pages and message boxes stay hidden.
        // Returns the installer process, or null when launch was supplied.
        internal static Process InstallApp(string path, string expectedHash, Action<ProcessStartInfo> launch = null,
                                           bool silent = false)
        {
            // Keep the verified file open without write/delete sharing through
            // UAC and process creation, preventing replacement after hashing.
            using (FileStream installer = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.Read))
            {
                string actualHash;
                using (SHA256 sha = SHA256.Create())
                    actualHash = BitConverter.ToString(sha.ComputeHash(installer)).Replace("-", "").ToLowerInvariant();
                if (actualHash != expectedHash) throw new InvalidDataException("安裝檔已改變，請重新下載。");
                string arguments = silent ? "/VERYSILENT /SUPPRESSMSGBOXES /SP- /NORESTART" : "/SP- /NORESTART";
                // Setup asks for elevation itself. Started elevated, it has no original user, so
                // its runasoriginaluser step would leave the update helper running elevated.
                var start = new ProcessStartInfo(path, arguments) { UseShellExecute = true };
                if (launch == null) return Process.Start(start);
                launch(start);
                return null;
            }
        }

        // The helper keeps checking while the desktop user decides in a separate window.
        internal static void StartUpdatePrompt(string executable, string version)
        {
            Process.Start(new ProcessStartInfo(executable, "/update-prompt " + Component(version)) {
                UseShellExecute = false });
        }

        internal static void StartBackgroundUpdater(string executable)
        {
            Process.Start(new ProcessStartInfo(executable, "/update-background") {
                UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden });
        }

        internal const string FromShellArgument = "/from-shell";

        // The installer registers chiakey-settings: to run "ChiaKeySettings.exe /link <link>",
        // so the input method can open settings from a sandboxed (AppContainer) app such as
        // Start search, which cannot start the program itself. Anything can open such a link,
        // so it only ever picks one of the pages.
        internal const string LinkArgument = "/link";

        internal static string[] LinkArguments(string link)
        {
            const string scheme = "chiakey-settings:";
            string page = link ?? "";
            if (page.StartsWith(scheme, StringComparison.OrdinalIgnoreCase)) page = page.Substring(scheme.Length);
            page = page.Trim('/', ' ').ToLowerInvariant();
            if (page == "phrases") return new[] { "/phrases" };
            if (page == "dictionary") return new[] { "/dictionary" };
            if (page == "about") return new[] { "/about" };
            return new string[0];
        }

        [DllImport("advapi32.dll", SetLastError = true)]
        private static extern bool GetTokenInformation(IntPtr token, int infoClass, out int info, int length, out int returned);

        // An elevated process of a user whose sign-in token is filtered by UAC
        // (TokenElevationTypeFull); not an administrator with UAC off.
        internal static bool RunningElevated()
        {
            using (WindowsIdentity identity = WindowsIdentity.GetCurrent())
            {
                int type, length;
                return GetTokenInformation(identity.Token, 18 /* TokenElevationType */, out type, 4, out length) && type == 2;
            }
        }

        [ComImport, Guid("85CB6900-4D95-11CF-960C-0080C7F4EE85"), InterfaceType(ComInterfaceType.InterfaceIsDual)]
        private interface IShellWindows
        {
            void Count(); void Item(); void NewEnum(); void Register(); void RegisterPending(); void Revoke(); void OnNavigate(); void OnActivated();
            [return: MarshalAs(UnmanagedType.IDispatch)]
            object FindWindowSW(ref object location, ref object root, int windowClass, out int window, int options);
        }

        [ComImport, Guid("6D5140C1-7436-11CE-8034-00AA006009FA"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IServiceProvider
        {
            [return: MarshalAs(UnmanagedType.IUnknown)]
            object QueryService(ref Guid service, ref Guid riid);
        }

        // Only the slot count before the method that is called matters.
        [ComImport, Guid("000214E2-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellBrowser
        {
            void S1(); void S2(); void S3(); void S4(); void S5(); void S6(); void S7(); void S8(); void S9(); void S10(); void S11(); void S12();
            IShellView QueryActiveShellView();
        }

        [ComImport, Guid("000214E3-0000-0000-C000-000000000046"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IShellView
        {
            void S1(); void S2(); void S3(); void S4(); void S5(); void S6(); void S7(); void S8(); void S9(); void S10(); void S11(); void S12();
            [return: MarshalAs(UnmanagedType.IDispatch)]
            object GetItemObject(uint item, ref Guid riid);
        }

        // Starts a program through the desktop's own shell, so it gets the signed-in user's
        // unelevated token even when this process is elevated. Throws without a desktop shell.
        internal static void StartThroughShell(string executable, string arguments, string directory)
        {
            object windows = Activator.CreateInstance(Type.GetTypeFromCLSID(new Guid("9BA05972-F6A8-11CF-A442-00A0C90A8F39")));
            try
            {
                object location = 0, root = 0; int window;
                // SWC_DESKTOP, SWFO_NEEDDISPATCH
                object desktop = ((IShellWindows)windows).FindWindowSW(ref location, ref root, 8, out window, 1);
                if (desktop == null) throw new InvalidOperationException("no desktop shell");
                Guid topLevelBrowser = new Guid("4C96BE40-915C-11CF-99D3-00AA004AE837");
                Guid shellBrowser = typeof(IShellBrowser).GUID, dispatch = new Guid("00020400-0000-0000-C000-000000000046");
                var browser = (IShellBrowser)((IServiceProvider)desktop).QueryService(ref topLevelBrowser, ref shellBrowser);
                object view = browser.QueryActiveShellView().GetItemObject(0 /* SVGIO_BACKGROUND */, ref dispatch);
                object shell = view.GetType().InvokeMember("Application", BindingFlags.GetProperty, null, view, null);
                shell.GetType().InvokeMember("ShellExecute", BindingFlags.InvokeMethod, null, shell,
                    new object[] { executable, arguments, directory, "open", 0 /* SW_HIDE */ });
            }
            finally { Marshal.FinalReleaseComObject(windows); }
        }

        internal void Configure(bool app, bool lexicon, bool includeBeta)
        {
            PrepareRoot();
            Plist preferences = Preferences;
            preferences.SetBool("AutoUpdateApp", app); preferences.SetBool("AutoUpdateLexicon", lexicon);
            preferences.SetBool("IncludeBetaReleases", includeBeta);
            preferences.Save();
            RegisterStartup();
            if (app || lexicon)
                StartBackgroundUpdater(Executable);
        }

        internal void RegisterStartup()
        {
            using (RegistryKey run = Registry.CurrentUser.CreateSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run"))
            {
                if (WantsBackgroundUpdates) run.SetValue("ChiaKeyUpdates", StartupCommand);
                else run.DeleteValue("ChiaKeyUpdates", false);
            }
        }

        private bool WantsBackgroundUpdates
        {
            get
            {
                Plist settings = Preferences;
                return settings.GetBool("AutoUpdateApp", true) || settings.GetBool("AutoUpdateLexicon", true);
            }
        }

        private string StartupCommand { get { return "\"" + Executable + "\" /update-background"; } }

        private static string RegisteredStartupCommand()
        {
            using (RegistryKey run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run"))
                return run == null ? null : run.GetValue("ChiaKeyUpdates") as string;
        }

        // Every account's login runs /install-lexicon, but only the account that ran the installer
        // gets /update-register. Another account has no startup entry, or one naming a version an
        // upgrade has since removed, so register this version's helper for it and start it once.
        // An entry that already names this exe has started the helper at this login by itself.
        internal void EnsureStartupRegistered()
        {
            string registered = RegisteredStartupCommand();
            if (WantsBackgroundUpdates)
            {
                if (registered == StartupCommand) return;
                RegisterStartup();
                StartBackgroundUpdater(Executable);
            }
            else if (registered != null) RegisterStartup();
        }

        private void Status(string value)
        {
            AtomicText(Path.Combine(Root, "status.txt"), DateTime.Now.ToString("yyyy-MM-dd HH:mm", CultureInfo.InvariantCulture) + "  " + value);
        }

        // Only V2 builds ship it, next to this executable.
        internal string LexiconPackageTool
        {
            get { return Path.Combine(Path.GetDirectoryName(Executable), "LexiconPackageTool.exe"); }
        }

        private Process lexiconPackageRun;
        private DateTime lexiconPackageLastRun = DateTime.MinValue;

        // Hourly from the background helper. The tool keeps the daily throttle and the random
        // delay in LexiconV2\update-state, so no TSF host ever checks on its own.
        internal void RunLexiconPackageTool(bool network)
        {
            string tool = LexiconPackageTool;
            if (!File.Exists(tool)) return;
            if (lexiconPackageRun != null)
            {
                if (!lexiconPackageRun.HasExited) return;
                lexiconPackageRun.Dispose();
                lexiconPackageRun = null;
            }
            if (DateTime.UtcNow - lexiconPackageLastRun < TimeSpan.FromHours(1)) return;
            string arguments;
            if (network) arguments = LexiconPackageUpdateArguments("72000", "3600");
            // the opt-out is about the network; the shipped package needs none
            else if (HasBundledLexiconPackage) arguments = LexiconPackageInstallBundledArguments();
            else return;

            lexiconPackageLastRun = DateTime.UtcNow;
            lexiconPackageRun = Process.Start(LexiconPackageStart(arguments, false));
        }

        internal bool HasLexiconPackageTool { get { return File.Exists(LexiconPackageTool); } }

        private string BundledLexiconPackage
        {
            get { return Path.Combine(Path.GetDirectoryName(LexiconPackageTool), "LexiconV2"); }
        }

        private bool HasBundledLexiconPackage
        {
            get { return File.Exists(Path.Combine(BundledLexiconPackage, "manifest.json")); }
        }

        private string LexiconPackageRoot { get { return Path.Combine(Root, "LexiconV2"); } }

        private string LexiconPackageCommonArguments()
        {
            PrepareRoot();
            string scratch = Path.Combine(Path.GetTempPath(), "ChiaKeyLexiconProbes");
            Directory.CreateDirectory(scratch);
            return " --root " + Quote(LexiconPackageRoot) +
                " --resources " + Quote(Path.GetDirectoryName(LexiconPackageTool)) + " --scratch " + Quote(scratch);
        }

        private string LexiconPackageUpdateArguments(string minInterval, string maxDelay)
        {
            return "update" + LexiconPackageCommonArguments() + " --min-interval " + minInterval +
                " --max-delay " + maxDelay + " --app-version " + Quote(AppReleaseVersion) +
                (HasBundledLexiconPackage ? " --bundled " + Quote(BundledLexiconPackage) : "");
        }

        private string LexiconPackageInstallBundledArguments()
        {
            return "install-bundled" + LexiconPackageCommonArguments() + " --from " + Quote(BundledLexiconPackage);
        }

        // only a run that is waited for reads the output; an unread pipe would block the tool
        private ProcessStartInfo LexiconPackageStart(string arguments, bool capture)
        {
            return new ProcessStartInfo(LexiconPackageTool, arguments) {
                UseShellExecute = false, CreateNoWindow = true, WindowStyle = ProcessWindowStyle.Hidden,
                RedirectStandardOutput = capture, RedirectStandardError = capture };
        }

        // Exit codes as the tool documents them: 0 installed, 3 nothing to do, 4 busy, else failed.
        private int RunLexiconPackageToolNow(string arguments, out string output, int timeoutMinutes = 10)
        {
            using (Process run = Process.Start(LexiconPackageStart(arguments, true)))
            {
                // drain both pipes while waiting: a full pipe would block the tool
                Task<string> stdout = run.StandardOutput.ReadToEndAsync();
                Task<string> stderr = run.StandardError.ReadToEndAsync();
                if (!run.WaitForExit(timeoutMinutes * 60000))
                {
                    try { run.Kill(); } catch (Exception) { }
                    output = "";
                    return -1;
                }
                output = stdout.Result;
                stderr.Wait();
                return run.ExitCode;
            }
        }

        // The installer runs this, so the first keystroke after it has a lexicon even with
        // updates turned off: a V2 build ships no V1 lexicon to fall back to.
        internal int InstallBundledLexiconPackage()
        {
            if (!HasLexiconPackageTool || !HasBundledLexiconPackage) return 3;
            string output;
            return RunLexiconPackageToolNow(LexiconPackageInstallBundledArguments(), out output);
        }

        // The update pane's button checks now, past the tool's daily throttle and random delay.
        internal int UpdateLexiconPackageNow(out bool tooRecent)
        {
            string output;
            // a download of over 200 MB; the tool gives up by itself when the line stalls
            int status = RunLexiconPackageToolNow(LexiconPackageUpdateArguments("0", "0"), out output, 60);
            tooRecent = output.Contains("is not old enough yet");
            return status;
        }

        internal string LexiconPackageVersion()
        {
            string latest, checkedAt;
            return LexiconPackageVersion(out latest, out checkedAt);
        }

        // latest and checkedAt: what the last completed check saw and when, "" before the first one
        internal string LexiconPackageVersion(out string latest, out string checkedAt)
        {
            string output;
            int status = RunLexiconPackageToolNow("status --root " + Quote(LexiconPackageRoot), out output);
            long seconds;
            checkedAt = long.TryParse(Regex.Match(output, @"^checked (\d+)", RegexOptions.Multiline).Groups[1].Value, out seconds)
                ? new DateTime(1970, 1, 1, 0, 0, 0, DateTimeKind.Utc).AddSeconds(seconds).ToLocalTime().ToString("yyyy-MM-dd HH:mm") : "";
            latest = Regex.Match(output, @"^latest (\S+)", RegexOptions.Multiline).Groups[1].Value;
            if (status != 0) return "0";
            Match version = Regex.Match(output, @"\(version ([^)]+)\)");
            return version.Success ? version.Groups[1].Value : "0";
        }

        // no path here ends in a backslash, which would escape the closing quote
        private static string Quote(string value) { return "\"" + value + "\""; }

        private string NextCheckPath { get { return Path.Combine(Root, "next-check.txt"); } }

        // longer than any delay RetryDelay gives
        private static readonly TimeSpan LongestDelay = TimeSpan.FromTicks(CheckInterval.Ticks * 11 / 10) + TimeSpan.FromMinutes(1);

        // "<next automatic check, UTC ISO 8601> <consecutive failed checks>"
        internal DateTime ReadNextCheck(out int failures)
        {
            failures = 0;
            DateTime next;
            if (File.Exists(NextCheckPath))
            {
                string[] parts = File.ReadAllText(NextCheckPath).Trim().Split(' ');
                if (parts.Length == 2 && int.TryParse(parts[1], NumberStyles.None, CultureInfo.InvariantCulture, out failures) &&
                    DateTime.TryParse(parts[0], CultureInfo.InvariantCulture, DateTimeStyles.RoundtripKind, out next))
                    return next.ToUniversalTime();
                failures = 0;
                return DateTime.MinValue;
            }
            // 2.0.0 and earlier kept only the time of the last successful check
            string legacy = Path.Combine(Root, "last-check.txt");
            if (File.Exists(legacy) && DateTime.TryParse(File.ReadAllText(legacy), CultureInfo.InvariantCulture,
                DateTimeStyles.RoundtripKind, out next))
                return next.ToUniversalTime() + CheckInterval;
            return DateTime.MinValue;
        }

        private void WriteNextCheck(DateTime next, int failures)
        {
            AtomicText(NextCheckPath, next.ToString("o", CultureInfo.InvariantCulture) + " " +
                Math.Min(failures, 1000).ToString(CultureInfo.InvariantCulture));
        }

        // 1, 2, 4, 8, 16, then 24 hours, each up to a tenth longer so failing helpers drift apart
        internal static TimeSpan RetryDelay(int failures, double jitter)
        {
            double hours = Math.Min(Math.Pow(2, Math.Min(Math.Max(failures, 1), 16) - 1), CheckInterval.TotalHours);
            return TimeSpan.FromHours(Math.Max(hours, MinimumCheckInterval.TotalHours) * (1 + 0.1 * Math.Min(Math.Max(jitter, 0), 1)));
        }

        private static readonly Random JitterSource = new Random();
        private static double NextJitter() { lock (JitterSource) return JitterSource.NextDouble(); }

        internal void AutomaticPass()
        {
            Plist options = Preferences;
            // the lexicon is LexiconPackageTool's: RunLexiconPackageTool
            bool app = options.GetBool("AutoUpdateApp", true);
            if (!app) return;
            PrepareRoot();
            UpdateOffer prompt = null;
            // Cross-process lock also serializes the persisted schedule.
            using (FileStream guard = new FileStream(Path.Combine(Root, "check.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None))
            {
                DateTime now = Clock();
                int failures;
                DateTime next = ReadNextCheck(out failures);
                // further ahead than any delay written here means the clock moved back
                if (now < next && next - now <= LongestDelay) return;
                // Written before any request, so a helper that dies mid-check still waits.
                WriteNextCheck(now + RetryDelay(failures + 1, Jitter()), failures + 1);
                bool networkFailed = false;
                List<string> results = new List<string>();
                {
                    try
                    {
                        UpdateOffer offer = CheckApp();
                        if (offer != null && now - offer.Published >= TimeSpan.FromDays(3))
                        {
                            // nothing is downloaded until the user agrees
                            if (offer.Version == options.GetString("SkippedAppVersion", ""))
                            {
                                results.Add(Ui.Text("已略過本體 ") + offer.Version);
                            }
                            else
                            {
                                prompt = offer;
                                results.Add(Ui.Text("本體有新版本 ") + offer.Version);
                            }
                        }
                        else results.Add(offer == null ? Ui.Text("本體已是最新") : Ui.Text("本體等待發布滿三天"));
                    }
                    catch (WebException error) { networkFailed = true; results.Add(Ui.Text("本體更新失敗：") + error.Message); }
                    catch (Exception error) { results.Add(Ui.Text("本體更新失敗：") + error.Message); }
                }
                // A failed connection keeps the backoff written above; anything else waits a day.
                if (!networkFailed) WriteNextCheck(now + CheckInterval, 0);
                Status(string.Join("；", results.ToArray()));
            }
            // asked after the lock is released, so another helper is never kept waiting on the user
            if (prompt != null) PromptApp(prompt);
        }

        // Lets the background helper check again after the minimum interval instead of the next
        // day, e.g. when the prompt could not reach the release feed to confirm the update.
        internal void RetryAutomaticCheck()
        {
            try
            {
                using (new FileStream(Path.Combine(Root, "check.lock"), FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None))
                {
                    int failures;
                    DateTime next = ReadNextCheck(out failures), soon = Clock() + MinimumCheckInterval;
                    if (next > soon) WriteNextCheck(soon, failures);
                }
            }
            // a helper holding the lock is checking right now anyway
            catch (IOException) { }
        }

        // Written by the input method (ChiaKeyEngine.cpp, kV2TypedMarker) once Smart Mandarin has
        // typed Han text on a V2 lexicon; the learning folder is the one an AppContainer can write.
        internal string V2TypedMarker
        {
            get { return Path.Combine(Path.GetDirectoryName(Root), "ChiaKey", "LexiconV2Typed"); }
        }

        private const uint InstallLayoutOrTipUninstall = 0x00000001;

        [DllImport("input.dll", CharSet = CharSet.Unicode)]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool InstallLayoutOrTip(string profile, uint flags);

        private string InputListMarker { get { return Path.Combine(Root, "input-list-added"); } }

        // Registering the TSF profile only enables it: Settings and the modern input indicator
        // know an input method once it is in the user's input list, which adds Chinese (Taiwan)
        // too if it is missing. Added once per account, so one the user removes stays removed.
        internal void AddToInputListOnce()
        {
            if (!File.Exists(InputListMarker))
            {
                bool added;
                try { added = ChangeInputList(InputProfile, false); }
                catch (Exception) { added = false; }
                if (added)
                {
                    try
                    {
                        Directory.CreateDirectory(Root);
                        File.WriteAllText(InputListMarker, "");
                    }
                    catch (IOException) { }
                    catch (UnauthorizedAccessException) { }
                }
            }
            EnableListedProfile();
        }

        // Removing ChiaKey in Settings leaves the account's own TSF switch off, and putting it
        // back in the list does not turn that on again (seen with InstallLayoutOrTip): the list
        // then shows ChiaKey while Win+Space and the input indicator leave it out. The list
        // decides, so one switched off only in the old Text Services dialog comes back on.
        private void EnableListedProfile()
        {
            try
            {
                if (InputListLanguages(ReadInputList(), true).Count > 0 && !ProfileEnabled())
                    EnableProfile();
            }
            catch (Exception) { }
        }

        // Uninstalling: an entry left behind shows in Settings as an unavailable input method.
        // A reinstall adds it again. Taking out a language's last input method takes the
        // language out too, and Windows then may switch its display language, so ChiaKey stays
        // where it is the only one. Removal covers every language at once, so it also stays
        // when it is alone in one language and shares another.
        internal void RemoveFromInputList()
        {
            try
            {
                Dictionary<string, List<string>> list = ReadInputList();
                List<string> languages = InputListLanguages(list, true);
                if (languages.Count > 0 && languages.Count == InputListLanguages(list, false).Count)
                    ChangeInputList(InputProfile, true);
            }
            catch (Exception) { }
            try { File.Delete(InputListMarker); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        // the languages whose inputs include ChiaKey; when any is false, only those where
        // another input method is there besides it
        private static List<string> InputListLanguages(Dictionary<string, List<string>> list, bool any)
        {
            var languages = new List<string>();
            foreach (KeyValuePair<string, List<string>> language in list)
            {
                bool ours = false, others = false;
                foreach (string input in language.Value)
                {
                    if (string.Equals(input, InputProfile, StringComparison.OrdinalIgnoreCase)) ours = true;
                    else others = true;
                }
                if (ours && (any || others)) languages.Add(language.Key);
            }
            return languages;
        }

        // HKCU\Control Panel\International\User Profile\<language> names each input method as a
        // value "<langid>:<keyboard layout>" or "<langid>:{text service}{profile}"; its Languages
        // value lists the languages in use, which a key left from a removed one is not part of
        private static Dictionary<string, List<string>> ReadUserInputList()
        {
            var list = new Dictionary<string, List<string>>(StringComparer.OrdinalIgnoreCase);
            using (RegistryKey profile = Registry.CurrentUser.OpenSubKey(@"Control Panel\International\User Profile"))
            {
                if (profile == null) return list;
                var languages = profile.GetValue("Languages") as string[];
                foreach (string name in languages ?? profile.GetSubKeyNames())
                {
                    if (string.IsNullOrEmpty(name)) continue;
                    using (RegistryKey language = profile.OpenSubKey(name))
                    {
                        if (language == null) continue;
                        var inputs = new List<string>();
                        foreach (string value in language.GetValueNames())
                            if (Regex.IsMatch(value, @"\A[0-9A-Fa-f]{4}:")) inputs.Add(value);
                        list[name] = inputs;
                    }
                }
            }
            return list;
        }

        private static readonly Guid TextServiceClsid = new Guid("25CF860B-9F43-4247-BF94-1077848E5D84");
        private static readonly Guid TextServiceProfile = new Guid("6B099DE6-58BA-4E93-AE22-6483738FA15A");
        private const ushort TraditionalChinese = 0x0404;

        private static ITfInputProcessorProfiles InputProcessorProfiles()
        {
            return (ITfInputProcessorProfiles)Activator.CreateInstance(
                Type.GetTypeFromCLSID(new Guid("33C53A50-F456-4884-B049-85FD643ECFED")));
        }

        private static bool IsProfileEnabled()
        {
            ITfInputProcessorProfiles profiles = InputProcessorProfiles();
            try
            {
                Guid clsid = TextServiceClsid, profile = TextServiceProfile;
                int enabled;
                Marshal.ThrowExceptionForHR(profiles.IsEnabledLanguageProfile(ref clsid, TraditionalChinese, ref profile, out enabled));
                return enabled != 0;
            }
            finally { Marshal.ReleaseComObject(profiles); }
        }

        // the account's own switch: value Enable under HKCU\Software\Microsoft\CTF\TIP\
        // {clsid}\LanguageProfile\0x00000404\{profile}
        private static void EnableUserProfile()
        {
            ITfInputProcessorProfiles profiles = InputProcessorProfiles();
            try
            {
                Guid clsid = TextServiceClsid, profile = TextServiceProfile;
                Marshal.ThrowExceptionForHR(profiles.EnableLanguageProfile(ref clsid, TraditionalChinese, ref profile, 1));
            }
            finally { Marshal.ReleaseComObject(profiles); }
        }

        // msctf.idl; the slots before the two used here are never called
        [ComImport, Guid("1F02B6C5-7842-4EE6-8A0B-9A24183A95CA"), InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface ITfInputProcessorProfiles
        {
            void Register(); void Unregister(); void AddLanguageProfile(); void RemoveLanguageProfile();
            void EnumInputProcessorInfo(); void GetDefaultLanguageProfile(); void SetDefaultLanguageProfile();
            void ActivateLanguageProfile(); void GetActiveLanguageProfile(); void GetLanguageProfileDescription();
            void GetCurrentLanguage(); void ChangeCurrentLanguage(); void GetLanguageList(); void EnumLanguageProfiles();
            [PreserveSig] int EnableLanguageProfile(ref Guid clsid, ushort language, ref Guid profile, int enable);
            [PreserveSig] int IsEnabledLanguageProfile(ref Guid clsid, ushort language, ref Guid profile, out int enabled);
        }

        // What 1.x installed and 2.x never reads. A 1.x DLL still loaded in a running
        // application keeps its database open, so the delete fails and the next tick retries.
        internal void RetireV1Lexicon()
        {
            string lexicons = Path.Combine(Root, "Lexicons");
            if (!File.Exists(V2TypedMarker) || !Directory.Exists(lexicons)) return;
            try
            {
                Directory.Delete(lexicons, true);
            }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }

        internal static void RunBackground(bool fromShell = false)
        {
            // A helper started by an elevated installer (a self-update started by a version that
            // launched Setup elevated) would download and run tools elevated until sign-out. Hand
            // over to the desktop shell; the startup entry still starts one at the next sign-in.
            if (!fromShell && RunningElevated())
            {
                try { StartThroughShell(Application.ExecutablePath, "/update-background " + FromShellArgument, Environment.SystemDirectory); }
                catch (Exception) { }
                return;
            }
            bool created;
            using (Mutex single = new Mutex(true, "Local\\ChiaKey.UpdateBackground", out created))
            {
                // The previous version notices the changed startup command within a minute.
                // Let the new helper take over after it exits instead of losing the scheduler.
                if (!created)
                {
                    try { if (!single.WaitOne(70000)) return; }
                    catch (AbandonedMutexException) { }
                }
                UpdateService service = Default();
                while (true)
                {
                    // Upgrade registration points at the new version; leave old helper processes.
                    using (RegistryKey run = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Run"))
                    {
                        string command = run == null ? "" : run.GetValue("ChiaKeyUpdates", "") as string;
                        if (command != service.StartupCommand) return;
                    }
                    service.RetireV1Lexicon();
                    Plist options = service.Preferences;
                    if (!options.GetBool("AutoUpdateApp", true) && !options.GetBool("AutoUpdateLexicon", true)) return;
                    try { service.RunLexiconPackageTool(options.GetBool("AutoUpdateLexicon", true)); }
                    catch (Exception error) { try { service.Status(Ui.Text("更新失敗：") + error.Message); } catch (IOException) { } }
                    try { service.AutomaticPass(); }
                    catch (Exception error) { try { service.Status(Ui.Text("更新失敗：") + error.Message); } catch (IOException) { } }
                    // A sleeping helper allocates too little to ever collect the large object heap,
                    // so a downloaded lexicon stayed resident until the next login.
                    GCSettings.LargeObjectHeapCompactionMode = GCLargeObjectHeapCompactionMode.CompactOnce;
                    GC.Collect();
                    // A one-minute tick notices uninstall/upgrade/opt-out without another network request.
                    Thread.Sleep(60000);
                }
            }
        }
    }
}
