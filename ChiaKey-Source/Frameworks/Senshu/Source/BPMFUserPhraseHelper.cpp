/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/

#include "BPMFUserPhraseHelper.h"

#include <cstdio>
#include <cstdlib>

#ifndef WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "Mandarin.h"
#include "StringVectorHelper.h"
#include "UserPhraseArchive.h"

//#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
// using namespace std;
// pair<char*, size_t> ObtenirUserDonneCle();
// int sqlite3_rekey(sqlite3 *db, const void *pKey, int nKey);
//#endif

namespace Senshu {

using namespace Formosa::Mandarin;

namespace {

string QstringFromReading(const string& reading) {
  return BPMFUserPhraseHelper::QString(reading).first;
}

string ReadingFromQstring(const string& qstring) {
  return BPMFUserPhraseHelper::BPMFString(qstring);
}

const UserPhraseArchive::ReadingCodec kReadingCodec = {QstringFromReading,
                                                       ReadingFromQstring};

bool WriteAndClose(FILE* f, const string& contents) {
  const bool ok =
      fwrite(contents.data(), 1, contents.size(), f) == contents.size();
  return fclose(f) == 0 && ok;
}

bool WriteInPlace(const string& filename, const string& contents) {
  FILE* f = OVFileHelper::OpenStream(filename, "wb");
  return f && WriteAndClose(f, contents);
}

// Swapped in whole where possible, so a failed export leaves an earlier backup
// alone.
bool WriteExport(const string& filename, const string& contents) {
#ifdef WIN32
  return WriteInPlace(filename, contents);
#else
  struct stat info;
  const bool exists = stat(filename.c_str(), &info) == 0;
  // A pipe cannot be swapped out, and a dangling symlink has to be followed.
  if (exists ? !S_ISREG(info.st_mode) : lstat(filename.c_str(), &info) == 0)
    return WriteInPlace(filename, contents);

  // Replace what a symlink points at, not the link.
  string target = filename;
  char* resolved = exists ? realpath(filename.c_str(), NULL) : NULL;
  if (resolved) target = resolved;
  free(resolved);

  string pattern = target + ".XXXXXX";
  const int fd = mkstemp(&pattern[0]);
  // No new files here (a read-only directory, /dev/stdout), but the target
  // itself may still be writable.
  if (fd < 0) return WriteInPlace(filename, contents);

  const mode_t mask = umask(0);
  umask(mask);
  fchmod(fd, exists ? info.st_mode & 0777 : 0666 & ~mask);
  FILE* f = fdopen(fd, "wb");
  if (!f) close(fd);
  const bool ok = f && WriteAndClose(f, contents) &&
                  rename(pattern.c_str(), target.c_str()) == 0;
  if (!ok) unlink(pattern.c_str());
  return ok;
#endif
}

}  // namespace

const pair<string, size_t> BPMFUserPhraseHelper::QString(
    const string& bpmfString) {
  size_t size = 0;
  string result;

  vector<string> bpmfs = OVStringHelper::Split(bpmfString, ',');
  for (vector<string>::const_iterator biter = bpmfs.begin();
       biter != bpmfs.end(); ++biter) {
    BPMF b = BPMF::FromComposedString(*biter);
    if (b.isEmpty()) continue;

    result += b.absoluteOrderString();
    ++size;
  }

  return pair<string, size_t>(result, size);
}

const string BPMFUserPhraseHelper::BPMFString(const string& absString) {
  vector<string> result;
  size_t len = absString.size();
  if (len % 2) return string();

  for (size_t i = 0; i < len; i += 2) {
    string as = absString.substr(i, 2);
    BPMF bpmf = BPMF::FromAbsoluteOrderString(as);
    result.push_back(bpmf.composedString());
  }

  return SVH::Join(result, ",");
}

bool BPMFUserPhraseHelper::Import(OVSQLiteConnection* db,
                                  const string& filename) {
  if (!db) return false;
  // The archive works on the raw handle, which cannot end a read batch.
  db->endReadBatch();

  UserPhraseArchive::ImportOptions options;
  options.codec = kReadingCodec;
  options.temporaryPath = OVDirectoryHelper::GenerateTempFilename();
  // What every V2 lexicon stores, and no other kind is loaded any more.
  options.userPhrasePrior = [] { return kFallbackUserPhrasePrior; };

  const UserPhraseArchive::ImportResult result =
      UserPhraseArchive::ImportFile(db->connection(), filename, options);
  if (!result.error.empty())
    cerr << "Importing " << filename << ": " << result.error << endl;
  // The phrases are committed either way; this reports the learning data.
  return result.imported && result.learningRestored;
}

bool BPMFUserPhraseHelper::Export(OVSQLiteConnection* db,
                                  const string& filename) {
  if (!db) return false;
  db->endReadBatch();

  string contents;
  return UserPhraseArchive::Export(db->connection(), kReadingCodec,
                                   OVDirectoryHelper::GenerateTempFilename(),
                                   &contents) &&
         WriteExport(filename, contents);
}

OVSQLiteConnection* BPMFUserPhraseHelper::OpenUserPhraseDB(
    OVPathInfo* pathInfo, OVLoaderService* loaderService) {
  OVDirectoryHelper::CheckDirectory(pathInfo->writablePath);

  string filename =
      OVPathHelper::PathCat(pathInfo->writablePath, "SmartMandarinUserData.db");
  loaderService->logger("BPMFUserPhraseHelper")
      << "attempting to open " << filename << endl;
  OVSQLiteConnection* userDB = OVSQLiteConnection::Open(filename);
  if (userDB) {
    // WAL is persistent but must be enabled by the IME as well as by the
    // Phrase Editor: the editor may not have opened a newly created DB yet.
    userDB->execute("PRAGMA journal_mode=WAL");
  }

  //	#ifdef OVIMSMARTMANDARIN_USE_SQLITE_CRYPTO
  //    pair<char*, size_t> cle = ObtenirUserDonneCle();
  //    if (cle.first) {
  //        sqlite3_key(userDB->connection(), cle.first, (int)cle.second);
  //        free(cle.first);
  //    }
  //	#endif

  return userDB;
}

};  // namespace Senshu
