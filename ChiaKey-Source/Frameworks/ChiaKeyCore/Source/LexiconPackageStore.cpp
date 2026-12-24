//
// LexiconPackageStore.cpp
//
// Package verification and the on-disk store: staging, packages/,
// current.json, high-water.json, the locks, and cleanup.
//

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <sqlite3.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <sstream>

#include "BigramStore.h"
#include "ContextStores.h"
#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

namespace fs = std::filesystem;

namespace {

const char* const c_currentName = "current.json";
const char* const c_highWaterName = "high-water.json";
const char* const c_lastUsedName = "last-used";
const char* const c_installLockName = "install.lock";
const char* const c_packagesName = "packages";
const char* const c_stagingName = "staging";
const char* const c_trashPrefix = "trash-";
const char* const c_temporaryMark = ".tmp-";

const std::int64_t c_secondsPerDay = 24 * 60 * 60;
const std::int64_t c_formatRetentionSeconds = 30 * c_secondsPerDay;

// --- platform ----------------------------------------------------------------

fs::path ToPath(const std::string& utf8) { return fs::u8path(utf8); }

std::string ToUTF8(const fs::path& path) {
  // u8string() is std::string in C++17 and std::u8string from C++20 on
  const auto text = path.u8string();
  return std::string(text.begin(), text.end());
}

std::string RandomName() {
  static const char digits[] = "0123456789abcdef";
  std::random_device device;
  std::string name;
  for (int i = 0; i < 4; ++i) {
    const unsigned value = device();
    for (int k = 0; k < 8; ++k) name.push_back(digits[(value >> (k * 4)) & 15]);
  }
  return name;
}

bool IsDirectory(const fs::path& path) {
  std::error_code ec;
  return fs::is_directory(fs::symlink_status(path, ec));
}

bool IsRegularFile(const fs::path& path) {
  std::error_code ec;
  return fs::is_regular_file(fs::symlink_status(path, ec));
}

bool MakeDirectories(const fs::path& path) {
  std::error_code ec;
  fs::create_directories(path, ec);
  return IsDirectory(path);
}

bool RemoveTree(const fs::path& path) {
  std::error_code ec;
#if defined(_WIN32)
  // Package files carry the read-only attribute, which DeleteFile refuses.
  if (IsDirectory(path))
    for (fs::recursive_directory_iterator it(path, ec), end; !ec && it != end;
         it.increment(ec)) {
      std::error_code each;
      if (it->is_regular_file(each))
        fs::permissions(it->path(), fs::perms::owner_write,
                        fs::perm_options::add, each);
    }
  ec.clear();
#endif
  fs::remove_all(path, ec);
  return !fs::exists(fs::symlink_status(path, ec));
}

// SQLite then opens the lexicon read-only on its own, while the learning
// database attached to the same connection stays writable.
bool MakeReadOnly(const fs::path& path) {
  std::error_code ec;
  fs::permissions(path,
                  fs::perms::owner_read | fs::perms::group_read |
                      fs::perms::others_read,
                  fs::perm_options::replace, ec);
  return !ec;
}

bool Rename(const fs::path& from, const fs::path& to) {
  std::error_code ec;
  fs::rename(from, to, ec);
  return !ec;
}

std::vector<std::string> ListDirectory(const fs::path& path) {
  std::vector<std::string> names;
  std::error_code ec;
  for (fs::directory_iterator it(path, ec), end; !ec && it != end;
       it.increment(ec))
    names.push_back(ToUTF8(it->path().filename()));
  std::sort(names.begin(), names.end());
  return names;
}

bool OlderThan(const fs::path& path, std::int64_t seconds) {
  std::error_code ec;
  const fs::file_time_type modified = fs::last_write_time(path, ec);
  if (ec) return false;
  return fs::file_time_type::clock::now() - modified >
         std::chrono::seconds(seconds);
}

#if defined(_WIN32)

// Share everything, delete included: an installer replaces current.json by
// renaming over it, which fails while a reader holds it any other way.
bool ReadWholeFile(const fs::path& path, std::uint64_t maximumSize,
                   std::string* bytes) {
  HANDLE file = CreateFileW(
      path.c_str(), GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
      OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT,
      nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  LARGE_INTEGER size;
  BY_HANDLE_FILE_INFORMATION info;
  bool ok = GetFileSizeEx(file, &size) && size.QuadPart >= 0 &&
            (std::uint64_t)size.QuadPart <= maximumSize &&
            GetFileInformationByHandle(file, &info) &&
            !(info.dwFileAttributes &
              (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
  std::string out;
  if (ok) {
    out.resize((std::size_t)size.QuadPart);
    std::size_t done = 0;
    while (ok && done < out.size()) {
      DWORD got = 0;
      ok = ReadFile(file, &out[done], (DWORD)(out.size() - done), &got,
                    nullptr) &&
           got > 0;
      done += got;
    }
  }
  CloseHandle(file);
  if (ok) bytes->swap(out);
  return ok;
}

bool WriteFileAtomic(const fs::path& path, const std::string& bytes) {
  fs::path temporary = path;
  temporary += c_temporaryMark + RandomName();
  HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr,
                            CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  DWORD written = 0;
  bool ok = WriteFile(file, bytes.data(), (DWORD)bytes.size(), &written,
                      nullptr) &&
            written == bytes.size() && FlushFileBuffers(file);
  CloseHandle(file);
  // Replacing a file fails while a reader has it open, however it shares it.
  // A reader holds current.json for one small read, so wait it out.
  bool moved = false;
  for (int attempt = 0; ok && !moved && attempt < 20; ++attempt) {
    if (attempt) Sleep(25);
    moved = MoveFileExW(temporary.c_str(), path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
  }
  ok = ok && moved;
  if (!ok) DeleteFileW(temporary.c_str());
  return ok;
}

bool SyncFile(const fs::path& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
                            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  const bool ok = FlushFileBuffers(file) != 0;
  CloseHandle(file);
  return ok;
}

void SyncDirectory(const fs::path&) {}

bool CreateEmptyFile(const fs::path& path) {
  HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                            FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE) return false;
  CloseHandle(file);
  return true;
}

// An open handle is the lock: a shared holder allows other readers, and an
// exclusive one allows nobody, so it fails while any other handle is open.
class FileLock {
 public:
  enum Mode { Shared, Exclusive };

  // error, when given, gets the system's reason for a lock not taken
  static std::unique_ptr<FileLock> TryAcquire(const fs::path& path, Mode mode,
                                              bool create, int* error = nullptr) {
    HANDLE file =
        mode == Shared
            ? CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
            : CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                          nullptr, create ? OPEN_ALWAYS : OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      if (error) *error = static_cast<int>(GetLastError());
      return nullptr;
    }
    return std::unique_ptr<FileLock>(new FileLock(file));
  }

  ~FileLock() { CloseHandle(file_); }

 private:
  explicit FileLock(HANDLE file) : file_(file) {}
  HANDLE file_;
};

#else

bool ReadWholeFile(const fs::path& path, std::uint64_t maximumSize,
                   std::string* bytes) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (fd < 0) return false;
  struct stat info;
  bool ok = fstat(fd, &info) == 0 && S_ISREG(info.st_mode) &&
            info.st_size >= 0 && (std::uint64_t)info.st_size <= maximumSize;
  std::string out;
  if (ok) {
    out.resize((std::size_t)info.st_size);
    std::size_t done = 0;
    while (ok && done < out.size()) {
      const ssize_t got = ::read(fd, &out[done], out.size() - done);
      ok = got > 0;
      if (ok) done += (std::size_t)got;
    }
  }
  ::close(fd);
  if (ok) bytes->swap(out);
  return ok;
}

void SyncDirectory(const fs::path& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return;
  fsync(fd);
  ::close(fd);
}

bool WriteFileAtomic(const fs::path& path, const std::string& bytes) {
  fs::path temporary = path;
  temporary += c_temporaryMark + RandomName();
  const int fd = ::open(temporary.c_str(),
                        O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
  if (fd < 0) return false;
  bool ok = true;
  std::size_t done = 0;
  while (ok && done < bytes.size()) {
    const ssize_t put = ::write(fd, bytes.data() + done, bytes.size() - done);
    ok = put > 0;
    if (ok) done += (std::size_t)put;
  }
  ok = ok && fsync(fd) == 0;
  ok = (::close(fd) == 0) && ok;
  ok = ok && ::rename(temporary.c_str(), path.c_str()) == 0;
  if (!ok) {
    ::unlink(temporary.c_str());
    return false;
  }
  SyncDirectory(path.parent_path());
  return true;
}

bool SyncFile(const fs::path& path) {
  const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) return false;
  const bool ok = fsync(fd) == 0;
  ::close(fd);
  return ok;
}

bool CreateEmptyFile(const fs::path& path) {
  const int fd = ::open(path.c_str(),
                        O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC,
                        0644);
  if (fd < 0) return false;
  ::close(fd);
  return true;
}

// flock, not fcntl: SQLite closing any descriptor of a file drops every fcntl
// lock the process holds on it.
class FileLock {
 public:
  enum Mode { Shared, Exclusive };

  // error, when given, gets the system's reason for a lock not taken
  static std::unique_ptr<FileLock> TryAcquire(const fs::path& path, Mode mode,
                                              bool create, int* error = nullptr) {
    // a shared holder may be a host with no write access to the directory
    const int flags = mode == Shared ? O_RDONLY
                                     : (O_RDWR | (create ? O_CREAT : 0));
    const int fd = ::open(path.c_str(), flags | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) {
      if (error) *error = errno;
      return nullptr;
    }
    if (flock(fd, (mode == Shared ? LOCK_SH : LOCK_EX) | LOCK_NB) != 0) {
      if (error) *error = errno;
      ::close(fd);
      return nullptr;
    }
    return std::unique_ptr<FileLock>(new FileLock(fd));
  }

  ~FileLock() { ::close(fd_); }

 private:
  explicit FileLock(int fd) : fd_(fd) {}
  int fd_;
};

#endif

// --- layout ------------------------------------------------------------------

std::string FormatDirectoryName(int format) {
  std::ostringstream name;
  name << "f" << format;
  return name.str();
}

// 0 when the name is not f<number>
int FormatOfDirectoryName(const std::string& name) {
  if (name.size() < 2 || name.size() > 6 || name[0] != 'f' || name[1] == '0')
    return 0;
  int format = 0;
  for (std::size_t i = 1; i < name.size(); ++i) {
    if (name[i] < '0' || name[i] > '9') return 0;
    format = format * 10 + (name[i] - '0');
  }
  return format;
}

bool IsPackageName(const std::string& name) {
  if (!IsSafeToken(name, 64) || name.size() < 14) return false;
  const std::size_t dash = name.size() - 13;
  if (name[dash] != '-' || !IsLowerHex(name.substr(dash + 1), 12)) return false;
  const std::string version = name.substr(0, dash);
  ReleaseVersion parsed;
  return version == "dev" || ParseReleaseVersion(version, &parsed);
}

std::vector<int> DescendingFormats(const std::vector<int>& formats) {
  std::vector<int> sorted;
  for (std::size_t i = 0; i < formats.size(); ++i)
    if (formats[i] > 0) sorted.push_back(formats[i]);
  std::sort(sorted.begin(), sorted.end(), std::greater<int>());
  sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
  return sorted;
}

// current.json and high-water.json: a small JSON object with "schema": 1.
bool ReadPointerFile(const fs::path& path, JSONValue* root) {
  std::string bytes;
  if (!ReadWholeFile(path, c_maxPointerFileSize, &bytes) ||
      !ParseJSON(bytes, root) || root->type != JSONValue::Object)
    return false;
  const JSONValue* schema = root->member("schema");
  return schema && schema->type == JSONValue::Number && schema->number == 1;
}

bool StringField(const JSONValue& root, const char* key, std::string* value) {
  const JSONValue* field = root.member(key);
  if (!field || field->type != JSONValue::String) return false;
  *value = field->string;
  return true;
}

bool ReadCurrent(const fs::path& formatDirectory, std::string* name) {
  JSONValue root;
  std::string package;
  if (!ReadPointerFile(formatDirectory / c_currentName, &root) ||
      !StringField(root, "package", &package) || !IsPackageName(package))
    return false;
  *name = package;
  return true;
}

// Values written here were validated as safe tokens, so none needs escaping.
bool WriteCurrent(const fs::path& formatDirectory, const std::string& name) {
  return WriteFileAtomic(formatDirectory / c_currentName,
                         "{\"schema\": 1, \"package\": \"" + name + "\"}\n");
}

struct HighWater {
  std::string version;
  std::string keyID;
};

bool ReadHighWater(const fs::path& formatDirectory, HighWater* mark) {
  JSONValue root;
  HighWater read;
  ReleaseVersion parsed;
  if (!ReadPointerFile(formatDirectory / c_highWaterName, &root) ||
      !StringField(root, "version", &read.version) ||
      !StringField(root, "key_id", &read.keyID) ||
      !ParseReleaseVersion(read.version, &parsed))
    return false;
  *mark = read;
  return true;
}

bool WriteHighWater(const fs::path& formatDirectory, const HighWater& mark) {
  return WriteFileAtomic(formatDirectory / c_highWaterName,
                         "{\"schema\": 1, \"version\": \"" + mark.version +
                             "\", \"key_id\": \"" + mark.keyID + "\"}\n");
}

bool FileSizeIs(const fs::path& path, std::uint64_t size) {
  if (!IsRegularFile(path)) return false;
  std::error_code ec;
  const std::uintmax_t actual = fs::file_size(path, ec);
  return !ec && actual == size;
}

// A package already under packages/: its manifest, and every file present at
// the listed size. Hashes were checked at install and are not checked again.
// An engine can do without the context stores, so loading may skip them; the
// installer never does, which is what gets a damaged package replaced.
bool LoadInstalledPackage(const fs::path& formatDirectory, int format,
                          const std::string& name, Manifest* manifest,
                          std::string* error, bool requireContextStores = true) {
  const fs::path directory = formatDirectory / c_packagesName / ToPath(name);
  std::string bytes;
  if (!ReadWholeFile(directory / kManifestName, c_maxManifestSize, &bytes))
    return Fail(error, "package " + name + ": cannot read manifest.json");
  Manifest parsed;
  if (!ParseManifest(bytes, ManifestOrigin::Installed,
                     std::vector<int>(1, format), &parsed, error))
    return false;
  if (PackageDirectoryName(parsed, bytes) != name)
    return Fail(error, "package " + name + ": manifest does not match its directory");
  for (std::size_t i = 0; i < parsed.files.size(); ++i)
    if (!FileSizeIs(directory / ToPath(parsed.files[i].name),
                    parsed.files[i].size) &&
        (requireContextStores ||
         (parsed.files[i].role != kRoleCharPairStore &&
          parsed.files[i].role != kRoleTrigramStore)))
      return Fail(error, "package " + name + ": " + parsed.files[i].name +
                             " is missing or truncated");
  if (manifest) *manifest = parsed;
  return true;
}

bool HashFile(const fs::path& path, std::string* hex) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  SHA256 hash;
  std::vector<char> buffer(1 << 16);
  while (in) {
    in.read(&buffer[0], (std::streamsize)buffer.size());
    if (in.gcount() > 0) hash.update(&buffer[0], (std::size_t)in.gcount());
  }
  if (in.bad()) return false;
  *hex = ToHex(hash.finish());
  return true;
}

// --- SQLite ------------------------------------------------------------------

class Database {
 public:
  Database() : db_(nullptr) {}
  ~Database() {
    if (db_) sqlite3_close(db_);
  }

