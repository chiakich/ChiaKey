//
// LexiconPackageTool.cpp
//
// Installs a local dev package the way the input method would install a
// downloaded one, probes included (Scripts/install-dev-lexicon-v2.sh), and runs
// one download round from the release locations. Probes need a process with no
// engine in use, which is why installers run this tool instead of linking it.
//

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "ChiaKeyCore/LexiconDownload.h"
#include "ChiaKeyCore/LexiconPackage.h"
#include "ChiaKeyCore/LexiconProbes.h"

#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#endif

using namespace ChiaKey::LexiconV2;
namespace fs = std::filesystem;

// Staged under the format its manifest names. Only a hint: the installer
// parses the manifest in full and refuses one that does not match.
static int DevPackageFormat(const std::string& directory) {
  std::ifstream in(fs::u8path(directory) / "manifest.json", std::ios::binary);
  const std::string text((std::istreambuf_iterator<char>(in)),
                         std::istreambuf_iterator<char>());
  const int format = ManifestFormat(text);
  if (format) return format;
  const std::vector<int> formats = SupportedFormats();
  return *std::max_element(formats.begin(), formats.end());
}

static int Usage() {
  std::cerr << "usage: LexiconPackageTool install-dev --root DIR --from DIR "
               "--resources DIR --scratch DIR\n"
               "       LexiconPackageTool install-bundled --root DIR --from DIR "
               "--resources DIR --scratch DIR\n"
               "       LexiconPackageTool update --root DIR --resources DIR "
               "--scratch DIR\n"
               "           [--bundled DIR] [--app-version V] "
               "[--min-interval SECONDS] [--max-delay SECONDS]\n"
               "           [--due-only]\n"
               "       LexiconPackageTool status --root DIR "
               "[--probe --resources DIR --scratch DIR]\n"
               "update exits 0 when a package was installed, 3 when nothing "
               "newer is due\nor the last check is younger than --min-interval, "
               "4 when another installer\nis busy, 1 on failure. A scheduled "
               "run passes --min-interval and --max-delay.\n"
               "With --due-only it sends nothing and exits 5 when a check is "
               "due; the caller\nwaits and runs it again without the flag.\n"
               "--bundled names the package the app ships; it is installed "
               "first whenever\nnothing installed is usable or it is older, network or not. "
               "install-bundled does only that.\n";
  return 2;
}

static void AnnouncePackageChange() {
#ifdef __APPLE__
  // the input method reloads at its next quiet moment
  CFNotificationCenterPostNotification(
      CFNotificationCenterGetDistributedCenter(),
      CFSTR("org.chiakey.inputmethod.LexiconPackageDidChange"), nullptr,
      nullptr, true);
#endif
}

#ifdef CHIAKEY_VERSION_STRING
static const char* const c_appVersion = CHIAKEY_VERSION_STRING;
#else
static const char* const c_appVersion = "unknown";
#endif

// -1 when not a plain non-negative number: a typo in a schedule must not
// quietly turn the throttle off
static std::int64_t Seconds(const std::string& text) {
  if (text.empty()) return 0;
  if (text.size() > 12 ||
      text.find_first_not_of("0123456789") != std::string::npos)
    return -1;
  return std::stoll(text);
}

#ifdef CHIAKEY_LEXICON_DRILL
// Rollback drill only (Scripts/drill-lexicon-v2-rollback.sh); release builds
// compile none of this. Serves every URL from DIR/<host>/<path>.
class DirectoryFetcher : public HttpFetcher {
 public:
  explicit DirectoryFetcher(const std::string& directory)
      : directory_(directory) {}
  bool get(const std::string& url, std::uint64_t maxBytes, const Sink& sink,
           std::string* error) override {
    const std::string prefix = "https://";
    if (url.compare(0, prefix.size(), prefix) != 0) {
      *error = "not https: " + url;
      return false;
    }
    std::ifstream in(fs::u8path(directory_) / fs::u8path(url.substr(prefix.size())),
                     std::ios::binary);
    if (!in) {
      *error = "HTTP 404 " + url;
      return false;
    }
    char buffer[1 << 16];
    std::uint64_t total = 0;
    while (in) {
      in.read(buffer, sizeof buffer);
      const std::size_t got = static_cast<std::size_t>(in.gcount());
      if (!got) break;
      total += got;
      if (total > maxBytes) {
        *error = "larger than allowed: " + url;
        return false;
      }
      if (!sink(buffer, got)) {
        *error = "stopped by the caller: " + url;
        return false;
      }
    }
    return true;
  }

