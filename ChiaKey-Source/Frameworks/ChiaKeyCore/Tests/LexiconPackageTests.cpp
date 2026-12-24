// Builds small V2 packages and drives them through manifest parsing,
// signature checks, installation and cleanup, including the ways each of
// those is meant to refuse. Needs no lexicon and no network.
//
//   LexiconPackageTests <scratch directory>
//   LexiconPackageTests --verify <point hex> <manifest> <signature>
#include <sqlite3.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <map>

#include "BigramStore.h"
#include "BigramStoreWriter.h"
#include "ContextStoreWriter.h"
#include "ChiaKeyCore/LexiconDownload.h"
#include "LexiconPackageInternal.h"

using namespace ChiaKey::LexiconV2;
namespace fs = std::filesystem;
using std::string;
using std::vector;

static int failures = 0;
#define CHECK(condition) do { if (!(condition)) { \
  std::cerr << "FAIL " << __LINE__ << ": " << #condition << std::endl; \
  ++failures; } } while (0)

// --- helpers -----------------------------------------------------------------

static string ReadAll(const fs::path& path) {
  std::ifstream in(path, std::ios::binary);
  return string((std::istreambuf_iterator<char>(in)),
                std::istreambuf_iterator<char>());
}

static void WriteAll(const fs::path& path, const string& bytes) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  out.write(bytes.data(), (std::streamsize)bytes.size());
}

static string Hex(const string& bytes) { return ToHex(bytes); }

// Installed files are read-only, which Windows refuses to delete.
static void MakeWritable(const fs::path& path) {
  std::error_code ec;
  fs::permissions(path, fs::perms::owner_write, fs::perm_options::add, ec);
}

static void RemoveAll(const fs::path& root) {
  std::error_code ec;
  for (fs::recursive_directory_iterator it(root, ec), end; !ec && it != end;
       it.increment(ec)) {
    std::error_code ignored;
    if (it->is_regular_file(ignored)) MakeWritable(it->path());
  }
  fs::remove_all(root, ec);
}

static bool Writable(const fs::path& path) {
  return (fs::status(path).permissions() & fs::perms::owner_write) !=
         fs::perms::none;
}

