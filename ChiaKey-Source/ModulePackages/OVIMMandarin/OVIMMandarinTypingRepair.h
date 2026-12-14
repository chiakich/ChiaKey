//
// OVIMMandarinTypingRepair.h
//
// Opt-in, local-only statistics on how typing gets repaired, to find out which
// slips (e.g. ㄓ on 5 pressed for ˋ on 4) a fuzzy correction should target.
// Only keys, Bopomofo components and counts are kept, never committed text.
//

#ifndef OVIMMandarinTypingRepair_h
#define OVIMMandarinTypingRepair_h

#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include <ctime>
#include <map>
#include <string>
#include <vector>

#include "Mandarin.h"
#include "OVIMMandarinTypingLogFile.h"

namespace OpenVanilla {
using namespace std;
using namespace Formosa::Mandarin;

struct TypingRepairKey {
  string layout;
  string kind;
  string typed;
  string intended;

  bool operator<(const TypingRepairKey& another) const {
    if (layout != another.layout) return layout < another.layout;
    if (kind != another.kind) return kind < another.kind;
    if (typed != another.typed) return typed < another.typed;
    return intended < another.intended;
  }
};

struct TypingRepairCount {
  size_t count = 0;
  string typedLabel;
  string intendedLabel;
};

typedef map<TypingRepairKey, TypingRepairCount> TypingRepairCounts;

class TypingRepairTracker {
 public:
  // A null sink switches tracking off, e.g. for secure input.
  void setSink(TypingRepairCounts* sink) {
    if (sink == m_sink) return;
    resetEpisode();
    m_lastComposedValid = false;
    m_sink = sink;
  }

  // A key handled under secure input: the reading being typed is not
  // counted, up to the next syllable or until the reading is empty again.
  void taint() {
    resetEpisode();
    m_lastComposedValid = false;
    m_tainted = true;
  }

  void clearTaint() { m_tainted = false; }

  void setLayout(const BopomofoKeyboardLayout* layout) {
    if (layout == m_layout) return;
    interrupt();
    // Pinyin readings have no per-key components to compare.
    m_layout =
        layout == BopomofoKeyboardLayout::HanyuPinyinLayout() ? 0 : layout;
  }

  void readingKey(char key, const BPMF& before, const BPMF& after) {
    if (!active()) return;
    m_lastComposedValid = false;
    // A key that left the reading as it was is invisible, so never repaired.
    if (before == after) return;
    m_keys += key;

    // Multi-component keys (Hsu, ETen26) reinterpret earlier keys by design.
    if (m_layout->keyToComponents(key).size() != 1) return;
    const BPMF::Component masks[] = {BPMF::ConsonantMask,
                                     BPMF::MiddleVowelMask, BPMF::VowelMask};
    for (BPMF::Component mask : masks) {
      BPMF::Component was = ComponentOf(before, mask);
      BPMF::Component now = ComponentOf(after, mask);
      if (!was || was == now) continue;
      const char displaced = m_layout->componentToKey(was);
      if (revertOverwrite(key, displaced)) continue;
      Overwrite overwrite;
      overwrite.typed = key;
      overwrite.displaced = displaced;
      overwrite.keyIndex = m_keys.size() - 1;
      // Once one overwrite is late, the rest belong to the same merged syllable.
      overwrite.late = FilledAfter(before, mask) ||
                       (!m_overwrites.empty() && m_overwrites.back().late);
      m_overwrites.push_back(overwrite);
    }
  }

  void readingBackspace() {
    if (!active() || m_keys.empty()) return;
    if (m_stage == kNoAttempt) {
      m_attempt = m_keys;
      m_stage = kReadingAttempt;
    }
    for (Overwrite& overwrite : m_overwrites) overwrite.repaired = true;
  }

  // Esc throws the reading away, which repairs any overwrite inside it.
  void readingDiscarded() {
    if (!active()) return;
    for (Overwrite& overwrite : m_overwrites) overwrite.repaired = true;
    interrupt();
  }

