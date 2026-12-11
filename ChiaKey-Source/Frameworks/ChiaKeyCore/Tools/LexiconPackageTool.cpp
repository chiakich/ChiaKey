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
#include <iostream>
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

static int Usage() {
  std::cerr << "usage: LexiconPackageTool install-dev --root DIR --from DIR "
               "--resources DIR --scratch DIR\n"
               "       LexiconPackageTool update --root DIR --resources DIR "
               "--scratch DIR\n"
               "           [--app-version V] [--min-interval SECONDS] "
               "[--max-delay SECONDS]\n"
               "       LexiconPackageTool status --root DIR\n"
               "update exits 0 when a package was installed, 3 when nothing "
               "newer is due\nor the last check is younger than --min-interval, "
               "4 when another installer\nis busy, 1 on failure. A scheduled "
               "run passes --min-interval and --max-delay.\n";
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

static int Update(const std::string& root, const std::string& resources,
                  const std::string& scratch, const std::string& appVersion,
                  std::int64_t minimumInterval, std::int64_t maximumDelay) {
  const std::vector<int> formats = SupportedFormats();
  UpdateOptions options;
  options.installer.root = root;
  options.minimumIntervalSeconds = minimumInterval;
  if (!UpdateIsDue(options)) {
    std::cout << "checked less than " << minimumInterval << " s ago"
              << std::endl;
    return 3;
  }
  // Scheduled runs on many machines fire at the same moment (login, the top
  // of the hour); spread them out.
  if (maximumDelay > 0) {
    std::random_device seed;
    std::uniform_int_distribution<std::int64_t> pick(0, maximumDelay);
    std::this_thread::sleep_for(std::chrono::seconds(pick(seed)));
  }

  std::unique_ptr<ProbeRunner> probes =
      CreateEngineProbeRunner(resources, scratch);
  std::unique_ptr<HttpFetcher> fetcher = CreatePlatformFetcher(UserAgent(
      appVersion, *std::max_element(formats.begin(), formats.end())));
  options.installer.probes = probes.get();
  options.fetcher = fetcher.get();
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
      return 3;
    case UpdateResult::TooRecent:
      std::cout << report.version << " is not old enough yet" << std::endl;
      return 3;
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
  std::cout << "failed" << std::endl;
  return 1;
}

int main(int argc, char* argv[]) {
  if (argc < 2) return Usage();
  const std::string command = argv[1];
  std::map<std::string, std::string> args;
  for (int i = 2; i + 1 < argc; i += 2) args[argv[i]] = argv[i + 1];
  const std::string root = args["--root"];
  if (root.empty()) return Usage();

  if (command == "status") {
    std::string error;
    std::unique_ptr<ActivePackage> package =
        ActivePackage::Open(root, SupportedFormats(), &error);
    if (!package) {
      std::cout << "no usable package: " << error << std::endl;
      return 1;
    }
    std::cout << package->name() << " (version " << package->manifest().version
              << ")\n"
              << package->pathForRole(kRoleLexiconDatabase) << "\n"
              << package->pathForRole(kRoleBigramStore) << std::endl;
    return 0;
  }

  if (command == "update") {
    if (args["--resources"].empty() || args["--scratch"].empty())
      return Usage();
    if (Seconds(args["--min-interval"]) < 0 || Seconds(args["--max-delay"]) < 0)
      return Usage();
    return Update(root, args["--resources"], args["--scratch"],
                  args["--app-version"].empty() ? c_appVersion
                                                : args["--app-version"],
                  Seconds(args["--min-interval"]), Seconds(args["--max-delay"]));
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

  const std::vector<int> formats = SupportedFormats();
  const std::string staging = installer->createStagingDirectory(
      *std::max_element(formats.begin(), formats.end()), &error);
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