static string Base64(const string& bytes) {
  static const char alphabet[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  string out;
  for (size_t i = 0; i < bytes.size(); i += 3) {
    unsigned chunk = (unsigned char)bytes[i] << 16;
    if (i + 1 < bytes.size()) chunk |= (unsigned char)bytes[i + 1] << 8;
    if (i + 2 < bytes.size()) chunk |= (unsigned char)bytes[i + 2];
    out.push_back(alphabet[chunk >> 18]);
    out.push_back(alphabet[(chunk >> 12) & 63]);
    out.push_back(i + 1 < bytes.size() ? alphabet[(chunk >> 6) & 63] : '=');
    out.push_back(i + 2 < bytes.size() ? alphabet[chunk & 63] : '=');
  }
  return out;
}

static string Replaced(string text, const string& from, const string& to) {
  const size_t at = text.find(from);
  if (at == string::npos) {
    std::cerr << "Replaced: no \"" << from << "\"" << std::endl;
    ++failures;
    return text;
  }
  return text.replace(at, from.size(), to);
}

// Stands in for the curve so the flow tests can sign whatever they build:
// a signature is good when r is SHA-256(point || digest) and s is 1.
static const string c_fakeS = string(31, '\0') + '\x01';

static string FakeR(const string& point, const string& digest) {
  SHA256 hash;
  hash.update(point.data(), point.size());
  hash.update(digest.data(), digest.size());
  string r = hash.finish();
  r[0] = (char)(r[0] | 1);
  return r;
}

static bool FakeCheck(const string& point, const string& digest,
                      const string& r, const string& s) {
  return r == FakeR(point, digest) && s == c_fakeS;
}

struct TestKey {
  string id;
  string pointHex;
};

static TestKey MakeKey(const string& id, char fill) {
  TestKey key;
  key.id = id;
  key.pointHex = "04" + Hex(string(64, fill));
  return key;
}

static string Sign(const TestKey& key, const string& manifestBytes) {
  string point;
  DecodeHex(key.pointHex, &point);
  SHA256 hash;
  hash.update(manifestBytes.data(), manifestBytes.size());
  return Base64(EncodeSignatureDER(FakeR(point, hash.finish()), c_fakeS)) +
         "\n";
}

class FakeProbes : public ProbeRunner {
 public:
  int runs = 0;
  bool pass = true;
  // a file the "engine" leaves behind in the package, if any
  string litter;
  // engines must see the data files exactly as installed
  bool sawWritableFile = false;

  bool run(const string& directory, const Manifest& manifest,
           string* error) override {
    ++runs;
    if (!litter.empty()) WriteAll(fs::u8path(directory) / litter, "x");
    for (size_t i = 0; i < manifest.files.size(); ++i)
      if (Writable(fs::u8path(directory) / manifest.files[i].name))
        sawWritableFile = true;
    if (manifest.probes.empty() || !pass) {
      *error = "expected 你好";
      return false;
    }
    return true;
  }
};

static const string c_pairing = "0123456789abcdef";
static const TestKey c_keyA = MakeKey("2026a", 'A');
static const TestKey c_keyB = MakeKey("2026b", 'B');
// 2027-01-12T03:00:00Z
static const std::int64_t c_published = 1799722800;
static const std::int64_t c_day = 24 * 60 * 60;

static void Execute(sqlite3* db, const string& sql) {
  char* message = 0;
  if (sqlite3_exec(db, sql.c_str(), 0, 0, &message) != SQLITE_OK) {
    std::cerr << "sqlite: " << (message ? message : "?") << std::endl;
    ++failures;
  }
  sqlite3_free(message);
}

struct PackageSpec {
  string version = "2027.01.3";
  TestKey key = c_keyA;
  // the key that actually signs; differs from key to forge a key_id
  TestKey signer = c_keyA;
  bool signerSet = false;
  string schemaVersion = "2";
  string pairingInDatabase = Hex(c_pairing);
  string extraSQL;
  // 3 adds chars.ckc and trigrams.ckt, written with contextPairing
  int format = 2;
  string contextPairing = c_pairing;
  // runs on the data files before the manifest records their hashes
  std::function<void(const fs::path&)> beforeManifest;
  // runs after everything is written and signed
  std::function<void(const fs::path&)> afterSigning;
  // edits the manifest text before it is signed
  std::function<string(const string&)> editManifest;
};

static void WriteDatabase(const fs::path& path, const PackageSpec& spec) {
  sqlite3* db = 0;
  CHECK(sqlite3_open(path.u8string().c_str(), &db) == SQLITE_OK);
  Execute(db,
          "CREATE TABLE cooked_information (key, value);"
          "CREATE TABLE prepopulated_service_data (key, value);"
          "CREATE TABLE unigrams (qstring, current, probability, backoff);"
          "CREATE TABLE chiaki_db_metadata (key, value);"
          "CREATE TABLE parameters (key, value);"
          "INSERT INTO unigrams VALUES ('a', '甲', -3.0, -0.5);"
          "INSERT INTO parameters VALUES ('phrase_length_bonus', '0.5');");
  Execute(db, "INSERT INTO chiaki_db_metadata VALUES ('schema_version', '" +
                  spec.schemaVersion + "');");
  if (!spec.pairingInDatabase.empty())
    Execute(db, "INSERT INTO chiaki_db_metadata VALUES ('pairing_id', '" +
                    spec.pairingInDatabase + "');");
  if (!spec.extraSQL.empty()) Execute(db, spec.extraSQL);
  sqlite3_close(db);
}

static void WriteStore(const fs::path& path) {
  Senshu::BigramStoreWriter writer;
  writer.addEntry("!", "");
  writer.addEntry("a", "甲");
  writer.addEntry("b", "乙");
  CHECK(writer.addRow("!", "", "a", "甲", -1.5));
  CHECK(writer.addRow("a", "甲", "b", "乙", -2.0));
  string error;
  CHECK(writer.write(path.u8string(), c_pairing, &error));
}

static void WriteContextStores(const fs::path& directory,
                               const string& pairing) {
  Senshu::CharPairStoreWriter chars;
  CHECK(chars.add("甲", "乙", 1.0));
  Senshu::TrigramStoreWriter trigrams;
  CHECK(trigrams.add("甲", "乙", "丙", 0.5));
  string error;
  CHECK(chars.write((directory / "chars.ckc").u8string(), pairing, &error));
  CHECK(trigrams.write((directory / "trigrams.ckt").u8string(), pairing, &error));
}

static string FileEntry(const fs::path& directory, const char* role,
                        const char* name) {
  const string bytes = ReadAll(directory / name);
  return string("    {\"role\": \"") + role + "\", \"name\": \"" + name +
         "\", \"size\": " + std::to_string(bytes.size()) +
         ", \"sha256\": \"" + SHA256Hex(bytes) + "\"}";
}

static string ManifestText(const fs::path& directory, const string& version,
                           const string& keyID, int format = 2) {
  const string database = ReadAll(directory / "lexicon.db");
  const string store = ReadAll(directory / "bigrams.ckb");
  const string contextStores =
      format >= 3 ? ",\n" + FileEntry(directory, "char-pair-store", "chars.ckc") +
                        ",\n" +
                        FileEntry(directory, "trigram-store", "trigrams.ckt")
                  : string();
  return "{\n"
         "  \"format\": " + std::to_string(format) + ",\n"
         "  \"version\": \"" + version + "\",\n"
         "  \"published_at\": \"2027-01-12T03:00:00Z\",\n"
         "  \"key_id\": \"" + keyID + "\",\n"
         "  \"files\": [\n"
         "    {\"role\": \"lexicon-db\", \"name\": \"lexicon.db\", \"size\": " +
         std::to_string(database.size()) + ", \"sha256\": \"" +
         SHA256Hex(database) + "\"},\n"
         "    {\"role\": \"bigram-store\", \"name\": \"bigrams.ckb\", \"size\": " +
         std::to_string(store.size()) + ", \"sha256\": \"" +
         SHA256Hex(store) + "\"}" + contextStores + "\n"
         "  ],\n"
         "  \"probes\": [\n"
         "    {\"layout\": \"Standard\", \"keys\": \"su3cl3\", \"expect\": \"你好\"}\n"
         "  ]\n"
         "}\n";
}

// Fills a directory the way a downloader would. Returns the manifest bytes.
static string BuildPackage(const fs::path& directory, const PackageSpec& spec) {
  fs::create_directories(directory);
  WriteDatabase(directory / "lexicon.db", spec);
  WriteStore(directory / "bigrams.ckb");
  if (spec.format >= 3) WriteContextStores(directory, spec.contextPairing);
  if (spec.beforeManifest) spec.beforeManifest(directory);
  string manifest =
      ManifestText(directory, spec.version, spec.key.id, spec.format);
  if (spec.editManifest) manifest = spec.editManifest(manifest);
  WriteAll(directory / kManifestName, manifest);
  WriteAll(directory / kSignatureName,
            Sign(spec.signerSet ? spec.signer : spec.key, manifest));
  if (spec.afterSigning) spec.afterSigning(directory);
  return manifest;
}

struct Store {
  fs::path root;
  TrustStore trust;
  FakeProbes probes;
  std::int64_t now = c_published + 10 * c_day;
  // what the tests before format 3 were written for
  vector<int> formats = vector<int>(1, 2);

  explicit Store(const fs::path& path) : root(path) {
    RemoveAll(root);
    PublicKey a, b;
    a.keyID = c_keyA.id;
    a.pointHex = c_keyA.pointHex;
    b.keyID = c_keyB.id;
    b.pointHex = c_keyB.pointHex;
    trust.keys.push_back(a);
    trust.keys.push_back(b);
  }

  InstallerOptions options() {
    InstallerOptions options;
    options.root = root.u8string();
    options.trust = &trust;
    options.verifySignature = &FakeCheck;
    options.probes = &probes;
    options.now = now;
    options.supportedFormats = formats;
    return options;
  }

  std::unique_ptr<Installer> acquire() {
    string error;
    std::unique_ptr<Installer> installer = Installer::Acquire(options(), &error);
    if (!installer) std::cerr << "acquire: " << error << std::endl;
    return installer;
  }

  InstallStatus install(const PackageSpec& spec, string* error = 0,
                        bool dev = false) {
    std::unique_ptr<Installer> installer = acquire();
    if (!installer) return InstallStatus::Failed;
    const string staging = installer->createStagingDirectory(spec.format);
    lastStaging = fs::u8path(staging);
    BuildPackage(lastStaging, spec);
    string detail;
    const InstallStatus status = dev ? installer->installDev(staging, &detail)
                                     : installer->install(staging, &detail);
    if (error) *error = detail;
    return status;
  }

  fs::path formatDirectory(int format = 2) const {
    return root / ("f" + std::to_string(format));
  }
  string current() const { return ReadAll(formatDirectory() / "current.json"); }
  string highWater() const {
    return ReadAll(formatDirectory() / "high-water.json");
  }

  vector<string> packages() const {
    vector<string> names;
    std::error_code ec;
    for (fs::directory_iterator it(formatDirectory() / "packages", ec), end;
         !ec && it != end; it.increment(ec))
      names.push_back(it->path().filename().u8string());
    std::sort(names.begin(), names.end());
    return names;
  }

  std::unique_ptr<ActivePackage> open(string* error = 0) const {
    return ActivePackage::Open(root.u8string(), formats, error);
  }

  fs::path lastStaging;
};

static PackageSpec Version(const string& version) {
  PackageSpec spec;
  spec.version = version;
  return spec;
}

static bool Contains(const string& text, const string& part) {
  return text.find(part) != string::npos;
}

static void Age(const fs::path& path, int hours) {
  fs::last_write_time(path, fs::file_time_type::clock::now() -
                                std::chrono::hours(hours));
}

// --- hashing and encodings ---------------------------------------------------

static void TestSHA256() {
  CHECK(SHA256Hex("") ==
        "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
  CHECK(SHA256Hex("abc") ==
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
  CHECK(SHA256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq") ==
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
  CHECK(SHA256Hex(string(1000000, 'a')) ==
        "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");

  // every split of the input across update() calls gives the same digest
  const string text(200, 'x');
  for (size_t cut = 0; cut <= text.size(); cut += 7) {
    SHA256 hash;
    hash.update(text.data(), cut);
    hash.update(text.data() + cut, text.size() - cut);
    CHECK(ToHex(hash.finish()) == SHA256Hex(text));
  }
}

static void TestEncodings() {
  string bytes;
  CHECK(DecodeBase64("aGVsbG8=", &bytes) && bytes == "hello");
  CHECK(DecodeBase64("aGVs\nbG8=\r\n", &bytes) && bytes == "hello");
  CHECK(DecodeBase64("aGk=", &bytes) && bytes == "hi");
  CHECK(!DecodeBase64("", &bytes));
  CHECK(!DecodeBase64("aGVsbG8", &bytes));
  CHECK(!DecodeBase64("aGVsbG8= ", &bytes));
  CHECK(!DecodeBase64("aGV*bG8=", &bytes));
  CHECK(!DecodeBase64("aG=sbG8=", &bytes));
  CHECK(!DecodeBase64("a===", &bytes));
  // same value, non-zero bits under the padding
  CHECK(!DecodeBase64("aGl=", &bytes));

  CHECK(DecodeHex("00ff10", &bytes) && bytes == string("\x00\xff\x10", 3));
  CHECK(!DecodeHex("0", &bytes));
  CHECK(!DecodeHex("zz", &bytes));

  const string r = string(31, '\0') + '\x05';
  const string s = '\x80' + string(31, '\x01');
  const string der = EncodeSignatureDER(r, s);
  string parsedR, parsedS;
  CHECK(ParseSignatureDER(der, &parsedR, &parsedS));
  CHECK(parsedR == r && parsedS == s);

  CHECK(!ParseSignatureDER("", &parsedR, &parsedS));
  CHECK(!ParseSignatureDER(der + '\0', &parsedR, &parsedS));
  CHECK(!ParseSignatureDER(der.substr(0, der.size() - 1), &parsedR, &parsedS));
  // zero, negative, and a needlessly padded integer
  CHECK(!ParseSignatureDER(string("\x30\x06\x02\x01\x00\x02\x01\x01", 8),
                           &parsedR, &parsedS));
  CHECK(!ParseSignatureDER(string("\x30\x06\x02\x01\x81\x02\x01\x01", 8),
                           &parsedR, &parsedS));
  CHECK(!ParseSignatureDER(string("\x30\x07\x02\x02\x00\x01\x02\x01\x01", 9),
                           &parsedR, &parsedS));
  // long-form length where the short form fits
  CHECK(!ParseSignatureDER(string("\x30\x81\x06\x02\x01\x01\x02\x01\x01", 9),
                           &parsedR, &parsedS));
  CHECK(ParseSignatureDER(string("\x30\x06\x02\x01\x01\x02\x01\x01", 8),
                          &parsedR, &parsedS));
}

// A signature made by OpenSSL, so the platform's curve code is checked
// against an independent implementation on every platform that has one.
static void TestPlatformSignature() {
#if defined(__APPLE__) || defined(_WIN32) || defined(CHIAKEY_OPENSSL_VERIFIER)
  const string message = "{\"format\":2,\"note\":\"known-answer vector\"}";
  const string signature =
      "MEYCIQDooY5U2/ciAJM2Egd2IZHqaLbhbuoKYbbV6QIAYsRe1wIhALzMyTzREr4xa9ZcMi9a"
      "y0rOnW0LIW834r6CaWrnHGRF";
  PublicKey key;
  key.keyID = "kat";
  key.pointHex =
      "04dccb933669de38c3212fd7f8a8bb67c1c438e4339bedc0ffba200dfdbda968869e3161"
      "2b45a44138e8da46ff57c06d18d6a2f2cba3b820ba6540eb1a79d772d3";
  TrustStore trust;
  trust.keys.push_back(key);

  CHECK(SHA256Hex(message) ==
        "c2988a91f4e84f3c36c039e7c42d58c7ec59d501cc24ac795850dab7f1d5efeb");

  string keyID, error;
  CHECK(VerifyManifestSignature(message, signature, trust, 0, &keyID, &error));
  CHECK(keyID == "kat");

  CHECK(!VerifyManifestSignature(message + " ", signature, trust, 0, &keyID));
  string flipped = signature;
  flipped[20] = flipped[20] == 'A' ? 'B' : 'A';
  CHECK(!VerifyManifestSignature(message, flipped, trust, 0, &keyID));

  // a valid point that is not the signer's
  TrustStore other;
  PublicKey wrong = key;
  wrong.pointHex =
      "046b17d1f2e12c4247f8bce6e563a440f277037d812deb33a0f4a13945d898c2964fe342"
      "e2fe1a7f9b8ee7eb4a7c0f9e162bce33576b315ececbb6406837bf51f5";
  other.keys.push_back(wrong);
  CHECK(!VerifyManifestSignature(message, signature, other, 0, &keyID));

  // not on the curve
  PublicKey broken = key;
  broken.pointHex[10] = broken.pointHex[10] == '0' ? '1' : '0';
  other.keys[0] = broken;
  CHECK(!VerifyManifestSignature(message, signature, other, 0, &keyID));

  trust.revokedKeyIDs.push_back("kat");
  CHECK(!VerifyManifestSignature(message, signature, trust, 0, &keyID));
  CHECK(!VerifyManifestSignature(message, signature, BuiltInTrustStore(), 0,
                                 &keyID));
#endif

  // the release key, and nothing the test key signed verifies against it
  const TrustStore& builtIn = BuiltInTrustStore();
  CHECK(builtIn.keys.size() == 1 && builtIn.keys[0].keyID == "2026a" &&
        builtIn.keys[0].pointHex.size() == 130 &&
        builtIn.keys[0].pointHex.compare(0, 2, "04") == 0);
  CHECK(builtIn.revokedKeyIDs.empty());
}

// --- manifest ----------------------------------------------------------------

static const char* const c_goodManifest =
    "{\"format\": 2, \"version\": \"2027.01.3\","
    " \"published_at\": \"2027-01-12T03:00:00Z\", \"key_id\": \"2026a\","
    " \"files\": ["
    "{\"role\": \"lexicon-db\", \"name\": \"lexicon.db\", \"size\": 31457280,"
    " \"sha256\": \"1111111111111111111111111111111111111111111111111111111111111111\"},"
    "{\"role\": \"bigram-store\", \"name\": \"bigrams.ckb\", \"size\": 72980000,"
    " \"sha256\": \"2222222222222222222222222222222222222222222222222222222222222222\"}],"
    " \"probes\": [{\"layout\": \"Standard\", \"keys\": \"su3cl3\","
    " \"expect\": \"\\u4f60\\u597d\"}]}";

static bool Parses(const string& text,
                   ManifestOrigin origin = ManifestOrigin::Remote) {
  Manifest manifest;
  string error;
  const bool ok =
      ParseManifest(text, origin, SupportedFormats(), &manifest, &error);
  CHECK(ok || !error.empty());
  return ok;
}

static void TestManifest() {
  const string good = c_goodManifest;
  Manifest manifest;
  string error;
  CHECK(ParseManifest(good, ManifestOrigin::Remote, SupportedFormats(),
                      &manifest, &error));
  CHECK(manifest.format == 2);
  CHECK(manifest.version == "2027.01.3");
  CHECK(manifest.publishedAtEpoch == c_published);
  CHECK(manifest.keyID == "2026a");
  CHECK(manifest.files.size() == 2);
  CHECK(manifest.fileForRole(kRoleLexiconDatabase)->size == 31457280);
  CHECK(manifest.fileForRole(kRoleBigramStore)->name == "bigrams.ckb");
  CHECK(!manifest.fileForRole("other"));
  CHECK(manifest.probes.size() == 1 && manifest.probes[0].expect == "你好");
  CHECK(PackageDirectoryName(manifest, good) ==
        "2027.01.3-" + SHA256Hex(good).substr(0, 12));

  // an unknown field is not a reason to refuse: optional ones can be added
  CHECK(Parses(Replaced(good, "{\"format\"", "{\"note\": [1, {\"a\": null}], \"format\"")));

  // format gate
  CHECK(!Parses(Replaced(good, "\"format\": 2", "\"format\": 3")));
  CHECK(!Parses(Replaced(good, "\"format\": 2", "\"format\": \"2\"")));
  CHECK(!Parses(Replaced(good, "\"format\": 2", "\"format\": 2.0")));
  CHECK(!Parses(Replaced(good, "\"format\": 2", "\"format\": -2")));
  CHECK(!ParseManifest(good, ManifestOrigin::Remote, vector<int>(1, 3),
                       &manifest, &error));

  // every field is required
  const char* const fields[] = {"\"format\"",   "\"version\"", "\"published_at\"",
                                "\"key_id\"",   "\"files\"",   "\"probes\"",
                                "\"role\"",     "\"name\"",    "\"size\"",
                                "\"sha256\"",   "\"layout\"",  "\"keys\"",
                                "\"expect\""};
  for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); ++i)
    CHECK(!Parses(Replaced(good, fields[i], "\"x\"")));

  // version
  CHECK(!Parses(Replaced(good, "2027.01.3", "dev")));
  CHECK(Parses(Replaced(good, "2027.01.3", "dev"), ManifestOrigin::LocalDev));
  CHECK(!Parses(good, ManifestOrigin::LocalDev));
  CHECK(Parses(good, ManifestOrigin::Installed));
  CHECK(Parses(Replaced(good, "2027.01.3", "dev"), ManifestOrigin::Installed));
  const char* const badVersions[] = {"2027.1.3",  "2027.13.1", "2027.00.1",
                                     "2027.01.03", "2027.01",   "2027.01.",
                                     "2027.01.x",  "v2027.01.3", "2027-01-3",
                                     "DEV",        "2027.01.3 "};
  for (size_t i = 0; i < sizeof(badVersions) / sizeof(badVersions[0]); ++i)
    CHECK(!Parses(Replaced(good, "2027.01.3", badVersions[i])));
  CHECK(Parses(Replaced(good, "2027.01.3", "2027.12.120")));
  CHECK(Parses(Replaced(good, "2027.01.3", "2027.01.0")));

  // published_at, key_id
  CHECK(!Parses(Replaced(good, "2027-01-12T03:00:00Z", "2027-01-12")));
  CHECK(!Parses(Replaced(good, "2027-01-12T03:00:00Z", "2027-02-30T03:00:00Z")));
  CHECK(!Parses(Replaced(good, "2027-01-12T03:00:00Z", "2027-01-12T03:00:00+08")));
  CHECK(!Parses(Replaced(good, "\"2026a\"", "\"../x\"")));
  CHECK(!Parses(Replaced(good, "\"2026a\"", "\"\"")));

  // roles
  CHECK(!Parses(Replaced(good, "\"bigram-store\"", "\"lexicon-db\"")));
  CHECK(!Parses(Replaced(good, "\"bigram-store\"", "\"model\"")));
  const string oneFile = good.substr(0, good.find(",{\"role\": \"bigram-store\"")) +
                         good.substr(good.find("], \"probes\""));
  CHECK(!Parses(oneFile));
  const string thirdFile = Replaced(
      good, "], \"probes\"",
      ",{\"role\": \"extra\", \"name\": \"extra.bin\", \"size\": 1, \"sha256\": "
      "\"3333333333333333333333333333333333333333333333333333333333333333\"}],"
      " \"probes\"");
  CHECK(!Parses(thirdFile));

  // names
  const char* const badNames[] = {"../lexicon.db", "a/b",          "a\\\\b",
                                  ".hidden",       "manifest.json", "IN-USE.LOCK",
                                  "manifest.json.sig", "BIGRAMS.CKB", "name.",
                                  "a b",           "",              "-x",
                                  "詞庫.db"};
  for (size_t i = 0; i < sizeof(badNames) / sizeof(badNames[0]); ++i)
    CHECK(!Parses(Replaced(good, "\"lexicon.db\"",
                           string("\"") + badNames[i] + "\"")));

  // size and hash
  CHECK(!Parses(Replaced(good, "31457280", "0")));
  CHECK(!Parses(Replaced(good, "31457280", "4294967296")));
  CHECK(!Parses(Replaced(good, "31457280", "99999999999999999999999")));
  CHECK(!Parses(Replaced(good, "31457280", "\"31457280\"")));
  CHECK(!Parses(Replaced(good, "1111111111", "111111111")));
  CHECK(!Parses(Replaced(good, "1111111111", "AAAAAAAAAA")));
  CHECK(!Parses(Replaced(good, "1111111111", "gggggggggg")));

  // probes
  CHECK(!Parses(good.substr(0, good.find("[{\"layout\"")) + "[]}"));
  CHECK(!Parses(Replaced(good, "\"su3cl3\"", "\"\"")));
  CHECK(!Parses(Replaced(good, "\"su3cl3\"", "7")));

  // JSON strictness
  CHECK(!Parses(""));
  CHECK(!Parses("[]"));
  CHECK(!Parses("null"));
  CHECK(!Parses(good + "x"));
  CHECK(!Parses(good + good));
  CHECK(!Parses(good.substr(0, good.size() - 1)));
  CHECK(!Parses("\xef\xbb\xbf" + good));
  CHECK(!Parses(Replaced(good, "{\"format\": 2,", "{\"format\": 2, \"format\": 2,")));
  CHECK(!Parses(Replaced(good, "\"probes\"", "\"version\": \"2099.01.1\", \"probes\"")));
  CHECK(!Parses(Replaced(good, "\\u4f60", "\\ud83d")));
  CHECK(!Parses(Replaced(good, "\\u4f60", "\\u0000")));
  CHECK(!Parses(Replaced(good, "\\u4f60", "\xff")));
  CHECK(!Parses(Replaced(good, "\\u4f60", "\\x41")));
  CHECK(!Parses(Replaced(good, "Standard", "Stan\ndard")));
  CHECK(!Parses(string(70 * 1024, ' ') + good));
  CHECK(!Parses(string(64, '[') + string(64, ']')));

  int order = 0;
  CHECK(CompareVersions("2027.01.3", "2027.01.3", &order) && order == 0);
  CHECK(CompareVersions("2027.01.3", "2027.01.10", &order) && order < 0);
  CHECK(CompareVersions("2027.02.1", "2027.01.10", &order) && order > 0);
  CHECK(CompareVersions("2026.12.9", "2027.01.1", &order) && order < 0);
  CHECK(!CompareVersions("dev", "2027.01.1", &order));
  CHECK(!CompareVersions("2027.01.1", "", &order));
}

// --- install -----------------------------------------------------------------

static void TestInstall(const fs::path& base) {
  Store store(base / "install");
  string error;

  CHECK(!store.open(&error));
  CHECK(!error.empty());
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer && installer->installedVersion().empty());
    CHECK(installer->installedVersion().empty());

    // one installer at a time
    CHECK(!Installer::Acquire(store.options(), &error));
    CHECK(Contains(error, "install.lock"));
  }

  CHECK(store.install(Version("2027.01.3"), &error) == InstallStatus::Installed);
  CHECK(store.probes.runs == 1);
  CHECK(store.packages().size() == 1);
  CHECK(!fs::exists(store.lastStaging));
  const string name = store.packages()[0];
  CHECK(name.compare(0, 10, "2027.01.3-") == 0 && name.size() == 22);
  CHECK(store.current() == "{\"schema\": 1, \"package\": \"" + name + "\"}\n");
  CHECK(store.highWater() ==
        "{\"schema\": 1, \"version\": \"2027.01.3\", \"key_id\": \"2026a\"}\n");
  CHECK(fs::exists(store.formatDirectory() / "packages" / name / kInUseLockName));
  CHECK(fs::exists(store.formatDirectory() / "last-used"));

  {
    std::unique_ptr<ActivePackage> active = store.open(&error);
    CHECK(active);
    if (active) {
      CHECK(active->name() == name);
      CHECK(active->manifest().version == "2027.01.3");
      CHECK(fs::exists(fs::u8path(active->pathForRole(kRoleLexiconDatabase))));
      CHECK(fs::exists(fs::u8path(active->pathForRole(kRoleBigramStore))));
      CHECK(active->pathForRole("other").empty());
      // so SQLite opens the lexicon read-only, whatever the engine asks for
      CHECK(!Writable(fs::u8path(active->pathForRole(kRoleLexiconDatabase))));
      CHECK(!Writable(fs::u8path(active->pathForRole(kRoleBigramStore))));
      CHECK(!store.probes.sawWritableFile);
    }
  }

  // the same bytes again are not a second copy
  CHECK(store.install(Version("2027.01.3")) == InstallStatus::AlreadyInstalled);
  CHECK(store.packages().size() == 1);
  CHECK(!fs::exists(store.lastStaging));

  // a newer one replaces it, and the old one is gone at once when unused
  CHECK(store.install(Version("2027.02.1")) == InstallStatus::Installed);
  CHECK(store.packages().size() == 1);
  CHECK(store.packages()[0].compare(0, 10, "2027.02.1-") == 0);
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->installedVersion() == "2027.02.1");
  }

  // install() takes only a staging directory it handed out itself, so no
  // path, however it is spelled, makes it delete or move anything else
  const fs::path outside = base / "outside";
  BuildPackage(outside, Version("2027.03.1"));
  {
    std::unique_ptr<Installer> installer = store.acquire();
    const string mine = installer->createStagingDirectory(2);
    const string notMine[] = {
        outside.u8string(),
        (store.formatDirectory() / "packages").u8string(),
        (store.formatDirectory() / "staging").u8string(),
        mine + "/..",
        mine + "/.",
        mine + "/",
        ""};
    for (size_t i = 0; i < sizeof(notMine) / sizeof(notMine[0]); ++i) {
      CHECK(installer->install(notMine[i], &error) == InstallStatus::Failed);
      CHECK(installer->installDev(notMine[i], &error) == InstallStatus::Failed);
    }
    CHECK(fs::exists(outside / "lexicon.db"));
    CHECK(fs::exists(fs::u8path(mine)));
    CHECK(store.packages().size() == 1);
    CHECK(store.open());
    CHECK(installer->createStagingDirectory(4, &error).empty());

    // one handed out by an earlier installer is not this one's either
    CHECK(installer->install(store.lastStaging.u8string(), &error) ==
          InstallStatus::Failed);

    // and a directory is good for one install
    BuildPackage(fs::u8path(mine), Version("2027.02.1"));
    CHECK(installer->install(mine, &error) == InstallStatus::AlreadyInstalled);
    CHECK(installer->install(mine, &error) == InstallStatus::Failed);
  }

  // a staging directory never installed goes away with its installer
  fs::path abandoned;
  {
    std::unique_ptr<Installer> installer = store.acquire();
    abandoned = fs::u8path(installer->createStagingDirectory(2));
    BuildPackage(abandoned, Version("2027.03.1"));
    // however long the download has been running, it is not a leftover
    Age(abandoned, 25);
    installer->cleanup(0);
    CHECK(fs::exists(abandoned / "lexicon.db"));
  }
  CHECK(!fs::exists(abandoned));

  // no probe runner, no install
  {
    InstallerOptions options = store.options();
    options.probes = 0;
    std::unique_ptr<Installer> installer = Installer::Acquire(options);
    const string staging = installer->createStagingDirectory(2);
    BuildPackage(fs::u8path(staging), Version("2027.03.1"));
    CHECK(installer->install(staging, &error) == InstallStatus::Failed);
    CHECK(!fs::exists(fs::u8path(staging)));
    CHECK(store.packages()[0].compare(0, 10, "2027.02.1-") == 0);
  }
}