  void syllableComposed(const BPMF& syllable, bool composedBySpace,
                        bool inDictionary) {
    // a syllable with keys typed under secure input is dropped whole
    if (m_tainted) {
      m_tainted = false;
      resetEpisode();
      m_lastComposedValid = false;
      return;
    }
    if (!active()) return;
    const string reading = m_layout->keySequenceFromSyllable(syllable);
    const string final = reading + (composedBySpace ? " " : "");

    record("syllable", "", "");
    for (char key : final) record("key", string(1, key), "");
    if (!inDictionary)
      record("no_candidate", reading, "", syllable.composedString());

    if (m_stage == kReadingAttempt)
      recordSlip("reading", m_attempt, final, true);
    else if (m_stage == kComposedAttempt)
      recordSlip("composed", m_attempt, final, false);

    if (composedBySpace) m_keys += ' ';
    flushOverwrites();
    resetEpisode();
    m_lastComposed = final;
    m_lastComposedValid = true;
  }

  // Backspace that reached the composing buffer. Any cursor move interrupts,
  // so a deletion right after composing always removes that syllable.
  void composedBackspace(bool deletedSyllable) {
    if (!active()) return;
    const bool canRetry = deletedSyllable && m_lastComposedValid &&
                          m_stage == kNoAttempt && m_keys.empty();
    const string attempt = m_lastComposed;
    interrupt();
    if (!canRetry) return;
    m_attempt = attempt;
    m_stage = kComposedAttempt;
  }

  void candidatePicked(size_t index) {
    if (!active()) return;
    interrupt();
    record("candidate.pick", index < 9 ? to_string(index) : string("9+"), "");
  }

  void interrupt() {
    if (active()) flushOverwrites();
    resetEpisode();
    m_lastComposedValid = false;
  }

 protected:
  enum Stage { kNoAttempt, kReadingAttempt, kComposedAttempt };

  struct Overwrite {
    char typed = 0;
    char displaced = 0;
    bool repaired = false;
    bool late = false;
    size_t keyIndex = 0;
  };

  struct Revert {
    char typed = 0;
    size_t keyIndex = 0;
  };

  bool active() const { return m_sink && m_layout && !m_tainted; }

  static BPMF::Component ComponentOf(const BPMF& syllable,
                                     BPMF::Component mask) {
    if (mask == BPMF::ConsonantMask) return syllable.consonantComponent();
    if (mask == BPMF::MiddleVowelMask) return syllable.middleVowelComponent();
    return syllable.vowelComponent();
  }

  // Typing over a component after a later one is filled looks like the next
  // syllable starting on a dropped tone key, not like a slip being fixed.
  static bool FilledAfter(const BPMF& syllable, BPMF::Component mask) {
    if (mask == BPMF::VowelMask) return false;
    if (syllable.vowelComponent()) return true;
    return mask == BPMF::ConsonantMask && syllable.middleVowelComponent();
  }

  string labelForKeys(const string& keys) const {
    string label;
    for (char key : keys) {
      if (key == ' ') {
        label += "\xE2\x90\xA3";  // ␣, the first tone
        continue;
      }
      vector<BPMF::Component> components = m_layout->keyToComponents(key);
      for (size_t i = 0; i < components.size(); ++i) {
        if (i) label += "/";
        label += BPMF(components[i]).composedString();
      }
    }
    return label;
  }

  void record(const string& kind, const string& typed, const string& intended,
              const string& typedLabel = string()) {
    TypingRepairKey key;
    key.layout = m_layout->name();
    key.kind = kind;
    key.typed = typed;
    key.intended = intended;
    TypingRepairCount& entry = (*m_sink)[key];
    entry.count++;
    entry.typedLabel = typedLabel.size() ? typedLabel : labelForKeys(typed);
    entry.intendedLabel = labelForKeys(intended);
  }

