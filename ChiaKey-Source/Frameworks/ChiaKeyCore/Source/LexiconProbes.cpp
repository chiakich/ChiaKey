//
// LexiconProbes.cpp
//

#include "ChiaKeyCore/LexiconProbes.h"

#include <filesystem>
#include <random>
#include <sstream>

#include "ChiaKeyCore/ChiaKeyCore.h"
#include "Mandarin.h"

namespace ChiaKey {
namespace LexiconV2 {

namespace {

namespace fs = std::filesystem;

// u8string() is a std::u8string from C++20 on.
std::string ToUTF8(const fs::path& path) {
  const auto text = path.u8string();
  return std::string(text.begin(), text.end());
}

class ScratchDirectory {
 public:
  explicit ScratchDirectory(const std::string& parent) {
    std::random_device random;
    std::ostringstream name;
    name << "probe-" << std::hex << random() << random();
    path_ = fs::u8path(parent) / name.str();
    std::error_code ignored;
    created_ = fs::create_directory(path_, ignored);
  }
  ~ScratchDirectory() {
    std::error_code ignored;
    if (created_) fs::remove_all(path_, ignored);
  }
  bool created() const { return created_; }
  std::string path() const { return ToUTF8(path_); }

 private:
  fs::path path_;
  bool created_ = false;
};

class EngineProbeRunner : public ProbeRunner {
 public:
  EngineProbeRunner(const std::string& resourcePath,
                    const std::string& scratchDirectory)
      : resourcePath_(resourcePath), scratchDirectory_(scratchDirectory) {}

  bool run(const std::string& packageDirectory, const Manifest& manifest,
           std::string* error) override {
    const ManifestFile* lexicon = manifest.fileForRole(kRoleLexiconDatabase);
    if (!lexicon) return fail(error, "the manifest names no lexicon");
    // An empty list would wave through a package nothing has typed on.
    if (manifest.probes.empty()) return fail(error, "the manifest has no probes");

    RuntimePaths paths;
    paths.loadedPath = paths.resourcePath = resourcePath_;
    paths.stagedPackageLexiconPath =
        ToUTF8(fs::u8path(packageDirectory) / fs::u8path(lexicon->name));

    for (std::size_t i = 0; i < manifest.probes.size(); ++i) {
      const ManifestProbe& probe = manifest.probes[i];
      // The engine falls back to Standard for a name it does not know, which
      // would let a misspelt layout pass on Standard keys.
      if (!Formosa::Mandarin::BopomofoKeyboardLayout::LayoutForName(probe.layout))
        return fail(error, "probe names an unknown layout: " + probe.layout);
      for (std::size_t at = 0; at < probe.keys.size(); ++at)
        if (probe.keys[at] < 0x20 || probe.keys[at] > 0x7e)
          return fail(error, "probe keys must be printable ASCII: " + probe.keys);

      // A fresh runtime and learning database for each probe: the layout is
      // runtime-wide, and what one probe teaches must not answer the next.
      ScratchDirectory scratch(scratchDirectory_);
      if (!scratch.created())
        return fail(error, "cannot create a scratch directory");
      paths.writablePath = scratch.path();
      EngineConfig config;
      config.keyboardLayout = probe.layout;
      std::string detail;
      std::unique_ptr<Engine> engine = Engine::Create(paths, config, &detail);
      if (!engine) return fail(error, "the engine did not start: " + detail);
      if (!engine->runtime()->setPrimaryInputMethod(
              Runtime::SmartMandarinIdentifier()))
        return fail(error, "Smart Mandarin is not available");
      engine->reset();
      for (std::size_t at = 0; at < probe.keys.size(); ++at)
        engine->handleAsciiKey(probe.keys[at]);
      const EngineState state = engine->snapshot();
      // a long probe has its head committed once the buffer fills
      const std::string composed = state.committedText + state.composingText;
      if (!state.readingText.empty())
        return fail(error, "probe " + probe.keys + " ends in an unfinished syllable");
      if (composed != probe.expect)
        return fail(error, "probe " + probe.keys + " (" + probe.layout +
                               ") composed " + composed + ", expected " +
                               probe.expect);
    }
    return true;
  }

 private:
  static bool fail(std::string* error, const std::string& message) {
    if (error) *error = message;
    return false;
  }

  std::string resourcePath_;
  std::string scratchDirectory_;
};

}  // namespace

std::unique_ptr<ProbeRunner> CreateEngineProbeRunner(
    const std::string& resourcePath, const std::string& scratchDirectory) {
  return std::unique_ptr<ProbeRunner>(
      new EngineProbeRunner(resourcePath, scratchDirectory));
}

}  // namespace LexiconV2
}  // namespace ChiaKey
