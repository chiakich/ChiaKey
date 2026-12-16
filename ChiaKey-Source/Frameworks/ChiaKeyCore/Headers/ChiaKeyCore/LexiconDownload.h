//
// LexiconDownload.h
//
// Fetches the newest V2 lexicon package from the release locations in
// Docs/LexiconV2Contract.md (發佈位置) and installs it with an Installer. The
// transport is passed in, so the flow itself runs and is tested without a
// network; CreatePlatformFetcher() supplies the real one.
//

#ifndef ChiaKeyCore_LexiconDownload_h
#define ChiaKeyCore_LexiconDownload_h

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

#include "ChiaKeyCore/LexiconPackage.h"

namespace ChiaKey {
namespace LexiconV2 {

// What a server said identifies a response body, echoed back so an unchanged
// one costs a 304.
struct Validators {
  std::string etag;
  std::string lastModified;
  bool empty() const { return etag.empty() && lastModified.empty(); }
};

enum class FetchStatus { Fetched, NotModified, Failed };

class HttpFetcher {
 public:
  // Receives the body in pieces; false stops the transfer.
  typedef std::function<bool(const char* data, std::size_t length)> Sink;

  virtual ~HttpFetcher() {}

  // GET over https, following redirects only to https. True only for a 200
  // whose body fit in maxBytes and was taken whole by sink.
  virtual bool get(const std::string& url, std::uint64_t maxBytes,
                   const Sink& sink, std::string* error) = 0;

  // get() sending If-None-Match / If-Modified-Since from `sent`. NotModified
  // leaves the sink untouched; Fetched fills `received` from the response.
  // A transport without conditional requests just fetches.
  virtual FetchStatus getIfChanged(const std::string& url,
                                   std::uint64_t maxBytes, const Sink& sink,
                                   const Validators& sent,
                                   Validators* received, std::string* error) {
    (void)sent;
    *received = Validators();
    return get(url, maxBytes, sink, error) ? FetchStatus::Fetched
                                           : FetchStatus::Failed;
  }
};

// "ChiaKey/<appVersion> (<macOS|Windows>; f<format>)". Nothing that tells one
// machine from another: the CDN's request counts are the only install count.
std::string UserAgent(const std::string& appVersion, int format);

// WinHTTP on Windows, the system libcurl elsewhere. Lives in
// chiakey_lexicon_download, not chiakey_core, so the engine never links it.
std::unique_ptr<HttpFetcher> CreatePlatformFetcher(const std::string& userAgent);

struct ReleaseLocations {
  // + "manifest-f<F>.json" and its ".sig"
  std::string githubLatest =
      "https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/latest/download/";
  // + "<version>/<name>"
  std::string githubRelease =
      "https://github.com/chiakich/ChiaKey-Lexicon-V2/releases/download/";
  // + "f<F>/manifest.json", "f<F>/manifest.json.sig", "f<F>/<version>/<name>"
  std::string cdn = "https://cdn.chiaki.ch/chiakey/lexicon-v2/";
};

struct UpdateOptions {
  InstallerOptions installer;
  UpdatePolicy policy;
  HttpFetcher* fetcher = nullptr;
  ReleaseLocations locations;
  // A round less than this long after the last completed check, or less than
  // a quarter of it after any round that went out, is skipped (NotDue); 0
  // checks every time. The scheduled tool passes about a day.
  std::int64_t minimumIntervalSeconds = 0;
};

enum class UpdateResult {
  Installed,
  UpToDate,   // the newest valid manifest is no newer than what is installed
  TooRecent,  // a newer one exists, younger than policy.minimumAgeSeconds
  Busy,       // another installer holds install.lock; try next round
  NotDue,     // checked less than minimumIntervalSeconds ago; nothing sent
  Failed
};

struct UpdateReport {
  UpdateResult result = UpdateResult::Failed;
  // the manifest's version when one was accepted
  std::string version;
  // "github" or "cdn": where the accepted manifest came from
  std::string manifestSource;
  // the CDN answered 304 and the manifest verified was the cached copy
  bool notModified = false;
  // one line per source that was tried and failed, for the log
  std::string log;
};

// One update round: manifest from the CDN, conditionally against the copy last
// verified, then GitHub; data files each from the CDN, then GitHub, checked
// against the same signed manifest; then Installer::install, and cleanup
// whatever happened. Takes the highest supported format that has a manifest
// published, never one below the installed package's. With no intact package
// installed the age threshold is skipped, and the installed version is fetched
// again to repair it.
UpdateReport UpdateLexiconPackage(const UpdateOptions& options);

// False while the last completed check is younger than
// options.minimumIntervalSeconds. Lets a scheduled caller skip its random
// delay when there is nothing to do.
bool UpdateIsDue(const UpdateOptions& options);

// The version the last accepted manifest named, installed or not; "" before
// the first one. `installed` when that is newer: an app update can bring a
// package no check has seen yet.
std::string LatestKnownVersion(const std::string& root,
                               const std::string& installed);

// When a check last completed, epoch seconds; 0 before the first one.
std::int64_t LastCheckTime(const std::string& root);

// Installs the signed package the app ships when nothing installed is usable
// (before the first release is published, or after an install broke) or the
// installed release is older than the bundle (an app update). Usable means
// ActivePackage::Open succeeds, or with checkHashes its files also match their
// manifest. UpToDate when something usable and as new is already there, or a
// dev package; the
// bundled package may be older than the rollback floor (installBundled).
UpdateResult InstallBundledPackage(const InstallerOptions& options,
                                   const std::string& bundleDirectory,
                                   bool checkHashes, std::string* log);

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