  bool open(const std::string& path) {
    return sqlite3_open_v2(path.c_str(), &db_, SQLITE_OPEN_READONLY, nullptr) ==
           SQLITE_OK;
  }

  bool query(const char* sql, std::vector<std::string>* rows) {
    sqlite3_stmt* statement = nullptr;
    if (sqlite3_prepare_v2(db_, sql, -1, &statement, nullptr) != SQLITE_OK)
      return false;
    int result;
    while ((result = sqlite3_step(statement)) == SQLITE_ROW) {
      const unsigned char* text = sqlite3_column_text(statement, 0);
      rows->push_back(text ? reinterpret_cast<const char*>(text) : "");
    }
    sqlite3_finalize(statement);
    return result == SQLITE_DONE;
  }

 private:
  sqlite3* db_;
};

bool VerifyLexiconDatabase(const fs::path& path, const std::string& pairingHex,
                           std::string* error) {
  // File-format bytes 18 and 19 are 2 for WAL, which the bundled SQLite 3.6.11
  // cannot open, and which a newer SQLite would open by writing -shm and -wal
  // files next to the database.
  {
    std::ifstream in(path, std::ios::binary);
    char header[20] = {0};
    in.read(header, sizeof(header));
    if (in.gcount() != (std::streamsize)sizeof(header) ||
        std::memcmp(header, "SQLite format 3", 16) != 0)
      return Fail(error, "lexicon.db: not an SQLite database");
    if (header[18] != 1 || header[19] != 1)
      return Fail(error, "lexicon.db: journal mode is not a rollback journal");
  }

  Database database;
  if (!database.open(ToUTF8(path)))
    return Fail(error, "lexicon.db: cannot open");

  // The signed hash already pins the bytes, so this only guards against a
  // build that wrote a broken file; integrity_check took ten times as long.
  std::vector<std::string> rows;
  if (!database.query("PRAGMA quick_check", &rows) || rows.size() != 1 ||
      rows[0] != "ok")
    return Fail(error, "lexicon.db: integrity check failed");

  rows.clear();
  if (!database.query("SELECT name FROM sqlite_master WHERE type = 'table'",
                      &rows))
    return Fail(error, "lexicon.db: cannot list tables");
  const std::set<std::string> tables(rows.begin(), rows.end());
  static const char* const required[] = {
      "cooked_information", "prepopulated_service_data", "unigrams",
      "chiaki_db_metadata", "parameters"};
  for (std::size_t i = 0; i < sizeof(required) / sizeof(required[0]); ++i)
    if (!tables.count(required[i]))
      return Fail(error,
                  std::string("lexicon.db: missing table ") + required[i]);
  if (tables.count("bigrams"))
    return Fail(error, "lexicon.db: carries a bigrams table");

  rows.clear();
  if (!database.query(
          "SELECT value FROM chiaki_db_metadata WHERE key = 'schema_version'",
          &rows) ||
      rows.size() != 1 || rows[0] != "2")
    return Fail(error, "lexicon.db: schema_version is not 2");

  rows.clear();
  if (!database.query(
          "SELECT value FROM chiaki_db_metadata WHERE key = 'pairing_id'",
          &rows) ||
      rows.size() != 1)
    return Fail(error, "lexicon.db: missing pairing_id");
  if (rows[0] != pairingHex)
    return Fail(error, "pairing_id differs between lexicon.db and bigrams.ckb");

  rows.clear();
  if (!database.query("SELECT 1 FROM unigrams LIMIT 1", &rows) || rows.empty())
    return Fail(error, "lexicon.db: unigrams is empty");
  return true;
}

// --- package verification ----------------------------------------------------

// Exactly the manifest, its signature and the listed files, each a regular
// file of the listed size and hash. Nothing unlisted may ride into packages/.
}  // namespace

