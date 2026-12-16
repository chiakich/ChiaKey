//
// LexiconDownload.cpp
//
// The update round from Docs/LexiconV2Contract.md (發佈位置, 安裝流程). No
// networking here: the HttpFetcher does that.
//

#include "ChiaKeyCore/LexiconDownload.h"

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

namespace fs = std::filesystem;

namespace {

// the installer refuses anything larger
const std::uint64_t c_manifestLimit = c_maxManifestSize;
const std::uint64_t c_signatureLimit = c_maxSignatureSize;

// Under the lexicon root, next to the format directories cleanup() owns.
const char* const c_stateDirectory = "update-state";
const char* const c_lastCheckName = "last-check";
const char* const c_lastAttemptName = "last-attempt";
const char* const c_latestVersionName = "latest-version";
const char* const c_validatorsName = "validators";
// manifest hash of a newer bundle the installer refused, so it is not retried
const char* const c_rejectedBundleName = "rejected-bundle";

struct Source {
  const char* name;
  std::string manifestURL;
  std::string signatureURL;
  // asked with the validators of the copy last verified from it
  bool conditional;
};

std::string FormatTag(int format) { return "f" + std::to_string(format); }

// The CDN first: its request log is where installs are counted, and a 304
// there costs a few hundred bytes.
std::vector<Source> ManifestSources(const ReleaseLocations& at, int format) {
  const std::string pointer = "manifest-" + FormatTag(format) + ".json";
  const std::string cdn = at.cdn + FormatTag(format) + "/";
  return {{"cdn", cdn + kManifestName, cdn + kSignatureName, true},
          {"github", at.githubLatest + pointer, at.githubLatest + pointer + ".sig",
           false}};
}

std::vector<std::pair<const char*, std::string>> FileURLs(
    const ReleaseLocations& at, int format, const std::string& version,
    const std::string& name) {
  // CDN first: GitHub's download hosts are often unreachable from mainland
  // China, and R2 serves the bytes without egress charges.
  return {{"cdn", at.cdn + FormatTag(format) + "/" + version + "/" + name},
          {"github", at.githubRelease + version + "/" + name}};
}

bool FetchText(HttpFetcher* fetcher, const std::string& url,
               std::uint64_t limit, std::string* text, std::string* error) {
  text->clear();
  return fetcher->get(
      url, limit,
      [&](const char* data, std::size_t length) {
        if (text->size() + length > limit) return false;
        text->append(data, length);
        return true;
      },
      error);
}

FetchStatus FetchTextIfChanged(HttpFetcher* fetcher, const std::string& url,
                               std::uint64_t limit, const Validators& sent,
                               Validators* received, std::string* text,
                               std::string* error) {
  text->clear();
  return fetcher->getIfChanged(
      url, limit,
      [&](const char* data, std::size_t length) {
        if (text->size() + length > limit) return false;
        text->append(data, length);
        return true;
      },
      sent, received, error);
}

bool ReadBytes(const fs::path& path, std::uint64_t limit, std::string* bytes) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream buffer;
  buffer << in.rdbuf();
  *bytes = buffer.str();
  return bytes->size() <= limit;
}

bool WriteBytes(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
  out.close();
  return out.good();
}

// For what `status` reads without the install lock, which every writer holds.
bool ReplaceBytes(const fs::path& path, const std::string& bytes) {
  fs::path temporary = path;
  temporary += ".tmp";
  std::error_code failed;
  if (WriteBytes(temporary, bytes)) {
    fs::rename(temporary, path, failed);
    if (!failed) return true;
  }
  fs::remove(temporary, failed);
  return false;
}

