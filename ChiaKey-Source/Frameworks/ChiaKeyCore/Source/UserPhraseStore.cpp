//
// UserPhraseStore.cpp
//

#include "ChiaKeyCore/UserPhraseStore.h"
#include "ChiaKeyCore/EditorLexicon.h"

#if defined(__APPLE__)
#include <OpenVanilla/OpenVanilla.h>
#else
#include "OpenVanilla.h"
#endif

#include "Mandarin.h"
#include "UserPhraseArchive.h"
#include "UserPhrasePrior.h"

#include <sqlite3.h>
#include <time.h>

#if defined(_WIN32)
#include <process.h>
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>

namespace ChiaKey {
namespace {

using Formosa::Mandarin::BPMF;
using OpenVanilla::OVFileHelper;
using OpenVanilla::OVFileTimestamp;
using OpenVanilla::OVPathHelper;

const char kUserDatabaseName[] = "SmartMandarinUserData.db";
const char kEditingLockName[] = "SmartMandarinUserData.editing";
const char kDirtyFlagName[] = "SmartMandarinUserData.dirty";
// keep in sync with kEditingLockTimeout in LanguageModel.h
const long long kEditingLockTimeoutSeconds = 30 * 60;

// qstring (2 bytes per syllable, absolute order) -> "ㄋㄧˇ,ㄏㄠˇ"
std::string ComposedFromQstring(const std::string& qstring) {
  std::string result;
  if (qstring.size() % 2) return result;
  for (std::size_t i = 0; i < qstring.size(); i += 2) {
    if (i) result += ",";
    result += BPMF::FromAbsoluteOrderString(qstring.substr(i, 2)).composedString();
  }
  return result;
}

// "ㄋㄧˇ,ㄏㄠˇ" -> qstring; empty syllables are skipped as the engine does
std::string QstringFromComposed(const std::string& composed) {
  std::string result;
  std::size_t start = 0;
  while (start <= composed.size()) {
    const std::size_t comma = composed.find(',', start);
    const BPMF syllable = BPMF::FromComposedString(composed.substr(
        start, comma == std::string::npos ? std::string::npos : comma - start));
    if (!syllable.isEmpty()) result += syllable.absoluteOrderString();
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return result;
}

const Senshu::UserPhraseArchive::ReadingCodec kReadingCodec = {QstringFromComposed,
                                                               ComposedFromQstring};

std::vector<std::string> CodePoints(const std::string& text) {
  return OpenVanilla::OVUTF8Helper::SplitStringByCodePoint(text);
}

std::string EscapeForLike(const std::string& text) {
  std::string result;
  for (char character : text) {
    if (character == '%' || character == '_' || character == '\\') result += '\\';
    result += character;
  }
  return result;
}

std::string ColumnText(sqlite3_stmt* statement, int column) {
  const unsigned char* text = sqlite3_column_text(statement, column);
  return text ? reinterpret_cast<const char*>(text) : std::string();
}

bool ReadFile(const std::string& path, std::string* contents, unsigned long long limit) {
  std::FILE* stream = OVFileHelper::OpenStream(path, "rb");
  if (!stream) return false;
  contents->clear();
  char buffer[65536];
  std::size_t read = 0;
  bool ok = true;
  while ((read = std::fread(buffer, 1, sizeof(buffer), stream)) > 0) {
    if (contents->size() + read > limit) {
      ok = false;
      break;
    }
    contents->append(buffer, read);
  }
  std::fclose(stream);
  return ok;
}

// another process reading the file must never see half of it
bool WriteFileAtomically(const std::string& path, const std::string& contents) {
  const std::string temporary = path + ".tmp";
  std::FILE* stream = OVFileHelper::OpenStream(temporary, "wb");
  if (!stream) return false;
  const bool written =
      std::fwrite(contents.data(), 1, contents.size(), stream) == contents.size();
  const bool closed = std::fclose(stream) == 0;
  if (!written || !closed) {
    OVPathHelper::RemoveEverythingAtPath(temporary);
    return false;
  }
#if defined(_WIN32)
  return MoveFileExW(OpenVanilla::OVUTF16::FromUTF8(temporary).c_str(),
                     OpenVanilla::OVUTF16::FromUTF8(path).c_str(),
                     MOVEFILE_REPLACE_EXISTING) != 0;
#else
  return std::rename(temporary.c_str(), path.c_str()) == 0;
#endif
}

void RemoveFile(const std::string& path) {
#if defined(_WIN32)
  DeleteFileW(OpenVanilla::OVUTF16::FromUTF8(path).c_str());
#else
  unlink(path.c_str());
#endif
}

// seconds since the last write, or -1 when the file is not there
long long SecondsSinceModified(const std::string& path) {
  const OVFileTimestamp modified = OVPathHelper::TimestampForPath(path);
  // a missing file hands back the zero timestamp
  if (modified.timestamp() == 0 && modified.subtimestamp() == 0) return -1;
  const long long modifiedSeconds = static_cast<long long>(modified.timestamp());
  const long long age = static_cast<long long>(time(nullptr)) - modifiedSeconds;
  return age < 0 ? 0 : age;
}

long CurrentProcessId() {
#if defined(_WIN32)
  return static_cast<long>(_getpid());
#else
  return static_cast<long>(getpid());
#endif
}

bool ProcessIsAlive(long pid) {
#if defined(_WIN32)
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE,
                               static_cast<DWORD>(pid));
  // a process we may not open is still running
  if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
  DWORD code = 0;
  const bool alive = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
  CloseHandle(process);
  return alive;
#else
  return kill(static_cast<pid_t>(pid), 0) == 0 || errno != ESRCH;
#endif
}

// Serializes rewrites of the lock's owner list across processes, as
// ChiaKeyLockEditingOwnerList() does on the mac; the system drops it if the
// holder dies.
class OwnerListGuard {
 public:
  explicit OwnerListGuard(const std::string& lockPath) {
    const std::string path = lockPath + ".lock";
#if defined(_WIN32)
    file_ = CreateFileW(OpenVanilla::OVUTF16::FromUTF8(path).c_str(),
                        GENERIC_READ | GENERIC_WRITE,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                        OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ != INVALID_HANDLE_VALUE) {
      OVERLAPPED overlapped{};
      if (!LockFileEx(file_, LOCKFILE_EXCLUSIVE_LOCK, 0, 1, 0, &overlapped)) {
        CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
      }
    }
#else
    fd_ = open(path.c_str(), O_RDONLY | O_CREAT | O_NOFOLLOW, 0600);
    if (fd_ >= 0 && flock(fd_, LOCK_EX) != 0) {
      close(fd_);
      fd_ = -1;
    }
#endif
  }