 private:
  std::string directory_;
};

static TrustStore s_drillTrust;
#endif

static void ApplyDrillOptions(std::map<std::string, std::string>& args,
                              InstallerOptions* options,
                              std::unique_ptr<HttpFetcher>* fetcher) {
#ifdef CHIAKEY_LEXICON_DRILL
  const std::string key = args["--drill-trust"];
  if (!key.empty() && key.find(':') != std::string::npos) {
    s_drillTrust.keys.push_back(
        {key.substr(0, key.find(':')), key.substr(key.find(':') + 1)});
    options->trust = &s_drillTrust;
  }
  if (fetcher && !args["--drill-source"].empty())
    fetcher->reset(new DirectoryFetcher(args["--drill-source"]));
#else
  (void)args;
  (void)options;
  (void)fetcher;
#endif
}

static bool InstallBundled(const InstallerOptions& options,
                           const std::string& bundled, bool checkHashes) {
  std::string log;
  const UpdateResult result =
      InstallBundledPackage(options, bundled, checkHashes, &log);
  std::cerr << log;
  if (result != UpdateResult::Installed) return false;
  AnnouncePackageChange();
  std::cout << "installed the bundled package" << std::endl;
  return true;
}

static int Update(std::map<std::string, std::string>& args,
                  const std::string& appVersion, std::int64_t minimumInterval,
                  std::int64_t maximumDelay, bool dueOnly) {
  const std::vector<int> formats = SupportedFormats();
  const std::string bundled = args["--bundled"];
  std::unique_ptr<ProbeRunner> probes =
      CreateEngineProbeRunner(args["--resources"], args["--scratch"]);
  std::unique_ptr<HttpFetcher> fetcher = CreatePlatformFetcher(UserAgent(
      appVersion, *std::max_element(formats.begin(), formats.end())));
  UpdateOptions options;
  options.installer.root = args["--root"];
  options.installer.probes = probes.get();
  options.minimumIntervalSeconds = minimumInterval;
  ApplyDrillOptions(args, &options.installer, &fetcher);
  options.fetcher = fetcher.get();

  // No network needed, so before the throttle: the engine has a lexicon from
  // the first run on, and a broken install is replaced within the hour.
  bool installedBundled =
      !bundled.empty() && InstallBundled(options.installer, bundled, false);
  if (!UpdateIsDue(options)) {
    std::cout << "checked less than " << minimumInterval << " s ago"
              << std::endl;
    return installedBundled ? 0 : 3;
  }
  // the caller waits instead, so no process sits in memory for an hour
  if (dueOnly) {
    std::cout << "a check is due" << std::endl;
    return 5;
  }
  // Scheduled runs on many machines fire at the same moment (login, the top
  // of the hour); spread them out.
  if (maximumDelay > 0) {
    std::random_device seed;
    std::uniform_int_distribution<std::int64_t> pick(0, maximumDelay);
    std::this_thread::sleep_for(std::chrono::seconds(pick(seed)));
    // another tool (release next to dev, a relaunched IME) may have checked
    // while this one slept
    if (!UpdateIsDue(options)) {
      std::cout << "checked by another run meanwhile" << std::endl;
      return installedBundled ? 0 : 3;
    }
  }
  // Hashes too, once a round: a same-size damaged file is repaired from the
  // app even when the network is down.
  if (!bundled.empty() && InstallBundled(options.installer, bundled, true))
    installedBundled = true;

  const UpdateReport report = UpdateLexiconPackage(options);
  std::cerr << report.log;
  switch (report.result) {
    case UpdateResult::Installed:
      AnnouncePackageChange();
      std::cout << "installed " << report.version << " (manifest from "
                << report.manifestSource << ")" << std::endl;
      return 0;
    case UpdateResult::UpToDate:
      std::cout << "up to date (" << report.version
                << (report.notModified ? ", not modified" : "") << ")"
                << std::endl;
      return installedBundled ? 0 : 3;
    case UpdateResult::TooRecent:
      std::cout << report.version << " is not old enough yet" << std::endl;
      return installedBundled ? 0 : 3;
    case UpdateResult::Busy:
      std::cout << "another installer is busy" << std::endl;
      return 4;
    case UpdateResult::NotDue:
      std::cout << "checked less than " << minimumInterval << " s ago"
                << std::endl;
      return 3;
    case UpdateResult::Failed:
      break;
  }
  std::cout << (installedBundled ? "update failed; the bundled package stays"
                                 : "failed")
            << std::endl;
  return 1;
}