// Hashes while writing, so a 100 MB file is not read back to check it.
bool FetchFile(HttpFetcher* fetcher, const std::string& url,
               const ManifestFile& file, const fs::path& path,
               std::string* error) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) {
    *error = "cannot write " + file.name;
    return false;
  }
  SHA256 hash;
  std::uint64_t received = 0;
  const bool fetched = fetcher->get(
      url, file.size,
      [&](const char* data, std::size_t length) {
        if (received + length > file.size) return false;
        received += length;
        hash.update(data, length);
        out.write(data, (std::streamsize)length);
        return out.good();
      },
      error);
  out.close();
  bool good = fetched && out.good();
  if (good && received != file.size) {
    *error = file.name + ": " + std::to_string(received) + " of " +
             std::to_string(file.size) + " bytes";
    good = false;
  } else if (good && ToHex(hash.finish()) != file.sha256) {
    *error = file.name + ": sha256 differs from the manifest";
    good = false;
  } else if (!good && error->empty()) {
    *error = file.name + ": transfer failed";
  }
  if (!good) {
    std::error_code ignored;
    fs::remove(path, ignored);
  }
  return good;
}

void Note(UpdateReport* report, const std::string& line) {
  report->log += line + "\n";
}

std::int64_t Now(const UpdateOptions& options) {
  return options.installer.now ? options.installer.now
                               : (std::int64_t)std::time(nullptr);
}

fs::path StateDirectory(const UpdateOptions& options) {
  return fs::u8path(options.installer.root) / c_stateDirectory;
}

// The CDN pointer of one format as last verified, with the validators that
// came with it. The validators are written last and removed first, so they
// are never sent for bytes that are not on disk.
class ManifestCache {
 public:
  ManifestCache(const UpdateOptions& options, int format)
      : directory_(StateDirectory(options) / FormatTag(format)) {}

  // Validators are only sent back to the URL that issued them: another host
  // answering 304 to a foreign Last-Modified would pass off the old copy.
  bool load(const std::string& url, std::string* manifest,
            std::string* signature, Validators* validators) const {
    std::string text;
    if (!ReadBytes(directory_ / c_validatorsName, 8192, &text)) return false;
    std::vector<std::string> lines;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) lines.push_back(line);
    if (lines.size() != 3 || lines[0] != url) return false;
    Validators loaded;
    loaded.etag = lines[1];
    loaded.lastModified = lines[2];
    if (loaded.empty() ||
        !ReadBytes(directory_ / kManifestName, c_manifestLimit, manifest) ||
        !ReadBytes(directory_ / kSignatureName, c_signatureLimit, signature))
      return false;
    *validators = loaded;
    return true;
  }

  void save(const std::string& url, const std::string& manifest,
            const std::string& signature, const Validators& validators) const {
    // validators left over would describe bytes that are about to change
    if (!forget() || validators.empty()) return;
    std::error_code ignored;
    fs::create_directories(directory_, ignored);
    if (WriteBytes(directory_ / kManifestName, manifest) &&
        WriteBytes(directory_ / kSignatureName, signature))
      WriteBytes(directory_ / c_validatorsName,
                 url + "\n" + validators.etag + "\n" +
                     validators.lastModified + "\n");
  }

  bool forget() const {
    std::error_code failed;
    fs::remove(directory_ / c_validatorsName, failed);
    return !failed;
  }

 private:
  fs::path directory_;
};

void RecordTime(const UpdateOptions& options, const char* name) {
  std::error_code ignored;
  fs::create_directories(StateDirectory(options), ignored);
  ReplaceBytes(StateDirectory(options) / name,
               std::to_string(Now(options)) + "\n");
}

// False while the time recorded in `name` is younger than `interval`.
bool Elapsed(const UpdateOptions& options, const char* name,
             std::int64_t interval) {
  std::string text;
  if (interval <= 0 || !ReadBytes(StateDirectory(options) / name, 64, &text))
    return true;
  std::int64_t last = 0;
  try {
    last = std::stoll(text);
  } catch (...) {
    return true;
  }
  const std::int64_t now = Now(options);
  // a clock set back must not stop updates until it catches up
  return last > now || now - last >= interval;
}

// The installed package of the highest format, when its files still match
// its manifest. A same-size damaged file is otherwise invisible until the
// engine trips over it, and the same version would then never be re-fetched.
bool InstalledPackageIsIntact(const std::string& root,
                              const std::vector<int>& formats, int* format) {
  std::unique_ptr<ActivePackage> package =
      ActivePackage::Open(root, formats, nullptr);
  if (!package) return false;
  *format = package->manifest().format;
  const std::string directory =
      fs::u8path(package->pathForRole(kRoleLexiconDatabase))
          .parent_path()
          .u8string();
  return FilesMatchManifest(directory, package->manifest(), nullptr);
}