static void TestManifestDecisions(const fs::path& base) {
  Store store(base / "decisions");
  const fs::path scratch = base / "decisions-scratch";
  UpdatePolicy policy;
  UpdatePolicy immediate;
  immediate.minimumAgeSeconds = 0;
  string error;
  Manifest manifest;

  const string first = BuildPackage(scratch / "a", Version("2027.01.3"));
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->checkManifest(first, Sign(c_keyA, first), policy,
                                   &manifest, &error) == ManifestDecision::Install);
    CHECK(manifest.version == "2027.01.3");

    // signature problems
    CHECK(installer->checkManifest(first + " ", Sign(c_keyA, first), policy, 0,
                                   &error) == ManifestDecision::Rejected);
    CHECK(Contains(error, "signature"));
    CHECK(installer->checkManifest(first, "", policy) ==
          ManifestDecision::Rejected);
    CHECK(installer->checkManifest(first, "not base64!", policy) ==
          ManifestDecision::Rejected);
    CHECK(installer->checkManifest(first, Sign(MakeKey("x", 'X'), first),
                                   policy) == ManifestDecision::Rejected);
    // signed by a trusted key, but not the one the manifest names
    CHECK(installer->checkManifest(first, Sign(c_keyB, first), policy, 0,
                                   &error) == ManifestDecision::Rejected);
    CHECK(Contains(error, "signed by"));

    // a correctly signed manifest can still be one this build must not take
    const string dev = Replaced(first, "2027.01.3", "dev");
    CHECK(installer->checkManifest(dev, Sign(c_keyA, dev), policy, 0, &error) ==
          ManifestDecision::Rejected);
    const string future = Replaced(first, "\"format\": 2", "\"format\": 3");
    CHECK(installer->checkManifest(future, Sign(c_keyA, future), policy) ==
          ManifestDecision::Rejected);
  }

  // the three-day gate
  store.now = c_published + 2 * c_day;
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->checkManifest(first, Sign(c_keyA, first), policy) ==
          ManifestDecision::TooRecent);
    CHECK(installer->checkManifest(first, Sign(c_keyA, first), immediate) ==
          ManifestDecision::Install);
  }
  store.now = c_published + 10 * c_day;

  CHECK(store.install(Version("2027.01.3")) == InstallStatus::Installed);
  const string older = BuildPackage(scratch / "b", Version("2027.01.2"));
  const string newer = BuildPackage(scratch / "c", Version("2027.01.10"));
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->checkManifest(first, Sign(c_keyA, first), policy) ==
          ManifestDecision::NotNewer);
    // a source that lags behind is "no update", not a reason to try another
    CHECK(installer->checkManifest(older, Sign(c_keyA, older), policy) ==
          ManifestDecision::NotNewer);
    CHECK(installer->checkManifest(newer, Sign(c_keyA, newer), policy) ==
          ManifestDecision::Install);
  }

  // a revoked key signs nothing any more
  store.trust.revokedKeyIDs.push_back(c_keyA.id);
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->checkManifest(newer, Sign(c_keyA, newer), policy) ==
          ManifestDecision::Rejected);
  }
}