bool FilesMatchManifest(const fs::path& directory, const Manifest& manifest,
                        std::string* error) {
  for (std::size_t i = 0; i < manifest.files.size(); ++i) {
    const ManifestFile& file = manifest.files[i];
    const fs::path path = directory / ToPath(file.name);
    if (!FileSizeIs(path, file.size))
      return Fail(error, file.name + ": missing or wrong size");
    std::string hex;
    if (!HashFile(path, &hex)) return Fail(error, file.name + ": cannot read");
    if (hex != file.sha256) return Fail(error, file.name + ": sha256 mismatch");
  }
  return true;
}

bool FilesMatchManifest(const std::string& directory, const Manifest& manifest,
                        std::string* error) {
  return FilesMatchManifest(ToPath(directory), manifest, error);
}

namespace {

bool VerifyPackageFiles(const fs::path& directory, const Manifest& manifest,
                        std::string* error) {
  const std::vector<std::string> present = ListDirectory(directory);
  for (std::size_t i = 0; i < present.size(); ++i) {
    const std::string& name = present[i];
    bool listed = name == kManifestName || name == kSignatureName;
    for (std::size_t k = 0; k < manifest.files.size(); ++k)
      if (manifest.files[k].name == name) listed = true;
    if (!listed || !IsRegularFile(directory / ToPath(name)))
      return Fail(error, "unexpected file in package: " + name);
  }
  return FilesMatchManifest(directory, manifest, error);
}

// A format 3 store in full, built with the same pairing as bigrams.ckb.
template <typename Store>
bool VerifyContextStore(const fs::path& directory, const Manifest& manifest,
                        const char* role, Store& store,
                        const std::string& pairingHex, std::string* error) {
  const ManifestFile* file = manifest.fileForRole(role);
  if (!file) return Fail(error, "manifest lacks a required role");
  std::string detail;
  if (!store.open(ToUTF8(directory / ToPath(file->name)), &detail) ||
      !store.verify(&detail))
    return Fail(error, file->name + ": " + detail);
  const bool paired = ToHex(store.pairingID()) == pairingHex;
  store.close();
  if (!paired)
    return Fail(error, "pairing_id differs between bigrams.ckb and " +
                           file->name);
  return true;
}

// bigrams.ckb in full, the SQLite sanity checks, and the pairing between them.
bool VerifyPackageStructure(const fs::path& directory, const Manifest& manifest,
                            std::string* error) {
  const ManifestFile* store = manifest.fileForRole(kRoleBigramStore);
  const ManifestFile* database = manifest.fileForRole(kRoleLexiconDatabase);
  if (!store || !database) return Fail(error, "manifest lacks a required role");

  std::string pairingHex;
  {
    // scoped: the mapping must be gone before the directory is renamed
    Senshu::BigramStore bigrams;
    std::string detail;
    if (!bigrams.open(ToUTF8(directory / ToPath(store->name)), &detail))
      return Fail(error, "bigrams.ckb: " + detail);
    if (!bigrams.verify(&detail)) return Fail(error, "bigrams.ckb: " + detail);
    pairingHex = ToHex(bigrams.pairingID());
  }
  if (manifest.format >= 3) {
    Senshu::CharPairStore chars;
    Senshu::TrigramStore trigrams;
    if (!VerifyContextStore(directory, manifest, kRoleCharPairStore, chars,
                            pairingHex, error) ||
        !VerifyContextStore(directory, manifest, kRoleTrigramStore, trigrams,
                            pairingHex, error))
      return false;
  }

  return VerifyLexiconDatabase(directory / ToPath(database->name), pairingHex,
                               error);
}

}  // namespace