void RunRound(const UpdateOptions& options, Installer* installer,
              UpdateReport* report) {
  std::string error;
  std::vector<int> formats = options.installer.supportedFormats;
  std::sort(formats.rbegin(), formats.rend());

  int installedFormat = 0;
  const bool intact = InstalledPackageIsIntact(options.installer.root, formats,
                                               &installedFormat);
  const std::string installed = installer->installedVersion();
  // Nothing usable installed: fetch whatever is newest, however young.
  UpdatePolicy policy = options.policy;
  if (!intact) policy.minimumAgeSeconds = 0;

  // A build ahead of the releases falls back to the newest format published,
  // but never below the one it already has.
  std::string manifestBytes, signature;
  Manifest manifest;
  int format = 0;
  for (int candidate : formats) {
    if (candidate < installedFormat) break;
    const ManifestCache cache(options, candidate);
    for (const Source& source : ManifestSources(options.locations, candidate)) {
      error.clear();
      // Each source is asked once a round: a retry would count twice.
      std::string cachedManifest, cachedSignature;
      Validators sent, received;
      const bool cached =
          source.conditional && cache.load(source.manifestURL, &cachedManifest,
                                           &cachedSignature, &sent);
      const FetchStatus fetched =
          source.conditional
              ? FetchTextIfChanged(options.fetcher, source.manifestURL,
                                   c_manifestLimit, sent, &received,
                                   &manifestBytes, &error)
              : (FetchText(options.fetcher, source.manifestURL,
                           c_manifestLimit, &manifestBytes, &error)
                     ? FetchStatus::Fetched
                     : FetchStatus::Failed);
      const bool notModified = fetched == FetchStatus::NotModified;
      if (notModified && !cached) {
        Note(report, std::string(source.name) +
                         ": 304 for a request that sent no validators");
        continue;
      }
      if (notModified) {
        // the signature can only have changed with the manifest
        manifestBytes = cachedManifest;
        signature = cachedSignature;
      } else if (fetched == FetchStatus::Failed ||
                 !FetchText(options.fetcher, source.signatureURL,
                            c_signatureLimit, &signature, &error)) {
        Note(report, std::string(source.name) + ": " + error);
        continue;
      }
      ManifestDecision decision = installer->checkManifest(
          manifestBytes, signature, policy, &manifest, &error);
      if (decision == ManifestDecision::Rejected) {
        Note(report, std::string(source.name) + ": rejected: " + error);
        if (source.conditional) cache.forget();
        continue;
      }
      if (source.conditional && !notModified)
        cache.save(source.manifestURL, manifestBytes, signature, received);
      // A valid signature settles it; the other source holds the same bytes.
      report->manifestSource = source.name;
      report->notModified = notModified;
      report->version = manifest.version;
      // the same version again repairs a damaged install
      if (decision == ManifestDecision::NotNewer && !intact &&
          manifest.version == installed)
        decision = ManifestDecision::Install;
      if (decision == ManifestDecision::NotNewer) {
        report->result = UpdateResult::UpToDate;
        return;
      }
      if (decision == ManifestDecision::TooRecent) {
        report->result = UpdateResult::TooRecent;
        return;
      }
      format = candidate;
      break;
    }
    if (format) break;
  }
  if (!format) return;

  const std::string stagingPath =
      installer->createStagingDirectory(format, &error);
  if (stagingPath.empty()) {
    Note(report, error);
    return;
  }
  const fs::path staging = fs::u8path(stagingPath);
  bool staged = WriteBytes(staging / kManifestName, manifestBytes) &&
                WriteBytes(staging / kSignatureName, signature);
  if (!staged) Note(report, "cannot write the manifest into staging");
  for (std::size_t i = 0; staged && i < manifest.files.size(); ++i) {
    const ManifestFile& file = manifest.files[i];
    bool fetched = false;
    for (const auto& url :
         FileURLs(options.locations, format, manifest.version, file.name)) {
      error.clear();
      if (FetchFile(options.fetcher, url.second, file,
                    staging / fs::u8path(file.name), &error)) {
        fetched = true;
        break;
      }
      Note(report, std::string(url.first) + ": " + error);
    }
    staged = fetched;
  }
  if (!staged) {
    // Our own staging directory only; nothing else is touched.
    std::error_code ignored;
    fs::remove_all(staging, ignored);
    return;
  }

  error.clear();
  const InstallStatus status = installer->install(stagingPath, &error);
  if (status == InstallStatus::Installed) {
    report->result = UpdateResult::Installed;
  } else if (status == InstallStatus::AlreadyInstalled) {
    report->result = UpdateResult::UpToDate;
  } else {
    Note(report, (status == InstallStatus::Rejected ? "rejected: "
                                                    : "install failed: ") +
                     error);
  }
}

}  // namespace