static void TestRollback(const fs::path& base) {
  Store store(base / "rollback");
  string error;
  CHECK(store.install(Version("2027.02.5")) == InstallStatus::Installed);
  const string current = store.current();
  const string mark = store.highWater();

  CHECK(store.install(Version("2027.02.4"), &error) == InstallStatus::Rejected);
  CHECK(Contains(error, "older"));
  CHECK(!fs::exists(store.lastStaging));
  CHECK(store.current() == current && store.highWater() == mark);
  CHECK(store.packages().size() == 1);

  // with the package and its pointer wiped, the mark alone still holds
  fs::remove(store.formatDirectory() / "current.json");
  RemoveAll(store.formatDirectory() / "packages");
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->installedVersion().empty());
  }
  CHECK(store.install(Version("2027.02.4")) == InstallStatus::Rejected);
  CHECK(store.install(Version("2026.12.9")) == InstallStatus::Rejected);
  CHECK(!store.open());
  // the same version is how a lost package comes back
  CHECK(store.install(Version("2027.02.5")) == InstallStatus::Installed);

  // with the mark wiped instead, the installed package stands in for it
  fs::remove(store.formatDirectory() / "high-water.json");
  CHECK(store.install(Version("2027.02.4")) == InstallStatus::Rejected);
  WriteAll(store.formatDirectory() / "high-water.json", "{\"schema\": 1");
  CHECK(store.install(Version("2027.02.4")) == InstallStatus::Rejected);
  CHECK(store.install(Version("2027.02.6")) == InstallStatus::Installed);
  CHECK(Contains(store.highWater(), "2027.02.6"));

  // Key compromise: someone signs a huge version to block updates. The next
  // app revokes that key, and the mark it left stops counting.
  Store hijacked(base / "rollback-revoked");
  CHECK(hijacked.install(Version("2999.12.1")) == InstallStatus::Installed);
  PackageSpec honest = Version("2027.03.1");
  honest.key = c_keyB;
  CHECK(hijacked.install(honest) == InstallStatus::Rejected);
  hijacked.trust.revokedKeyIDs.push_back(c_keyA.id);
  CHECK(hijacked.install(Version("2999.12.2")) == InstallStatus::Rejected);
  {
    // The planted package no longer counts as installed, so the honest
    // release is an update to fetch at once rather than "not newer".
    const string manifest =
        BuildPackage(base / "rollback-honest", honest);
    std::unique_ptr<Installer> installer = hijacked.acquire();
    CHECK(installer->installedVersion().empty());
    CHECK(installer->checkManifest(manifest, Sign(c_keyB, manifest),
                                   UpdatePolicy()) == ManifestDecision::Install);
    // engines keep what they have until the replacement is in
    CHECK(hijacked.open());
  }
  CHECK(hijacked.install(honest, &error) == InstallStatus::Installed);
  CHECK(hijacked.packages().size() == 1);
  CHECK(Contains(hijacked.highWater(), "\"2027.03.1\""));
  CHECK(Contains(hijacked.highWater(), "\"2026b\""));
  PackageSpec olderHonest = Version("2027.02.1");
  olderHonest.key = c_keyB;
  CHECK(hijacked.install(olderHonest) == InstallStatus::Rejected);
}

static void TestDamagedPackages(const fs::path& base) {
  Store store(base / "damaged");
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  const string current = store.current();
  const string mark = store.highWater();

  struct Case {
    const char* expect;
    PackageSpec spec;
  };
  vector<Case> cases;
  const auto add = [&cases](const char* expect) -> PackageSpec& {
    Case entry;
    entry.expect = expect;
    entry.spec.version = "2027.05.1";
    cases.push_back(entry);
    return cases.back().spec;
  };

  // files that do not match the signed manifest
  add("sha256 mismatch").afterSigning = [](const fs::path& d) {
    string bytes = ReadAll(d / "bigrams.ckb");
    bytes[bytes.size() - 1] ^= 1;
    WriteAll(d / "bigrams.ckb", bytes);
  };
  add("wrong size").afterSigning = [](const fs::path& d) {
    WriteAll(d / "lexicon.db", ReadAll(d / "lexicon.db") + "x");
  };
  add("wrong size").afterSigning = [](const fs::path& d) {
    fs::remove(d / "bigrams.ckb");
  };
  add("unexpected file").afterSigning = [](const fs::path& d) {
    WriteAll(d / "lexicon.db-journal", "x");
  };
  add("unexpected file").afterSigning = [](const fs::path& d) {
    fs::create_directories(d / "extra");
  };
  add("unexpected file").afterSigning = [](const fs::path& d) {
    // a link is not the file, whatever it points at
    fs::path real = d;
    real += "-real.db";
    fs::rename(d / "lexicon.db", real);
    std::error_code ec;
    fs::create_symlink(real, d / "lexicon.db", ec);
    // without the right to make links, any other non-file does
    if (ec) fs::create_directories(d / "lexicon.db");
  };
  add("signature").afterSigning = [](const fs::path& d) {
    WriteAll(d / kManifestName, ReadAll(d / kManifestName) + " ");
  };
  add("manifest.json.sig").afterSigning = [](const fs::path& d) {
    fs::remove(d / kSignatureName);
  };
  add("manifest.json").afterSigning = [](const fs::path& d) {
    fs::remove(d / kManifestName);
  };
  add("signature").afterSigning = [](const fs::path& d) {
    WriteAll(d / kSignatureName, "AAAA");
  };

  // correctly signed, but the content is not a package
  add("bigrams.ckb").beforeManifest = [](const fs::path& d) {
    string bytes = ReadAll(d / "bigrams.ckb");
    // the last row now names an entry far past the end
    bytes[bytes.size() - 1] = '\x7f';
    WriteAll(d / "bigrams.ckb", bytes);
  };
  add("bigrams.ckb").beforeManifest = [](const fs::path& d) {
    WriteAll(d / "bigrams.ckb", "CKB2 but not really");
  };
  add("not an SQLite database").beforeManifest = [](const fs::path& d) {
    WriteAll(d / "lexicon.db", string(4096, 'x'));
  };
  add("integrity").beforeManifest = [](const fs::path& d) {
    string bytes = ReadAll(d / "lexicon.db");
    for (size_t i = 1024 + 100; i < bytes.size(); ++i) bytes[i] = '\x5a';
    WriteAll(d / "lexicon.db", bytes);
  };
  add("rollback journal").beforeManifest = [](const fs::path& d) {
    string bytes = ReadAll(d / "lexicon.db");
    bytes[18] = bytes[19] = 2;
    WriteAll(d / "lexicon.db", bytes);
  };
  add("schema_version").schemaVersion = "1";
  add("pairing_id").pairingInDatabase = "";
  add("pairing_id").pairingInDatabase = Hex("fedcba9876543210");
  add("bigrams table").extraSQL = "CREATE TABLE bigrams (qstring, current)";
  add("missing table parameters").extraSQL = "DROP TABLE parameters";
  add("unigrams is empty").extraSQL = "DELETE FROM unigrams";
  add("signed by").signer = c_keyB;
  cases.back().spec.signerSet = true;
  add("unsupported format").editManifest = [](const string& text) {
    return Replaced(text, "\"format\": 2", "\"format\": 3");
  };
  add("version dev").version = "dev";

  for (size_t i = 0; i < cases.size(); ++i) {
    string error;
    const InstallStatus status = store.install(cases[i].spec, &error);
    if (status != InstallStatus::Rejected || !Contains(error, cases[i].expect))
      std::cerr << "case " << i << " (" << cases[i].expect << "): " << error
                << std::endl;
    CHECK(status == InstallStatus::Rejected);
    CHECK(Contains(error, cases[i].expect));
    CHECK(!fs::exists(store.lastStaging));
    CHECK(store.current() == current);
    CHECK(store.highWater() == mark);
    CHECK(store.packages().size() == 1);
  }

  // the engine's verdict is final, and it may not write into the package
  string error;
  store.probes.pass = false;
  CHECK(store.install(Version("2027.05.1"), &error) == InstallStatus::Rejected);
  CHECK(Contains(error, "probe failed"));
  store.probes.pass = true;
  store.probes.litter = "lexicon.db-journal";
  CHECK(store.install(Version("2027.05.1"), &error) == InstallStatus::Rejected);
  CHECK(Contains(error, "unexpected file"));
  store.probes.litter.clear();
  CHECK(store.current() == current && store.highWater() == mark);
  CHECK(!fs::exists(store.lastStaging));

  // and the store still takes a good package afterwards
  CHECK(store.install(Version("2027.05.1")) == InstallStatus::Installed);
  CHECK(store.packages().size() == 1);
}