  // Only a one-key difference counts as a slip; anything larger is the user
  // changing their mind, which says nothing about neighbouring keys.
  void recordSlip(const string& stage, const string& attempt,
                  const string& final, bool attemptMayBeUnfinished) {
    string target = final;
    if (attemptMayBeUnfinished) target = ClosestPrefix(attempt, final);

    const size_t distance = EditDistance(attempt, target);
    if (!distance) return;  // retyped the same keys
    if (distance > 1) {
      // Kept whole: a merged syllable and a change of mind differ only here.
      record(stage + ".rewrite", attempt, target);
      return;
    }

    size_t at = 0;
    while (at < attempt.size() && at < target.size() &&
           attempt[at] == target[at])
      ++at;

    if (attempt.size() == target.size()) {
      // A lone key is one edit away from the start of any other syllable.
      const bool restart = attemptMayBeUnfinished && attempt.size() == 1;
      record(restart ? stage + ".restart" : stage + ".sub",
             string(1, attempt[at]), string(1, target[at]));
    } else if (attempt.size() > target.size()) {
      record(stage + ".extra", string(1, attempt[at]), "");
    } else {
      record(stage + ".missing", "", string(1, target[at]));
    }
  }

  // An abandoned reading may have stopped short, so the keys the user never
  // reached in it are not part of the slip.
  static string ClosestPrefix(const string& attempt, const string& final) {
    size_t bestLength = final.size();
    size_t bestDistance = EditDistance(attempt, final);
    for (size_t length = 0; length < final.size(); ++length) {
      size_t distance = EditDistance(attempt, final.substr(0, length));
      size_t gap = length > attempt.size() ? length - attempt.size()
                                           : attempt.size() - length;
      size_t bestGap = bestLength > attempt.size()
                           ? bestLength - attempt.size()
                           : attempt.size() - bestLength;
      if (distance < bestDistance ||
          (distance == bestDistance && gap < bestGap)) {
        bestDistance = distance;
        bestLength = length;
      }
    }
    return final.substr(0, bestLength);
  }

  static size_t EditDistance(const string& a, const string& b) {
    vector<size_t> row(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
    for (size_t i = 1; i <= a.size(); ++i) {
      size_t diagonal = row[0];
      row[0] = i;
      for (size_t j = 1; j <= b.size(); ++j) {
        size_t above = row[j];
        size_t cost = a[i - 1] == b[j - 1] ? 0 : 1;
        row[j] = min(min(row[j] + 1, row[j - 1] + 1), diagonal + cost);
        diagonal = above;
      }
    }
    return row[b.size()];
  }

  // X, then Y over X, then X over Y is one slip on Y. The key meant instead of
  // Y is whichever lands in its place once the detour leaves the attempt.
  bool revertOverwrite(char key, char displaced) {
    for (size_t i = m_overwrites.size(); i-- > 0;) {
      const Overwrite overwrite = m_overwrites[i];
      if (overwrite.repaired || overwrite.displaced != key ||
          overwrite.typed != displaced)
        continue;

      m_overwrites.erase(m_overwrites.begin() + i);
      m_keys.erase(m_keys.size() - 1);
      m_keys.erase(overwrite.keyIndex, 1);
      for (Overwrite& other : m_overwrites)
        if (other.keyIndex > overwrite.keyIndex) --other.keyIndex;
      for (Revert& other : m_reverts)
        if (other.keyIndex > overwrite.keyIndex) --other.keyIndex;

      Revert revert;
      revert.typed = overwrite.typed;
      revert.keyIndex = overwrite.keyIndex;
      m_reverts.push_back(revert);
      return true;
    }
    return false;
  }

  void flushOverwrites() {
    for (const Overwrite& overwrite : m_overwrites) {
      const string kind =
          overwrite.repaired ? "overwrite.repaired" : "overwrite.kept";
      record(overwrite.late ? kind + ".late" : kind, string(1, overwrite.typed),
             string(1, overwrite.displaced));
    }
    m_overwrites.clear();
    for (const Revert& revert : m_reverts) {
      record("overwrite.reverted", string(1, revert.typed),
             revert.keyIndex < m_keys.size()
                 ? string(1, m_keys[revert.keyIndex])
                 : string());
    }
    m_reverts.clear();
  }

  void resetEpisode() {
    m_keys.clear();
    m_attempt.clear();
    m_stage = kNoAttempt;
    m_overwrites.clear();
    m_reverts.clear();
  }

  TypingRepairCounts* m_sink = 0;
  const BopomofoKeyboardLayout* m_layout = 0;
  bool m_tainted = false;

  string m_keys;  // reading keys typed since the last composed syllable
  string m_attempt;
  Stage m_stage = kNoAttempt;
  vector<Overwrite> m_overwrites;
  vector<Revert> m_reverts;

  string m_lastComposed;
  bool m_lastComposedValid = false;
};

// Kept out of the user phrase database so backups, the Phrase Editor lock and
// the learning fingerprint never see it; deleting the file erases everything.
class TypingRepairStore {
 public:
  explicit TypingRepairStore(const string& path) : m_path(path) {}
  ~TypingRepairStore() { delete m_db; }

