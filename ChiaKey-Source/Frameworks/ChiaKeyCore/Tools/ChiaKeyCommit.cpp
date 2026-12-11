//
// ChiaKeyCommit.cpp
//
// Types rows into the real engine and prints what Return commits, for
// external fair-eval drivers. One row per stdin line, one result per stdout
// line, in order:
//
//   in:  [text_before<TAB>]<keys on the Standard (Daqian) layout>
//   out: <ms per key, comma-separated><TAB><committed text>
//
// The engine has no preceding-text input, so text_before is accepted and
// ignored. Learning is paused, and Space here never opens the candidate
// window, so rows do not affect each other. A Space after a finished
// syllable is typed as a space.
//
#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif
#include <chrono>
#include <cstdio>
#include <cstring>
#include <memory>
#include <iostream>
#include <string>
#include <vector>

#include "ChiaKeyCore/ChiaKeyCore.h"
#include "ChiaKeyCore/LexiconPackage.h"

namespace {

const char kUsage[] =
    "usage: chiakey-commit --resources DIR --writable DIR --package-root DIR\n"
    "\n"
    "Reads rows from stdin: [text_before<TAB>]<keys>, keys on the Standard\n"
    "(Daqian) layout, Space ending a first-tone syllable. Types each key, then\n"
    "Return, and prints <ms per key, comma-separated><TAB><committed text>.\n"
    "text_before is ignored: the engine takes no preceding text.\n"
    "Learning is paused and Space never opens the candidate window, so rows\n"
    "are independent.\n"
    "\n"
    "--resources     the ChiaKey-Source folder of this checkout\n"
    "--package-root  a LexiconV2 root as LexiconPackageTool installs it\n"
    "--writable      an empty scratch folder for the engine's user data\n";

double Milliseconds(std::chrono::steady_clock::duration duration) {
  return std::chrono::duration<double, std::milli>(duration).count();
}

}  // namespace

int main(int argc, char* argv[]) {
#if defined(_WIN32)
  // LF line ends on every platform, for drivers that split on \n
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  ChiaKey::RuntimePaths paths;
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    if (arg == "-h" || arg == "--help") {
      std::fputs(kUsage, stdout);
      return 0;
    }
    if (i + 1 >= argc) {
      std::fputs(kUsage, stderr);
      return 2;
    }
    const std::string value = argv[++i];
    if (arg == "--resources") {
      paths.loadedPath = paths.resourcePath = value;
    } else if (arg == "--writable") {
      paths.writablePath = value;
    } else if (arg == "--package-root") {
      paths.lexiconPackageRoot = value;
    } else {
      std::fputs(kUsage, stderr);
      return 2;
    }
  }
  if (paths.resourcePath.empty() || paths.writablePath.empty() ||
      paths.lexiconPackageRoot.empty()) {
    std::fputs(kUsage, stderr);
    return 2;
  }
  std::string error;
  ChiaKey::EngineConfig config;
  // a stray Space would open the candidate window, where Return picks instead of committing
  config.showCandidateListWithSpace = false;
  // the guarantee, rather than relying on Return never learning
  config.learningPaused = true;
  std::unique_ptr<ChiaKey::Engine> engine =
      ChiaKey::Engine::Create(paths, config, &error);
  if (!engine) {
    std::cerr << "chiakey-commit: " << error;
    // with no fallback lexicon an unusable package surfaces as a missing path
    if (!ChiaKey::LexiconV2::ActivePackage::Open(
            paths.lexiconPackageRoot, ChiaKey::LexiconV2::SupportedFormats()))
      std::cerr << " (no usable package under " << paths.lexiconPackageRoot << ")";
    std::cerr << std::endl;
    return 1;
  }
  engine->runtime()->setPrimaryInputMethod(
      ChiaKey::Runtime::SmartMandarinIdentifier());
  // without this the bundled fallback lexicon would be scored silently
  if (engine->runtime()->lexiconPackageName().empty()) {
    std::cerr << "chiakey-commit: the package was not loaded" << std::endl;
    return 1;
  }

  ChiaKey::KeyEvent enter;
  enter.keyCode = 13;

  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line[line.size() - 1] == '\r')
      line.erase(line.size() - 1);
    const size_t tab = line.rfind('\t');
    const std::string keys =
        tab == std::string::npos ? line : line.substr(tab + 1);

    engine->reset();
    std::string times;
    char buffer[32];
    for (size_t at = 0; at <= keys.size(); ++at) {
      const std::chrono::steady_clock::time_point start =
          std::chrono::steady_clock::now();
      if (at < keys.size())
        engine->handleAsciiKey(keys[at]);
      else
        engine->handleKey(enter);
      const double ms = Milliseconds(std::chrono::steady_clock::now() - start);
      std::snprintf(buffer, sizeof(buffer), "%s%.3f", at ? "," : "", ms);
      times += buffer;
    }
    // everything committed since reset, a full buffer's early commits included
    std::string committed = engine->snapshot().committedText;
    for (size_t i = 0; i < committed.size(); ++i)
      if (committed[i] == '\t' || committed[i] == '\n') committed[i] = ' ';
    std::printf("%s\t%s\n", times.c_str(), committed.c_str());
    // a driver may wait for each row's line before sending the next
    std::fflush(stdout);
  }
  return 0;
}