static void TestInterruptedInstalls(const fs::path& base) {
  Store store(base / "interrupted");
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  const string current = store.current();
  const fs::path staging = store.formatDirectory() / "staging";

  // died while downloading: the lock is free, so even a fresh one is dead
  BuildPackage(staging / "old-download", Version("2027.02.1"));
  BuildPackage(staging / "fresh-download", Version("2027.02.1"));
  Age(staging / "old-download", 25);
  // died while deleting a retired package
  BuildPackage(staging / "trash-0011", Version("2026.12.1"));
  // died between the move into packages/ and the pointer update
  const string orphanManifest =
      BuildPackage(store.formatDirectory() / "packages" / "pending",
                   Version("2027.02.1"));
  Manifest parsed;
  CHECK(ParseManifest(orphanManifest, ManifestOrigin::Remote,
                      SupportedFormats(), &parsed));
  const string orphan = PackageDirectoryName(parsed, orphanManifest);
  fs::rename(store.formatDirectory() / "packages" / "pending",
             store.formatDirectory() / "packages" / orphan);
  // died inside an atomic write
  WriteAll(store.formatDirectory() / "current.json.tmp-0011", "{");
  WriteAll(store.formatDirectory() / "high-water.json.tmp-0022", "{");
  Age(store.formatDirectory() / "current.json.tmp-0011", 25);
  // not a package at all
  WriteAll(store.formatDirectory() / "packages" / "stray.txt", "x");

  CHECK(store.packages().size() == 3);
  // none of it is visible to an engine
  {
    std::unique_ptr<ActivePackage> active = store.open();
    CHECK(active && active->manifest().version == "2027.01.1");
  }

  CleanupReport report;
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(&report);
  }
  CHECK(store.current() == current);
  CHECK(store.packages().size() == 1);
  CHECK(report.removed.size() == 2 && report.inUse.empty());
  CHECK(!fs::exists(staging / "old-download"));
  CHECK(!fs::exists(staging / "fresh-download"));
  CHECK(!fs::exists(staging / "trash-0011"));
  CHECK(!fs::exists(store.formatDirectory() / "current.json.tmp-0011"));
  CHECK(fs::exists(store.formatDirectory() / "high-water.json.tmp-0022"));

  // the pointer names something that is not there
  WriteAll(store.formatDirectory() / "current.json",
            "{\"schema\": 1, \"package\": \"2027.09.1-0123456789ab\"}\n");
  string error;
  CHECK(!store.open(&error));
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->installedVersion().empty());
  }
  // Nothing says which package is live, so cleanup leaves them all alone.
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(&report);
  }
  CHECK(store.packages().size() == 1);
  CHECK(fs::exists(store.formatDirectory() / "packages" / store.packages()[0] /
                   "lexicon.db"));
  const char* const badPointers[] = {
      "", "{", "[]", "{\"schema\": 2, \"package\": \"2027.01.1-0123456789ab\"}",
      "{\"schema\": 1, \"package\": \"../../outside\"}",
      "{\"schema\": 1, \"package\": \"2027.01.1\"}",
      "{\"schema\": 1, \"package\": 7}"};
  for (size_t i = 0; i < sizeof(badPointers) / sizeof(badPointers[0]); ++i) {
    WriteAll(store.formatDirectory() / "current.json", badPointers[i]);
    CHECK(!store.open());
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
    CHECK(store.packages().size() == 1);
  }

  // a package that lost a file is not usable, and reinstalling repairs it
  CHECK(store.install(Version("2027.03.1")) == InstallStatus::Installed);
  const fs::path package = store.formatDirectory() / "packages" / store.packages()[0];
  MakeWritable(package / "bigrams.ckb");
  fs::remove(package / "bigrams.ckb");
  CHECK(!store.open(&error));
  CHECK(Contains(error, "bigrams.ckb"));
  CHECK(store.install(Version("2027.03.1")) == InstallStatus::Installed);
  CHECK(store.open());
  CHECK(store.packages().size() == 1);

  // a manifest swapped inside an installed package no longer matches its name
  WriteAll(package / kManifestName,
            Replaced(ReadAll(package / kManifestName), "su3cl3", "su3cl4"));
  CHECK(!store.open(&error));
  CHECK(Contains(error, "does not match"));
}

// An engine falls back when the package does not open; the reason it gives has
// to tell an unreadable pointer, a package being removed and an incomplete one apart.
static void TestOpenFailureReasons(const fs::path& base) {
  Store store(base / "open-failures");
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  const string name = store.packages()[0];
  const fs::path lock = store.formatDirectory() / "packages" / name / kInUseLockName;
  string error;
  {
    // an installer removing it holds the lock alone
#if defined(_WIN32)
    HANDLE held = CreateFileW(lock.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    CHECK(held != INVALID_HANDLE_VALUE);
    CHECK(!store.open(&error));
    CloseHandle(held);
#else
    const int held = ::open(lock.c_str(), O_RDWR);
    CHECK(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0);
    CHECK(!store.open(&error));
    ::close(held);
#endif
    CHECK(Contains(error, "is being removed"));
    CHECK(Contains(error, name));
  }
  CHECK(store.open());
#if !defined(_WIN32)
  // root searches any directory
  if (geteuid() != 0) {
    const fs::path package = lock.parent_path();
    const fs::perms before = fs::status(package).permissions();
    fs::permissions(package, fs::perms::none);
    const bool opened = store.open(&error) != nullptr;
    fs::permissions(package, before);
    CHECK(!opened);
    CHECK(Contains(error, "in-use lock cannot be read"));
  }
#endif
  fs::remove(lock);
  CHECK(!store.open(&error));
  CHECK(Contains(error, "is incomplete: it has no in-use lock"));
  WriteAll(store.formatDirectory() / "current.json", "not json");
  CHECK(!store.open(&error));
  CHECK(Contains(error, "f2/current.json cannot be read"));
}

static void TestCleanupWhileInUse(const fs::path& base) {
  Store store(base / "in-use");
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  const string first = store.packages()[0];

  // an engine that loaded the first package and keeps running
  std::unique_ptr<ActivePackage> engine = store.open();
  CHECK(engine && engine->name() == first);
  std::unique_ptr<ActivePackage> secondEngine = store.open();
  CHECK(secondEngine);

  CHECK(store.install(Version("2027.02.1")) == InstallStatus::Installed);
  CHECK(store.packages().size() == 2);
  CHECK(fs::exists(fs::u8path(engine->pathForRole(kRoleLexiconDatabase))));

  // a new engine gets the new package while the old one keeps its files
  {
    std::unique_ptr<ActivePackage> fresh = store.open();
    CHECK(fresh && fresh->manifest().version == "2027.02.1");
  }

  CleanupReport report;
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(&report);
  }
  CHECK(report.removed.empty());
  CHECK(report.inUse.size() == 1 && report.inUse[0] == "f2/" + first);
  CHECK(store.packages().size() == 2);

  // every holder has to let go, not just one
  engine.reset();
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  }
  CHECK(store.packages().size() == 2);

  secondEngine.reset();
  report = CleanupReport();
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(&report);
  }
  CHECK(report.removed.size() == 1 && report.removed[0] == "f2/" + first);
  CHECK(store.packages().size() == 1);
  CHECK(store.packages()[0].compare(0, 10, "2027.02.1-") == 0);
  CHECK(fs::is_empty(store.formatDirectory() / "staging"));

  // the current package is never a candidate, used or not
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  }
  CHECK(store.packages().size() == 1);
  CHECK(store.open());
}

// A mapping whose file and mapping handles are already closed, the state a
// view is in once nothing but the view itself keeps the file.
class BareView {
 public:
  explicit BareView(const fs::path& path) {
#if defined(_WIN32)
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (mapping) data_ = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (mapping) CloseHandle(mapping);
    CloseHandle(file);
#else
    const int fd = ::open(path.c_str(), O_RDONLY);
    if (fd < 0) return;
    size_ = (size_t)fs::file_size(path);
    void* data = mmap(nullptr, size_, PROT_READ, MAP_PRIVATE, fd, 0);
    if (data != MAP_FAILED) data_ = data;
    ::close(fd);
#endif
  }
  ~BareView() {
#if defined(_WIN32)
    if (data_) UnmapViewOfFile(data_);
#else
    if (data_) munmap(data_, size_);
#endif
  }
  bool mapped() const { return data_ != nullptr; }
  // the first byte, so a view that outlived its file is seen to still read
  char first() const { return *static_cast<const char*>(data_); }

 private:
  void* data_ = nullptr;
  size_t size_ = 0;
};

// Cleanup trusts in-use.lock alone. A mapping that outlives the lock (a host
// tearing down out of order) must at worst delay cleanup, never leave a
// half-deleted package in packages/ or lose the current one.
static void TestCleanupWhileMapped(const fs::path& base, bool handleOpen) {
  Store store(base / (handleOpen ? "mapped-open" : "mapped-bare"));
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  const string first = store.packages()[0];
  const fs::path old = store.formatDirectory() / "packages" / first;
  const fs::path oldStore = old / "bigrams.ckb";
  std::unique_ptr<Senshu::BigramStore> held;
  std::unique_ptr<BareView> bare;
  if (handleOpen) {
    held.reset(new Senshu::BigramStore);
    CHECK(held->open(oldStore.u8string()));
  } else {
    bare.reset(new BareView(oldStore));
    CHECK(bare->mapped());
  }

  // installing the next one runs a cleanup with the mapping still alive
  CHECK(store.install(Version("2027.02.1")) == InstallStatus::Installed);
  const vector<string> listed = store.packages();
  const bool oldListed =
      std::find(listed.begin(), listed.end(), first) != listed.end();
  bool trashLeft = false;
  std::error_code ec;
  for (fs::directory_iterator it(store.formatDirectory() / "staging", ec), end;
       !ec && it != end; it.increment(ec))
    trashLeft = true;
  std::cout << "mapped bigrams.ckb, "
            << (handleOpen ? "handle open" : "handles closed")
            << ": old package " << (oldListed ? "stayed in packages/" : "retired")
            << (trashLeft ? ", trash left in staging/" : "") << std::endl;
  // all or nothing: a package left listed has every file it had
  if (oldListed) {
    CHECK(fs::exists(oldStore));
    CHECK(fs::exists(old / "lexicon.db"));
    CHECK(fs::exists(old / kManifestName));
  }
  {
    std::unique_ptr<ActivePackage> current = store.open();
    CHECK(current && current->manifest().version == "2027.02.1");
  }
  if (bare && bare->mapped()) CHECK(bare->first() == 'C');
  if (held) CHECK(held->entryCount() > 0);

  held.reset();
  bare.reset();
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  }
  CHECK(store.packages().size() == 1);
  CHECK(fs::is_empty(store.formatDirectory() / "staging"));
}

static void TestDevPackages(const fs::path& base) {
  Store store(base / "dev");
  string error;

  // a release manifest cannot come in through the unsigned door
  CHECK(store.install(Version("2027.01.1"), &error, true) ==
        InstallStatus::Rejected);
  CHECK(store.packages().empty());

  PackageSpec dev = Version("dev");
  dev.afterSigning = [](const fs::path& d) { fs::remove(d / kSignatureName); };
  CHECK(store.install(dev, &error, true) ==
        InstallStatus::Installed);
  CHECK(store.packages().size() == 1);
  CHECK(store.packages()[0].compare(0, 4, "dev-") == 0);
  // a lock file or a non-file smuggled into staging is refused
  PackageSpec locked = Version("dev");
  locked.afterSigning = [](const fs::path& d) {
    WriteAll(d / kInUseLockName, "");
  };
  CHECK(store.install(locked, &error, true) == InstallStatus::Rejected);
  CHECK(Contains(error, "unexpected file"));
  PackageSpec folder = Version("dev");
  folder.afterSigning = [](const fs::path& d) {
    fs::remove(d / kSignatureName);
    fs::create_directories(d / kSignatureName);
  };
  CHECK(store.install(folder, &error, true) == InstallStatus::Rejected);

  // a newer local build replaces the older one instead of piling up
  PackageSpec rebuilt = Version("dev");
  rebuilt.extraSQL = "INSERT INTO unigrams VALUES ('b', '乙', -4.0, -0.5)";
  CHECK(store.install(rebuilt, &error, true) == InstallStatus::Installed);
  CHECK(store.packages().size() == 1);
  // a local build says nothing about which releases were seen
  CHECK(!fs::exists(store.formatDirectory() / "high-water.json"));
  {
    std::unique_ptr<ActivePackage> active = store.open();
    CHECK(active && active->manifest().isDev());
  }

  const fs::path scratch = base / "dev-scratch";
  const string release = BuildPackage(scratch, Version("2027.01.1"));
  UpdatePolicy policy;
  UpdatePolicy replace;
  replace.replaceDevPackage = true;
  {
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->installedVersion() == "dev");
    CHECK(installer->checkManifest(release, Sign(c_keyA, release), policy) ==
          ManifestDecision::NotNewer);
    CHECK(installer->checkManifest(release, Sign(c_keyA, release), replace) ==
          ManifestDecision::Install);
  }
  // nor does a newer format take over from it
  {
    PackageSpec three = Version("2027.01.1");
    three.format = 3;
    const string newer = BuildPackage(base / "dev-scratch-f3", three);
    store.formats = SupportedFormats();
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->checkManifest(newer, Sign(c_keyA, newer), policy) ==
          ManifestDecision::NotNewer);
    CHECK(installer->checkManifest(newer, Sign(c_keyA, newer), replace) ==
          ManifestDecision::Install);
    store.formats = vector<int>(1, 2);
  }

  // once a release is current, the dev build stays until its owner removes it
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);
  CHECK(store.packages().size() == 2);
  {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  }
  CHECK(store.packages().size() == 2);
  {
    std::unique_ptr<ActivePackage> active = store.open();
    CHECK(active && active->manifest().version == "2027.01.1");
  }
}