// --- ActivePackage -----------------------------------------------------------

class ActivePackage::Impl {
 public:
  std::string name;
  fs::path directory;
  Manifest manifest;
  std::unique_ptr<FileLock> lock;
};

ActivePackage::ActivePackage(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
ActivePackage::~ActivePackage() {}

const std::string& ActivePackage::name() const { return impl_->name; }
const Manifest& ActivePackage::manifest() const { return impl_->manifest; }

std::string ActivePackage::pathForRole(const std::string& role) const {
  const ManifestFile* file = impl_->manifest.fileForRole(role);
  return file ? ToUTF8(impl_->directory / ToPath(file->name)) : std::string();
}

const char* const ActivePackage::kNoneInstalled =
    "no lexicon package is installed";

// true as well when access is denied, which exists() reports as absent
static bool MayExist(const fs::path& path) {
  std::error_code ignored;
  return fs::status(path, ignored).type() != fs::file_type::not_found;
}

std::unique_ptr<ActivePackage> ActivePackage::Open(
    const std::string& root, const std::vector<int>& supportedFormats,
    std::string* error) {
  const std::vector<int> formats = DescendingFormats(supportedFormats);
  std::string lastError = kNoneInstalled;
  for (std::size_t i = 0; i < formats.size(); ++i) {
    const fs::path formatDirectory =
        ToPath(root) / FormatDirectoryName(formats[i]);
    // Twice: the first read can land in the middle of a switch, where the
    // package it names is already being retired.
    for (int attempt = 0; attempt < 2; ++attempt) {
      std::unique_ptr<Impl> impl(new Impl);
      if (!ReadCurrent(formatDirectory, &impl->name)) {
        // a format never installed has no current.json, which is no failure
        if (MayExist(formatDirectory / c_currentName))
          lastError = FormatDirectoryName(formats[i]) + "/current.json cannot be read";
        continue;
      }
      impl->directory = formatDirectory / c_packagesName / ToPath(impl->name);
      // the lock first, so the files checked next cannot be deleted under us
      int lockError = 0;
      impl->lock = FileLock::TryAcquire(impl->directory / kInUseLockName,
                                        FileLock::Shared, false, &lockError);
      if (!impl->lock) {
        lastError = "package " + impl->name +
                    (MayExist(impl->directory / kInUseLockName)
                         ? " is being removed or its in-use lock cannot be read (error "
                         : " is incomplete: it has no in-use lock (error ") +
                    std::to_string(lockError) + ")";
        continue;
      }
      if (!LoadInstalledPackage(formatDirectory, formats[i], impl->name,
                                &impl->manifest, &lastError, false))
        continue;
      return std::unique_ptr<ActivePackage>(new ActivePackage(std::move(impl)));
    }
  }
  Fail(error, lastError);
  return nullptr;
}

std::string CurrentPackageState(const std::string& root,
                                const std::vector<int>& supportedFormats) {
  const std::vector<int> formats = DescendingFormats(supportedFormats);
  std::string state;
  for (std::size_t i = 0; i < formats.size(); ++i) {
    std::string name;
    if (ReadCurrent(ToPath(root) / FormatDirectoryName(formats[i]), &name))
      state += FormatDirectoryName(formats[i]) + "/" + name + "\n";
  }
  return state;
}

// --- Installer ---------------------------------------------------------------

class Installer::Impl {
 public:
  InstallerOptions options;
  fs::path root;
  std::unique_ptr<FileLock> lock;
  // The staging directories handed out, by path. install() takes nothing
  // else, so it can never be pointed at a directory that is not its own.
  std::map<std::string, int> staged;

  const TrustStore& trust() const {
    return options.trust ? *options.trust : BuiltInTrustStore();
  }

  std::int64_t now() const {
    return options.now ? options.now : (std::int64_t)std::time(nullptr);
  }

  bool supports(int format) const {
    return std::find(options.supportedFormats.begin(),
                     options.supportedFormats.end(),
                     format) != options.supportedFormats.end();
  }

  fs::path formatDirectory(int format) const {
    return root / FormatDirectoryName(format);
  }

  // The package current.json names, when it is whole and still trusted. One
  // signed by a key revoked since counts as no package at all: it is replaced
  // at once, and its version says nothing about what is newer.
  bool currentPackage(int format, Manifest* manifest) const {
    std::string name;
    Manifest loaded;
    if (!ReadCurrent(formatDirectory(format), &name) ||
        !LoadInstalledPackage(formatDirectory(format), format, name, &loaded,
                              nullptr) ||
        (!loaded.isDev() && trust().isRevoked(loaded.keyID)))
      return false;
    if (manifest) *manifest = loaded;
    return true;
  }

  // Whether this machine has had a newer release than the manifest's. The
  // floor is the recorded high-water mark or the installed version, whichever
  // is higher, so losing either file does not reopen old versions. A mark
  // left by a revoked key is void: its holder could have signed an absurdly
  // high version to block every later update.
  bool isBelowFloor(const Manifest& manifest, std::string* floor) const {
    const fs::path directory = formatDirectory(manifest.format);
    std::vector<std::string> seen;
    HighWater mark;
    if (ReadHighWater(directory, &mark) && !trust().isRevoked(mark.keyID))
      seen.push_back(mark.version);
    Manifest installed;
    if (currentPackage(manifest.format, &installed) && !installed.isDev())
      seen.push_back(installed.version);

    for (std::size_t i = 0; i < seen.size(); ++i) {
      int order;
      if (CompareVersions(manifest.version, seen[i], &order) && order < 0) {
        *floor = seen[i];
        return true;
      }
    }
    return false;
  }

  bool verifyRemote(const std::string& manifestBytes,
                    const std::string& signatureText, Manifest* manifest,
                    std::string* error) const {
    std::string keyID;
    if (!VerifyManifestSignature(manifestBytes, signatureText, trust(),
                                 options.verifySignature, &keyID, error) ||
        !ParseManifest(manifestBytes, ManifestOrigin::Remote,
                       options.supportedFormats, manifest, error))
      return false;
    if (manifest->keyID != keyID)
      return Fail(error, "manifest names key " + manifest->keyID +
                             " but was signed by " + keyID);
    return true;
  }

  // False while an engine holds the package. It leaves packages/ in one
  // rename and is deleted afterwards, so a half-deleted package is never
  // something current.json could name.
  bool retire(int format, const std::string& name) {
    const fs::path directory =
        formatDirectory(format) / c_packagesName / ToPath(name);
    if (!IsDirectory(directory)) return RemoveTree(directory);

    std::unique_ptr<FileLock> inUse = FileLock::TryAcquire(
        directory / kInUseLockName, FileLock::Exclusive, true);
    const fs::path staging = formatDirectory(format) / c_stagingName;
    if (!inUse || !MakeDirectories(staging)) return false;
#if defined(_WIN32)
    // A directory cannot be renamed around an open handle. A host that opens
    // the lock in this gap makes the rename fail, which reads as in use.
    inUse.reset();
#endif
    const fs::path trash = staging / (c_trashPrefix + RandomName());
    if (!Rename(directory, trash)) return false;
    inUse.reset();
    RemoveTree(trash);
    return true;
  }

  void retireAndReport(int format, const std::string& name,
                       CleanupReport* report) {
    const bool retired = retire(format, name);
    if (report)
      (retired ? report->removed : report->inUse)
          .push_back(FormatDirectoryName(format) + "/" + name);
  }

  static bool readLastUsed(const fs::path& directory, std::int64_t* seconds) {
    std::string bytes;
    if (!ReadWholeFile(directory / c_lastUsedName, 32, &bytes)) return false;
    std::int64_t value = 0;
    std::size_t digits = 0;
    for (; digits < bytes.size() && bytes[digits] >= '0' && bytes[digits] <= '9';
         ++digits) {
      if (digits >= 18) return false;
      value = value * 10 + (bytes[digits] - '0');
    }
    *seconds = value;
    return digits > 0;
  }

  void writeLastUsed(const fs::path& directory) const {
    WriteFileAtomic(directory / c_lastUsedName, std::to_string(now()) + "\n");
  }

  void cleanFormat(int format, CleanupReport* report) {
    const fs::path directory = formatDirectory(format);
    if (!IsDirectory(directory)) return;

    // Written by installers, not engines: a Windows host cannot write here.
    std::int64_t last;
    if (!readLastUsed(directory, &last) || now() < last ||
        now() - last >= c_secondsPerDay)
      writeLastUsed(directory);

    // Unless the pointer names a package that loads, nothing says which one
    // is live, and the failure may be passing, so no package is touched.
    std::string current;
    if (ReadCurrent(directory, &current) &&
        LoadInstalledPackage(directory, format, current, nullptr, nullptr)) {
      const bool currentIsDev = current.compare(0, 4, "dev-") == 0;
      const std::vector<std::string> packages =
          ListDirectory(directory / c_packagesName);
      for (std::size_t i = 0; i < packages.size(); ++i) {
        const std::string& name = packages[i];
        if (name == current) continue;
        // A local build outlives release updates; only a newer local build
        // replaces it.
        if (name.compare(0, 4, "dev-") == 0 && !currentIsDev) continue;
        retireAndReport(format, name, report);
      }
    }

    // install.lock is ours, so whatever is staged by no one here is a dead
    // installer's. A temporary of an interrupted atomic write may belong to a
    // process without the lock: only once it is a day old.
    const fs::path staging = directory / c_stagingName;
    const std::vector<std::string> leftovers = ListDirectory(staging);
    for (std::size_t i = 0; i < leftovers.size(); ++i) {
      const fs::path entry = staging / ToPath(leftovers[i]);
      if (staged.count(ToUTF8(entry))) continue;
      RemoveTree(entry);
    }
    const std::vector<std::string> entries = ListDirectory(directory);
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const fs::path entry = directory / ToPath(entries[i]);
      if (entries[i].find(c_temporaryMark) != std::string::npos &&
          OlderThan(entry, c_secondsPerDay))
        RemoveTree(entry);
    }
  }

  // A format this build does not read: gone once it has gone unused for 30
  // days, which is the only way an outgrown format's lexicon is reclaimed.
  void cleanForeignFormat(int format, CleanupReport* report) {
    const fs::path directory = formatDirectory(format);
    std::int64_t last;
    if (!readLastUsed(directory, &last)) {
      // no record: start the clock rather than delete on sight
      writeLastUsed(directory);
      return;
    }
    if (now() - last <= c_formatRetentionSeconds) return;

    const std::vector<std::string> packages =
        ListDirectory(directory / c_packagesName);
    for (std::size_t i = 0; i < packages.size(); ++i)
      retireAndReport(format, packages[i], report);
    if (ListDirectory(directory / c_packagesName).empty()) RemoveTree(directory);
  }

  void cleanup(CleanupReport* report) {
    // Formats are in descending order. Below the newest one that has a live
    // package, a format is outgrown like one this build does not read.
    bool newerIsLive = false;
    for (std::size_t i = 0; i < options.supportedFormats.size(); ++i) {
      const int format = options.supportedFormats[i];
      if (newerIsLive) {
        if (IsDirectory(formatDirectory(format)))
          cleanForeignFormat(format, report);
        continue;
      }
      cleanFormat(format, report);
      newerIsLive = currentPackage(format, nullptr);
    }

    const std::vector<std::string> entries = ListDirectory(root);
    for (std::size_t i = 0; i < entries.size(); ++i) {
      const int format = FormatOfDirectoryName(entries[i]);
      if (format && !supports(format) &&
          IsDirectory(root / ToPath(entries[i])))
        cleanForeignFormat(format, report);
    }
  }

  InstallStatus install(const std::string& stagingDirectory,
                        ManifestOrigin origin, bool enforceFloor,
                        std::string* error);
};

