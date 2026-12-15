//
// KeystrokeBench.cpp
//
// Types sentences into the real engine one key at a time and reports what a
// keystroke costs: wall time per key, CPU per key, and the process's memory.
// It measures the engine only; a host's event handling and drawing are extra.
//
//   KeystrokeBench (--lexicon DB | --package-root DIR) --resources DIR
//                  --writable DIR (--keys FILE | --gold FILE) [--passes N]
//                  [--write-keys FILE] [--idle-after-load MS]
//
// --keys: one sentence per line, "keys<TAB>expected" on the Standard layout.
// --gold: a walker gold set (readings<TAB>expected), converted to keys.
// --write-keys: save the converted sentences in the --keys format and exit.
// --idle-after-load: wait before typing, as a person does after switching in.
//

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <psapi.h>
#else
#include <sys/resource.h>
#include <sys/time.h>
#if defined(__APPLE__)
#include <mach/mach.h>
#endif
#endif

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "ChiaKeyCore/ChiaKeyCore.h"
#include "Mandarin.h"

namespace {

struct Sentence {
  std::string keys;
  std::string expected;
};

struct Memory {
  double residentMB = 0;
  double peakMB = 0;
  // what the process alone is charged for; a mapped file is not in it
  double privateMB = 0;
};

Memory ReadMemory() {
  Memory memory;
  const double mb = 1024.0 * 1024.0;
#if defined(_WIN32)
  PROCESS_MEMORY_COUNTERS_EX counters;
  if (GetProcessMemoryInfo(GetCurrentProcess(),
                           reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                           sizeof(counters))) {
    memory.residentMB = counters.WorkingSetSize / mb;
    memory.peakMB = counters.PeakWorkingSetSize / mb;
    memory.privateMB = counters.PrivateUsage / mb;
  }
#else
  struct rusage usage;
  if (getrusage(RUSAGE_SELF, &usage) == 0) {
#if defined(__APPLE__)
    memory.peakMB = usage.ru_maxrss / mb;
#else
    memory.peakMB = usage.ru_maxrss / 1024.0;
#endif
  }
#if defined(__APPLE__)
  task_vm_info_data_t info;
  mach_msg_type_number_t count = TASK_VM_INFO_COUNT;
  if (task_info(mach_task_self(), TASK_VM_INFO,
                reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
    memory.residentMB = info.resident_size / mb;
    memory.privateMB = info.phys_footprint / mb;
  }
#endif
#endif
  return memory;
}

// user + kernel CPU of the whole process, in seconds
double ProcessCPUSeconds() {
#if defined(_WIN32)
  FILETIME created, exited, kernel, user;
  if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user))
    return 0;
  ULARGE_INTEGER k, u;
  k.LowPart = kernel.dwLowDateTime;
  k.HighPart = kernel.dwHighDateTime;
  u.LowPart = user.dwLowDateTime;
  u.HighPart = user.dwHighDateTime;
  return (double)(k.QuadPart + u.QuadPart) / 1e7;
#else
  struct rusage usage;
  if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
  return usage.ru_utime.tv_sec + usage.ru_utime.tv_usec / 1e6 +
         usage.ru_stime.tv_sec + usage.ru_stime.tv_usec / 1e6;
#endif
}

double Milliseconds(std::chrono::steady_clock::duration duration) {
  return std::chrono::duration<double, std::milli>(duration).count();
}

double Percentile(const std::vector<double>& sorted, double fraction) {
  if (sorted.empty()) return 0;
  const size_t index = std::min(
      sorted.size() - 1, (size_t)(fraction * (double)(sorted.size() - 1) + 0.5));
  return sorted[index];
}

void Report(const char* label, std::vector<double> samples) {
  std::sort(samples.begin(), samples.end());
  double total = 0;
  for (size_t i = 0; i < samples.size(); ++i) total += samples[i];
  std::printf("%s: n=%zu mean=%.3f p50=%.3f p95=%.3f p99=%.3f max=%.3f ms\n",
              label, samples.size(),
              samples.empty() ? 0.0 : total / (double)samples.size(),
              Percentile(samples, 0.50), Percentile(samples, 0.95),
              Percentile(samples, 0.99),
              samples.empty() ? 0.0 : samples.back());
}

bool IsToneKey(char key) {
  return key == '3' || key == '4' || key == '6' || key == '7';
}

// A first-tone syllable has no tone key; Space completes it.
std::string KeysForReadings(const std::string& readings) {
  using namespace Formosa::Mandarin;
  std::string keys;
  std::istringstream stream(readings);
  std::string reading;
  while (stream >> reading) {
    if (reading.size() != 2) return std::string();
    const std::string sequence =
        BopomofoKeyboardLayout::StandardLayout()->keySequenceFromSyllable(
            BPMF::FromAbsoluteOrderString(reading));
    if (sequence.empty()) return std::string();
    keys += sequence;
    if (!IsToneKey(sequence[sequence.size() - 1])) keys += ' ';
  }
  return keys;
}

bool LoadSentences(const std::string& path, bool gold,
                   std::vector<Sentence>* sentences) {
  std::ifstream in(path.c_str());
  if (!in) return false;
  std::string line;
  while (std::getline(in, line)) {
    if (!line.empty() && line[line.size() - 1] == '\r')
      line.erase(line.size() - 1);
    if (line.empty() || line[0] == '#') continue;
    const size_t tab = line.find('\t');
    Sentence sentence;
    sentence.keys = line.substr(0, tab);
    if (tab != std::string::npos) {
      const size_t next = line.find('\t', tab + 1);
      sentence.expected = line.substr(tab + 1, next == std::string::npos
                                                   ? std::string::npos
                                                   : next - tab - 1);
    }
    if (gold) sentence.keys = KeysForReadings(sentence.keys);
    if (!sentence.keys.empty()) sentences->push_back(sentence);
  }
  return true;
}

}  // namespace

