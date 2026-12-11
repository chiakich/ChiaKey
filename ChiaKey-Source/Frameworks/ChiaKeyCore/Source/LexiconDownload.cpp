//
// LexiconDownload.cpp
//
// The update round from Docs/LexiconV2Contract.md (發佈位置, 安裝流程). No
// networking here: the HttpFetcher does that.
//

#include "ChiaKeyCore/LexiconDownload.h"

#include <algorithm>
#include <filesystem>
#include <fstream>

#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

namespace fs = std::filesystem;

namespace {

const std::uint64_t c_manifestLimit = 64 * 1024;
const std::uint64_t c_signatureLimit = 4 * 1024;

struct Source {
  const char* name;
  std::string manifestURL;
  std::string signatureURL;
};

std::string FormatTag(int format) { return "f" + std::to_string(format); }

std::vector<Source> ManifestSources(const ReleaseLocations& at, int format) {
  const std::string pointer = "manifest-" + FormatTag(format) + ".json";
  const std::string cdn = at.cdn + FormatTag(format) + "/";
  return {{"github", at.githubLatest + pointer, at.githubLatest + pointer + ".sig"},
          {"cdn", cdn + kManifestName, cdn + kSignatureName}};
}

std::vector<std::pair<const char*, std::string>> FileURLs(
    const ReleaseLocations& at, int format, const std::string& version,
    const std::string& name) {
  return {{"github", at.githubRelease + version + "/" + name},
          {"cdn", at.cdn + FormatTag(format) + "/" + version + "/" + name}};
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

bool WriteBytes(const fs::path& path, const std::string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
  out.close();
  return out.good();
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

}  // namespace

UpdateReport UpdateLexiconPackage(const UpdateOptions& options) {
  UpdateReport report;
  std::string error;
  if (!options.fetcher || options.installer.supportedFormats.empty()) {
    Note(&report, "no fetcher or no supported format");
    return report;
  }
  std::unique_ptr<Installer> installer =
      Installer::Acquire(options.installer, &error);
  if (!installer) {
    report.result = UpdateResult::Busy;
    Note(&report, error);
    return report;
  }

  const std::vector<int>& formats = options.installer.supportedFormats;
  const int format = *std::max_element(formats.begin(), formats.end());

  // Nothing usable installed: fetch whatever is newest, however young.
  UpdatePolicy policy = options.policy;
  if (installer->installedVersion().empty()) policy.minimumAgeSeconds = 0;

  std::string manifestBytes, signature;
  Manifest manifest;
  bool accepted = false;
  for (const Source& source : ManifestSources(options.locations, format)) {
    error.clear();
    if (!FetchText(options.fetcher, source.manifestURL, c_manifestLimit,
                   &manifestBytes, &error) ||
        !FetchText(options.fetcher, source.signatureURL, c_signatureLimit,
                   &signature, &error)) {
      Note(&report, std::string(source.name) + ": " + error);
      continue;
    }
    const ManifestDecision decision = installer->checkManifest(
        manifestBytes, signature, policy, &manifest, &error);
    if (decision == ManifestDecision::Rejected) {
      Note(&report, std::string(source.name) + ": rejected: " + error);
      continue;
    }
    // A valid signature settles it; the other source holds the same bytes.
    report.manifestSource = source.name;
    report.version = manifest.version;
    if (decision == ManifestDecision::NotNewer) {
      report.result = UpdateResult::UpToDate;
      installer->cleanup();
      return report;
    }
    if (decision == ManifestDecision::TooRecent) {
      report.result = UpdateResult::TooRecent;
      installer->cleanup();
      return report;
    }
    accepted = true;
    break;
  }
  if (!accepted) return report;

  const std::string stagingPath =
      installer->createStagingDirectory(format, &error);
  if (stagingPath.empty()) {
    Note(&report, error);
    return report;
  }
  const fs::path staging = fs::u8path(stagingPath);
  bool staged = WriteBytes(staging / kManifestName, manifestBytes) &&
                WriteBytes(staging / kSignatureName, signature);
  if (!staged) Note(&report, "cannot write the manifest into staging");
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
      Note(&report, std::string(url.first) + ": " + error);
    }
    staged = fetched;
  }
  if (!staged) {
    // Our own staging directory only; nothing else is touched.
    std::error_code ignored;
    fs::remove_all(staging, ignored);
    return report;
  }

  error.clear();
  const InstallStatus status = installer->install(stagingPath, &error);
  if (status == InstallStatus::Installed) {
    report.result = UpdateResult::Installed;
  } else if (status == InstallStatus::AlreadyInstalled) {
    report.result = UpdateResult::UpToDate;
  } else {
    Note(&report, (status == InstallStatus::Rejected ? "rejected: "
                                                     : "install failed: ") +
                      error);
  }
  return report;
}

}  // namespace LexiconV2
}  // namespace ChiaKey