static void TestFormatDirectories(const fs::path& base) {
  Store store(base / "formats");
  CHECK(store.install(Version("2027.01.1")) == InstallStatus::Installed);

  // a lexicon left by an engine that read format 1
  const fs::path old = store.root / "f1";
  const fs::path oldPackage = old / "packages" / "2026.11.1-0123456789ab";
  fs::create_directories(oldPackage);
  WriteAll(oldPackage / "lexicon.db", "old");
  WriteAll(oldPackage / kInUseLockName, "");
  fs::create_directories(store.root / "notes");

  const auto clean = [&store]() {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  };

  // no record of use: the clock starts now
  clean();
  CHECK(fs::exists(oldPackage / "lexicon.db"));
  CHECK(fs::exists(old / "last-used"));

  store.now += 29 * c_day;
  clean();
  CHECK(fs::exists(oldPackage / "lexicon.db"));

  // past thirty days, but an old engine still holds it
  store.now += 2 * c_day;
#if !defined(_WIN32)
  {
    const int fd = ::open((oldPackage / kInUseLockName).c_str(), O_RDONLY);
    CHECK(fd >= 0 && flock(fd, LOCK_SH | LOCK_NB) == 0);
    CleanupReport report;
    {
      std::unique_ptr<Installer> installer = store.acquire();
      installer->cleanup(&report);
    }
    CHECK(report.inUse.size() == 1);
    CHECK(fs::exists(oldPackage / "lexicon.db"));
    ::close(fd);
  }
#endif
  clean();
  CHECK(!fs::exists(old));
  CHECK(fs::exists(store.root / "notes"));
  // our own format is used, so it stays however much time passes
  store.now += 400 * c_day;
  clean();
  CHECK(store.open());

  CHECK(ReadAll(store.formatDirectory() / "last-used") ==
        std::to_string(store.now) + "\n");
}

// Format 3 carries the context stores: exactly four roles, verified and
// paired at install, and once it is live the format 2 package is outgrown.
static void TestFormat3(const fs::path& base) {
  Store store(base / "format3");
  store.formats = SupportedFormats();
  string error;
  PackageSpec three = Version("2027.01.3");
  three.format = 3;

  BuildPackage(base / "format3-manifest", three);
  const string good = ReadAll(base / "format3-manifest" / kManifestName);
  Manifest manifest;
  CHECK(ParseManifest(good, ManifestOrigin::Remote, SupportedFormats(),
                      &manifest, &error));
  CHECK(manifest.format == 3 && manifest.files.size() == 4);
  CHECK(manifest.fileForRole(kRoleCharPairStore)->name == "chars.ckc");
  CHECK(manifest.fileForRole(kRoleTrigramStore)->name == "trigrams.ckt");
  // format 2 has no such roles, and format 3 needs both
  CHECK(!ParseManifest(Replaced(good, "\"format\": 3", "\"format\": 2"),
                       ManifestOrigin::Remote, SupportedFormats(), &manifest,
                       &error) &&
        Contains(error, "unknown role"));
  CHECK(!ParseManifest(Replaced(good, "\"trigram-store\"",
                                "\"/Users/alice/private\""),
                       ManifestOrigin::Remote, SupportedFormats(), &manifest,
                       &error) &&
        error == "manifest: unknown role");
  CHECK(!ParseManifest(Replaced(good, "\"trigram-store\"", "\"char-pair-store\""),
                       ManifestOrigin::Remote, SupportedFormats(), &manifest,
                       &error));
  CHECK(!ParseManifest(Replaced(good, "\"name\": \"chars.ckc\"",
                                "\"name\": \"chars.bin\""),
                       ManifestOrigin::Remote, SupportedFormats(), &manifest,
                       &error) &&
        Contains(error, "must be named chars.ckc"));

  // built for another lexicon
  PackageSpec mismatched = three;
  mismatched.contextPairing = "fedcba9876543210";
  CHECK(store.install(mismatched, &error) == InstallStatus::Rejected);
  CHECK(Contains(error, "pairing_id differs between bigrams.ckb and chars.ckc"));

  // damaged: the last trigram names a word past the word table
  PackageSpec damaged = three;
  damaged.beforeManifest = [](const fs::path& directory) {
    string bytes = ReadAll(directory / "trigrams.ckt");
    const uint32_t beyond = 77u << 8;
    memcpy(&bytes[bytes.size() - 4], &beyond, 4);
    WriteAll(directory / "trigrams.ckt", bytes);
  };
  CHECK(store.install(damaged, &error) == InstallStatus::Rejected);
  CHECK(Contains(error, "trigrams.ckt"));

  CHECK(store.install(Version("2027.01.2")) == InstallStatus::Installed);
  CHECK(store.install(three, &error) == InstallStatus::Installed);
  {
    std::unique_ptr<ActivePackage> active = store.open(&error);
    CHECK(active && active->manifest().format == 3);
    if (active) {
      CHECK(fs::exists(fs::u8path(active->pathForRole(kRoleCharPairStore))));
      CHECK(fs::exists(fs::u8path(active->pathForRole(kRoleTrigramStore))));
    }
  }

  const auto clean = [&store]() {
    std::unique_ptr<Installer> installer = store.acquire();
    installer->cleanup(0);
  };
  clean();
  CHECK(fs::exists(store.formatDirectory(2) / "current.json"));
  // a cleanup in between must not count as a use of format 2
  store.now += 20 * c_day;
  clean();
  CHECK(fs::exists(store.formatDirectory(2) / "current.json"));
  // installing into the outgrown format is a use: the package it just
  // reported installed is not cleaned up on the format's old date
  store.now += 11 * c_day;
  CHECK(store.install(Version("2027.01.4"), &error) == InstallStatus::Installed);
  CHECK(fs::exists(store.formatDirectory(2) / "current.json"));
  store.now += 31 * c_day;
  clean();
  CHECK(!fs::exists(store.formatDirectory(2)));
  CHECK(fs::exists(store.formatDirectory(3) / "current.json"));
  CHECK(store.open());

  // the app's format 2 bundle does not bring the old format back
  const fs::path bundle = base / "format3-bundle";
  BuildPackage(bundle, Version("2027.02.1"));
  string log;
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), true, &log) ==
        UpdateResult::UpToDate);
  CHECK(!fs::exists(store.formatDirectory(2) / "current.json"));

  // an engine loads without a context store; the installer still sees damage
  fs::path chars;
  {
    std::unique_ptr<ActivePackage> active = store.open(&error);
    CHECK(active);
    if (active) chars = fs::u8path(active->pathForRole(kRoleCharPairStore));
  }
  {
    // installed files are read-only, which Windows will not delete
    std::error_code ec;
    fs::permissions(chars, fs::perms::owner_write, fs::perm_options::add, ec);
    CHECK(fs::remove(chars, ec) && !ec);
  }
  {
    std::unique_ptr<ActivePackage> active = store.open(&error);
    CHECK(active && active->manifest().format == 3);
    std::unique_ptr<Installer> installer = store.acquire();
    CHECK(installer->installedVersion().empty());
  }
}

static void TestRandomDamage(const fs::path& base) {
  // No truncation or bit flip of a manifest may crash the parser or pass the
  // signature; ASan and UBSan are what make the first half meaningful.
  const fs::path scratch = base / "fuzz";
  const string manifest = BuildPackage(scratch, Version("2027.01.3"));
  const string signature = Sign(c_keyA, manifest);
  Store store(base / "fuzz-store");
  std::unique_ptr<Installer> installer = store.acquire();
  UpdatePolicy policy;

  for (size_t length = 0; length < manifest.size(); length += 3) {
    Manifest parsed;
    ParseManifest(manifest.substr(0, length), ManifestOrigin::Remote,
                  SupportedFormats(), &parsed);
    CHECK(installer->checkManifest(manifest.substr(0, length), signature,
                                   policy) == ManifestDecision::Rejected);
  }
  unsigned seed = 12345;
  for (int round = 0; round < 2000; ++round) {
    string damaged = manifest;
    seed = seed * 1103515245u + 12345u;
    const size_t at = (seed >> 8) % damaged.size();
    seed = seed * 1103515245u + 12345u;
    damaged[at] = (char)(damaged[at] ^ (1u << ((seed >> 8) % 8)));
    Manifest parsed;
    ParseManifest(damaged, ManifestOrigin::Remote, SupportedFormats(), &parsed);
    CHECK(installer->checkManifest(damaged, signature, policy) ==
          ManifestDecision::Rejected);
  }
  // the last character is only the line break
  for (size_t length = 0; length + 1 < signature.size(); ++length)
    CHECK(installer->checkManifest(manifest, signature.substr(0, length),
                                   policy) == ManifestDecision::Rejected);
  CHECK(installer->checkManifest(manifest, signature, policy) ==
        ManifestDecision::Install);
}

// --- main --------------------------------------------------------------------

// --- download ----------------------------------------------------------------

// Serves a fixed set of URLs in small pieces, so hashing spans many writes.
class FakeFetcher : public HttpFetcher {
 public:
  std::map<string, string> files;
  vector<string> requested;

  bool get(const string& url, std::uint64_t maxBytes, const Sink& sink,
           string* error) override {
    requested.push_back(url);
    auto found = files.find(url);
    if (found == files.end()) {
      *error = "HTTP 404";
      return false;
    }
    const string& body = found->second;
    for (std::size_t at = 0; at < body.size(); at += 4093) {
      if (at + std::min<std::size_t>(4093, body.size() - at) > maxBytes) {
        *error = "larger than expected";
        return false;
      }
      if (!sink(body.data() + at, std::min<std::size_t>(4093, body.size() - at)))
        return false;
    }
    return true;
  }

  FetchStatus getIfChanged(const string& url, std::uint64_t maxBytes,
                           const Sink& sink, const Validators& sent,
                           Validators* received, string* error) override {
    sentValidators[url] = sent;
    auto found = files.find(url);
    if (found != files.end() &&
        ((!sent.etag.empty() && sent.etag == ETag(found->second)) ||
         (sent.etag.empty() && !sent.lastModified.empty() &&
          sent.lastModified == LastModified(found->second)))) {
      requested.push_back(url);
      return FetchStatus::NotModified;
    }
    if (!get(url, maxBytes, sink, error)) return FetchStatus::Failed;
    if (!dropETags) received->etag = ETag(files[url]);
    received->lastModified = LastModified(files[url]);
    return FetchStatus::Fetched;
  }

  static string LastModified(const string& body) {
    return "LM " + std::to_string(std::hash<string>()(body) % 100000);
  }

  // a server that sends Last-Modified only
  bool dropETags = false;

  static string ETag(const string& body) {
    return "\"" + std::to_string(std::hash<string>()(body)) + "\"";
  }

  bool asked(const string& prefix) const {
    for (const string& url : requested)
      if (url.compare(0, prefix.size(), prefix) == 0) return true;
    return false;
  }

  std::map<string, Validators> sentValidators;
};

static const char* const c_github = "https://github.test/latest/";
static const char* const c_release = "https://github.test/download/";
static const char* const c_cdn = "https://cdn.test/lexicon-v2/";

struct Published {
  int format = 2;
  string manifest;
  string signature;
  // data files by name
  std::map<string, string> files;
};

static Published Publish(const fs::path& directory, const PackageSpec& spec) {
  Published release;
  release.format = spec.format;
  release.manifest = BuildPackage(directory, spec);
  release.signature = ReadAll(directory / kSignatureName);
  vector<const char*> names = {"lexicon.db", "bigrams.ckb"};
  if (spec.format >= 3) {
    names.push_back("chars.ckc");
    names.push_back("trigrams.ckt");
  }
  for (const char* name : names) release.files[name] = ReadAll(directory / name);
  return release;
}