int main(int argc, char* argv[]) {
  std::map<std::string, std::string> args;
  for (int i = 1; i + 1 < argc; i += 2) args[argv[i]] = argv[i + 1];

  std::vector<Sentence> sentences;
  const bool gold = !args["--gold"].empty();
  if (!LoadSentences(gold ? args["--gold"] : args["--keys"], gold, &sentences) ||
      sentences.empty()) {
    std::cerr << "no sentences; give --keys FILE or --gold FILE" << std::endl;
    return 2;
  }
  if (!args["--write-keys"].empty()) {
    std::ofstream out(args["--write-keys"].c_str(), std::ios::binary);
    for (size_t i = 0; i < sentences.size(); ++i)
      out << sentences[i].keys << '\t' << sentences[i].expected << '\n';
    return out.good() ? 0 : 1;
  }

  ChiaKey::RuntimePaths paths;
  paths.loadedPath = paths.resourcePath = args["--resources"];
  paths.writablePath = args["--writable"];
  paths.lexiconDatabasePath = args["--lexicon"];
  paths.lexiconPackageRoot = args["--package-root"];
  if (paths.resourcePath.empty() || paths.writablePath.empty() ||
      (paths.lexiconDatabasePath.empty() && paths.lexiconPackageRoot.empty())) {
    std::cerr << "need --resources, --writable and a lexicon" << std::endl;
    return 2;
  }
  const int passes = std::max(1, std::atoi(args["--passes"].c_str()));

  const Memory before = ReadMemory();
  const std::chrono::steady_clock::time_point loadStart =
      std::chrono::steady_clock::now();
  std::string error;
  std::unique_ptr<ChiaKey::Engine> engine =
      ChiaKey::Engine::Create(paths, ChiaKey::EngineConfig(), &error);
  if (!engine) {
    std::cerr << "engine: " << error << std::endl;
    return 1;
  }
  engine->runtime()->setPrimaryInputMethod(
      ChiaKey::Runtime::SmartMandarinIdentifier());
  const double loadMs =
      Milliseconds(std::chrono::steady_clock::now() - loadStart);
  const Memory loaded = ReadMemory();
  const std::string package = engine->runtime()->lexiconPackageName();
  if (!paths.lexiconPackageRoot.empty() && package.empty()) {
    std::cerr << "the package was not loaded" << std::endl;
    return 1;
  }

  const int idleMs = std::atoi(args["--idle-after-load"].c_str());
  if (idleMs > 0)
    std::this_thread::sleep_for(std::chrono::milliseconds(idleMs));

  ChiaKey::KeyEvent enter;
  enter.keyCode = 13;

  for (int pass = 1; pass <= passes; ++pass) {
    std::vector<double> keyMs, commitMs;
    size_t right = 0, known = 0;
    const double cpuStart = ProcessCPUSeconds();
    const std::chrono::steady_clock::time_point wallStart =
        std::chrono::steady_clock::now();
    for (size_t i = 0; i < sentences.size(); ++i) {
      engine->reset();
      const std::string& keys = sentences[i].keys;
      for (size_t at = 0; at < keys.size(); ++at) {
        const std::chrono::steady_clock::time_point start =
            std::chrono::steady_clock::now();
        engine->handleAsciiKey(keys[at]);
        keyMs.push_back(Milliseconds(std::chrono::steady_clock::now() - start));
      }
      const ChiaKey::EngineState state = engine->snapshot();
      if (!sentences[i].expected.empty()) {
        ++known;
        if (state.committedText + state.composingText == sentences[i].expected)
          ++right;
      }
      // committing is where learning is saved
      const std::chrono::steady_clock::time_point start =
          std::chrono::steady_clock::now();
      engine->handleKey(enter);
      commitMs.push_back(Milliseconds(std::chrono::steady_clock::now() - start));
    }
    const double cpu = ProcessCPUSeconds() - cpuStart;
    const double wall =
        Milliseconds(std::chrono::steady_clock::now() - wallStart) / 1000.0;
    const Memory now = ReadMemory();

    std::printf("--- pass %d: %zu sentences, %zu keys, right first time %zu/%zu\n",
                pass, sentences.size(), keyMs.size(), right, known);
    Report("key   wall", keyMs);
    Report("commit wall", commitMs);
    std::printf("cpu: %.3f ms per key (commits included), %.1f%% of one core "
                "while typing flat out\n",
                keyMs.empty() ? 0.0 : cpu * 1000.0 / (double)keyMs.size(),
                wall > 0 ? cpu * 100.0 / wall : 0.0);
    std::printf("memory after pass: resident %.1f MB, private %.1f MB, peak "
                "%.1f MB\n",
                now.residentMB, now.privateMB, now.peakMB);
  }

  std::printf("--- lexicon: %s\n",
              package.empty() ? paths.lexiconDatabasePath.c_str()
                              : ("package " + package).c_str());
  std::printf("engine load: %.1f ms\n", loadMs);
  std::printf("memory before load: resident %.1f MB, private %.1f MB\n",
              before.residentMB, before.privateMB);
  std::printf("memory after load (idle): resident %.1f MB, private %.1f MB\n",
              loaded.residentMB, loaded.privateMB);
  return 0;
}
