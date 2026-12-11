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

class HttpFetcher {
 public:
  // Receives the body in pieces; false stops the transfer.
  typedef std::function<bool(const char* data, std::size_t length)> Sink;

  virtual ~HttpFetcher() {}

  // GET over https, following redirects only to https. True only for a 200
  // whose body fit in maxBytes and was taken whole by sink.
  virtual bool get(const std::string& url, std::uint64_t maxBytes,
                   const Sink& sink, std::string* error) = 0;
};

// WinHTTP on Windows, the system libcurl elsewhere. Lives in
// chiakey_lexicon_download, not chiakey_core, so the engine never links it.
std::unique_ptr<HttpFetcher> CreatePlatformFetcher();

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
};

enum class UpdateResult {
  Installed,
  UpToDate,   // the newest valid manifest is no newer than what is installed
  TooRecent,  // a newer one exists, younger than policy.minimumAgeSeconds
  Busy,       // another installer holds install.lock; try next round
  Failed
};

struct UpdateReport {
  UpdateResult result = UpdateResult::Failed;
  // the manifest's version when one was accepted
  std::string version;
  // "github" or "cdn": where the accepted manifest came from
  std::string manifestSource;
  // one line per source that was tried and failed, for the log
  std::string log;
};

// One update round: manifest from GitHub, then the CDN; data files each from
// GitHub, then the CDN, checked against the same signed manifest; then
// Installer::install, and cleanup whatever happened. Takes the highest
// supported format that has a manifest published, never one below the
// installed package's. With no intact package installed the age threshold is
// skipped, and the installed version is fetched again to repair it.
UpdateReport UpdateLexiconPackage(const UpdateOptions& options);

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