// Puts a release where the contract says each source keeps it.
static void Serve(FakeFetcher* fetcher, const string& version,
                  const Published& release, bool github, bool cdn) {
  const string tag = "f" + std::to_string(release.format);
  if (github) {
    const string pointer = string(c_github) + "manifest-" + tag + ".json";
    fetcher->files[pointer] = release.manifest;
    fetcher->files[pointer + ".sig"] = release.signature;
    for (const auto& file : release.files)
      fetcher->files[c_release + version + "/" + file.first] = file.second;
  }
  if (cdn) {
    const string folder = string(c_cdn) + tag + "/";
    fetcher->files[folder + "manifest.json"] = release.manifest;
    fetcher->files[folder + "manifest.json.sig"] = release.signature;
    for (const auto& file : release.files)
      fetcher->files[folder + version + "/" + file.first] = file.second;
  }
}

static UpdateReport RunUpdate(Store* store, FakeFetcher* fetcher,
                              vector<int> formats = vector<int>(),
                              std::int64_t minimumInterval = 0) {
  fetcher->requested.clear();
  fetcher->sentValidators.clear();
  UpdateOptions options;
  options.minimumIntervalSeconds = minimumInterval;
  options.installer = store->options();
  if (!formats.empty()) options.installer.supportedFormats = formats;
  options.fetcher = fetcher;
  options.locations.githubLatest = c_github;
  options.locations.githubRelease = c_release;
  options.locations.cdn = c_cdn;
  return UpdateLexiconPackage(options);
}

static bool StagingIsEmpty(const Store& store) {
  std::error_code ec;
  for (fs::directory_iterator it(store.formatDirectory() / "staging", ec), end;
       !ec && it != end; it.increment(ec))
    if (it->path().filename().u8string().compare(0, 6, "trash-") != 0)
      return false;
  return true;
}

static void TestDownload(const fs::path& base) {
  Store store(base / "download");
  const fs::path remote = base / "download-remote";
  FakeFetcher fetcher;
  const string root = store.root.u8string();
  CHECK(LatestKnownVersion(root, "2027.01.1").empty());
  CHECK(LastCheckTime(root) == 0);

  // nothing installed: a day-old release is taken at once
  const Published first = Publish(remote / "a", Version("2027.01.3"));
  Serve(&fetcher, "2027.01.3", first, true, true);
  store.now = c_published + c_day;
  UpdateReport report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.version == "2027.01.3");
  CHECK(report.manifestSource == "cdn");
  CHECK(!report.notModified);
  CHECK(!fetcher.asked(c_github));
  // data files come from the CDN too; GitHub is only the fallback
  CHECK(fetcher.asked(string(c_cdn) + "f2/2027.01.3/lexicon.db"));
  CHECK(!fetcher.asked(c_release));
  CHECK(Contains(store.current(), "2027.01.3-"));
  CHECK(store.open() != nullptr);

  // the same release again: one request, answered 304, no signature fetched
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::UpToDate);
  CHECK(report.notModified);
  CHECK(fetcher.requested ==
        vector<string>{string(c_cdn) + "f2/manifest.json"});

  // a newer one, still inside the three-day gate now that one is installed
  const Published second = Publish(remote / "b", Version("2027.01.10"));
  fetcher.files.clear();
  Serve(&fetcher, "2027.01.10", second, true, true);
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::TooRecent);
  CHECK(!fetcher.asked(c_release));
  CHECK(LatestKnownVersion(root, "2027.01.3") == "2027.01.10");
  CHECK(LatestKnownVersion(root, "2027.01.11") == "2027.01.11");
  CHECK(LatestKnownVersion(root, "dev") == "2027.01.10");
  // a round no source answers keeps what the last one learned
  FakeFetcher offline;
  const std::int64_t checked = store.now;
  CHECK(LastCheckTime(root) == checked);
  store.now += c_day / 24;
  CHECK(RunUpdate(&store, &offline).result == UpdateResult::Failed);
  CHECK(LastCheckTime(root) == checked);
  CHECK(LatestKnownVersion(root, "2027.01.3") == "2027.01.10");
  store.now = c_published + 10 * c_day;

  // the CDN's pointer is missing and its lexicon.db is damaged: GitHub
  // supplies the manifest and that file, checked against it
  fetcher.files.erase(string(c_cdn) + "f2/manifest.json");
  fetcher.files[string(c_cdn) + "f2/2027.01.10/lexicon.db"][100] ^= 1;
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.manifestSource == "github");
  CHECK(Contains(report.log, "sha256"));
  CHECK(fetcher.asked(string(c_release) + "2027.01.10/lexicon.db"));
  CHECK(fetcher.asked(string(c_cdn) + "f2/2027.01.10/bigrams.ckb"));
  CHECK(!fetcher.asked(string(c_release) + "2027.01.10/bigrams.ckb"));
  CHECK(Contains(store.current(), "2027.01.10-"));
  CHECK(store.packages().size() == 1);

  // a CDN pointer that lags behind is "no update"; GitHub is not asked
  const Published lagging = Publish(remote / "c", Version("2027.01.4"));
  const Published third = Publish(remote / "d", Version("2027.01.11"));
  fetcher.files.clear();
  Serve(&fetcher, "2027.01.4", lagging, false, true);
  Serve(&fetcher, "2027.01.11", third, true, false);
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::UpToDate);
  CHECK(!fetcher.asked(c_github));

  // a forged CDN manifest is skipped for GitHub's
  fetcher.files.clear();
  Serve(&fetcher, "2027.01.11", third, true, true);
  fetcher.files[string(c_cdn) + "f2/manifest.json"] =
      Replaced(third.manifest, "2027.01.11", "2027.01.99");
  // and a file both sources get wrong fails the round without touching
  // current.json
  fetcher.files[string(c_release) + "2027.01.11/bigrams.ckb"] += "x";
  fetcher.files.erase(string(c_cdn) + "f2/2027.01.11/bigrams.ckb");
  const string before = store.current();
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Failed);
  CHECK(Contains(report.log, "cdn: rejected"));
  CHECK(Contains(report.log, "larger than expected"));
  CHECK(Contains(report.log, "HTTP 404"));
  CHECK(store.current() == before);
  CHECK(StagingIsEmpty(store));

  // a short file is refused too
  fetcher.files[string(c_release) + "2027.01.11/bigrams.ckb"] =
      third.files.at("bigrams.ckb").substr(0, third.files.at("bigrams.ckb").size() - 1);
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Failed);
  CHECK(Contains(report.log, "bytes"));
  CHECK(StagingIsEmpty(store));

  // with the file restored the same round installs
  fetcher.files[string(c_release) + "2027.01.11/bigrams.ckb"] = third.files.at("bigrams.ckb");
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.manifestSource == "github");

  // nothing anywhere
  fetcher.files.clear();
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Failed);
  CHECK(Contains(store.current(), "2027.01.11-"));

  // another installer at work
  {
    std::unique_ptr<Installer> holder = store.acquire();
    CHECK(RunUpdate(&store, &fetcher).result == UpdateResult::Busy);
  }

  // a round that installs nothing still cleans up: a leftover package goes
  const fs::path packages = store.formatDirectory() / "packages";
  const string kept = store.packages()[0];
  fs::copy(packages / kept, packages / "2027.01.1-000000000000",
           fs::copy_options::recursive);
  CHECK(store.packages().size() == 2);
  Serve(&fetcher, "2027.01.11", third, true, true);
  CHECK(RunUpdate(&store, &fetcher).result == UpdateResult::UpToDate);
  CHECK(store.packages() == vector<string>{kept});

  // a damaged install of the current version is fetched again, gate or not
  const fs::path installedStore = packages / kept / "bigrams.ckb";
  string damaged = ReadAll(installedStore);
  damaged[damaged.size() / 2] ^= 1;
  fs::permissions(installedStore, fs::perms::owner_write,
                  fs::perm_options::add);
  WriteAll(installedStore, damaged);
  // (from the copy the CDN's 304 points at)
  store.now = c_published + c_day;
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.notModified);
  CHECK(ReadAll(store.formatDirectory() / "packages" / store.packages()[0] /
                "bigrams.ckb") == third.files.at("bigrams.ckb"));
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::UpToDate);
  store.now = c_published + 10 * c_day;
}

// The CDN pointer is fetched conditionally, its signature only when it
// changed, and a scheduled caller checks at most once per interval.
static void TestDownloadConditional(const fs::path& base) {
  Store store(base / "download-conditional");
  const fs::path remote = base / "download-conditional-remote";
  FakeFetcher fetcher;
  const string cdnManifest = string(c_cdn) + "f2/manifest.json";
  const string cdnSignature = string(c_cdn) + "f2/manifest.json.sig";
  const Published first = Publish(remote / "a", Version("2027.01.3"));
  Serve(&fetcher, "2027.01.3", first, true, true);
  store.now = c_published + 10 * c_day;

  // the first request has nothing to send
  UpdateReport report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed);
  CHECK(fetcher.sentValidators[cdnManifest].empty());

  // the next sends what came back and gets a 304
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::UpToDate && report.notModified);
  CHECK(fetcher.sentValidators[cdnManifest].etag ==
        FakeFetcher::ETag(first.manifest));
  CHECK(!fetcher.asked(cdnSignature));

  // a new pointer: fetched with its signature and installed
  const Published second = Publish(remote / "b", Version("2027.01.10"));
  fetcher.files.clear();
  Serve(&fetcher, "2027.01.10", second, true, true);
  store.now = c_published + 20 * c_day;
  report = RunUpdate(&store, &fetcher);
  CHECK(report.result == UpdateResult::Installed && !report.notModified);
  CHECK(fetcher.asked(cdnSignature));
  CHECK(!fetcher.asked(c_github));

  // caught mid-swap, the new manifest with the old signature: rejected, the
  // round goes to GitHub, and the cached copy is not trusted again
  const Published third = Publish(remote / "c", Version("2027.01.11"));
  fetcher.files.clear();
  Serve(&fetcher, "2027.01.11", third, true, true);
  fetcher.files[cdnSignature] = second.signature;
  store.now = c_published + 30 * c_day;
  report = RunUpdate(&store, &fetcher);
  CHECK(Contains(report.log, "cdn: rejected"));
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.manifestSource == "github");
  fetcher.files[cdnSignature] = third.signature;
  report = RunUpdate(&store, &fetcher);
  CHECK(fetcher.sentValidators[cdnManifest].empty());
  CHECK(report.result == UpdateResult::UpToDate && !report.notModified);

  // at most one check per interval, and none sent while it is not due
  report = RunUpdate(&store, &fetcher, {}, c_day);
  CHECK(report.result == UpdateResult::NotDue);
  CHECK(fetcher.requested.empty());
  store.now += c_day;
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::UpToDate);
  // a failed round is not a check, but holds the next off a quarter interval
  // so a release that fails everywhere is not re-fetched every run
  store.now += c_day;
  fetcher.files.clear();
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::Failed);
  Serve(&fetcher, "2027.01.11", third, true, true);
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::NotDue);
  store.now += c_day / 4;
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::UpToDate);
  // a round killed while downloading leaves the same record, and the next
  // clears what it had staged
  {
    struct Killed {};
    struct KilledFetcher : FakeFetcher {
      bool get(const string& url, std::uint64_t maxBytes, const Sink& sink,
               string* error) override {
        if (Contains(url, "lexicon.db")) throw Killed();
        return FakeFetcher::get(url, maxBytes, sink, error);
      }
    };
    Store broken(base / "download-killed");
    KilledFetcher killer;
    killer.files = fetcher.files;
    broken.now = store.now;
    bool killed = false;
    try {
      RunUpdate(&broken, &killer, {}, c_day);
    } catch (const Killed&) {
      killed = true;
    }
    CHECK(killed);
    const fs::path leftover = broken.formatDirectory() / "staging" / "killed";
    fs::create_directories(leftover);
    WriteAll(leftover / "lexicon.db", "half");
    CHECK(RunUpdate(&broken, &fetcher, {}, c_day).result ==
          UpdateResult::NotDue);
    CHECK(fetcher.requested.empty());
    broken.now += c_day / 4;
    fetcher.files.clear();
    CHECK(RunUpdate(&broken, &fetcher, {}, c_day).result ==
          UpdateResult::Failed);
    CHECK(!fs::exists(leftover));
    Serve(&fetcher, "2027.01.11", third, true, true);
  }
  // an unreadable record is no record
  WriteAll(store.root / "update-state" / "last-check", "soon");
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::NotDue);
  store.now += c_day / 4;
  WriteAll(store.root / "update-state" / "last-check", "soon");
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::UpToDate);
  // a clock set back does not stop checks until it catches up
  store.now -= 5 * c_day;
  CHECK(RunUpdate(&store, &fetcher, {}, c_day).result == UpdateResult::UpToDate);

  // validators go back only to the URL that issued them
  const fs::path validators = store.root / "update-state" / "f2" / "validators";
  CHECK(RunUpdate(&store, &fetcher).notModified);
  string saved = ReadAll(validators);
  WriteAll(validators, Replaced(saved, c_cdn, "https://old-cdn.test/"));
  CHECK(!RunUpdate(&store, &fetcher).notModified);
  CHECK(fetcher.sentValidators[cdnManifest].empty());
  // nor does a damaged validators file
  WriteAll(validators, "\"etag-only\"\n");
  CHECK(!RunUpdate(&store, &fetcher).notModified);
  CHECK(fetcher.sentValidators[cdnManifest].empty());
  // Last-Modified alone is enough for a 304
  fetcher.dropETags = true;
  WriteAll(validators, "");
  CHECK(!RunUpdate(&store, &fetcher).notModified);
  report = RunUpdate(&store, &fetcher);
  CHECK(report.notModified && report.result == UpdateResult::UpToDate);
  CHECK(fetcher.sentValidators[cdnManifest].etag.empty());
  fetcher.dropETags = false;

  // nothing in the user agent but the version, the platform and the format
