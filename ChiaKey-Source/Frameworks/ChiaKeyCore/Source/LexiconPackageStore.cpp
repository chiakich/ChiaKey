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
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <random>
#include <set>
#include <sstream>

#include "BigramStore.h"
#include "ChiaKeyCore/LexiconPackage.h"
#include "LexiconPackageInternal.h"

namespace ChiaKey {
namespace LexiconV2 {

using namespace Internal;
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
  fs::remove_all(path, ec);
  return !fs::exists(fs::symlink_status(path, ec));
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
  ok = ok && MoveFileExW(temporary.c_str(), path.c_str(),
                         MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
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

// An open handle is the lock: a shared holder allows other readers, and an
// exclusive one allows nobody, so it fails while any other handle is open.
class FileLock {
 public:
  enum Mode { Shared, Exclusive };

  static std::unique_ptr<FileLock> TryAcquire(const fs::path& path, Mode mode,
                                              bool create) {
    HANDLE file =
        mode == Shared
            ? CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                          OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr)
            : CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0,
                          nullptr, create ? OPEN_ALWAYS : OPEN_EXISTING,
                          FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return nullptr;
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

// flock, not fcntl: SQLite closing any descriptor of a file drops every fcntl
// lock the process holds on it.
class FileLock {
 public:
  enum Mode { Shared, Exclusive };

  static std::unique_ptr<FileLock> TryAcquire(const fs::path& path, Mode mode,
                                              bool create) {
    // a shared holder may be a host with no write access to the directory
    const int flags = mode == Shared ? O_RDONLY
                                     : (O_RDWR | (create ? O_CREAT : 0));
    const int fd = ::open(path.c_str(), flags | O_NOFOLLOW | O_CLOEXEC, 0644);
    if (fd < 0) return nullptr;
    if (flock(fd, (mode == Shared ? LOCK_SH : LOCK_EX) | LOCK_NB) != 0) {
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

bool ReadCurrent(const fs::path& formatDirectory, std::string* name) {
  std::string bytes;
  JSONValue root;
  if (!ReadWholeFile(formatDirectory / c_currentName, c_maxPointerFileSize,
                     &bytes) ||
      !ParseJSON(bytes, &root) || root.type != JSONValue::Object)
    return false;
  const JSONValue* schema = root.member("schema");
  const JSONValue* package = root.member("package");
  if (!schema || schema->type != JSONValue::Number || schema->number != 1 ||
      !package || package->type != JSONValue::String ||
      !IsPackageName(package->string))
    return false;
  *name = package->string;
  return true;
}

bool WriteCurrent(const fs::path& formatDirectory, const std::string& name) {
  return WriteFileAtomic(formatDirectory / c_currentName,
                         "{\"schema\": 1, \"package\": " + QuoteJSON(name) +
                             "}\n");
}

struct HighWater {
  std::string version;
  std::string keyID;
};

// A mark left by a key that has since been revoked does not count: whoever
// held the key could have signed an absurdly high version to block updates.
bool ReadHighWater(const fs::path& formatDirectory, const TrustStore& trust,
                   HighWater* mark) {
  std::string bytes;
  JSONValue root;
  if (!ReadWholeFile(formatDirectory / c_highWaterName, c_maxPointerFileSize,
                     &bytes) ||
      !ParseJSON(bytes, &root) || root.type != JSONValue::Object)
    return false;
  const JSONValue* schema = root.member("schema");
  const JSONValue* version = root.member("version");
  const JSONValue* keyID = root.member("key_id");
  ReleaseVersion parsed;
  if (!schema || schema->type != JSONValue::Number || schema->number != 1 ||
      !version || version->type != JSONValue::String ||
      !ParseReleaseVersion(version->string, &parsed) || !keyID ||
      keyID->type != JSONValue::String || trust.isRevoked(keyID->string))
    return false;
  mark->version = version->string;
  mark->keyID = keyID->string;
  return true;
}

bool WriteHighWater(const fs::path& formatDirectory, const HighWater& mark) {
  return WriteFileAtomic(formatDirectory / c_highWaterName,
                         "{\"schema\": 1, \"version\": " +
                             QuoteJSON(mark.version) + ", \"key_id\": " +
                             QuoteJSON(mark.keyID) + "}\n");
}

bool FileSizeIs(const fs::path& path, std::uint64_t size) {
  if (!IsRegularFile(path)) return false;
  std::error_code ec;
  const std::uintmax_t actual = fs::file_size(path, ec);
  return !ec && actual == size;
}

// A package already under packages/: its manifest, and every file present at
// the listed size. Hashes were checked at install and are not checked again.
bool LoadInstalledPackage(const fs::path& formatDirectory, int format,
                          const std::string& name, Manifest* manifest,
                          std::string* error) {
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
                    parsed.files[i].size))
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
  *hex = SHA256::HexOfDigest(hash.finish());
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

  std::vector<std::string> rows;
  if (!database.query("PRAGMA integrity_check", &rows) || rows.size() != 1 ||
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

}  // namespace

// --- package verification ----------------------------------------------------

bool VerifyPackageFiles(const std::string& directory, const Manifest& manifest,
                        std::string* error) {
  const fs::path base = ToPath(directory);
  if (!IsDirectory(base)) return Fail(error, "package directory is missing");

  // Nothing unlisted may ride along into packages/.
  const std::vector<std::string> present = ListDirectory(base);
  for (std::size_t i = 0; i < present.size(); ++i) {
    const std::string& name = present[i];
    bool listed = name == kManifestName || name == kSignatureName ||
                  name == kInUseLockName;
    for (std::size_t k = 0; k < manifest.files.size(); ++k)
      if (manifest.files[k].name == name) listed = true;
    if (!listed) return Fail(error, "unexpected file in package: " + name);
  }

  for (std::size_t i = 0; i < manifest.files.size(); ++i) {
    const ManifestFile& file = manifest.files[i];
    const fs::path path = base / ToPath(file.name);
    if (!FileSizeIs(path, file.size))
      return Fail(error, file.name + ": missing or wrong size");
    std::string hex;
    if (!HashFile(path, &hex)) return Fail(error, file.name + ": cannot read");
    if (hex != file.sha256) return Fail(error, file.name + ": sha256 mismatch");
  }
  return true;
}

bool VerifyPackageStructure(const std::string& directory,
                            const Manifest& manifest, std::string* error) {
  const fs::path base = ToPath(directory);
  const ManifestFile* store = manifest.fileForRole(kRoleBigramStore);
  const ManifestFile* database = manifest.fileForRole(kRoleLexiconDatabase);
  if (!store || !database) return Fail(error, "manifest lacks a required role");

  std::string pairingHex;
  {
    // scoped: the mapping must be gone before the directory is renamed
    Manjusri::BigramStore bigrams;
    std::string detail;
    if (!bigrams.open(ToUTF8(base / ToPath(store->name)), &detail))
      return Fail(error, "bigrams.ckb: " + detail);
    if (!bigrams.verify(&detail)) return Fail(error, "bigrams.ckb: " + detail);
    pairingHex = SHA256::HexOfDigest(bigrams.pairingID());
  }

  return VerifyLexiconDatabase(base / ToPath(database->name), pairingHex,
                               error);
}

// --- ActivePackage -----------------------------------------------------------

class ActivePackage::Impl {
 public:
  int format = 0;
  std::string name;
  std::string directory;
  Manifest manifest;
  std::unique_ptr<FileLock> lock;
};

ActivePackage::ActivePackage(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
ActivePackage::~ActivePackage() {}

int ActivePackage::format() const { return impl_->format; }
const std::string& ActivePackage::name() const { return impl_->name; }
const std::string& ActivePackage::directory() const { return impl_->directory; }
const Manifest& ActivePackage::manifest() const { return impl_->manifest; }

std::string ActivePackage::pathForRole(const std::string& role) const {
  const ManifestFile* file = impl_->manifest.fileForRole(role);
  if (!file) return std::string();
  return ToUTF8(ToPath(impl_->directory) / ToPath(file->name));
}

std::unique_ptr<ActivePackage> ActivePackage::Open(
    const std::string& root, const std::vector<int>& supportedFormats,
    std::string* error) {
  const std::vector<int> formats = DescendingFormats(supportedFormats);
  std::string lastError = "no lexicon package is installed";
  for (std::size_t i = 0; i < formats.size(); ++i) {
    const fs::path formatDirectory =
        ToPath(root) / FormatDirectoryName(formats[i]);
    // Twice: the first read can land in the middle of a switch, where the
    // package it names is already being retired.
    for (int attempt = 0; attempt < 2; ++attempt) {
      std::unique_ptr<Impl> impl(new Impl);
      if (!ReadCurrent(formatDirectory, &impl->name)) continue;
      const fs::path directory =
          formatDirectory / c_packagesName / ToPath(impl->name);
      // the lock first, so the files checked next cannot be deleted under us
      impl->lock = FileLock::TryAcquire(directory / kInUseLockName,
                                        FileLock::Shared, false);
      if (!impl->lock) {
        lastError = "package " + impl->name + " is being removed or is incomplete";
        continue;
      }
      if (!LoadInstalledPackage(formatDirectory, formats[i], impl->name,
                                &impl->manifest, &lastError))
        continue;
      impl->format = formats[i];
      impl->directory = ToUTF8(directory);
      return std::unique_ptr<ActivePackage>(new ActivePackage(std::move(impl)));
    }
  }
  Fail(error, lastError);
  return nullptr;
}

// --- Installer ---------------------------------------------------------------

class Installer::Impl {
 public:
  InstallerOptions options;
  fs::path root;
  std::unique_ptr<FileLock> lock;

  const TrustStore& trust() const {
    return options.trust ? *options.trust : BuiltInTrustStore();
  }

  std::int64_t now() const {
    return options.now ? options.now : (std::int64_t)std::time(nullptr);
  }

  bool supports(int format) const {
    return std::find(options.supportedFormats.begin(),
                     options.supportedFormats.end(),
                     format) != options.supportedFormats.end() &&
           format > 0;
  }

  fs::path formatDirectory(int format) const {
    return root / FormatDirectoryName(format);
  }

  bool currentPackage(int format, std::string* name, Manifest* manifest) const {
    std::string current;
    if (!ReadCurrent(formatDirectory(format), &current)) return false;
    if (!LoadInstalledPackage(formatDirectory(format), format, current,
                              manifest, nullptr))
      return false;
    if (name) *name = current;
    return true;
  }

  // The lowest version a remote manifest may carry: the recorded high-water
  // mark, or the installed version when that is higher or the record is lost.
  bool floorVersion(int format, std::string* version) const {
    bool found = false;
    HighWater mark;
    if (ReadHighWater(formatDirectory(format), trust(), &mark)) {
      *version = mark.version;
      found = true;
    }
    Manifest installed;
    int order;
    if (currentPackage(format, nullptr, &installed) && !installed.isDev() &&
        !trust().isRevoked(installed.keyID) &&
        (!found ||
         (CompareVersions(installed.version, *version, &order) && order > 0))) {
      *version = installed.version;
      found = true;
    }
    return found;
  }

  bool rejectsRollback(const Manifest& manifest, std::string* error) const {
    std::string floor;
    int order;
    if (!floorVersion(manifest.format, &floor)) return false;
    if (!CompareVersions(manifest.version, floor, &order) || order < 0) {
      Fail(error, "version " + manifest.version +
                      " is older than the highest installed, " + floor);
      return true;
    }
    return false;
  }

  bool verifyRemote(const std::string& manifestBytes,
                    const std::string& signatureText, Manifest* manifest,
                    std::string* error) const {
    std::string keyID;
    if (!VerifyManifestSignature(manifestBytes, signatureText, trust(), &keyID,
                                 error, options.verifier))
      return false;
    if (!ParseManifest(manifestBytes, ManifestOrigin::Remote,
                       options.supportedFormats, manifest, error))
      return false;
    if (manifest->keyID != keyID)
      return Fail(error, "manifest names key " + manifest->keyID +
                             " but was signed by " + keyID);
    return true;
  }

  enum RetireResult { Retired, InUse };

  // Out of packages/ in one rename, then deleted, so a half-deleted package
  // is never something current.json could name.
  RetireResult retire(int format, const std::string& name) {
    const fs::path directory =
        formatDirectory(format) / c_packagesName / ToPath(name);
    if (!IsDirectory(directory)) return RemoveTree(directory) ? Retired : InUse;

    std::unique_ptr<FileLock> inUse = FileLock::TryAcquire(
        directory / kInUseLockName, FileLock::Exclusive, true);
    if (!inUse) return InUse;

    const fs::path staging = formatDirectory(format) / c_stagingName;
    if (!MakeDirectories(staging)) return InUse;
    const fs::path trash = staging / (c_trashPrefix + RandomName());
#if defined(_WIN32)
    // A directory cannot be renamed around an open handle. A host that opens
    // the lock in this gap makes the rename fail, which reads as in use.
    inUse.reset();
#endif
    if (!Rename(directory, trash)) return InUse;
    inUse.reset();
    RemoveTree(trash);
    return Retired;
  }

  void touchLastUsed(int format) {
    const fs::path directory = formatDirectory(format);
    if (!IsDirectory(directory)) return;
    std::int64_t last;
    if (readLastUsed(directory, &last) && now() - last < c_secondsPerDay &&
        now() >= last)
      return;
    writeLastUsed(directory);
  }

  static bool readLastUsed(const fs::path& directory, std::int64_t* seconds) {
    std::string bytes;
    if (!ReadWholeFile(directory / c_lastUsedName, 64, &bytes)) return false;
    std::int64_t value = 0;
    std::size_t digits = 0;
    for (; digits < bytes.size() && bytes[digits] >= '0' && bytes[digits] <= '9';
         ++digits) {
      if (digits >= 18) return false;
      value = value * 10 + (bytes[digits] - '0');
    }
    if (!digits) return false;
    *seconds = value;
    return true;
  }

  void writeLastUsed(const fs::path& directory) {
    std::ostringstream text;
    text << now() << "\n";
    WriteFileAtomic(directory / c_lastUsedName, text.str());
  }

  void cleanFormat(int format, CleanupReport* report) {
    const fs::path directory = formatDirectory(format);
    if (!IsDirectory(directory)) return;

    std::string current;
    const bool hasCurrent = ReadCurrent(directory, &current);
    const std::vector<std::string> packages =
        ListDirectory(directory / c_packagesName);
    for (std::size_t i = 0; i < packages.size(); ++i) {
      const std::string& name = packages[i];
      if (hasCurrent && name == current) continue;
      // a developer's local build is theirs to remove
      Manifest manifest;
      if (name.compare(0, 4, "dev-") == 0 &&
          LoadInstalledPackage(directory, format, name, &manifest, nullptr) &&
          manifest.isDev())
        continue;
      const std::string label = FormatDirectoryName(format) + "/" + name;
      if (retire(format, name) == Retired) {
        if (report) report->removed.push_back(label);
      } else if (report) {
        report->inUse.push_back(label);
      }
    }

    // Trash is always ours to finish; other staging entries may only be
    // leftovers once they are a day old.
    const fs::path staging = directory / c_stagingName;
    const std::vector<std::string> staged = ListDirectory(staging);
    for (std::size_t i = 0; i < staged.size(); ++i) {
      const fs::path entry = staging / ToPath(staged[i]);
      if (staged[i].compare(0, std::strlen(c_trashPrefix), c_trashPrefix) == 0 ||
          OlderThan(entry, c_secondsPerDay))
        RemoveTree(entry);
    }

    // temporaries of an atomic write that never reached its rename
    const std::vector<std::string> entries = ListDirectory(directory);
    for (std::size_t i = 0; i < entries.size(); ++i)
      if (entries[i].find(c_temporaryMark) != std::string::npos &&
          OlderThan(directory / ToPath(entries[i]), c_secondsPerDay))
        RemoveTree(directory / ToPath(entries[i]));
  }

  // A format this build does not read: gone once no engine has used it for
  // 30 days, which is the only way an outgrown format's lexicon is reclaimed.
  void cleanForeignFormat(int format, CleanupReport* report) {
    const fs::path directory = formatDirectory(format);
    std::int64_t last;
    if (!readLastUsed(directory, &last)) {
      // no record: start the clock rather than delete on sight
      writeLastUsed(directory);
      return;
    }
    if (now() - last <= c_formatRetentionSeconds) return;

    bool busy = false;
    const std::vector<std::string> packages =
        ListDirectory(directory / c_packagesName);
    for (std::size_t i = 0; i < packages.size(); ++i) {
      const std::string label = FormatDirectoryName(format) + "/" + packages[i];
      if (retire(format, packages[i]) == Retired) {
        if (report) report->removed.push_back(label);
      } else {
        busy = true;
        if (report) report->inUse.push_back(label);
      }
    }
    if (!busy) RemoveTree(directory);
  }
};

Installer::Installer(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Installer::~Installer() {}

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

bool Installer::hasUsablePackage() const {
  for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i)
    if (impl_->currentPackage(impl_->options.supportedFormats[i], nullptr,
                              nullptr))
      return true;
  return false;
}

std::string Installer::installedVersion() const {
  for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i) {
    Manifest manifest;
    if (impl_->currentPackage(impl_->options.supportedFormats[i], nullptr,
                              &manifest))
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
  if (impl_->rejectsRollback(parsed, error)) return ManifestDecision::Rejected;
  if (manifest) *manifest = parsed;

  Manifest installed;
  if (impl_->currentPackage(parsed.format, nullptr, &installed)) {
    int order;
    if (installed.isDev()) {
      if (!policy.replaceDevPackage) return ManifestDecision::NotNewer;
    } else if (CompareVersions(parsed.version, installed.version, &order) &&
               order <= 0) {
      return ManifestDecision::NotNewer;
    }
  }

  if (impl_->now() - parsed.publishedAtEpoch < policy.minimumAgeSeconds)
    return ManifestDecision::TooRecent;
  return ManifestDecision::Install;
}

std::string Installer::createStagingDirectory(int format, std::string* error) {
  if (!impl_->supports(format)) {
    Fail(error, "unsupported format");
    return std::string();
  }
  const fs::path directory =
      impl_->formatDirectory(format) / c_stagingName / RandomName();
  if (!MakeDirectories(directory)) {
    Fail(error, "cannot create a staging directory");
    return std::string();
  }
  return ToUTF8(directory);
}

InstallStatus Installer::install(const std::string& stagingDirectory,
                                 ManifestOrigin origin, std::string* error) {
  const fs::path staging = ToPath(stagingDirectory);

  // Only a directory of ours is ever deleted or moved: f<format>/staging/<x>.
  int format = 0;
  {
    std::error_code ec;
    const fs::path parent = staging.parent_path();
    for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i) {
      const int candidate = impl_->options.supportedFormats[i];
      if (fs::equivalent(
              parent, impl_->formatDirectory(candidate) / c_stagingName, ec) &&
          !ec)
        format = candidate;
    }
    if (!format || !IsDirectory(staging) || staging.filename().empty()) {
      Fail(error, "not a staging directory of this store");
      return InstallStatus::Failed;
    }
  }

  struct Discard {
    fs::path path;
    ~Discard() {
      if (!path.empty()) RemoveTree(path);
    }
  } discard;
  discard.path = staging;

  if (origin == ManifestOrigin::Installed) {
    Fail(error, "origin must be Remote or LocalDev");
    return InstallStatus::Failed;
  }
  if (!impl_->options.probes) {
    Fail(error, "no probe runner: a package cannot be accepted unprobed");
    return InstallStatus::Failed;
  }

  std::string manifestBytes;
  if (!ReadWholeFile(staging / kManifestName, c_maxManifestSize,
                     &manifestBytes)) {
    Fail(error, "cannot read manifest.json");
    return InstallStatus::Rejected;
  }

  Manifest manifest;
  if (origin == ManifestOrigin::Remote) {
    std::string signatureText;
    if (!ReadWholeFile(staging / kSignatureName, c_maxSignatureSize,
                       &signatureText)) {
      Fail(error, "cannot read manifest.json.sig");
      return InstallStatus::Rejected;
    }
    if (!impl_->verifyRemote(manifestBytes, signatureText, &manifest, error) ||
        impl_->rejectsRollback(manifest, error))
      return InstallStatus::Rejected;
  } else if (!ParseManifest(manifestBytes, ManifestOrigin::LocalDev,
                            impl_->options.supportedFormats, &manifest,
                            error)) {
    return InstallStatus::Rejected;
  }
  if (manifest.format != format) {
    Fail(error, "manifest format does not match its staging directory");
    return InstallStatus::Rejected;
  }

  if (!VerifyPackageFiles(stagingDirectory, manifest, error) ||
      !VerifyPackageStructure(stagingDirectory, manifest, error))
    return InstallStatus::Rejected;

  std::string probeError;
  if (!impl_->options.probes->run(stagingDirectory, manifest, &probeError)) {
    Fail(error, "probe failed: " + probeError);
    return InstallStatus::Rejected;
  }
  // again: loading the package must not have left a journal or anything else
  if (!VerifyPackageFiles(stagingDirectory, manifest, error))
    return InstallStatus::Rejected;

  const fs::path formatDirectory = impl_->formatDirectory(format);
  const std::string name = PackageDirectoryName(manifest, manifestBytes);
  const fs::path packages = formatDirectory / c_packagesName;
  const fs::path target = packages / ToPath(name);

  HighWater mark;
  mark.version = manifest.version;
  mark.keyID = manifest.keyID;
  // Before activation: a crash in between leaves the mark one install ahead,
  // which still admits this same version, never an older one.
  const bool recordsMark = origin == ManifestOrigin::Remote;

  std::string current;
  const bool hasCurrent = ReadCurrent(formatDirectory, &current);
  std::error_code ec;
  if (fs::exists(fs::symlink_status(target, ec))) {
    if (hasCurrent && current == name &&
        LoadInstalledPackage(formatDirectory, format, name, nullptr, nullptr)) {
      if (recordsMark && !WriteHighWater(formatDirectory, mark)) {
        Fail(error, "cannot write high-water.json");
        return InstallStatus::Failed;
      }
      return InstallStatus::AlreadyInstalled;
    }
    if (impl_->retire(format, name) != Impl::Retired) {
      Fail(error, "a damaged copy of " + name + " is still in use");
      return InstallStatus::Failed;
    }
  }

  // Created before the move so the package is never visible without its lock.
  {
    std::ofstream lockFile(staging / kInUseLockName,
                           std::ios::binary | std::ios::app);
    if (!lockFile) {
      Fail(error, "cannot create in-use.lock");
      return InstallStatus::Failed;
    }
  }
  bool synced = SyncFile(staging / kManifestName);
  for (std::size_t i = 0; i < manifest.files.size(); ++i)
    synced = SyncFile(staging / ToPath(manifest.files[i].name)) && synced;
  SyncDirectory(staging);
  if (!synced || !MakeDirectories(packages)) {
    Fail(error, "cannot flush the package to disk");
    return InstallStatus::Failed;
  }

  if (recordsMark && !WriteHighWater(formatDirectory, mark)) {
    Fail(error, "cannot write high-water.json");
    return InstallStatus::Failed;
  }
  if (!Rename(staging, target)) {
    Fail(error, "cannot move the package into packages/");
    return InstallStatus::Failed;
  }
  discard.path.clear();
  SyncDirectory(packages);

  if (!WriteCurrent(formatDirectory, name)) {
    // not current, so the next cleanup takes it away
    Fail(error, "cannot write current.json");
    return InstallStatus::Failed;
  }

  cleanup(nullptr);
  return InstallStatus::Installed;
}

void Installer::cleanup(CleanupReport* report) {
  for (std::size_t i = 0; i < impl_->options.supportedFormats.size(); ++i) {
    const int format = impl_->options.supportedFormats[i];
    impl_->touchLastUsed(format);
    impl_->cleanFormat(format, report);
  }

  const std::vector<std::string> entries = ListDirectory(impl_->root);
  for (std::size_t i = 0; i < entries.size(); ++i) {
    const int format = FormatOfDirectoryName(entries[i]);
    if (!format || impl_->supports(format) ||
        !IsDirectory(impl_->root / ToPath(entries[i])))
      continue;
    impl_->cleanForeignFormat(format, report);
  }
}

}  // namespace LexiconV2
}  // namespace ChiaKey
