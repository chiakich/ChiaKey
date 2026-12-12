//
// LexiconPackageInternal.h
//
// Shared between the LexiconPackage sources and their tests; not public.
//

#ifndef ChiaKeyCore_LexiconPackageInternal_h
#define ChiaKeyCore_LexiconPackageInternal_h

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "ChiaKeyCore/LexiconPackage.h"

namespace ChiaKey {
namespace LexiconV2 {

extern const char* const kManifestName;   // manifest.json
extern const char* const kSignatureName;  // manifest.json.sig
extern const char* const kInUseLockName;  // in-use.lock

enum : std::uint64_t {
  c_maxManifestSize = 64 * 1024,
  c_maxSignatureSize = 1024,
  c_maxPointerFileSize = 4 * 1024,
  // bigrams.ckb cannot exceed 4 GB by its own format
  c_maxDataFileSize = 0xffffffffULL
};

bool Fail(std::string* error, const std::string& message);

// --- JSON and text -----------------------------------------------------------

struct JSONValue {
  enum Type { Null, Bool, Number, String, Array, Object };
  Type type = Null;
  bool truth = false;
  std::uint64_t number = 0;
  std::string string;
  std::vector<JSONValue> items;
  std::vector<std::pair<std::string, JSONValue> > members;

  const JSONValue* member(const std::string& key) const;
};

// Strict: no duplicate keys, no trailing bytes, numbers are non-negative
// integers, strings are valid UTF-8 without NUL.
bool ParseJSON(const std::string& text, JSONValue* value);
bool IsValidUTF8(const std::string& text);

// [A-Za-z0-9._-], not starting with . or -, not ending with .
bool IsSafeToken(const std::string& text, std::size_t maximumLength);
bool IsLowerHex(const std::string& text, std::size_t length);
std::string LowerASCII(const std::string& text);
std::string ToHex(const std::string& bytes);
bool DecodeHex(const std::string& hex, std::string* bytes);
bool DecodeBase64(const std::string& text, std::string* bytes);

// --- manifest ----------------------------------------------------------------

enum class ManifestOrigin {
  Remote,    // "dev" is rejected
  LocalDev,  // only "dev" is accepted
  Installed  // either; for a package already on disk
};

bool ParseManifest(const std::string& bytes, ManifestOrigin origin,
                   const std::vector<int>& supportedFormats, Manifest* manifest,
                   std::string* error = nullptr);

struct ReleaseVersion {
  unsigned year = 0;
  unsigned month = 0;
  unsigned build = 0;
};

bool ParseReleaseVersion(const std::string& text, ReleaseVersion* version);
bool ParseTimestamp(const std::string& text, std::int64_t* epoch);

// YYYY.MM.N compared number by number. False when either is not a release
// version, "dev" included.
bool CompareVersions(const std::string& left, const std::string& right,
                     int* order);

// <version>-<first 12 hex of the manifest's SHA-256>
std::string PackageDirectoryName(const Manifest& manifest,
                                 const std::string& manifestBytes);

// --- hashing and signature ---------------------------------------------------

class SHA256 {
 public:
  SHA256();
  ~SHA256();
  SHA256(const SHA256&) = delete;
  SHA256& operator=(const SHA256&) = delete;
  void update(const void* data, std::size_t length);
  // 32 bytes; the object is spent afterwards
  std::string finish();

 private:
  void compress(const unsigned char* block);
  // CommonCrypto or CNG when available: package files run to hundreds of MB
  void* platform_;
  std::uint32_t state_[8];
  std::uint64_t length_;
  unsigned char buffer_[64];
  std::size_t buffered_;
};

std::string SHA256Hex(const std::string& bytes);

// Every file the manifest lists is in directory (UTF-8) with its size and
// sha256. Reads them all.
bool FilesMatchManifest(const std::string& directory, const Manifest& manifest,
                        std::string* error);

// Strict DER: one encoding per signature, so both platforms accept the same
// set of inputs whatever their own parsers tolerate.
bool ParseSignatureDER(const std::string& der, std::string* r, std::string* s);
std::string EncodeSignatureDER(const std::string& r, const std::string& s);

// Security.framework, CNG or OpenSSL; false on a platform with none.
bool PlatformVerifySignature(const std::string& point,
                             const std::string& digest, const std::string& r,
                             const std::string& s);

// Tries every key that is not revoked and reports the one that verified, so
// the manifest need not be parsed before its signature holds. A null check
// means PlatformVerifySignature.
bool VerifyManifestSignature(const std::string& manifestBytes,
                             const std::string& signatureText,
                             const TrustStore& trust, SignatureCheck check,
                             std::string* keyID, std::string* error = nullptr);

}  // namespace LexiconV2
}  // namespace ChiaKey

#endif
