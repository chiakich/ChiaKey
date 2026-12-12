//
// LexiconProbes.h
//
// The ProbeRunner an installer passes to LexiconV2::Installer: it loads a
// staged package with the real engine and types the manifest's probes.
//

#ifndef ChiaKeyCore_LexiconProbes_h
#define ChiaKeyCore_LexiconProbes_h

#include <memory>
#include <string>

#include "ChiaKeyCore/LexiconPackage.h"

namespace ChiaKey {
namespace LexiconV2 {

// resourcePath is what RuntimePaths::resourcePath would be for this host.
// scratchDirectory must exist and be writable; each run works in a fresh
// subdirectory of it and removes that afterwards, so the user's learning data
// is never touched.
//
// Run this in a process with no engine in use: a lexicon's parameters are
// process-wide, and the probes would apply the staged package's to it.
std::unique_ptr<ProbeRunner> CreateEngineProbeRunner(
    const std::string& resourcePath, const std::string& scratchDirectory);

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
