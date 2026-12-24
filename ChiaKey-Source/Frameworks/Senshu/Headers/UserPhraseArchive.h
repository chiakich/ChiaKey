/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#ifndef Senshu_UserPhraseArchive_h
#define Senshu_UserPhraseArchive_h

// Reading and writing MJSR 1.0.0 user phrase files, shared by the CLI and both
// phrase editors. Header-only and on plain sqlite3 for the same reason as
// LearningCacheTables.h.

#include <sqlite3.h>

#include <cstdio>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#if defined(_WIN32)
#include <exception>
#include <filesystem>
#include <fstream>
#include <system_error>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "ExportCipher.h"
#include "LearningCacheTables.h"
#include "UserPhrasePrior.h"

// The file is read whole and copied several times over, so both sizes are
// bounded. Generous on purpose: a phrase line is 45-90 bytes, so a million of
// them already comes to 60 MB. Overridable for the tests.
#ifndef SENSHU_MAX_IMPORT_FILE_SIZE
#define SENSHU_MAX_IMPORT_FILE_SIZE (256ULL * 1024 * 1024)
#endif
#ifndef SENSHU_MAX_LEARNING_BLOB_SIZE
#define SENSHU_MAX_LEARNING_BLOB_SIZE (96UL * 1024 * 1024)
#endif

namespace Senshu {

class UserPhraseArchive {
 public:
  // Between "ㄋㄧˇ,ㄏㄠˇ" and the two-bytes-per-syllable key the database uses.
  struct ReadingCodec {
    std::string (*toQstring)(const std::string& reading);
    std::string (*toReading)(const std::string& qstring);
  };

  struct ImportOptions {
    ReadingCodec codec;
    // Where the learning block is unpacked; removed again afterwards.
    std::string temporaryPath;
    // Asked only when a phrase carries a weight to be replaced.
    std::function<double()> userPhrasePrior;
    // For a file from another input method: phrases get a hand-added one's
    // weight, and learning data merges instead of replacing.
    bool foreign = false;
  };

  struct ImportResult {
    bool imported = false;
    // False when the file's learning data was refused, damaged or not
    // restored; a block encrypted with a key that is not ours is no failure.
    bool learningRestored = false;
    // For a foreign file, the qstrings each learning table gained.
    std::map<std::string, std::set<std::string>> addedKeys;
    std::string error;
  };

  // Regular files within the size limit only.
  static bool ReadFile(const std::string& path, std::string* contents,
                       std::string* error) {
    contents->clear();
    error->clear();
#if defined(_WIN32)
    try {
      const std::filesystem::path file = std::filesystem::u8path(path);
      std::error_code code;
      if (!std::filesystem::is_regular_file(file, code)) {
        *error = "not a regular file";
        return false;
      }
      std::ifstream stream(file, std::ios::binary);
      if (!stream) {
        *error = "cannot be opened";
        return false;
      }
      std::vector<char> buffer(65536);
      while (stream.read(buffer.data(), (std::streamsize)buffer.size()),
             stream.gcount() > 0) {
        if (contents->size() + (size_t)stream.gcount() >
            SENSHU_MAX_IMPORT_FILE_SIZE) {
          contents->clear();
          *error = "over the size limit";
          return false;
        }
        contents->append(buffer.data(), (size_t)stream.gcount());
      }
      if (stream.bad()) {
        contents->clear();
        *error = "could not be read to the end";
        return false;
      }
      return true;
    } catch (const std::exception& exception) {
      *error = exception.what();
      return false;
    }
#else
    // fstat() the descriptor that is read, so the file cannot be swapped
    // between the checks and the read. O_NONBLOCK: a FIFO must not hang us.
    const int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
      *error = "cannot be opened";
      return false;
    }
    struct stat info;
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode)) {
      *error = "not a regular file";
    } else if ((unsigned long long)info.st_size > SENSHU_MAX_IMPORT_FILE_SIZE) {
      *error = "over the size limit";
    } else {
      contents->resize((size_t)info.st_size);
      size_t offset = 0;
      while (offset < contents->size()) {
        const ssize_t count =
            read(fd, &(*contents)[offset], contents->size() - offset);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) break;
        offset += (size_t)count;
      }
      // A file that shrank under us would import as if it were the whole.
      if (offset != contents->size()) *error = "could not be read to the end";
    }
    close(fd);
    if (error->empty()) return true;
    contents->clear();
    return false;
