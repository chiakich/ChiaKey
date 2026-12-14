// Opt-in, local-only log of committed sentences; unlike the repair log it keeps the text.

#ifndef OVIMMandarinSentenceLog_h
#define OVIMMandarinSentenceLog_h

#ifndef OV_USE_SQLITE
#define OV_USE_SQLITE
#endif

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include "OVIMMandarinTypingLogFile.h"

#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

// dev-install-local.sh passes the commit, so a log row says which engine it saw
#ifndef CHIAKEY_BUILD_COMMIT
#define CHIAKEY_BUILD_COMMIT ""
#endif

namespace OpenVanilla {
using namespace std;

struct SentenceWord {
  vector<string> readings;
  string text;
};

typedef vector<SentenceWord> SentenceWords;

struct SentencePick {
  string kind;  // "candidate" or "completion"
  size_t at = 0;  // the cursor's reading index within the sentence
  size_t rank = 0;
  string text;
};

struct SentenceRecord {
  long long time = 0;
  SentenceWords committed;
  bool hasShown = false;
  SentenceWords shown;
  vector<SentencePick> picks;
};

class SentenceLogTracker {
 public:
  // A null sink switches logging off, e.g. for secure input.
  void setSink(vector<SentenceRecord>* sink) {
    if (sink == m_sink) return;
    reset();
    m_sink = sink;
  }

  // A key handled under secure input: the buffer may now hold protected text,
  // so nothing of it is kept until it is committed or emptied.
  void taint() {
    reset();
    m_tainted = true;
  }

  // onScreen is the composing buffer only; words already shifted out precede it.
  void beforePick(const SentenceWords& onScreen) {
    if (!m_sink || m_tainted || m_record.hasShown) return;
    m_record.shown = m_record.committed;
    m_record.shown.insert(m_record.shown.end(), onScreen.begin(),
                          onScreen.end());
    m_record.hasShown = true;
  }

  void picked(const string& kind, size_t atOnScreen, size_t rank,
              const string& text) {
    if (!m_sink || m_tainted) return;
    SentencePick pick;
    pick.kind = kind;
    pick.at = shiftedReadings() + atOnScreen;
    pick.rank = rank;
    pick.text = text;
    m_record.picks.push_back(pick);
  }

  // The head of a long buffer leaves before the sentence ends.
  void shifted(const SentenceWord& word) {
    if (!m_sink || m_tainted) return;
    m_record.committed.push_back(word);
  }

  void committed(const SentenceWords& onScreen) {
    if (m_tainted || !m_sink) {
      discarded();
      return;
    }
    m_record.committed.insert(m_record.committed.end(), onScreen.begin(),
                              onScreen.end());
    if (!m_record.committed.empty()) {
      m_record.time = (long long)time(NULL);
      m_sink->push_back(m_record);
    }
    reset();
  }

  // Esc, a focus change or a mode switch: what was on screen may never land.
  void discarded() {
    reset();
    m_tainted = false;
  }

 protected:
  size_t shiftedReadings() const {
    size_t count = 0;
    for (const SentenceWord& word : m_record.committed)
      count += word.readings.size();
    return count;
  }

  void reset() { m_record = SentenceRecord(); }

  vector<SentenceRecord>* m_sink = 0;
  SentenceRecord m_record;
  bool m_tainted = false;
};

// A file of its own: deleting it erases everything, and nothing else reads it.
class SentenceLogStore {
 public:
  SentenceLogStore(const string& path, const string& build)
      : m_path(path), m_build(build) {}
  ~SentenceLogStore() { delete m_db; }

  static const long long c_keepSeconds = 90LL * 24 * 60 * 60;

  // Clears what it wrote; on failure the records stay for the next attempt.
  bool flush(vector<SentenceRecord>* records) {
    if (records->empty()) return true;
    if (!open()) return false;
    if (m_db->execute("BEGIN") != SQLITE_OK) return false;

    for (const SentenceRecord& record : *records) {
      const string committed = WordsJSON(record.committed);
      const string shown =
          record.hasShown ? WordsJSON(record.shown) : string();
      const string picks = PicksJSON(record.picks);
      size_t syllables = 0;
      for (const SentenceWord& word : record.committed)
        syllables += word.readings.size();
      bool ok = m_db->execute(
                    "INSERT INTO sentences (time, build, syllables, "
                    "pick_count, committed, shown, picks) VALUES(%lld, %Q, "
                    "%lld, %lld, %Q, %Q, %Q)",
                    record.time, m_build.c_str(), (long long)syllables,
                    (long long)record.picks.size(), committed.c_str(),
                    record.hasShown ? shown.c_str() : NULL,
                    picks.c_str()) == SQLITE_OK;
      if (!ok) {
        m_db->execute("ROLLBACK");
        return false;
      }
    }
    if (m_db->execute("DELETE FROM sentences WHERE time < %lld",
                      (long long)time(NULL) - c_keepSeconds) != SQLITE_OK) {
      m_db->execute("ROLLBACK");
      return false;
    }
    const bool expired = sqlite3_changes(m_db->connection()) > 0;

    if (m_db->execute("COMMIT") != SQLITE_OK) {
      m_db->execute("ROLLBACK");
      return false;
    }
    records->clear();

    // Expired text would otherwise linger in free pages; at most daily, since
    // a flush runs on the input thread.
    const long long now = (long long)time(NULL);
    if ((expired || m_vacuumDue) && now - m_lastVacuum >= 24 * 60 * 60) {
      m_vacuumDue = m_db->execute("VACUUM") != SQLITE_OK;
      m_lastVacuum = now;
    }
    return true;
  }

  static string JSONString(const string& value) {
    string result = "\"";
    for (unsigned char c : value) {
      if (c == '"' || c == '\\') {
        result += '\\';
        result += (char)c;
      } else if (c < 0x20) {
        char escaped[8];
        snprintf(escaped, sizeof(escaped), "\\u%04x", c);
        result += escaped;
      } else {
        result += (char)c;
      }
    }
    return result + "\"";
  }

  static string WordsJSON(const SentenceWords& words) {
    string result = "[";
    for (size_t i = 0; i < words.size(); ++i) {
      if (i) result += ",";
      result += "{\"r\":[";
      for (size_t j = 0; j < words[i].readings.size(); ++j) {
        if (j) result += ",";
        result += JSONString(words[i].readings[j]);
      }
      result += "],\"t\":" + JSONString(words[i].text) + "}";
    }
    return result + "]";
  }

  static string PicksJSON(const vector<SentencePick>& picks) {
    string result = "[";
    for (size_t i = 0; i < picks.size(); ++i) {
      if (i) result += ",";
      result += "{\"kind\":" + JSONString(picks[i].kind) +
                ",\"at\":" + to_string(picks[i].at) +
                ",\"rank\":" + to_string(picks[i].rank) +
                ",\"t\":" + JSONString(picks[i].text) + "}";
    }
    return result + "]";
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
        m_db->execute("CREATE TABLE IF NOT EXISTS sentences (id INTEGER "
                      "PRIMARY KEY, time, build, syllables, pick_count, "
                      "committed, shown, picks)") != SQLITE_OK) {
      delete m_db;
      m_db = 0;
      return false;
    }
    return true;
  }

  string m_path;
  string m_build;
  OVSQLiteConnection* m_db = 0;
  long long m_lastVacuum = 0;
  bool m_vacuumDue = false;
};

}  // namespace OpenVanilla

#endif