#if defined(_WIN32)
  const string platform = "Windows";
#elif defined(__APPLE__)
  const string platform = "macOS";
#else
  const string platform = "other";
#endif
  CHECK(UserAgent("2027.1.2", 2) == "ChiaKey/2027.1.2 (" + platform + "; f2)");
  CHECK(UserAgent("1.0\r\nX-Id: 7", 2) == "ChiaKey/1.0X-Id7 (" + platform +
                                              "; f2)");
  CHECK(UserAgent("", 3) == "ChiaKey/unknown (" + platform + "; f3)");
}

// A build that also reads a format nobody publishes yet keeps updating the
// one that is published, and never drops below the format it has.
static void TestDownloadFormats(const fs::path& base) {
  Store store(base / "download-formats");
  FakeFetcher fetcher;
  const Published release =
      Publish(base / "download-formats-remote", Version("2027.01.3"));
  Serve(&fetcher, "2027.01.3", release, true, true);
  UpdateReport report = RunUpdate(&store, &fetcher, {2, 3});
  CHECK(report.result == UpdateResult::Installed);
  CHECK(fetcher.asked(string(c_github) + "manifest-f3.json"));
  CHECK(fetcher.asked(string(c_cdn) + "f3/manifest.json"));
  CHECK(Contains(store.current(), "2027.01.3-"));
  CHECK(RunUpdate(&store, &fetcher, {2, 3}).result == UpdateResult::UpToDate);
  // until format 3 is published, every round asks both of its sources first
  CHECK(fetcher.requested ==
        (vector<string>{string(c_cdn) + "f3/manifest.json",
                        string(c_github) + "manifest-f3.json",
                        string(c_cdn) + "f2/manifest.json"}));

  // published: the newer format wins, all four files from the CDN
  PackageSpec three = Version("2027.01.10");
  three.format = 3;
  const Published third =
      Publish(base / "download-formats-remote3", three);
  Serve(&fetcher, "2027.01.10", third, true, true);
  store.formats = {2, 3};
  store.now = c_published + 10 * c_day;
  report = RunUpdate(&store, &fetcher, {2, 3});
  CHECK(report.result == UpdateResult::Installed);
  CHECK(report.version == "2027.01.10");
  for (const char* name : {"lexicon.db", "bigrams.ckb", "chars.ckc", "trigrams.ckt"})
    CHECK(fetcher.asked(string(c_cdn) + "f3/2027.01.10/" + name));
  CHECK(!fetcher.asked(c_release));
  CHECK(!fetcher.asked(string(c_cdn) + "f2/manifest.json"));
  std::unique_ptr<ActivePackage> active = store.open();
  CHECK(active && active->manifest().format == 3);
  CHECK(fs::exists(store.formatDirectory(3) / "current.json"));
  // and a build that only reads format 2 keeps its own package
  store.formats = {2};
  active = store.open();
  CHECK(active && active->manifest().version == "2027.01.3");
  store.formats = {2, 3};
  CHECK(RunUpdate(&store, &fetcher, {2, 3}).result == UpdateResult::UpToDate);
  CHECK(fetcher.requested ==
        vector<string>{string(c_cdn) + "f3/manifest.json"});
}

// The package the app ships: installed when nothing usable is there or the
// installed one is older, below the rollback floor if need be, and never
// lowering it.
static void TestBundledPackage(const fs::path& base) {
  Store store(base / "bundled");
  const fs::path bundle = base / "bundled-app" / "LexiconV2";
  BuildPackage(bundle, Version("2027.01.3"));
  string log;

  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), false,
                              &log) == UpdateResult::Installed);
  CHECK(Contains(store.current(), "2027.01.3-"));
  CHECK(Contains(store.highWater(), "2027.01.3"));
  // the app's copy is read, never moved
  CHECK(fs::exists(bundle / "lexicon.db") && fs::exists(bundle / kManifestName));
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), true, &log) ==
        UpdateResult::UpToDate);

  // a newer usable package is left alone
  CHECK(store.install(Version("2027.02.1")) == InstallStatus::Installed);
  const string newer = store.current();
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), true, &log) ==
        UpdateResult::UpToDate);
  CHECK(store.current() == newer);

  // A same-size damaged file only shows with hashes; the older bundle then
  // replaces it without lowering the mark.
  const fs::path installed =
      store.formatDirectory() / "packages" / store.packages().back();
  // installed files are read-only
  fs::permissions(installed / "lexicon.db", fs::perms::owner_write,
                  fs::perm_options::add);
  {
    std::fstream file(installed / "lexicon.db",
                      std::ios::in | std::ios::out | std::ios::binary);
    file.seekp(200);
    file.put('\x5a');
  }
  CHECK(store.open() != nullptr);
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), false,
                              &log) == UpdateResult::UpToDate);
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), true, &log) ==
        UpdateResult::Installed);
  CHECK(Contains(store.current(), "2027.01.3-"));
  CHECK(Contains(store.highWater(), "2027.02.1"));
  // the floor still holds for anything from the network
  string error;
  CHECK(store.install(Version("2027.01.9"), &error) == InstallStatus::Rejected);
  CHECK(Contains(store.current(), "2027.01.3-"));

  // a bundle that fails its checks changes nothing
  fs::remove_all(store.formatDirectory() / "packages");
  fs::remove(store.formatDirectory() / "current.json");
  const fs::path forged = base / "bundled-forged";
  PackageSpec spec = Version("2027.03.1");
  spec.signer = c_keyB;
  spec.signerSet = true;
  BuildPackage(forged, spec);
  log.clear();
  CHECK(InstallBundledPackage(store.options(), forged.u8string(), false,
                              &log) == UpdateResult::Failed);
  CHECK(Contains(log, "rejected"));
  CHECK(!fs::exists(store.formatDirectory() / "current.json"));
  CHECK(store.packages().empty());
  CHECK(InstallBundledPackage(store.options(),
                              (base / "no-such-bundle").u8string(), false,
                              &log) == UpdateResult::Failed);

  // an app update with a newer bundle replaces an older installed package
  {
    Store older(base / "bundled-upgrade");
    CHECK(older.install(Version("2027.01.1")) == InstallStatus::Installed);
    CHECK(InstallBundledPackage(older.options(), bundle.u8string(), false,
                                &log) == UpdateResult::Installed);
    CHECK(Contains(older.current(), "2027.01.3-"));
    CHECK(InstallBundledPackage(older.options(), bundle.u8string(), true,
                                &log) == UpdateResult::UpToDate);
  }

  // a newer bundle the installer refuses is tried once, not every run
  {
    Store refused(base / "bundled-refused");
    CHECK(refused.install(Version("2027.01.1")) == InstallStatus::Installed);
    const string current = refused.current();
    const fs::path bad = base / "bundled-refused-app";
    PackageSpec spec = Version("2027.04.1");
    spec.signer = c_keyB;
    spec.signerSet = true;
    BuildPackage(bad, spec);
    log.clear();
    CHECK(InstallBundledPackage(refused.options(), bad.u8string(), false,
                                &log) == UpdateResult::Failed);
    CHECK(Contains(log, "rejected"));
    log.clear();
    CHECK(InstallBundledPackage(refused.options(), bad.u8string(), false,
                                &log) == UpdateResult::UpToDate);
    CHECK(log.empty());
    CHECK(refused.current() == current);
    // a different bundle is still tried
    CHECK(InstallBundledPackage(refused.options(), bundle.u8string(), false,
                                &log) == UpdateResult::Installed);
  }

  // a local dev package is never replaced by a bundle
  {
    Store dev(base / "bundled-dev");
    PackageSpec spec = Version("dev");
    spec.afterSigning = [](const fs::path& d) {
      fs::remove(d / kSignatureName);
    };
    CHECK(dev.install(spec, nullptr, true) == InstallStatus::Installed);
    const string current = dev.current();
    CHECK(InstallBundledPackage(dev.options(), bundle.u8string(), false,
                                &log) == UpdateResult::UpToDate);
    CHECK(dev.current() == current);
  }

  // an unreadable bundle beside a usable package is not a failure
  CHECK(InstallBundledPackage(store.options(), bundle.u8string(), false,
                              &log) == UpdateResult::Installed);
  CHECK(InstallBundledPackage(store.options(),
                              (base / "no-such-bundle").u8string(), false,
                              &log) == UpdateResult::UpToDate);
}

static int VerifyCommand(const string& pointHex, const string& manifestPath,
                         const string& signaturePath) {
  PublicKey key;
  key.keyID = "cli";
  key.pointHex = pointHex;
  TrustStore trust;
  trust.keys.push_back(key);
  string error;
  if (VerifyManifestSignature(ReadAll(fs::u8path(manifestPath)),
                              ReadAll(fs::u8path(signaturePath)), trust, 0,
                              &error)) {
    std::cout << "verified" << std::endl;
    return 0;
  }
  std::cout << error << std::endl;
  return 1;
}

int main(int argc, char** argv) {
  if (argc == 5 && string(argv[1]) == "--verify")
    return VerifyCommand(argv[2], argv[3], argv[4]);

  const fs::path base = fs::u8path(argc > 1 ? argv[1] : ".") / "lexicon-package";
  RemoveAll(base);
  fs::create_directories(base);

  TestSHA256();
  TestEncodings();
  TestPlatformSignature();
  TestManifest();
  TestInstall(base);
  TestManifestDecisions(base);
  TestRollback(base);
  TestDamagedPackages(base);
  TestInterruptedInstalls(base);
  TestCleanupWhileInUse(base);
  TestOpenFailureReasons(base);
  TestCleanupWhileMapped(base, true);
  TestCleanupWhileMapped(base, false);
  TestDevPackages(base);
  TestFormatDirectories(base);
  TestFormat3(base);
  TestRandomDamage(base);
  TestDownload(base);
  TestDownloadConditional(base);
  TestDownloadFormats(base);
  TestBundledPackage(base);

  if (failures) return 1;
  std::cout << "LexiconPackageTests passed." << std::endl;
  return 0;
}