#endif
  }

  static ImportResult ImportFile(sqlite3* db, const std::string& path,
                                 const ImportOptions& options) {
    ImportResult result;
    const TemporaryFile temporary(options.temporaryPath);
    std::string contents;
    if (!ReadFile(path, &contents, &result.error)) return result;
    return Import(db, contents, options);
  }

  // The whole file as text. `temporaryPath` is where the learning block is
  // built; removed again afterwards. False rather than a file without that
  // block, which would take the place of a complete backup.
  static bool Export(sqlite3* db, const ReadingCodec& codec,
                     const std::string& temporaryPath, std::string* out) {
    const TemporaryFile temporary(temporaryPath);
    *out = "MJSR version 1.0.0\n";
    {
      Statement select(
          db, "SELECT qstring, current, probability, backoff FROM user_unigrams");
      if (!select) return false;
      int status;
      while ((status = select.step()) == SQLITE_ROW) {
        const std::string qstring = select.text(0);
        const std::string current = select.text(1);
        const std::string probability = select.text(2);
        const std::string backoff = select.text(3);
        // Older importers reject a whole file over one byte that is not UTF-8.
        std::vector<unsigned int> codePoints;
        if (current.empty() || !DecodeUTF8(current, &codePoints)) continue;
        if (qstring.find("punctuation") != std::string::npos ||
            qstring.find("passthru") != std::string::npos)
          continue;
        *out += current + "\t" + codec.toReading(qstring) + "\t" +
                (probability.empty() ? "-1.0" : probability) + "\t" +
                (backoff.empty() ? "0.0" : backoff) + "\n";
      }
      // A backup cut short by a read error must not pass for a whole one.
      if (status != SQLITE_DONE) return false;
    }

    std::string block;
    if (!BuildLearningBlock(db, temporaryPath, &block)) return false;
    *out +=
        "\n# What follows is the \"Automatic Learning\" database, do not "
        "remove this\n<database>";
    AppendHex(block, out);
    *out += "\n</database>\n";
    return true;
  }

 private:
  // The caller may have created the file along with its name, so it goes on
  // every way out.
  class TemporaryFile {
   public:
    explicit TemporaryFile(const std::string& path) : m_path(path) {}
    ~TemporaryFile() {
      if (m_path.empty()) return;
#if defined(_WIN32)
      std::error_code ignored;
      std::filesystem::remove(std::filesystem::u8path(m_path), ignored);
#else
      unlink(m_path.c_str());
#endif
    }
    TemporaryFile(const TemporaryFile&) = delete;
    TemporaryFile& operator=(const TemporaryFile&) = delete;

   private:
    const std::string m_path;
  };

  class Statement {
   public:
    Statement(sqlite3* db, const std::string& sql) : m_statement(NULL) {
      if (sqlite3_prepare_v2(db, sql.c_str(), -1, &m_statement, NULL) !=
          SQLITE_OK)
        m_statement = NULL;
    }
    ~Statement() { sqlite3_finalize(m_statement); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    explicit operator bool() const { return m_statement != NULL; }
    int step() { return sqlite3_step(m_statement); }
    void reset() { sqlite3_reset(m_statement); }
    void bind(int index, const std::string& text) {
      sqlite3_bind_text(m_statement, index, text.data(), (int)text.size(),
                        SQLITE_TRANSIENT);
    }
    std::string text(int column) {
      const unsigned char* value = sqlite3_column_text(m_statement, column);
      return value ? (const char*)value : std::string();
    }

   private:
    sqlite3_stmt* m_statement;
  };

  class LineReader {
   public:
    explicit LineReader(const std::string& text) : m_text(text), m_at(0) {}
    // Any of \n, \r\n and \r ends a line.
    bool next(std::string* line) {
      if (m_at >= m_text.size()) return false;
      size_t end = m_text.find_first_of("\r\n", m_at);
      if (end == std::string::npos) end = m_text.size();
      line->assign(m_text, m_at, end - m_at);
      m_at = end + 1;
      if (end + 1 < m_text.size() && m_text[end] == '\r' &&
          m_text[end + 1] == '\n')
        ++m_at;
      return true;
    }

   private:
    const std::string& m_text;
    size_t m_at;
  };

  struct Entry {
    std::string phrase;
    std::string qstring;
    std::string probability;
    std::string backoff;
  };

  static ImportResult Import(sqlite3* db, const std::string& contents,
                             const ImportOptions& options) {
    ImportResult result;
    LineReader lines(contents);
    std::string line;
    if (!lines.next(&line) || !ContainsNoCase(line, "mjsr version 1.0.0")) {
      result.error = "not an MJSR 1.0.0 file";
      return result;
    }

    bool sawBlock = false;
    if (!ImportPhrases(db, &lines, options, &sawBlock, &result.error))
      return result;
    result.imported = true;

    // Backups made before the p99 prior carry the old placeholder weights.
    if (options.userPhrasePrior &&
        UserPhrasePriorsNeedMigration(db, "user_unigrams"))
      MigrateUserPhrasePriors(db, "user_unigrams", options.userPhrasePrior());

    result.learningRestored =
        !sawBlock || ImportLearningBlock(db, &lines, options, &result);
    return result;
  }

  static bool Execute(sqlite3* db, const std::string& sql) {
    return sqlite3_exec(db, sql.c_str(), NULL, NULL, NULL) == SQLITE_OK;
  }

  static bool Attach(sqlite3* db, const std::string& path) {
    // No KEY: macOS's libsqlite3 has a codec, so passing one really encrypts
    // the file, and no importer can read that back.
    char* sql = sqlite3_mprintf("ATTACH DATABASE %Q AS export", path.c_str());
    const bool ok = sql && Execute(db, sql);
    sqlite3_free(sql);
    return ok;
  }

  static bool TableExists(sqlite3* db, const std::string& schema,
                          const std::string& table) {
    Statement statement(db, "SELECT COUNT(*) FROM " + schema +
                                ".sqlite_master WHERE type = 'table' AND "
                                "name = '" +
                                table + "'");
    return statement && statement.step() == SQLITE_ROW &&
           statement.text(0) != "0";
  }

  // `pattern` in lower case.
  static bool ContainsNoCase(const std::string& text,
                             const std::string& pattern) {
    std::string lower(text);
    for (char& c : lower)
      if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
    return lower.find(pattern) != std::string::npos;
  }

  // False for anything that is not well-formed UTF-8, embedded NULs included.
  static bool DecodeUTF8(const std::string& text,
                         std::vector<unsigned int>* codePoints) {
    codePoints->clear();
    for (size_t i = 0; i < text.size();) {
      const unsigned char lead = (unsigned char)text[i];
      size_t length = 1;
      unsigned int value = lead;
      unsigned int smallest = 1;
      if (lead >= 0xf0 && lead < 0xf8) {
        length = 4;
        value = lead & 0x07;
        smallest = 0x10000;
      } else if (lead >= 0xe0 && lead < 0xf0) {
        length = 3;
        value = lead & 0x0f;
        smallest = 0x800;
      } else if (lead >= 0xc0 && lead < 0xe0) {
        length = 2;
        value = lead & 0x1f;
        smallest = 0x80;
      } else if (lead >= 0x80) {
        return false;
      }
      if (i + length > text.size()) return false;
      for (size_t j = 1; j < length; ++j) {
        const unsigned char next = (unsigned char)text[i + j];
        if ((next & 0xc0) != 0x80) return false;
        value = (value << 6) | (next & 0x3f);
      }
      if (value < smallest || value > 0x10ffff ||
          (value >= 0xd800 && value < 0xe000))
        return false;
      codePoints->push_back(value);
      i += length;
    }
    return true;
  }

  // Joins the character before it: combining marks, variation selectors,
  // emoji modifiers.
  static bool IsExtender(unsigned int c) {
    return (c >= 0x0300 && c <= 0x036f) || (c >= 0x1ab0 && c <= 0x1aff) ||
           (c >= 0x1dc0 && c <= 0x1dff) || (c >= 0x20d0 && c <= 0x20ff) ||
           (c >= 0x302a && c <= 0x302f) || c == 0x3099 || c == 0x309a ||
           (c >= 0xfe00 && c <= 0xfe0f) || (c >= 0xfe20 && c <= 0xfe2f) ||
           c == 0xff9e || c == 0xff9f ||
           (c >= 0x1f3fb && c <= 0x1f3ff) || (c >= 0xe0020 && c <= 0xe007f) ||
           (c >= 0xe0100 && c <= 0xe01ef);
  }

  static size_t VisibleCharacterCount(
      const std::vector<unsigned int>& codePoints) {
    const unsigned int kJoiner = 0x200d;
    size_t count = 0;
    bool flagOpen = false;
    for (size_t i = 0; i < codePoints.size(); ++i) {
      const unsigned int c = codePoints[i];
      const bool regional = c >= 0x1f1e6 && c <= 0x1f1ff;
      const bool joined =
          i && (IsExtender(c) || c == kJoiner ||
                codePoints[i - 1] == kJoiner || (regional && flagOpen));
      flagOpen = regional && !flagOpen;
      if (!joined) ++count;
    }
    return count;
  }

  static bool IsSpace(unsigned int c, bool wide) {
    if (c == ' ' || c == '\t') return true;
    return wide && (c == 0xa0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200a) ||
                    c == 0x202f || c == 0x205f || c == 0x3000);
  }

  // The runs between spaces; `wide` counts full-width and other Unicode ones.
  static std::vector<std::string> SplitBySpaces(const std::string& line,
                                                bool wide) {
    std::vector<std::string> fields;
    std::string field;
    for (size_t i = 0; i < line.size();) {
      size_t length = 1;
      while (i + length < line.size() &&
             ((unsigned char)line[i + length] & 0xc0) == 0x80)
        ++length;
      const std::string character = line.substr(i, length);
      std::vector<unsigned int> codePoint;
      if (DecodeUTF8(character, &codePoint) && IsSpace(codePoint[0], wide)) {
        if (!field.empty()) fields.push_back(field);
        field.clear();
      } else {
        field += character;
      }
      i += length;
    }
    if (!field.empty()) fields.push_back(field);
    return fields;
  }

  // Exactly as Export() writes a line, so a phrase may hold spaces. Empty when
  // it is not in that form.
  static std::vector<std::string> SplitExportedLine(const std::string& line) {
    std::vector<std::string> fields;
    size_t start = 0;
    while (true) {
      const size_t tab = line.find('\t', start);
      fields.push_back(line.substr(
          start, tab == std::string::npos ? std::string::npos : tab - start));
      if (tab == std::string::npos) break;
      start = tab + 1;
    }
    for (size_t i = 0; i < fields.size(); ++i) {
      if (fields[i].empty() ||
          (i && fields[i].find(' ') != std::string::npos))
        return std::vector<std::string>();
    }
    return fields;
  }

  static bool EntryFromFields(const std::vector<std::string>& fields,
                              const ReadingCodec& codec, Entry* entry) {
    if (fields.size() < 2) return false;
    entry->phrase = fields[0];
    entry->qstring = codec.toQstring(fields[1]);
    const size_t syllables = entry->qstring.size() / 2;
    std::vector<unsigned int> codePoints;
    // The reading has to cover the phrase character for character. The mac
    // editor counts a variation selector with its character and the Windows
    // one does not; files from both are around.
    if (!syllables || !DecodeUTF8(entry->phrase, &codePoints) ||
        (syllables != codePoints.size() &&
         syllables != VisibleCharacterCount(codePoints)))
      return false;
    entry->probability = fields.size() > 2 ? fields[2] : "-1.0";
    entry->backoff = fields.size() > 3 ? fields[3] : "0.0";
    return true;
  }

  static bool ParseEntry(const std::string& line, const ReadingCodec& codec,
                         Entry* entry) {
    if (EntryFromFields(SplitExportedLine(line), codec, entry)) return true;
    // A phrase may itself start with '#', but only an exported line that
    // parses is taken for one; every other '#' line is a comment.
    if (line[0] == '#') return false;
    return EntryFromFields(SplitBySpaces(line, false), codec, entry) ||
           EntryFromFields(SplitBySpaces(line, true), codec, entry);
  }

  // All or nothing. Stops after the <database> line, if there is one.
  static bool ImportPhrases(sqlite3* db, LineReader* lines,
                            const ImportOptions& options, bool* sawBlock,
                            std::string* error) {
    if (!Execute(db, "BEGIN")) {
      *error = sqlite3_errmsg(db);
      return false;
    }
    bool ok = InsertPhrases(db, lines, options, sawBlock, error);
    if (ok && !Execute(db, "COMMIT")) {
      *error = sqlite3_errmsg(db);
      ok = false;
    }
    if (!ok) Execute(db, "ROLLBACK");
    return ok;
  }

  // Split out so its statements are finalized before the transaction ends.
  static bool InsertPhrases(sqlite3* db, LineReader* lines,
                            const ImportOptions& options, bool* sawBlock,
                            std::string* error) {
    Statement exists(db,
                     "SELECT 1 FROM user_unigrams WHERE qstring = ? AND "
                     "current = ? LIMIT 1");
    Statement insert(db, "INSERT INTO user_unigrams VALUES (?, ?, ?, ?)");
    if (!exists || !insert) {
      *error = sqlite3_errmsg(db);
      return false;
    }

    size_t entries = 0;
    size_t undecodable = 0;
    std::string line;
    std::vector<unsigned int> codePoints;
    while (lines->next(&line)) {
      if (line.empty()) continue;
      if (line[0] != '#') {
        if (ContainsNoCase(line, "<database>")) {
          *sawBlock = true;
          break;
        }
        if (!DecodeUTF8(line, &codePoints)) ++undecodable;
      }

      Entry entry;
      if (!ParseEntry(line, options.codec, &entry)) continue;
      ++entries;

      exists.reset();
      exists.bind(1, entry.qstring);
      exists.bind(2, entry.phrase);
      const int found = exists.step();
      exists.reset();
      if (found == SQLITE_ROW) continue;

      insert.reset();
      insert.bind(1, entry.qstring);
      insert.bind(2, entry.phrase);
      // A foreign file's weights were estimated against another lexicon; left
      // alone, a phrase added on purpose can land too low ever to win.
      insert.bind(3, options.foreign ? "-1.0" : entry.probability);
      insert.bind(4, options.foreign ? "0.0" : entry.backoff);
      if (found != SQLITE_DONE || insert.step() != SQLITE_DONE) {
        *error = sqlite3_errmsg(db);
        return false;
      }
    }

    if (undecodable && !entries && !*sawBlock) {
      *error = "not UTF-8 text";
      return false;
    }
    return true;
  }

  static bool ImportLearningBlock(sqlite3* db, LineReader* lines,
                                  const ImportOptions& options,
                                  ImportResult* result) {
    std::string block;
    int pending = -1;
    bool closed = false;
    std::string line;
    while (lines->next(&line)) {
      if (ContainsNoCase(line, "</database>")) {
        closed = true;
        break;
      }
      // Before decoding, so one huge line is never held whole either.
      if (block.size() + line.size() / 2 > SENSHU_MAX_LEARNING_BLOB_SIZE) {
        result->error = "learning data over the size limit";
        return false;
      }
      for (char c : line) {
        const int nibble = Nibble(c);
        if (nibble < 0) continue;
        if (pending < 0) {
          pending = nibble;
        } else {
          block += (char)((pending << 4) | nibble);
          pending = -1;
        }
      }
    }
    // Every exporter closes the block, so without the tag the file was cut
    // short, and restoring half a database empties the tables it replaces.
    if (!closed) {
      result->error = "learning data cut short";
      return false;
    }

    // Yahoo! KeyKey's blocks are encrypted and ours are not. One that is
    // neither costs the learning data, not the phrases already imported.
    if (!DecryptExportDatabase(block)) {
      // 512 is SQLite's smallest page: anything else has lost bytes.
      if (block.size() % 512 == 0) return true;
      result->error = "learning data damaged";
      return false;
    }

    const std::string& path = options.temporaryPath;
    bool ok = !path.empty() && WriteTemporary(path, block);
    if (ok && !IsIntact(path)) {
      result->error = "learning data damaged";
      ok = false;
    }
    if (ok) ok = RestoreLearningTables(db, path, options.foreign, result);
    return ok;
  }

  // SQLite reads the missing pages of a truncated file as empty ones, so a
  // damaged block could otherwise replace good learning data without an error.
  static bool IsIntact(const std::string& path) {
    sqlite3* db = NULL;
    bool ok = sqlite3_open(path.c_str(), &db) == SQLITE_OK;
    if (ok) {
      Statement check(db, "PRAGMA integrity_check(1)");
      ok = check && check.step() == SQLITE_ROW && check.text(0) == "ok";
    }
    sqlite3_close(db);
    return ok;
  }

  // All or nothing, so a failure part way cannot leave the tables emptied.
  static bool RestoreLearningTables(sqlite3* db, const std::string& path,
                                    bool merge, ImportResult* result) {
    if (!Attach(db, path)) {
      result->error = sqlite3_errmsg(db);
      return false;
    }
    bool ok = Execute(db, "BEGIN");
    for (size_t i = 0; ok && i < kLearningCacheTableCount; ++i)
      ok = RestoreLearningTable(db, kLearningCacheTables[i], merge, result);
    if (ok) ok = Execute(db, "COMMIT");
    if (!ok) {
      result->error = sqlite3_errmsg(db);
      result->addedKeys.clear();
      Execute(db, "ROLLBACK");
    }
    Execute(db, "DETACH DATABASE export");
    return ok;
  }

  static bool RestoreLearningTable(sqlite3* db, const LearningCacheTable& table,
                                   bool merge, ImportResult* result) {
    const std::string name = table.name;
    const std::string columns = table.columns;
    // An older or foreign file has nothing for the newer stores; keep what is
    // here.
    if (!TableExists(db, "export", name)) return true;
    if (!TableExists(db, "main", name)) {
      if (!Execute(db, "CREATE TABLE " + name + " (" + columns + ")"))
        return false;
      // Just created, so no duplicates for the unique key to trip over.
      Execute(db, table.uniqueIndex);
    }

    if (merge) {
      Statement added(db, "SELECT qstring FROM export." + name +
                              " EXCEPT SELECT qstring FROM main." + name);
      std::set<std::string>& keys = result->addedKeys[name];
      while (added && added.step() == SQLITE_ROW) keys.insert(added.text(0));
    } else if (!Execute(db, "DELETE FROM main." + name)) {
      return false;
    }

    // Our own backup is a snapshot and replaces the table. A foreign file
    // merges, and what the user trained here wins. Either way a block may
    // repeat a key that is unique here.
    return Execute(db, std::string("INSERT OR ") +
                           (merge ? "IGNORE" : "REPLACE") + " INTO main." +
                           name + " (" + columns + ") SELECT " + columns +
                           " FROM export." + name);
  }

  static bool BuildLearningBlock(sqlite3* db, const std::string& path,
                                 std::string* block) {
    if (path.empty()) return false;
    bool ok = Attach(db, path);
    if (ok) {
      for (size_t i = 0; ok && i < kLearningCacheTableCount; ++i) {
        const std::string name = kLearningCacheTables[i].name;
        const std::string columns = kLearningCacheTables[i].columns;
        ok = Execute(db, "CREATE TABLE export." + name + " (" + columns + ")");
        // A database predating the table exports it empty, which is what it
        // holds. One that cannot be read is left out: an empty table would
        // wipe the importer's.
        if (ok && TableExists(db, "main", name) &&
            !Execute(db, "INSERT INTO export." + name + " (" + columns +
                             ") SELECT " + columns + " FROM main." + name))
          ok = Execute(db, "DROP TABLE export." + name);
      }
      if (!Execute(db, "DETACH DATABASE export")) ok = false;
    }
    if (ok) ok = ReadTemporary(path, block) && !block->empty();
    return ok;
  }

  static int Nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  }

  // 30 bytes per line, as Yahoo! KeyKey wrote it.
  static void AppendHex(const std::string& data, std::string* out) {
    static const char digits[] = "0123456789abcdef";
    out->reserve(out->size() + data.size() * 2 + data.size() / 30 + 64);
    for (size_t i = 0; i < data.size(); ++i) {
      if (!(i % 30)) *out += '\n';
      const unsigned char byte = (unsigned char)data[i];
      *out += digits[byte >> 4];
      *out += digits[byte & 0x0f];
    }
  }

  static std::FILE* OpenTemporary(const std::string& path, bool forWriting) {
#if defined(_WIN32)
    std::FILE* stream = NULL;
    return _wfopen_s(&stream, std::filesystem::u8path(path).c_str(),
                     forWriting ? L"wb" : L"rb") == 0
               ? stream
               : NULL;
#else
    return std::fopen(path.c_str(), forWriting ? "wb" : "rb");
#endif
  }

  static bool WriteTemporary(const std::string& path, const std::string& data) {
    std::FILE* stream = OpenTemporary(path, true);
    if (!stream) return false;
    const bool written =
        std::fwrite(data.data(), 1, data.size(), stream) == data.size();
    return std::fclose(stream) == 0 && written;
  }

  static bool ReadTemporary(const std::string& path, std::string* data) {
    std::FILE* stream = OpenTemporary(path, false);
    if (!stream) return false;
    data->clear();
    std::vector<char> buffer(65536);
    size_t count;
    while ((count = std::fread(buffer.data(), 1, buffer.size(), stream)) > 0)
      data->append(buffer.data(), count);
    const bool ok = !std::ferror(stream);
    std::fclose(stream);
    return ok;
  }
};

}  // namespace Senshu

#endif