std::string UserAgent(const std::string& appVersion, int format) {
  // a header value: keep to what a version string needs
  std::string version;
  for (char c : appVersion)
    if (version.size() < 32 &&
        ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
         (c >= 'a' && c <= 'z') || c == '.' || c == '-' || c == '+'))
      version += c;
  if (version.empty()) version = "unknown";
#if defined(_WIN32)
  const char* const platform = "Windows";
#elif defined(__APPLE__)
  const char* const platform = "macOS";
#else
  const char* const platform = "other";
#endif
  return "ChiaKey/" + version + " (" + platform + "; " + FormatTag(format) +
         ")";
}

// A completed check holds the next one off for the whole interval; any round
// that went out, failed ones included, for a quarter of it, so a release
// every machine fails on is not re-fetched on every scheduled run.
bool UpdateIsDue(const UpdateOptions& options) {
  return Elapsed(options, c_lastCheckName, options.minimumIntervalSeconds) &&
         Elapsed(options, c_lastAttemptName,
                 options.minimumIntervalSeconds / 4);
}

std::string LatestKnownVersion(const std::string& root,
                               const std::string& installed) {
  std::string version;
  if (!ReadBytes(fs::u8path(root) / c_stateDirectory / c_latestVersionName, 64,
                 &version))
    return std::string();
  version = version.substr(0, version.find('\n'));
  int order = 0;
  return CompareVersions(version, installed, &order) && order < 0 ? installed
                                                                  : version;
}

std::int64_t LastCheckTime(const std::string& root) {
  std::string text;
  if (!ReadBytes(fs::u8path(root) / c_stateDirectory / c_lastCheckName, 64,
                 &text))
    return 0;
  try {
    return std::stoll(text);
  } catch (...) {
    return 0;
  }
}

UpdateReport UpdateLexiconPackage(const UpdateOptions& options) {
  UpdateReport report;
  std::string error;
  if (!options.fetcher || options.installer.supportedFormats.empty()) {
    Note(&report, "no fetcher or no supported format");
    return report;
  }
  if (!UpdateIsDue(options)) {
    report.result = UpdateResult::NotDue;
    return report;
  }
  // so that a failed Acquire below can only mean another installer
  std::error_code failed;
  fs::create_directories(fs::u8path(options.installer.root), failed);
  if (failed) {
    Note(&report, "cannot create the lexicon root: " + failed.message());
    return report;
  }
  std::unique_ptr<Installer> installer =
      Installer::Acquire(options.installer, &error);
  if (!installer) {
    report.result = UpdateResult::Busy;
    Note(&report, error);
    return report;
  }
  // both before the download: a round that is killed still counts as one, and
  // the next clears what it left
  RecordTime(options, c_lastAttemptName);
  installer->cleanup();
  RunRound(options, installer.get(), &report);
  if (!report.version.empty())
    ReplaceBytes(StateDirectory(options) / c_latestVersionName,
                 report.version + "\n");
  if (report.result == UpdateResult::Installed ||
      report.result == UpdateResult::UpToDate ||
      report.result == UpdateResult::TooRecent)
    RecordTime(options, c_lastCheckName);
  // every round, installed or not: old packages, trash and stale staging
  installer->cleanup();
  return report;
}