Installer::Installer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}

Installer::~Installer() {
  // staging directories that were handed out and never installed
  for (std::map<std::string, int>::const_iterator it = impl_->staged.begin();
       it != impl_->staged.end(); ++it)
    RemoveTree(ToPath(it->first));
}

std::unique_ptr<Installer> Installer::Acquire(const InstallerOptions& options,
                                              std::string* error) {
  std::unique_ptr<Impl> impl(new Impl);
  impl->options = options;
  impl->options.supportedFormats = DescendingFormats(options.supportedFormats);
  impl->root = ToPath(options.root);
  if (options.root.empty() || impl->options.supportedFormats.empty() ||
      !MakeDirectories(impl->root)) {
    Fail(error, "cannot create the lexicon root");
    return nullptr;
  }
  impl->lock = FileLock::TryAcquire(impl->root / c_installLockName,
                                    FileLock::Exclusive, true);
  if (!impl->lock) {
    Fail(error, "another installer holds install.lock");
    return nullptr;
  }
  return std::unique_ptr<Installer>(new Installer(std::move(impl)));
}

std::string Installer::installedVersion() const {
  for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i) {
    Manifest manifest;
    if (impl_->currentPackage(impl_->options.supportedFormats[i], &manifest))
      return manifest.version;
  }
  return std::string();
}