  ~OwnerListGuard() {
#if defined(_WIN32)
    if (file_ != INVALID_HANDLE_VALUE) {
      OVERLAPPED overlapped{};
      UnlockFileEx(file_, 0, 1, 0, &overlapped);
      CloseHandle(file_);
    }
#else
    if (fd_ >= 0) {
      flock(fd_, LOCK_UN);
      close(fd_);
    }
#endif
  }

  OwnerListGuard(const OwnerListGuard&) = delete;
  OwnerListGuard& operator=(const OwnerListGuard&) = delete;

 private:
#if defined(_WIN32)
  HANDLE file_ = INVALID_HANDLE_VALUE;
#else
  int fd_ = -1;
#endif
};

// The lock lists one PID per line, so overlapping sessions keep each other's
// claim; a dead PID is dropped whenever the list is rewritten.
std::vector<long> LiveLockOwners(const std::string& lockPath) {
  std::vector<long> owners;
  std::string contents;
  if (!ReadFile(lockPath, &contents, 1 << 20)) return owners;
  std::istringstream lines(contents);
  std::string line;
  while (std::getline(lines, line)) {
    const long pid = std::atol(line.c_str());
    if (pid <= 0 || !ProcessIsAlive(pid)) continue;
    if (std::find(owners.begin(), owners.end(), pid) == owners.end()) owners.push_back(pid);
  }
  return owners;
}

void WriteLockOwners(const std::string& lockPath, const std::vector<long>& owners) {
  std::ostringstream contents;
  for (std::size_t index = 0; index < owners.size(); ++index) {
    if (index) contents << "\n";
    contents << owners[index];
  }
  WriteFileAtomically(lockPath, contents.str());
}

std::string FilterClause(const std::string& filter, std::vector<std::string>* parameters) {
  if (filter.empty()) return std::string();
  std::string clause = "WHERE (current LIKE ? ESCAPE '\\')";
  parameters->push_back("%" + EscapeForLike(filter) + "%");
  // a filter that reads as Bopomofo also matches readings by whole-syllable prefix
  const std::string qstring = QstringFromComposed(filter);
  if (!qstring.empty()) {
    // Absolute-order syllable codes use both ASCII cases; LIKE folds them.
    clause += " OR (substr(qstring, 1, length(?)) = ?)";
    parameters->push_back(qstring);
    parameters->push_back(qstring);
  }
  return clause;
}

std::string OrderClause(UserPhraseOrder order, bool ascending) {
  const std::string direction = ascending ? "ASC" : "DESC";
  switch (order) {
    case UserPhraseOrder::Phrase:
      return "ORDER BY current " + direction + ", rowid " + direction;
    case UserPhraseOrder::Reading:
      return "ORDER BY qstring " + direction + ", rowid " + direction;
    case UserPhraseOrder::Insertion:
    default:
      return "ORDER BY rowid " + direction;
  }
}

class Statement {
 public:
  Statement(sqlite3* database, const std::string& sql) {
    if (database) sqlite3_prepare_v2(database, sql.c_str(), -1, &statement_, nullptr);
  }
  ~Statement() { sqlite3_finalize(statement_); }
  Statement(const Statement&) = delete;
  Statement& operator=(const Statement&) = delete;