UpdateResult InstallBundledPackage(const InstallerOptions& options,
                                   const std::string& bundleDirectory,
                                   bool checkHashes, std::string* log) {
  const auto note = [log](const std::string& line) {
    if (log) *log += "bundled: " + line + "\n";
    return UpdateResult::Failed;
  };
  std::vector<int> formats = options.supportedFormats;
  std::sort(formats.rbegin(), formats.rend());

  const fs::path bundle = fs::u8path(bundleDirectory);
  std::string manifestBytes, error;
  {
    std::ifstream in(bundle / kManifestName, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    manifestBytes = text.str();
    if (!in || manifestBytes.empty() || manifestBytes.size() > c_maxManifestSize)
      manifestBytes.clear();
  }
  // the signature is checked by the installer, from the staged copy
  Manifest manifest;
  const bool readable =
      !manifestBytes.empty() &&
      ParseManifest(manifestBytes, ManifestOrigin::Remote, formats, &manifest,
                    &error);

  // An app update brings its lexicon along, updates turned off or not; a newer
  // installed package, one in a newer format or a local dev one stays.
  const fs::path rejectedPath =
      fs::u8path(options.root) / c_stateDirectory / c_rejectedBundleName;
  const std::string bundleHash = readable ? SHA256Hex(manifestBytes) : "";
  const auto bundleIsNewer = [&]() {
    if (!readable) return false;
    std::unique_ptr<ActivePackage> installed =
        ActivePackage::Open(options.root, formats, nullptr);
    if (!installed || installed->manifest().isDev()) return false;
    const Manifest& current = installed->manifest();
    if (current.format != manifest.format)
      return manifest.format > current.format;
    std::string rejected;
    if (ReadBytes(rejectedPath, 128, &rejected) &&
        rejected.compare(0, bundleHash.size(), bundleHash) == 0)
      return false;
    int order = 0;
    return CompareVersions(manifest.version, current.version, &order) &&
           order > 0;
  };
  const auto usable = [&]() {
    int format = 0;
    const bool intact =
        checkHashes ? InstalledPackageIsIntact(options.root, formats, &format)
                    : ActivePackage::Open(options.root, formats, nullptr) !=
                          nullptr;
    return intact && !bundleIsNewer();
  };
  if (usable()) return UpdateResult::UpToDate;
  if (manifestBytes.empty())
    return note("cannot read " + (bundle / kManifestName).u8string());
  if (!readable) return note(error);

  std::error_code failed;
  fs::create_directories(fs::u8path(options.root), failed);
  std::unique_ptr<Installer> installer = Installer::Acquire(options, &error);
  if (!installer) {
    note(error);
    return UpdateResult::Busy;
  }
  // another installer may have finished while this one waited
  if (usable()) return UpdateResult::UpToDate;
  // what a killed install left
  installer->cleanup();

  const std::string stagingPath =
      installer->createStagingDirectory(manifest.format, &error);
  if (stagingPath.empty()) return note(error);
  const fs::path staging = fs::u8path(stagingPath);
  std::vector<std::string> names = {kManifestName, kSignatureName};
  for (const ManifestFile& file : manifest.files) names.push_back(file.name);
  for (const std::string& name : names) {
    if (!fs::is_regular_file(bundle / fs::u8path(name), failed) ||
        !fs::copy_file(bundle / fs::u8path(name), staging / fs::u8path(name),
                       failed)) {
      fs::remove_all(staging, failed);
      return note("cannot copy " + name);
    }
  }
  const bool replacing = ActivePackage::Open(options.root, formats, nullptr) != nullptr;
  const InstallStatus status = installer->installBundled(stagingPath, &error);
  installer->cleanup();
  // a refused upgrade leaves the usable package; retrying it every run only re-probes
  if (status == InstallStatus::Rejected && replacing) {
    fs::create_directories(rejectedPath.parent_path(), failed);
    WriteBytes(rejectedPath, bundleHash + "\n");
  }
  if (status == InstallStatus::Installed) return UpdateResult::Installed;
  if (status == InstallStatus::AlreadyInstalled) return UpdateResult::UpToDate;
  return note((status == InstallStatus::Rejected ? "rejected: "
                                                 : "install failed: ") +
              error);
}

}  // namespace LexiconV2
}  // namespace ChiaKey