ManifestDecision Installer::checkManifest(const std::string& manifestBytes,
                                          const std::string& signatureText,
                                          const UpdatePolicy& policy,
                                          Manifest* manifest,
                                          std::string* error) {
  Manifest parsed;
  if (!impl_->verifyRemote(manifestBytes, signatureText, &parsed, error))
    return ManifestDecision::Rejected;
  if (manifest) *manifest = parsed;

  // A validly signed older manifest is a source that lags, not an attack to
  // report: the caller should not go and try the other source for it.
  std::string floor;
  if (impl_->isBelowFloor(parsed, &floor)) return ManifestDecision::NotNewer;

  // A local build in use is kept whatever format the manifest is: a newer
  // format would otherwise take over from it.
  for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i) {
    Manifest active;
    if (!impl_->currentPackage(impl_->options.supportedFormats[i], &active))
      continue;
    if (active.isDev() && !policy.replaceDevPackage)
      return ManifestDecision::NotNewer;
    break;
  }
  Manifest installed;
  if (impl_->currentPackage(parsed.format, &installed)) {
    if (installed.isDev() ? !policy.replaceDevPackage
                          : installed.version == parsed.version)
      return ManifestDecision::NotNewer;
  }

  if (impl_->now() - parsed.publishedAtEpoch < policy.minimumAgeSeconds)
    return ManifestDecision::TooRecent;
  return ManifestDecision::Install;
}