static int Run(int argc, char* argv[]) {
  if (argc < 2) return Usage();
  const std::string command = argv[1];
  std::map<std::string, std::string> args;
  for (int i = 2; i < argc; ++i) {
    // a flag without a value
    if (std::string(argv[i]) == "--probe" ||
        std::string(argv[i]) == "--due-only") {
      args[argv[i]] = "1";
      continue;
    }
    if (i + 1 < argc) {
      args[argv[i]] = argv[i + 1];
      ++i;
    }
  }
  const std::string root = args["--root"];
  if (root.empty()) return Usage();

  if (command == "status") {
    std::string error;
    std::unique_ptr<ActivePackage> package =
        ActivePackage::Open(root, SupportedFormats(), &error);
    // the update panes show these, with or without a usable package
    const std::string latest = LatestKnownVersion(
        root, package ? package->manifest().version : std::string());
    if (!latest.empty()) std::cout << "latest " << latest << std::endl;
    if (const std::int64_t checked = LastCheckTime(root))
      std::cout << "checked " << checked << std::endl;
    if (!package) {
      std::cout << "no usable package: " << error << std::endl;
      return 1;
    }
    std::cout << package->name() << " (version " << package->manifest().version
              << ")\n"
              << package->pathForRole(kRoleLexiconDatabase) << "\n"
              << package->pathForRole(kRoleBigramStore) << std::endl;
    if (!args["--probe"].empty()) {
      if (args["--resources"].empty() || args["--scratch"].empty())
        return Usage();
      // the engine loads the installed files and types the manifest's probes
      std::unique_ptr<ProbeRunner> probes =
          CreateEngineProbeRunner(args["--resources"], args["--scratch"]);
      const std::string directory =
          fs::u8path(package->pathForRole(kRoleLexiconDatabase))
              .parent_path()
              .u8string();
      if (!probes->run(directory, package->manifest(), &error)) {
        std::cout << "probe failed: " << error << std::endl;
        return 1;
      }
      std::cout << "probes pass" << std::endl;
    }
    return 0;
  }

#ifdef CHIAKEY_LEXICON_DRILL
  // stands in for an engine in another process holding its package
  if (command == "hold") {
    std::unique_ptr<ActivePackage> package =
        ActivePackage::Open(root, SupportedFormats(), nullptr);
    if (!package) return 1;
    std::cout << "holding " << package->name() << std::endl;
    std::this_thread::sleep_for(std::chrono::seconds(
        std::max<std::int64_t>(1, Seconds(args["--seconds"]))));
    return 0;
  }
#endif

  if (command == "install-bundled") {
    if (args["--from"].empty() || args["--resources"].empty() ||
        args["--scratch"].empty())
      return Usage();
    std::unique_ptr<ProbeRunner> probes =
        CreateEngineProbeRunner(args["--resources"], args["--scratch"]);
    InstallerOptions options;
    options.root = root;
    options.probes = probes.get();
    ApplyDrillOptions(args, &options, nullptr);
    std::string log;
    const UpdateResult result =
        InstallBundledPackage(options, args["--from"], false, &log);
    std::cerr << log;
    if (result == UpdateResult::Installed) {
      AnnouncePackageChange();
      std::cout << "installed the bundled package" << std::endl;
      return 0;
    }
    if (result == UpdateResult::UpToDate) {
      std::cout << "an installed package is usable" << std::endl;
      return 3;
    }
    return result == UpdateResult::Busy ? 4 : 1;
  }

  if (command == "update") {
    if (args["--resources"].empty() || args["--scratch"].empty())
      return Usage();
    if (Seconds(args["--min-interval"]) < 0 || Seconds(args["--max-delay"]) < 0)
      return Usage();
    const std::string appVersion = args["--app-version"].empty()
                                       ? std::string(c_appVersion)
                                       : args["--app-version"];
    return Update(args, appVersion, Seconds(args["--min-interval"]),
                  Seconds(args["--max-delay"]), !args["--due-only"].empty());
  }

  if (command != "install-dev" || args["--from"].empty() ||
      args["--resources"].empty() || args["--scratch"].empty())
    return Usage();

  std::unique_ptr<ProbeRunner> probes =
      CreateEngineProbeRunner(args["--resources"], args["--scratch"]);
  InstallerOptions options;
  options.root = root;
  options.probes = probes.get();
  std::string error;
  std::unique_ptr<Installer> installer = Installer::Acquire(options, &error);
  if (!installer) {
    std::cerr << "cannot start an install: " << error << std::endl;
    return 1;
  }

  const std::string staging = installer->createStagingDirectory(
      DevPackageFormat(args["--from"]), &error);
  if (staging.empty()) {
    std::cerr << "cannot create a staging directory: " << error << std::endl;
    return 1;
  }
  // Plain visible files only: a .DS_Store would be an unexpected file in the
  // package, and the installer refuses links anyway.
  std::error_code failed;
  for (fs::directory_iterator entry(fs::u8path(args["--from"]), failed), end;
       !failed && entry != end; entry.increment(failed)) {
    const std::string name = entry->path().filename().string();
    if (entry->is_symlink() || !entry->is_regular_file() || name.empty() ||
        name[0] == '.')
      continue;
    fs::copy_file(entry->path(), fs::u8path(staging) / entry->path().filename(),
                  failed);
  }
  if (failed) {
    std::cerr << "cannot stage the package: " << failed.message() << std::endl;
    return 1;
  }

  const InstallStatus status = installer->installDev(staging, &error);
  if (status == InstallStatus::Installed) {
    AnnouncePackageChange();
    std::cout << "installed" << std::endl;
    return 0;
  }
  if (status == InstallStatus::AlreadyInstalled) {
    std::cout << "already installed" << std::endl;
    return 0;
  }
  std::cerr << (status == InstallStatus::Rejected ? "rejected: " : "failed: ")
            << error << std::endl;
  return 1;
}

#ifdef _WIN32
// A narrow main gets its arguments in the system code page, and the paths
// below are read as UTF-8: an account with a Chinese name would fail here.
int wmain(int argc, wchar_t* argv[]) {
  std::vector<std::string> arguments;
  for (int i = 0; i < argc; ++i)
    arguments.push_back(fs::path(argv[i]).u8string());
  std::vector<char*> pointers;
  for (std::string& argument : arguments) pointers.push_back(&argument[0]);
  pointers.push_back(nullptr);
  return Run(argc, pointers.data());
}
#else
int main(int argc, char* argv[]) { return Run(argc, argv); }
#endif