  explicit operator bool() const { return statement_ != nullptr; }
  sqlite3_stmt* get() const { return statement_; }
  void bind(int index, const std::string& text) {
    sqlite3_bind_text(statement_, index, text.c_str(), -1, SQLITE_TRANSIENT);
  }
  void bind(int index, long long value) { sqlite3_bind_int64(statement_, index, value); }
  int step() { return sqlite3_step(statement_); }
  void reset() { sqlite3_reset(statement_); }

 private:
  sqlite3_stmt* statement_ = nullptr;
};

}  // namespace

class UserPhraseStore::Impl {
 public:
  ~Impl() {
    endEditingSession();
    if (user) sqlite3_close(user);
  }

  bool open(const std::string& writable, const std::string& lexiconPath,
            const std::string& lexiconPackageRoot, std::string* errorMessage) {
    writablePath = writable;
    const std::string userPath = OVPathHelper::PathCat(writablePath, kUserDatabaseName);
    if (sqlite3_open(userPath.c_str(), &user) != SQLITE_OK) {
      if (errorMessage) {
        *errorMessage = "failed to open " + userPath + ": " +
                        (user ? sqlite3_errmsg(user) : "out of memory");
      }
      return false;
    }
    // an editor, not the key path: waiting a little is better than failing an edit
    sqlite3_busy_timeout(user, 3000);
    // lets the engine keep reading while the editor writes; the mode persists
    sqlite3_exec(user, "PRAGMA journal_mode=WAL", nullptr, nullptr, nullptr);
    createSchema();

    lexiconOwner = EditorLexicon::Open(lexiconPackageRoot, lexiconPath);
    if (lexiconOwner) lexicon = lexiconOwner->connection();
    return true;
  }

  // exactly as the engine creates it: it inserts positionally, so no new columns
  void createSchema() {
    sqlite3_exec(user,
                 "CREATE TABLE IF NOT EXISTS user_unigrams "
                 "(qstring, current, probability, backoff);"
                 "CREATE INDEX IF NOT EXISTS user_unigrams_index ON user_unigrams (qstring);"
                 "CREATE INDEX IF NOT EXISTS user_unigrams_current_index "
                 "ON user_unigrams (current);"
                 "CREATE TABLE IF NOT EXISTS user_bigram_cache "
                 "(qstring, previous, current, probability);"
                 "CREATE INDEX IF NOT EXISTS user_bigram_cache_index "
                 "ON user_bigram_cache (qstring);"
                 "CREATE TABLE IF NOT EXISTS user_candidate_override_cache (qstring, current);"
                 "CREATE INDEX IF NOT EXISTS user_candidate_override_cache_index "
                 "ON user_candidate_override_cache (qstring);"
                 "CREATE TABLE IF NOT EXISTS user_context_override_cache (qstring, current);"
                 "CREATE UNIQUE INDEX IF NOT EXISTS user_context_override_cache_qstring_unique "
                 "ON user_context_override_cache (qstring);"
                 "CREATE TABLE IF NOT EXISTS user_learning_stats "
                 "(store, qstring, selection_count, last_used);"
                 "CREATE UNIQUE INDEX IF NOT EXISTS user_learning_stats_key "
                 "ON user_learning_stats (store, qstring);",
                 nullptr, nullptr, nullptr);
    // the unique keys the engine's incremental saves need, once older
    // duplicates are gone; mirrors LanguageModel::MigrateUserLearningTables()
    static const char* const kDeduplicate[] = {
        "DELETE FROM user_bigram_cache WHERE rowid NOT IN "
        "(SELECT MAX(rowid) FROM user_bigram_cache GROUP BY qstring)",
        "DELETE FROM user_candidate_override_cache WHERE rowid NOT IN "
        "(SELECT MAX(rowid) FROM user_candidate_override_cache GROUP BY qstring)",
        "CREATE UNIQUE INDEX IF NOT EXISTS user_bigram_cache_qstring_unique "
        "ON user_bigram_cache (qstring)",
        "CREATE UNIQUE INDEX IF NOT EXISTS user_candidate_override_cache_qstring_unique "
        "ON user_candidate_override_cache (qstring)",
    };
    for (const char* sql : kDeduplicate) sqlite3_exec(user, sql, nullptr, nullptr, nullptr);
  }