std::string Installer::createStagingDirectory(int format, std::string* error) {
  const fs::path directory =
      impl_->formatDirectory(format) / c_stagingName / RandomName();
  if (!impl_->supports(format) || !MakeDirectories(directory)) {
    Fail(error, "cannot create a staging directory");
    return std::string();
  }
  const std::string path = ToUTF8(directory);
  impl_->staged[path] = format;
  return path;
}

InstallStatus Installer::install(const std::string& stagingDirectory,
                                 std::string* error) {
  return impl_->install(stagingDirectory, ManifestOrigin::Remote, true, error);
}

InstallStatus Installer::installBundled(const std::string& stagingDirectory,
                                        std::string* error) {
  return impl_->install(stagingDirectory, ManifestOrigin::Remote, false,
                        error);
}

InstallStatus Installer::installDev(const std::string& stagingDirectory,
                                    std::string* error) {
  return impl_->install(stagingDirectory, ManifestOrigin::LocalDev, false,
                        error);
}

void Installer::cleanup(CleanupReport* report) { impl_->cleanup(report); }

InstallStatus Installer::Impl::install(const std::string& stagingDirectory,
                                       ManifestOrigin origin,
                                       bool enforceFloor, std::string* error) {
  const std::map<std::string, int>::iterator entry =
      staged.find(stagingDirectory);
  if (entry == staged.end()) {
    Fail(error, "not a staging directory this installer created");
    return InstallStatus::Failed;
  }
  const int format = entry->second;
  const fs::path staging = ToPath(stagingDirectory);
  const fs::path directory = formatDirectory(format);
  staged.erase(entry);

  // Whatever happens below, the staging directory does not outlive this call.
  struct Discard {
    fs::path path;
    ~Discard() {
      if (!path.empty()) RemoveTree(path);
    }
  } discard;
  discard.path = staging;

  const auto reject = [error](const std::string& message) {
    if (!message.empty()) Fail(error, message);
    return InstallStatus::Rejected;
  };
  const auto fail = [error](const std::string& message) {
    Fail(error, message);
    return InstallStatus::Failed;
  };

  if (!options.probes)
    return fail("no probe runner: a package cannot be accepted unprobed");

  // 1. The manifest, from the bytes on disk: nothing checked earlier is
  //    trusted to still hold.
  std::string manifestBytes, signatureText, floor;
  bool belowFloor = false;
  Manifest manifest;
  if (!ReadWholeFile(staging / kManifestName, c_maxManifestSize,
                     &manifestBytes))
    return reject("cannot read manifest.json");
  if (origin == ManifestOrigin::Remote) {
    if (!ReadWholeFile(staging / kSignatureName, c_maxSignatureSize,
                       &signatureText))
      return reject("cannot read manifest.json.sig");
    if (!verifyRemote(manifestBytes, signatureText, &manifest, error))
      return reject("");
    if (isBelowFloor(manifest, &floor)) {
      if (enforceFloor)
        return reject("version " + manifest.version +
                      " is older than one this machine has had, " + floor);
      belowFloor = true;
    }
  } else if (!ParseManifest(manifestBytes, origin, options.supportedFormats,
                            &manifest, error)) {
    return reject("");
  }
  if (manifest.format != format)
    return reject("manifest format does not match its staging directory");

  // 2. The files, then what the real engine makes of them. The file check
  //    runs again afterwards: loading must not leave a journal behind.
  std::string probeError;
  if (!VerifyPackageFiles(staging, manifest, error) ||
      !VerifyPackageStructure(staging, manifest, error))
    return reject("");
  // Flushed first: a read-only file cannot be opened for flushing on Windows,
  // and one copied from an installed package arrives read-only. The probes
  // then load the files exactly as engines will.
  for (std::size_t i = 0; i < manifest.files.size(); ++i) {
    const fs::path file = staging / ToPath(manifest.files[i].name);
    std::error_code ec;
    fs::permissions(file, fs::perms::owner_write, fs::perm_options::add, ec);
    if (ec || !SyncFile(file))
      return fail("cannot flush " + manifest.files[i].name + " to disk");
    if (!MakeReadOnly(file))
      return fail("cannot make " + manifest.files[i].name + " read-only");
  }
  if (!options.probes->run(stagingDirectory, manifest, &probeError))
    return reject("probe failed: " + probeError);
  if (!VerifyPackageFiles(staging, manifest, error)) return reject("");

  // 3. Activation. The mark goes first: a crash after it leaves the mark one
  //    install ahead, which still admits this same version and nothing older.
  const std::string name = PackageDirectoryName(manifest, manifestBytes);
  const fs::path packages = directory / c_packagesName;
  HighWater mark;
  mark.version = manifest.version;
  mark.keyID = manifest.keyID;
  // an older bundled package must not lower the mark
  if (origin == ManifestOrigin::Remote && !belowFloor &&
      !WriteHighWater(directory, mark))
    return fail("cannot write high-water.json");

  std::string current;
  const bool isCurrent = ReadCurrent(directory, &current) && current == name;
  // hashes as well as sizes: a same-size damaged file is why a downloader
  // installs the current version again
  std::string damage;
  if (isCurrent &&
      LoadInstalledPackage(directory, format, name, nullptr, nullptr) &&
      FilesMatchManifest(packages / ToPath(name), manifest, &damage))
    return InstallStatus::AlreadyInstalled;
  // a leftover or damaged directory of the same name is in the way
  if (!retire(format, name))
    return fail("a damaged copy of " + name + " is still in use");

  // The lock file exists before the move, so the package is never visible
  // without it.
  const bool flushed = CreateEmptyFile(staging / kInUseLockName) &&
                       SyncFile(staging / kManifestName);
  SyncDirectory(staging);
  if (!flushed || !MakeDirectories(packages))
    return fail("cannot flush the package to disk");

  if (!Rename(staging, packages / ToPath(name)))
    return fail("cannot move the package into packages/");
  discard.path.clear();
  SyncDirectory(packages);

  // If this fails the package is not current, and the next install of the
  // same version finds it in the way and retires it.
  if (!WriteCurrent(directory, name)) return fail("cannot write current.json");

  // An install is a use: a format a newer live one has outgrown would
  // otherwise be cleaned up on its old date, this package with it.
  writeLastUsed(directory);
  cleanup(nullptr);
  return InstallStatus::Installed;
}

}  // namespace LexiconV2
}  // namespace ChiaKey