  // Clears what it wrote; on failure the counts stay for the next attempt.
  bool flush(TypingRepairCounts* counts) {
    if (counts->empty()) return true;
    if (!open()) return false;
    if (m_db->execute("BEGIN") != SQLITE_OK) return false;

    const long long now = (long long)time(NULL);
    for (TypingRepairCounts::const_iterator iter = counts->begin();
         iter != counts->end(); ++iter) {
      const TypingRepairKey& key = iter->first;
      const TypingRepairCount& value = iter->second;
      // No UPSERT: Windows still links SQLite 3.6.
      bool ok = m_db->execute(
                    "UPDATE typing_repair_stats SET count = count + %lld, "
                    "last_seen = %lld WHERE layout = %Q AND kind = %Q AND "
                    "typed = %Q AND intended = %Q",
                    (long long)value.count, now, key.layout.c_str(),
                    key.kind.c_str(), key.typed.c_str(),
                    key.intended.c_str()) == SQLITE_OK;
      if (ok && !sqlite3_changes(m_db->connection())) {
        ok = m_db->execute(
                 "INSERT INTO typing_repair_stats VALUES(%Q, %Q, %Q, %Q, %Q, "
                 "%Q, %lld, %lld)",
                 key.layout.c_str(), key.kind.c_str(), key.typed.c_str(),
                 key.intended.c_str(), value.typedLabel.c_str(),
                 value.intendedLabel.c_str(), (long long)value.count,
                 now) == SQLITE_OK;
      }
      if (!ok) {
        m_db->execute("ROLLBACK");
        return false;
      }
    }

    if (m_db->execute("COMMIT") != SQLITE_OK) {
      m_db->execute("ROLLBACK");
      return false;
    }
    counts->clear();
    return true;
  }

 protected:
  bool open() {
    if (m_db) return true;
    if (!PrepareTypingLogFile(m_path)) return false;
    m_db = OVSQLiteConnection::Open(m_path);
    if (!m_db) return false;
    m_db->setBusyTimeout(200);
    // kept only once fully set up, so a busy first open is retried in full
    if (!ConfigureTypingLogDatabase(m_db) ||
        m_db->execute("CREATE TABLE IF NOT EXISTS typing_repair_stats (layout, "
                      "kind, typed, intended, typed_label, intended_label, "
                      "count, last_seen)") != SQLITE_OK ||
        m_db->execute("CREATE UNIQUE INDEX IF NOT EXISTS "
                      "typing_repair_stats_key ON typing_repair_stats "
                      "(layout, kind, typed, intended)") != SQLITE_OK) {
      delete m_db;
      m_db = 0;
      return false;
    }
    return true;
  }

  string m_path;
  OVSQLiteConnection* m_db = 0;
};

}  // namespace OpenVanilla

#endif