  std::string lockPath() const { return OVPathHelper::PathCat(writablePath, kEditingLockName); }

  void beginEditingSession() {
    if (sessionActive) return;
    sessionActive = true;
    OwnerListGuard guard(lockPath());
    std::vector<long> owners;
    const long long age = SecondsSinceModified(lockPath());
    if (age >= 0 && age < kEditingLockTimeoutSeconds) owners = LiveLockOwners(lockPath());
    const long me = CurrentProcessId();
    if (std::find(owners.begin(), owners.end(), me) == owners.end()) owners.push_back(me);
    WriteLockOwners(lockPath(), owners);
  }

  void refreshEditingSession() {
    if (!sessionActive) return;
    OwnerListGuard guard(lockPath());
    std::vector<long> owners = LiveLockOwners(lockPath());
    const long me = CurrentProcessId();
    if (std::find(owners.begin(), owners.end(), me) == owners.end()) owners.push_back(me);
    // rewriting it is what advances the time the engine looks at
    WriteLockOwners(lockPath(), owners);
  }

  void endEditingSession() {
    if (!sessionActive) return;
    sessionActive = false;
    OwnerListGuard guard(lockPath());
    std::vector<long> owners = LiveLockOwners(lockPath());
    owners.erase(std::remove(owners.begin(), owners.end(), CurrentProcessId()), owners.end());
    // another live editor keeps the engine suspended
    if (owners.empty()) {
      RemoveFile(lockPath());
    } else {
      WriteLockOwners(lockPath(), owners);
    }
  }

  void markDirty() {
    std::ostringstream stamp;
    stamp << CurrentProcessId() << " " << ++dirtyGeneration;
    WriteFileAtomically(OVPathHelper::PathCat(writablePath, kDirtyFlagName), stamp.str());
  }

  // the engine's value, so a phrase scores the same wherever it was added
  double userPhrasePrior() {
    if (userPhrasePriorProbability == 0.0)
      userPhrasePriorProbability = Senshu::UserPhrasePriorProbability(lexicon, "unigrams");
    return userPhrasePriorProbability;
  }

  bool insert(const std::string& phrase, const std::string& qstring) {
    Statement statement(user,
                        "INSERT INTO user_unigrams (qstring, current, probability, backoff) "
                        "VALUES (?, ?, ?, 0.0)");
    if (!statement) return false;
    statement.bind(1, qstring);
    statement.bind(2, phrase);
    sqlite3_bind_double(statement.get(), 3, userPhrasePrior());
    return statement.step() == SQLITE_DONE;
  }

  std::vector<std::string> readingsForCharacter(const std::string& character) const {
    std::vector<std::string> result;
    std::set<std::string> seen;
    const auto take = [&](const std::string& qstring) {
      const std::string composed = ComposedFromQstring(qstring);
      if (!composed.empty() && seen.insert(composed).second) result.push_back(composed);
    };
    if (lexicon) {
      Statement unigrams(lexicon,
                         "SELECT qstring FROM unigrams WHERE current = ? "
                         "ORDER BY probability DESC");
      if (unigrams) {
        unigrams.bind(1, character);
        while (unigrams.step() == SQLITE_ROW) {
          const std::string qstring = ColumnText(unigrams.get(), 0);
          // special entries such as "xxx#" markers
          if (!qstring.empty() && qstring.back() == '#') continue;
          take(qstring);
        }
      }
      // rare characters missing from unigrams are in the Bopomofo table
      if (result.empty()) {
        Statement table(lexicon, "SELECT key FROM 'Mandarin-bpmf-cin' WHERE value = ?");
        if (table) {
          table.bind(1, character);
          while (table.step() == SQLITE_ROW) take(ColumnText(table.get(), 0));
        }
      }
    }
    if (result.empty()) result.push_back("ㄅ");
    return result;
  }

  std::string defaultReading(const std::string& phrase) const {
    std::string reading;
    for (const std::string& character : CodePoints(phrase)) {
      if (!reading.empty()) reading += ",";
      reading += readingsForCharacter(character).front();
    }
    return reading;
  }

  bool execute(const char* sql) const {
    return sqlite3_exec(user, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
  }

  std::string writablePath;
  sqlite3* user = nullptr;
  // holds a package's in-use lock for as long as the store reads it
  std::unique_ptr<EditorLexicon> lexiconOwner;
  // lexiconOwner's connection; null when no lexicon opened
  sqlite3* lexicon = nullptr;
  double userPhrasePriorProbability = 0.0;
  bool sessionActive = false;
  unsigned long long dirtyGeneration = 0;
};

std::unique_ptr<UserPhraseStore> UserPhraseStore::Open(const std::string& writablePath,
                                                       const std::string& lexiconDatabasePath,
                                                       const std::string& lexiconPackageRoot,
                                                       std::string* errorMessage) {
  std::unique_ptr<Impl> impl(new Impl);
  if (!impl->open(writablePath, lexiconDatabasePath, lexiconPackageRoot, errorMessage))
    return nullptr;
  return std::unique_ptr<UserPhraseStore>(new UserPhraseStore(std::move(impl)));
}

UserPhraseStore::UserPhraseStore(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

UserPhraseStore::~UserPhraseStore() {}

void UserPhraseStore::beginEditingSession() { impl_->beginEditingSession(); }
void UserPhraseStore::refreshEditingSession() { impl_->refreshEditingSession(); }
void UserPhraseStore::endEditingSession() { impl_->endEditingSession(); }

std::size_t UserPhraseStore::count(const std::string& filter) const {
  std::vector<std::string> parameters;
  Statement statement(impl_->user,
                      "SELECT COUNT(*) FROM user_unigrams " + FilterClause(filter, &parameters));
  if (!statement) return 0;
  for (std::size_t index = 0; index < parameters.size(); ++index) {
    statement.bind(static_cast<int>(index) + 1, parameters[index]);
  }
  return statement.step() == SQLITE_ROW
             ? static_cast<std::size_t>(sqlite3_column_int64(statement.get(), 0))
             : 0;
}

std::vector<UserPhrase> UserPhraseStore::phrases(const std::string& filter,
                                                 UserPhraseOrder order, bool ascending,
                                                 std::size_t offset,
                                                 std::size_t limit) const {
  std::vector<UserPhrase> result;
  std::vector<std::string> parameters;
  Statement statement(impl_->user, "SELECT rowid, qstring, current FROM user_unigrams " +
                                       FilterClause(filter, &parameters) + " " +
                                       OrderClause(order, ascending) + " LIMIT ? OFFSET ?");
  if (!statement) return result;
  int index = 1;
  for (const std::string& parameter : parameters) statement.bind(index++, parameter);
  statement.bind(index++, static_cast<long long>(limit));
  statement.bind(index++, static_cast<long long>(offset));
  while (statement.step() == SQLITE_ROW) {
    UserPhrase phrase;
    phrase.rowid = sqlite3_column_int64(statement.get(), 0);
    phrase.reading = ComposedFromQstring(ColumnText(statement.get(), 1));
    phrase.phrase = ColumnText(statement.get(), 2);
    result.push_back(phrase);
  }
  return result;
}

bool UserPhraseStore::contains(const std::string& phrase) const {
  Statement statement(impl_->user, "SELECT 1 FROM user_unigrams WHERE current = ? LIMIT 1");
  if (!statement) return false;
  statement.bind(1, phrase);
  return statement.step() == SQLITE_ROW;
}

bool UserPhraseStore::add(const std::string& phrase, const std::string& reading,
                          UserPhrase* added) {
  if (phrase.empty()) return false;
  const std::string composed = reading.empty() ? impl_->defaultReading(phrase) : reading;
  const std::string qstring = QstringFromComposed(composed);
  if (qstring.empty() || qstring.size() / 2 != CodePoints(phrase).size()) return false;
  if (!impl_->insert(phrase, qstring)) return false;
  if (added) {
    added->rowid = sqlite3_last_insert_rowid(impl_->user);
    added->phrase = phrase;
    added->reading = ComposedFromQstring(qstring);
  }
  impl_->markDirty();
  return true;
}

bool UserPhraseStore::setPhrase(long long rowid, const std::string& phrase) {
  return setPhraseAndReading(rowid, phrase, impl_->defaultReading(phrase));
}

bool UserPhraseStore::setPhraseAndReading(long long rowid, const std::string& phrase,
                                         const std::string& reading) {
  if (phrase.empty()) return false;
  const std::string qstring = QstringFromComposed(reading);
  if (qstring.empty() || qstring.size() / 2 != CodePoints(phrase).size()) return false;
  Statement statement(impl_->user,
                      "UPDATE user_unigrams SET qstring = ?, current = ? WHERE rowid = ?");
  if (!statement) return false;
  statement.bind(1, qstring);
  statement.bind(2, phrase);
  statement.bind(3, rowid);
  const bool ok = statement.step() == SQLITE_DONE && sqlite3_changes(impl_->user) == 1;
  if (ok) impl_->markDirty();
  return ok;
}

bool UserPhraseStore::setReading(long long rowid, const std::string& reading) {
  const std::string qstring = QstringFromComposed(reading);
  if (qstring.empty()) return false;
  {
    Statement current(impl_->user, "SELECT current FROM user_unigrams WHERE rowid = ?");
    if (!current) return false;
    current.bind(1, rowid);
    if (current.step() != SQLITE_ROW ||
        qstring.size() / 2 != CodePoints(ColumnText(current.get(), 0)).size()) {
      return false;
    }
  }
  Statement statement(impl_->user, "UPDATE user_unigrams SET qstring = ? WHERE rowid = ?");
  if (!statement) return false;
  statement.bind(1, qstring);
  statement.bind(2, rowid);
  const bool ok = statement.step() == SQLITE_DONE;
  impl_->markDirty();
  return ok;
}

bool UserPhraseStore::remove(const std::vector<long long>& rowids) {
  if (rowids.empty()) return true;
  Statement statement(impl_->user, "DELETE FROM user_unigrams WHERE rowid = ?");
  if (!statement || !impl_->execute("BEGIN")) return false;
  for (long long rowid : rowids) {
    statement.reset();
    statement.bind(1, rowid);
    statement.step();
  }
  const bool ok = impl_->execute("COMMIT");
  if (!ok) impl_->execute("ROLLBACK");
  impl_->markDirty();
  return ok;
}

std::vector<std::string> UserPhraseStore::readingsForCharacter(
    const std::string& character) const {
  return impl_->readingsForCharacter(character);
}

bool UserPhraseStore::exportTo(const std::string& path) const {
  std::string contents;
  return Senshu::UserPhraseArchive::Export(
             impl_->user, kReadingCodec,
             OpenVanilla::OVDirectoryHelper::GenerateTempFilename(), &contents) &&
         WriteFileAtomically(path, contents);
}

bool UserPhraseStore::importFrom(const std::string& path, bool* learningDataRestored) {
  if (learningDataRestored) *learningDataRestored = false;
  Senshu::UserPhraseArchive::ImportOptions options;
  options.codec = kReadingCodec;
  options.temporaryPath = OpenVanilla::OVDirectoryHelper::GenerateTempFilename();
  options.userPhrasePrior = [this] { return impl_->userPhrasePrior(); };
  const Senshu::UserPhraseArchive::ImportResult result =
      Senshu::UserPhraseArchive::ImportFile(impl_->user, path, options);
  if (!result.imported) return false;
  impl_->markDirty();
  if (learningDataRestored) *learningDataRestored = result.learningRestored;
  return true;
}

}  // namespace ChiaKey
