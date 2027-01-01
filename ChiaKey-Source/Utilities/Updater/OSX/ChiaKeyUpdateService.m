//
//  ChiaKeyUpdateService.m
//

#import "ChiaKeyUpdateService.h"

#import <AppKit/AppKit.h>

#import <sys/file.h>
#import <sys/stat.h>
#import <unistd.h>

NSString *const ChiaKeyUpdateErrorDomain = @"ChiaKeyUpdate";
NSString *const ChiaKeyUpdateSharedDefaultsSuiteName = @"com.chiakey.ChiaKey";
NSString *const ChiaKeyIncludeBetaReleasesDefaultsKey =
    @"ChiaKeyApplicationIncludeBetaReleases";

// The per-platform feed, as Windows reads; the root appcast.json is kept only
// for Mac clients already shipped, and the CDN holds it for an hour.
static NSString *const ChiaKeyUpdateManifestURL =
    @"https://cdn.chiaki.ch/chiakey/updates/macos/appcast.json";
static NSString *const ChiaKeyApplicationReleasesURL =
    @"https://api.github.com/repos/chiakich/ChiaKey/releases";
static NSString *const ChiaKeyReleaseNotesCDNPrefix =
    @"https://cdn.chiaki.ch/chiakey/updates/macos/releases/";
static NSString *const ChiaKeyPackageCDNPrefix =
    @"https://cdn.chiaki.ch/chiakey/releases/";
static NSString *const ChiaKeyReleaseDownloadPrefix =
    @"https://github.com/chiakich/ChiaKey/releases/download/";
static NSString *const ChiaKeyReleasePagePrefix =
    @"https://github.com/chiakich/ChiaKey/releases/tag/";
static NSString *const ChiaKeySkippedApplicationVersionKey =
    @"ChiaKeySkippedApplicationVersion";
static NSString *const ChiaKeyIMEBundleIdentifierString =
    @"com.chiakey.inputmethod.ChiaKey";

// An attempt that brought at least kDownloadProgress does not count.
static const NSUInteger kDownloadAttempts = 20;
static const int64_t kDownloadProgress = 1024 * 1024;
// Failures in a row that brought nothing new: each source three times, over
// about a minute, to outlast a change of network.
static const NSUInteger kStalledAttempts = 6;

@implementation ChiaKeyUpdateRelease

@synthesize tag = _tag;
@synthesize releaseURL = _releaseURL;
@synthesize packageURL = _packageURL;
@synthesize packageName = _packageName;
@synthesize packageSHA256 = _packageSHA256;
@synthesize notesURL = _notesURL;
@synthesize publishedAt = _publishedAt;
@synthesize prerelease = _prerelease;

- (void)dealloc {
  [_tag release];
  [_releaseURL release];
  [_packageURL release];
  [_packageName release];
  [_packageSHA256 release];
  [_notesURL release];
  [_publishedAt release];
  [super dealloc];
}

@end

static const NSUInteger kChiaKeyReleaseNotesMaxBytes = 64 * 1024;

// Enforces the size cap while bytes arrive, so an oversized body is never buffered.
@interface ChiaKeyReleaseNotesLoader : NSObject <NSURLSessionDataDelegate> {
  NSMutableData *_data;
  void (^_completion)(NSString *notes);
}
- (instancetype)initWithCompletion:(void (^)(NSString *notes))completion;
@end

@implementation ChiaKeyReleaseNotesLoader

- (instancetype)initWithCompletion:(void (^)(NSString *notes))completion {
  self = [super init];
  if (self) {
    _data = [[NSMutableData alloc] init];
    _completion = [completion copy];
  }
  return self;
}

- (void)dealloc {
  [_data release];
  [_completion release];
  [super dealloc];
}

- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveResponse:(NSURLResponse *)response
     completionHandler:
         (void (^)(NSURLSessionResponseDisposition disposition))
             completionHandler {
  NSInteger statusCode =
      [response isKindOfClass:[NSHTTPURLResponse class]]
          ? [(NSHTTPURLResponse *)response statusCode]
          : 0;
  long long expected = [response expectedContentLength];
  BOOL acceptable =
      statusCode == 200 &&
      (expected == NSURLResponseUnknownLength ||
       (expected >= 0 && expected <= (long long)kChiaKeyReleaseNotesMaxBytes));
  completionHandler(acceptable ? NSURLSessionResponseAllow
                               : NSURLSessionResponseCancel);
}

- (void)URLSession:(NSURLSession *)session
          dataTask:(NSURLSessionDataTask *)dataTask
    didReceiveData:(NSData *)data {
  if ([_data length] + [data length] > kChiaKeyReleaseNotesMaxBytes) {
    [_data setLength:0];
    [dataTask cancel];
    return;
  }
  [_data appendData:data];
}

- (void)URLSession:(NSURLSession *)session
                    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error {
  NSString *notes = nil;
  if (!error && [_data length]) {
    NSString *markdown =
        [[[NSString alloc] initWithData:_data encoding:NSUTF8StringEncoding]
            autorelease];
    notes = [ChiaKeyUpdateService displayTextForReleaseNotes:markdown];
  }
  if (_completion) _completion(notes);
  [_completion release];
  _completion = nil;
}

@end

@interface ChiaKeyUpdateService () <NSURLSessionDownloadDelegate>
@end

@implementation ChiaKeyUpdateService

- (id)init {
  self = [super init];
  if (self) {
    _installLockDescriptor = -1;
  }
  return self;
}

- (void)dealloc {
  if (_installLockDescriptor >= 0) close(_installLockDescriptor);
  [_downloadSession invalidateAndCancel];
  [_downloadSession release];
  [_progressHandler release];
  [_downloadCompletionHandler release];
  [_downloadDestinationPath release];
  [_downloadTag release];
  [_expectedSHA256 release];
  [_downloadURL release];
  [_resumeData release];
  [_downloadedBytes release];
  [super dealloc];
}

#pragma mark Shared preferences

- (NSUserDefaults *)_sharedDefaults {
  return [[[NSUserDefaults alloc]
      initWithSuiteName:ChiaKeyUpdateSharedDefaultsSuiteName] autorelease];
}

- (BOOL)isVersionSkipped:(NSString *)tag {
  if (![tag length]) return NO;

  NSString *skipped =
      [[self _sharedDefaults] stringForKey:ChiaKeySkippedApplicationVersionKey];
  if (![skipped length]) return NO;

  return [[ChiaKeyUpdateService class] compareVersion:skipped
                                            toVersion:tag] != NSOrderedAscending;
}

- (void)skipVersion:(NSString *)tag {
  if (![tag length]) return;

  NSUserDefaults *defaults = [self _sharedDefaults];
  [defaults setObject:tag forKey:ChiaKeySkippedApplicationVersionKey];
  [defaults synchronize];
}

#pragma mark Cross-session locking

- (BOOL)acquireInstallLock {
  if (_installLockDescriptor >= 0) return YES;

  // /var/tmp survives logout, and flock releases automatically if we crash,
  // so a stale lock cannot wedge updates forever. Per-uid and 0600: installs
  // are per-user, and one world-writable file would let any local user hold
  // the lock and silently suppress everyone else's automatic updates.
  char path[128];
  snprintf(path, sizeof(path), "/var/tmp/com.chiakey.ChiaKey.update.%d.lock",
           (int)getuid());
  int descriptor = open(path, O_RDONLY | O_CREAT | O_NOFOLLOW, 0600);
  if (descriptor < 0) return YES;  // Cannot lock: do not block the update.

  // /var/tmp is world-writable, so another user can squat the path first;
  // a file we do not own must not get to gate our updates.
  struct stat lockInfo;
  if (fstat(descriptor, &lockInfo) != 0 || lockInfo.st_uid != getuid() ||
      !S_ISREG(lockInfo.st_mode)) {
    close(descriptor);
    return YES;
  }

  if (flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
    close(descriptor);
    return NO;
  }

  _installLockDescriptor = descriptor;
  return YES;
}

#pragma mark Version policy

+ (NSString *)installedApplicationBundlePath {
  NSArray *running = [NSRunningApplication
      runningApplicationsWithBundleIdentifier:ChiaKeyIMEBundleIdentifierString];
  for (NSRunningApplication *application in running) {
    NSString *path = [[application bundleURL] path];
    if ([path length]) return path;
  }

  // Not running: the Updater lives in <IME>.app/Contents/SharedSupport, so
  // walk back up to the enclosing input method bundle.
  NSString *path = [[NSBundle mainBundle] bundlePath];
  for (NSUInteger index = 0; index < 4; index++) {
    path = [path stringByDeletingLastPathComponent];
    if ([[path pathExtension] isEqualToString:@"app"]) return path;
  }

  return nil;
}

+ (NSString *)installedApplicationVersion {
  NSString *path = [self installedApplicationBundlePath];
  if (![path length]) return nil;
  // NSBundle keeps what it first read, even after an update replaced the app
  return [self _releaseVersionInInfo:
                   [NSDictionary
                       dictionaryWithContentsOfFile:
                           [path stringByAppendingPathComponent:
                                     @"Contents/Info.plist"]]];
}

+ (NSString *)releaseVersionOfBundle:(NSBundle *)bundle {
  return [self _releaseVersionInInfo:[bundle infoDictionary]];
}

+ (NSString *)_releaseVersionInInfo:(NSDictionary *)info {
  // CFBundleVersion must stay purely numeric, so the release tag -- which may
  // carry a pre-release suffix like "-beta.2" -- is stamped into its own key.
  // Without the suffix a beta install reports its stable core and semver
  // precedence then hides every later beta of, and the final, that version.
  NSString *version = [info objectForKey:@"ChiaKeyReleaseTag"];
  if (![version length])
    version = [info objectForKey:@"CFBundleVersion"];
  if (![version length])
    version = [info objectForKey:@"CFBundleShortVersionString"];

  return version;
}

+ (NSString *)_baseVersionString:(NSString *)version {
  if (![version length]) return nil;

  NSString *trimmed = [version
      stringByTrimmingCharactersInSet:[NSCharacterSet
                                          whitespaceAndNewlineCharacterSet]];
  NSCharacterSet *digits = [NSCharacterSet decimalDigitCharacterSet];
  NSUInteger firstDigit = NSNotFound;
  for (NSUInteger index = 0; index < [trimmed length]; index++) {
    if ([digits characterIsMember:[trimmed characterAtIndex:index]]) {
      firstDigit = index;
      break;
    }
  }
  if (firstDigit == NSNotFound) return trimmed;

  NSString *base = [trimmed substringFromIndex:firstDigit];
  NSRange hyphenRange = [base rangeOfString:@"-"];
  if (hyphenRange.location != NSNotFound)
    base = [base substringToIndex:hyphenRange.location];

  NSRange metadataRange = [base rangeOfString:@"+"];
  if (metadataRange.location != NSNotFound)
    base = [base substringToIndex:metadataRange.location];

  return base;
}

+ (NSArray *)_numericVersionParts:(NSString *)version {
  NSString *base = [self _baseVersionString:version];
  if (![base length]) return [NSArray array];

  NSArray *rawParts = [base
      componentsSeparatedByCharactersInSet:[[NSCharacterSet
                                               decimalDigitCharacterSet]
                                               invertedSet]];
  NSMutableArray *parts = [NSMutableArray array];
  for (NSString *part in rawParts) {
    if (![part length]) continue;
    [parts addObject:[NSNumber numberWithInteger:[part integerValue]]];
  }
  return parts;
}

// A pre-release identifier made only of digits, e.g. the "3" in "beta.3".
static BOOL CKIdentifierIsNumeric(NSString *identifier) {
  if (![identifier length]) return NO;
  return [identifier
             rangeOfCharacterFromSet:[[NSCharacterSet decimalDigitCharacterSet]
                                         invertedSet]]
             .location == NSNotFound;
}

// Semver precedence for one pre-release identifier: all-numeric identifiers
// compare numerically and rank below alphanumeric ones; the rest compare ASCII.
static NSComparisonResult CKCompareIdentifier(NSString *lhs, NSString *rhs) {
  BOOL lhsNumeric = CKIdentifierIsNumeric(lhs);
  BOOL rhsNumeric = CKIdentifierIsNumeric(rhs);
  if (lhsNumeric && rhsNumeric) {
    NSInteger leftValue = [lhs integerValue];
    NSInteger rightValue = [rhs integerValue];
    if (leftValue < rightValue) return NSOrderedAscending;
    if (leftValue > rightValue) return NSOrderedDescending;
    return NSOrderedSame;
  }
  if (lhsNumeric != rhsNumeric)
    return lhsNumeric ? NSOrderedAscending : NSOrderedDescending;
  return [lhs compare:rhs options:NSLiteralSearch];
}

// The dot-separated pre-release identifiers (after the first "-", before any
// "+build"), or nil when there are none. Per semver, a version with pre-release
// identifiers ranks below the same numeric version without them.
+ (NSArray *)_prereleaseIdentifiers:(NSString *)version {
  if (![version length]) return nil;
  NSString *trimmed = [version
      stringByTrimmingCharactersInSet:[NSCharacterSet
                                          whitespaceAndNewlineCharacterSet]];
  NSRange hyphen = [trimmed rangeOfString:@"-"];
  if (hyphen.location == NSNotFound) return nil;

  NSString *prerelease = [trimmed substringFromIndex:hyphen.location + 1];
  NSRange metadata = [prerelease rangeOfString:@"+"];
  if (metadata.location != NSNotFound)
    prerelease = [prerelease substringToIndex:metadata.location];
  if (![prerelease length]) return nil;

  return [prerelease componentsSeparatedByString:@"."];
}

+ (NSComparisonResult)compareVersion:(NSString *)lhs
                           toVersion:(NSString *)rhs {
  NSArray *leftParts = [self _numericVersionParts:lhs];
  NSArray *rightParts = [self _numericVersionParts:rhs];
  NSUInteger count = MAX([leftParts count], [rightParts count]);

  for (NSUInteger index = 0; index < count; index++) {
    NSInteger leftValue = (index < [leftParts count])
                              ? [[leftParts objectAtIndex:index] integerValue]
                              : 0;
    NSInteger rightValue = (index < [rightParts count])
                               ? [[rightParts objectAtIndex:index] integerValue]
                               : 0;
    if (leftValue < rightValue) return NSOrderedAscending;
    if (leftValue > rightValue) return NSOrderedDescending;
  }

  // Equal numeric core: fall back to semver pre-release precedence so an
  // accepted beta channel actually advances between betas of one version
  // ("1.2.1-beta.3" < "1.2.1-beta.4" < "1.2.1").
  NSArray *leftPre = [self _prereleaseIdentifiers:lhs];
  NSArray *rightPre = [self _prereleaseIdentifiers:rhs];
  if (!leftPre && !rightPre) return NSOrderedSame;
  if (leftPre && !rightPre) return NSOrderedAscending;
  if (!leftPre && rightPre) return NSOrderedDescending;

  NSUInteger shared = MIN([leftPre count], [rightPre count]);
  for (NSUInteger index = 0; index < shared; index++) {
    NSComparisonResult result = CKCompareIdentifier(
        [leftPre objectAtIndex:index], [rightPre objectAtIndex:index]);
    if (result != NSOrderedSame) return result;
  }
  if ([leftPre count] < [rightPre count]) return NSOrderedAscending;
  if ([leftPre count] > [rightPre count]) return NSOrderedDescending;
  return NSOrderedSame;
}

- (BOOL)release:(ChiaKeyUpdateRelease *)release
    hasSettledForDays:(NSInteger)days {
  NSDate *publishedAt = [release publishedAt];
  // No usable timestamp means we cannot prove the soak period elapsed, so
  // treat it as too new rather than waving it through.
  if (!publishedAt) return NO;

  return [[NSDate date] timeIntervalSinceDate:publishedAt] >=
         (NSTimeInterval)days * 24.0 * 60.0 * 60.0;
}

#pragma mark Release lookup

- (NSError *)_errorWithDescription:(NSString *)description
                              code:(NSInteger)code {
  NSDictionary *userInfo =
      [NSDictionary dictionaryWithObject:(description ? description : @"")
                                  forKey:NSLocalizedDescriptionKey];
  return [NSError errorWithDomain:ChiaKeyUpdateErrorDomain
                             code:code
                         userInfo:userInfo];
}

- (NSDictionary *)_packageAssetFromRelease:(NSDictionary *)release {
  NSArray *assets = [release objectForKey:@"assets"];
  if (![assets isKindOfClass:[NSArray class]]) return nil;

  NSDictionary *fallbackAsset = nil;
  for (id item in assets) {
    if (![item isKindOfClass:[NSDictionary class]]) continue;
    NSDictionary *asset = (NSDictionary *)item;
    NSString *name = [asset objectForKey:@"name"];
    NSString *downloadURL = [asset objectForKey:@"browser_download_url"];
    if (![name isKindOfClass:[NSString class]] ||
        ![downloadURL isKindOfClass:[NSString class]] || ![downloadURL length])
      continue;
    if ([[name pathExtension] caseInsensitiveCompare:@"pkg"] != NSOrderedSame)
      continue;
    if ([[name lowercaseString] rangeOfString:@"unsigned"].location !=
        NSNotFound)
      continue;

    if (!fallbackAsset) fallbackAsset = asset;
    if ([[name lowercaseString] hasPrefix:@"chiakey-"]) return asset;
  }

  return fallbackAsset;
}

- (NSString *)_sha256FromPackageAsset:(NSDictionary *)asset {
  NSString *digest = [asset objectForKey:@"digest"];
  if (![digest isKindOfClass:[NSString class]] || ![digest length])
    digest = [asset objectForKey:@"sha256"];
  if (![digest isKindOfClass:[NSString class]]) return nil;

  NSString *lowercaseDigest = [digest lowercaseString];
  if ([lowercaseDigest hasPrefix:@"sha256:"])
    lowercaseDigest = [lowercaseDigest substringFromIndex:7];

  NSCharacterSet *nonHexCharacters =
      [[NSCharacterSet characterSetWithCharactersInString:@"0123456789abcdef"]
          invertedSet];
  if ([lowercaseDigest length] != 64 ||
      [lowercaseDigest rangeOfCharacterFromSet:nonHexCharacters].location !=
          NSNotFound)
    return nil;

  return lowercaseDigest;
}

- (NSDate *)_dateFromISO8601String:(NSString *)string {
  if (![string isKindOfClass:[NSString class]] || ![string length]) return nil;

  static NSISO8601DateFormatter *formatter = nil;
  static dispatch_once_t onceToken;
  dispatch_once(&onceToken, ^{
    formatter = [[NSISO8601DateFormatter alloc] init];
  });

  return [formatter dateFromString:string];
}

- (BOOL)_isMacReleaseTag:(id)tag {
  if (![tag isKindOfClass:[NSString class]]) return NO;
  return [tag rangeOfString:@"^v[0-9]+\\.[0-9]+\\.[0-9]+(-beta\\.[1-9][0-9]*)?$"
                   options:NSRegularExpressionSearch].location != NSNotFound;
}

// Feed-supplied links must point back at this project's release locations.
- (NSString *)_allowedURLString:(id)value prefixes:(NSArray *)prefixes {
  if (![value isKindOfClass:[NSString class]]) return nil;
  NSURL *url = [NSURL URLWithString:value];
  if (!url || [url query] || [url fragment] || [url user] || [url port] ||
      [value rangeOfString:@".."].location != NSNotFound ||
      [value rangeOfString:@"%"].location != NSNotFound)
    return nil;
  for (NSString *prefix in prefixes)
    if ([value hasPrefix:prefix]) return value;
  return nil;
}

- (NSString *)_notesURLString:(id)value forTag:(NSString *)tag {
  return [self _allowedURLString:value
                        prefixes:[NSArray arrayWithObjects:
                                     [NSString stringWithFormat:@"%@%@/",
                                         ChiaKeyReleaseNotesCDNPrefix, tag],
                                     [NSString stringWithFormat:@"%@%@/",
                                         ChiaKeyReleaseDownloadPrefix, tag],
                                     nil]];
}

- (NSString *)_releasePageURLString:(id)value forTag:(NSString *)tag {
  NSString *expected =
      [NSString stringWithFormat:@"%@%@", ChiaKeyReleasePagePrefix, tag];
  return [value isKindOfClass:[NSString class]] && [value isEqualToString:expected]
             ? value
             : nil;
}

- (NSString *)_notesURLFromRelease:(NSDictionary *)release tag:(NSString *)tag {
  NSArray *assets = [release objectForKey:@"assets"];
  if (![assets isKindOfClass:[NSArray class]]) return nil;
  for (id asset in assets) {
    if (![asset isKindOfClass:[NSDictionary class]]) continue;
    if (![[asset objectForKey:@"name"] isEqual:@"release-notes-macos.md"])
      continue;
    return [self _notesURLString:[asset objectForKey:@"browser_download_url"]
                          forTag:tag];
  }
  return nil;
}

- (ChiaKeyUpdateRelease *)_releaseFromJSON:(NSDictionary *)json {
  NSString *tag = [json objectForKey:@"tag_name"];
  if (![self _isMacReleaseTag:tag]) return nil;

  NSDictionary *asset = [self _packageAssetFromRelease:json];
  NSString *releaseURL = [json objectForKey:@"html_url"];
  NSString *packageURL = [asset objectForKey:@"browser_download_url"];
  NSString *packageName = [asset objectForKey:@"name"];
  if (![packageURL isKindOfClass:[NSString class]] || ![packageURL length])
    return nil;

  ChiaKeyUpdateRelease *release =
      [[[ChiaKeyUpdateRelease alloc] init] autorelease];
  [release setTag:tag];
  [release setReleaseURL:[self _releasePageURLString:releaseURL forTag:tag]];
  [release
      setPackageURL:([packageURL isKindOfClass:[NSString class]] ? packageURL
                                                                : nil)];
  [release setPackageName:([packageName isKindOfClass:[NSString class]]
                               ? packageName
                               : nil)];
  [release setPackageSHA256:[self _sha256FromPackageAsset:asset]];
  [release setNotesURL:[self _notesURLFromRelease:json tag:tag]];
  [release setPublishedAt:[self _dateFromISO8601String:
                                   [json objectForKey:@"published_at"]]];
  [release setPrerelease:[[json objectForKey:@"prerelease"] boolValue]];

  return release;
}

- (ChiaKeyUpdateRelease *)_releaseFromManifestEntry:(NSDictionary *)entry {
  if (![entry isKindOfClass:[NSDictionary class]]) return nil;

  NSString *tag = [entry objectForKey:@"tag"];
  NSString *packageURL = [entry objectForKey:@"package_url"];
  if (![self _isMacReleaseTag:tag]) return nil;
  if (![packageURL isKindOfClass:[NSString class]] || ![packageURL length])
    return nil;

  NSString *sha256 = [entry objectForKey:@"sha256"];
  NSString *packageName = [entry objectForKey:@"package_name"];

  ChiaKeyUpdateRelease *release =
      [[[ChiaKeyUpdateRelease alloc] init] autorelease];
  [release setTag:tag];
  [release setPackageURL:packageURL];
  [release setPackageName:([packageName isKindOfClass:[NSString class]]
                               ? packageName
                               : nil)];
  [release setPackageSHA256:([sha256 isKindOfClass:[NSString class]]
                                 ? [sha256 lowercaseString]
                                 : nil)];
  [release setNotesURL:[self _notesURLString:[entry objectForKey:@"notes_url"]
                                       forTag:tag]];
  [release setReleaseURL:[self _releasePageURLString:
                                   [entry objectForKey:@"release_url"]
                                              forTag:tag]];
  [release setPublishedAt:[self _dateFromISO8601String:
                                   [entry objectForKey:@"published_at"]]];
  [release setPrerelease:[[entry objectForKey:@"prerelease"] boolValue]];

  return release;
}

// R2 first: the GitHub API's unauthenticated 60/hour is per IP, so everyone
// behind one corporate NAT shares it, and a daily check per user is enough to
// exhaust it. GitHub stays as the fallback so a CDN outage cannot strand
// anyone on an old build.
- (void)_fetchManifestReleaseIncludingBeta:(BOOL)includeBeta
                                completion:(void (^)(ChiaKeyUpdateRelease *,
                                                     NSError *))completion {
  NSMutableURLRequest *request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:ChiaKeyUpdateManifestURL]
         cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
     timeoutInterval:15.0];
  [request setValue:@"ChiaKey Updater" forHTTPHeaderField:@"User-Agent"];

  NSURLSessionDataTask *task = [[NSURLSession sharedSession]
      dataTaskWithRequest:request
        completionHandler:^(NSData *data, NSURLResponse *response,
                            NSError *requestError) {
          NSInteger statusCode =
              [response isKindOfClass:[NSHTTPURLResponse class]]
                  ? [(NSHTTPURLResponse *)response statusCode]
                  : 0;
          if (requestError || statusCode >= 400 || !data) {
            completion(nil, requestError);
            return;
          }

          id object = [NSJSONSerialization JSONObjectWithData:data
                                                      options:0
                                                        error:NULL];
          if (![object isKindOfClass:[NSDictionary class]]) {
            completion(nil, nil);
            return;
          }

          NSDictionary *manifest = (NSDictionary *)object;
          ChiaKeyUpdateRelease *release = [self
              _releaseFromManifestEntry:[manifest objectForKey:(includeBeta
                                                                    ? @"beta"
                                                                    : @"stable")]];
          completion(release, nil);
        }];
  [task resume];
}

- (void)fetchLatestReleaseIncludingBeta:(BOOL)includeBeta
                             completion:(void (^)(ChiaKeyUpdateRelease *,
                                                  NSError *))completion {
#if !CHIAKEY_APPLICATION_UPDATES
  // The feeds above are upstream's: following them would replace this fork.
  if (completion)
    completion(nil, [self _errorWithDescription:
                              @"This is a self-built ChiaKey. Update it by "
                              @"rebuilding from source."
                                           code:0]);
  return;
#endif
  [self _fetchManifestReleaseIncludingBeta:includeBeta
                                completion:^(ChiaKeyUpdateRelease *release,
                                             NSError *error) {
    if (release) {
      if (completion) completion(release, nil);
      return;
    }
    [self _fetchGitHubReleaseIncludingBeta:includeBeta completion:completion];
  }];
}

- (void)_fetchGitHubReleaseIncludingBeta:(BOOL)includeBeta
                              completion:(void (^)(ChiaKeyUpdateRelease *,
                                                   NSError *))completion {
  NSMutableURLRequest *request = [NSMutableURLRequest
      requestWithURL:[NSURL URLWithString:ChiaKeyApplicationReleasesURL]
         cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
     timeoutInterval:20.0];
  [request setValue:@"ChiaKey Updater" forHTTPHeaderField:@"User-Agent"];
  [request setValue:@"application/vnd.github+json"
      forHTTPHeaderField:@"Accept"];

  NSURLSessionDataTask *task = [[NSURLSession sharedSession]
      dataTaskWithRequest:request
        completionHandler:^(NSData *data, NSURLResponse *response,
                            NSError *requestError) {
          NSError *error = requestError;
          NSInteger statusCode =
              [response isKindOfClass:[NSHTTPURLResponse class]]
                  ? [(NSHTTPURLResponse *)response statusCode]
                  : 0;
          if (!error && statusCode >= 400) {
            error = [self _errorWithDescription:@"GitHub returned an error."
                                           code:statusCode];
          }

          ChiaKeyUpdateRelease *best = nil;
          if (!error) {
            NSError *jsonError = nil;
            id object = [NSJSONSerialization JSONObjectWithData:data
                                                        options:0
                                                          error:&jsonError];
            if (![object isKindOfClass:[NSArray class]]) {
              error = jsonError
                          ? jsonError
                          : [self _errorWithDescription:
                                      @"GitHub returned an unexpected response."
                                                   code:0];
            } else {
              for (id item in (NSArray *)object) {
                if (![item isKindOfClass:[NSDictionary class]]) continue;
                NSDictionary *json = (NSDictionary *)item;
                if ([[json objectForKey:@"draft"] boolValue]) continue;
                if ([[json objectForKey:@"prerelease"] boolValue] &&
                    !includeBeta)
                  continue;

                ChiaKeyUpdateRelease *candidate =
                    [self _releaseFromJSON:json];
                if (!candidate) continue;
                if (best &&
                    [[self class] compareVersion:[best tag]
                                       toVersion:[candidate tag]] !=
                        NSOrderedAscending)
                  continue;
                best = candidate;
              }
            }
          }

          if (completion) completion(error ? nil : best, error);
        }];
  [task resume];
}

#pragma mark Release notes


+ (NSString *)displayTextForReleaseNotes:(NSString *)markdown {
  if (![markdown isKindOfClass:[NSString class]]) return nil;

  NSMutableString *text = [[markdown mutableCopy] autorelease];
  [text replaceOccurrencesOfString:@"\r\n"
                        withString:@"\n"
                           options:0
                             range:NSMakeRange(0, [text length])];
  NSArray *rules = [NSArray arrayWithObjects:
      @"<details>[\\s\\S]*?(</details>|$)", @"",
      @"(?i)<br\\s*/?>", @"\n",
      @"(?m)^[ \\t]*([-*_])([ \\t]*\\1){2,}[ \\t]*$", @"",
      @"(?m)^[ \\t]*[-*+][ \\t]+", @"• ",
      @"(?m)^#{1,6}[ \\t]+", @"",
      @"(?m)^>[ \\t]?", @"",
      @"\\[([^\\]]+)\\]\\([^)]*\\)", @"$1",
      @"\\*\\*([^*]+)\\*\\*", @"$1",
      @"`([^`]+)`", @"$1",
      @"\\n{3,}", @"\n\n", nil];
  for (NSUInteger i = 0; i + 1 < [rules count]; i += 2) {
    NSRegularExpression *expression = [NSRegularExpression
        regularExpressionWithPattern:[rules objectAtIndex:i]
                             options:0
                               error:NULL];
    [expression replaceMatchesInString:text
                               options:0
                                 range:NSMakeRange(0, [text length])
                          withTemplate:[rules objectAtIndex:i + 1]];
  }

  NSString *trimmed = [text
      stringByTrimmingCharactersInSet:[NSCharacterSet
                                          whitespaceAndNewlineCharacterSet]];
  return [trimmed length] ? trimmed : nil;
}

- (void)fetchReleaseNotesForRelease:(ChiaKeyUpdateRelease *)release
                         completion:(void (^)(NSString *notes))completion {
  NSString *notesURL = [release notesURL];
  if (![notesURL length]) {
    if (completion) completion(nil);
    return;
  }

  // A resource timeout caps the whole transfer: the prompt waits on this.
  NSURLSessionConfiguration *configuration =
      [NSURLSessionConfiguration ephemeralSessionConfiguration];
  [configuration setTimeoutIntervalForRequest:5.0];
  [configuration setTimeoutIntervalForResource:5.0];
  [configuration setHTTPAdditionalHeaders:
                     [NSDictionary dictionaryWithObject:@"ChiaKey Updater"
                                                 forKey:@"User-Agent"]];
  ChiaKeyReleaseNotesLoader *loader =
      [[[ChiaKeyReleaseNotesLoader alloc] initWithCompletion:completion]
          autorelease];
  // The session retains its delegate until it is invalidated.
  NSURLSession *session =
      [NSURLSession sessionWithConfiguration:configuration
                                    delegate:loader
                               delegateQueue:nil];
  [[session dataTaskWithURL:[NSURL URLWithString:notesURL]] resume];
  [session finishTasksAndInvalidate];
}

#pragma mark Package validation

- (BOOL)_runTool:(NSString *)launchPath
       arguments:(NSArray *)arguments
          output:(NSString **)output {
  NSTask *task = [[[NSTask alloc] init] autorelease];
  NSPipe *pipe = [NSPipe pipe];
  [task setLaunchPath:launchPath];
  [task setArguments:arguments];
  [task setStandardOutput:pipe];
  [task setStandardError:pipe];

  @try {
    [task launch];
  } @catch (NSException *exception) {
    if (output) *output = [exception description];
    return NO;
  }

  // Read before waiting: a chatty tool can fill the pipe buffer and deadlock
  // against waitUntilExit.
  NSData *data = [[pipe fileHandleForReading] readDataToEndOfFile];
  [task waitUntilExit];

  NSString *toolOutput =
      [[[NSString alloc] initWithData:data
                             encoding:NSUTF8StringEncoding] autorelease];
  if (output) *output = toolOutput ? toolOutput : @"";

  return [task terminationStatus] == 0;
}

- (NSString *)_teamIdentifierInString:(NSString *)string {
  // Developer ID subject lines end with the team identifier in parentheses,
  // e.g. "Developer ID Installer: Someone (A1B2C3D4E5)".
  NSRegularExpression *expression = [NSRegularExpression
      regularExpressionWithPattern:@"Developer ID [A-Za-z]+: .*\\(([A-Z0-9]{10})\\)"
                           options:0
                             error:NULL];
  NSTextCheckingResult *match =
      [expression firstMatchInString:string
                             options:0
                               range:NSMakeRange(0, [string length])];
  if (!match || [match numberOfRanges] < 2) return nil;

  return [string substringWithRange:[match rangeAtIndex:1]];
}

- (NSString *)_installedApplicationTeamIdentifier {
  NSString *path = [[self class] installedApplicationBundlePath];
  if (![path length]) return nil;

  NSString *output = nil;
  [self _runTool:@"/usr/bin/codesign"
       arguments:[NSArray arrayWithObjects:@"-dv", @"--verbose=4", path, nil]
          output:&output];
  if (![output length]) return nil;

  for (NSString *line in [output componentsSeparatedByString:@"\n"]) {
    if (![line hasPrefix:@"TeamIdentifier="]) continue;
    NSString *identifier = [line substringFromIndex:[@"TeamIdentifier=" length]];
    identifier = [identifier
        stringByTrimmingCharactersInSet:[NSCharacterSet
                                            whitespaceAndNewlineCharacterSet]];
    if ([identifier length] && ![identifier isEqualToString:@"not set"])
      return identifier;
  }

  return nil;
}

- (BOOL)_verifySHA256OfFileAtPath:(NSString *)path
                         expected:(NSString *)expectedSHA256
                            error:(NSError **)error {
  if (![expectedSHA256 length]) {
    if (error) {
      *error = [self _errorWithDescription:
                         @"The release metadata carried no SHA-256 digest."
                                      code:0];
    }
    return NO;
  }

  NSString *output = nil;
  BOOL ran = [self _runTool:@"/usr/bin/shasum"
                  arguments:[NSArray arrayWithObjects:@"-a", @"256", path, nil]
                     output:&output];
  NSArray *components = [output
      componentsSeparatedByCharactersInSet:[NSCharacterSet
                                               whitespaceAndNewlineCharacterSet]];
  NSString *actual = [components count] ? [components objectAtIndex:0] : nil;
  if (!ran || [actual caseInsensitiveCompare:expectedSHA256] != NSOrderedSame) {
    if (error) {
      *error = [self _errorWithDescription:
                         @"Downloaded package SHA-256 did not match the "
                         @"release metadata."
                                      code:0];
    }
    return NO;
  }

  return YES;
}

- (BOOL)_validatePackageAtPath:(NSString *)path error:(NSError **)error {
  NSString *signatureOutput = nil;
  BOOL signedWithDeveloperID =
      [self _runTool:@"/usr/sbin/pkgutil"
           arguments:[NSArray arrayWithObjects:@"--check-signature", path, nil]
              output:&signatureOutput] &&
      [signatureOutput rangeOfString:@"Developer ID Installer"
                             options:NSCaseInsensitiveSearch].location !=
          NSNotFound;
  if (!signedWithDeveloperID) {
    if (error) {
      *error = [self _errorWithDescription:
                         @"Downloaded package is not signed with a Developer "
                         @"ID Installer certificate."
                                      code:0];
    }
    return NO;
  }

  // A valid Developer ID signature only proves *some* Apple developer built
  // it; pin it to the team that signed what is already installed so a
  // different account's certificate cannot ship us an update.
  NSString *expectedTeam = [self _installedApplicationTeamIdentifier];
  NSString *packageTeam = [self _teamIdentifierInString:signatureOutput];
  // An installed copy with no team (ad-hoc signed) has nothing to pin to, so
  // it accepts no package at all.
  if (![expectedTeam length] || ![packageTeam length] ||
      ![packageTeam isEqualToString:expectedTeam]) {
    if (error) {
      *error = [self
          _errorWithDescription:
              [NSString stringWithFormat:
                            @"Downloaded package was signed by team %@, but "
                            @"the installed input method belongs to team %@.",
                            [packageTeam length] ? packageTeam : @"(unknown)",
                            [expectedTeam length] ? expectedTeam : @"(none)"]
                           code:0];
    }
    return NO;
  }

  NSString *gatekeeperOutput = nil;
  BOOL acceptedByGatekeeper =
      [self _runTool:@"/usr/sbin/spctl"
           arguments:[NSArray arrayWithObjects:@"--assess", @"--type",
                                               @"install", @"--verbose=4", path,
                                               nil]
              output:&gatekeeperOutput] &&
      [gatekeeperOutput rangeOfString:@"Notarized Developer ID"
                              options:NSCaseInsensitiveSearch].location !=
          NSNotFound;
  if (!acceptedByGatekeeper) {
    if (error) {
      *error = [self _errorWithDescription:
                         @"Downloaded package was rejected by Gatekeeper or is "
                         @"not notarized."
                                      code:0];
    }
    return NO;
  }

  return YES;
}

#pragma mark Download

// Shared by the Updater and Preferences; each download gets its own folder here.
- (NSString *)_downloadDirectory {
  return [NSTemporaryDirectory() stringByAppendingPathComponent:@"ChiaKeyUpdates"];
}

- (NSString *)_safePackageFileNameForRelease:(ChiaKeyUpdateRelease *)release {
  NSString *fileName = [[release packageName] length]
                           ? [release packageName]
                           : [NSString stringWithFormat:@"ChiaKey-%@.pkg",
                                                        [release tag]];
  NSCharacterSet *unsafeCharacters =
      [NSCharacterSet characterSetWithCharactersInString:@"/:"];
  fileName = [[fileName componentsSeparatedByCharactersInSet:unsafeCharacters]
      componentsJoinedByString:@"-"];
  if ([[fileName pathExtension] caseInsensitiveCompare:@"pkg"] !=
      NSOrderedSame)
    fileName = [fileName stringByAppendingPathExtension:@"pkg"];

  return fileName;
}

- (void)_finishDownloadWithPath:(NSString *)path error:(NSError *)error {
  void (^completion)(NSString *, NSError *) =
      [[_downloadCompletionHandler retain] autorelease];

  [_progressHandler release];
  _progressHandler = nil;
  [_downloadCompletionHandler release];
  _downloadCompletionHandler = nil;

  if (completion) {
    dispatch_async(dispatch_get_main_queue(), ^{
      completion(path, error);
    });
  }
}

- (void)_removeDownload {
  if (_downloadDestinationPath)
    [[NSFileManager defaultManager]
        removeItemAtPath:[_downloadDestinationPath
                             stringByDeletingLastPathComponent]
                   error:NULL];
}

// A cancelled or failed install leaves its package behind. A recent one may
// still be waiting for its installer in the other app.
- (void)_removeAbandonedDownloads {
  NSFileManager *fileManager = [NSFileManager defaultManager];
  NSString *directory = [self _downloadDirectory];
  for (NSString *name in [fileManager contentsOfDirectoryAtPath:directory
                                                          error:NULL]) {
    NSString *path = [directory stringByAppendingPathComponent:name];
    NSDate *modified = [[fileManager attributesOfItemAtPath:path
                                                      error:NULL]
        fileModificationDate];
    if (modified && [modified timeIntervalSinceNow] < -24.0 * 60.0 * 60.0)
      [fileManager removeItemAtPath:path error:NULL];
  }
}

- (void)downloadPackageForRelease:(ChiaKeyUpdateRelease *)release
                         progress:(void (^)(double))progress
                       completion:(void (^)(NSString *, NSError *))completion {
  NSURL *url = [NSURL URLWithString:[release packageURL]];
  if (!url) {
    if (completion) {
      completion(nil, [self _errorWithDescription:@"Invalid package URL."
                                             code:0]);
    }
    return;
  }

  [self _removeDownload];
  [self _removeAbandonedDownloads];
  NSString *directory = [[self _downloadDirectory]
      stringByAppendingPathComponent:[[NSUUID UUID] UUIDString]];

  [_progressHandler release];
  _progressHandler = [progress copy];
  [_downloadCompletionHandler release];
  _downloadCompletionHandler = [completion copy];
  [_downloadDestinationPath release];
  _downloadDestinationPath =
      [[directory stringByAppendingPathComponent:
                      [self _safePackageFileNameForRelease:release]] copy];
  [_downloadTag release];
  _downloadTag = [[release tag] copy];
  [_expectedSHA256 release];
  _expectedSHA256 = [[release packageSHA256] copy];
  [_downloadURL release];
  _downloadURL = [[release packageURL] copy];
  [_resumeData release];
  _resumeData = [[NSMutableDictionary alloc] init];
  [_downloadedBytes release];
  _downloadedBytes = [[NSMutableDictionary alloc] init];
  _downloadAttempts = _stalledAttempts = _wrongDownloads = 0;

  if (!_downloadSession) {
    NSURLSessionConfiguration *configuration =
        [NSURLSessionConfiguration ephemeralSessionConfiguration];
    [configuration setTimeoutIntervalForRequest:30.0];
    _downloadSession =
        [[NSURLSession sessionWithConfiguration:configuration
                                       delegate:self
                                  delegateQueue:nil] retain];
  }

  [self _startDownloadTask];
}

- (void)_startDownloadTask {
  _taskBytes = 0;
  NSData *resumeData = [_resumeData objectForKey:_downloadURL];
  NSURLSessionDownloadTask *task =
      resumeData
          ? [_downloadSession downloadTaskWithResumeData:resumeData]
          : [_downloadSession
                downloadTaskWithURL:[NSURL URLWithString:_downloadURL]];
  [task resume];
}

// The CDN and GitHub carry the same packages under the same tag.
- (NSString *)_mirrorOfPackageURL:(NSString *)url {
  if ([url hasPrefix:ChiaKeyPackageCDNPrefix])
    return [ChiaKeyReleaseDownloadPrefix
        stringByAppendingString:
            [url substringFromIndex:[ChiaKeyPackageCDNPrefix length]]];
  if ([url hasPrefix:ChiaKeyReleaseDownloadPrefix])
    return [ChiaKeyPackageCDNPrefix
        stringByAppendingString:
            [url substringFromIndex:[ChiaKeyReleaseDownloadPrefix length]]];
  return url;
}

- (NSTimeInterval)_retryDelay {
  return (NSTimeInterval)(1 << _stalledAttempts);
}

- (void)_reportProgress:(double)fraction {
  void (^handler)(double) = [[_progressHandler retain] autorelease];
  if (!handler) return;
  dispatch_async(dispatch_get_main_queue(), ^{
    handler(fraction);
  });
}

- (void)_retryDownloadAfterError:(NSError *)error {
  int64_t before = [[_downloadedBytes objectForKey:_downloadURL] longLongValue];
  // without resume data the next attempt starts over, so nothing was gained
  BOOL resumable = [_resumeData objectForKey:_downloadURL] != nil;
  int64_t gained = resumable ? _taskBytes - before : 0;
  if (!resumable)
    [_downloadedBytes removeObjectForKey:_downloadURL];
  else if (gained > 0)
    [_downloadedBytes setObject:[NSNumber numberWithLongLong:_taskBytes]
                         forKey:_downloadURL];

  if (gained < kDownloadProgress) _downloadAttempts++;
  if (gained > 0) {
    _stalledAttempts = 0;
  } else {
    _stalledAttempts++;
    NSString *mirror = [[self _mirrorOfPackageURL:_downloadURL] copy];
    [_downloadURL release];
    _downloadURL = mirror;
  }
  if (_downloadAttempts >= kDownloadAttempts ||
      _stalledAttempts >= kStalledAttempts) {
    [self _finishDownloadWithPath:nil error:error];
    return;
  }

  // the next attempt starts from nothing, so the last percentage is not true
  if (![_resumeData objectForKey:_downloadURL]) [self _reportProgress:-1.0];

  dispatch_after(
      dispatch_time(DISPATCH_TIME_NOW,
                    (int64_t)([self _retryDelay] * NSEC_PER_SEC)),
      dispatch_get_global_queue(DISPATCH_QUEUE_PRIORITY_DEFAULT, 0), ^{
        [self _startDownloadTask];
      });
}

#pragma mark NSURLSessionDownloadDelegate

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)downloadTask
                 didWriteData:(int64_t)bytesWritten
            totalBytesWritten:(int64_t)totalBytesWritten
    totalBytesExpectedToWrite:(int64_t)totalBytesExpectedToWrite {
  // An error page is not part of the package.
  if ([[downloadTask response] isKindOfClass:[NSHTTPURLResponse class]] &&
      [(NSHTTPURLResponse *)[downloadTask response] statusCode] >= 400)
    return;
  _taskBytes = totalBytesWritten;

  double fraction =
      (totalBytesExpectedToWrite > 0)
          ? (double)totalBytesWritten / (double)totalBytesExpectedToWrite
          : -1.0;
  [self _reportProgress:fraction];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)downloadTask
    didFinishDownloadingToURL:(NSURL *)location {
  NSInteger statusCode =
      [[downloadTask response] isKindOfClass:[NSHTTPURLResponse class]]
          ? [(NSHTTPURLResponse *)[downloadTask response] statusCode]
          : 0;
  if (statusCode >= 400) {
    // the system has already discarded the part it refers to, even for a 503
    [_resumeData removeObjectForKey:_downloadURL];
    [self _retryDownloadAfterError:
              [self _errorWithDescription:@"The server returned an error."
                                     code:statusCode]];
    return;
  }

  NSFileManager *fileManager = [NSFileManager defaultManager];
  NSURL *destinationURL = [NSURL fileURLWithPath:_downloadDestinationPath];
  NSError *error = nil;

  [fileManager createDirectoryAtPath:[_downloadDestinationPath
                                         stringByDeletingLastPathComponent]
         withIntermediateDirectories:YES
                          attributes:nil
                               error:&error];
  if (!error) {
    [fileManager removeItemAtURL:destinationURL error:nil];
    [fileManager moveItemAtURL:location toURL:destinationURL error:&error];
  }
  if (!error &&
      ![self _verifySHA256OfFileAtPath:_downloadDestinationPath
                              expected:_expectedSHA256
                                 error:&error] &&
      [_expectedSHA256 length] && ++_wrongDownloads < 2) {
    // One source may hold a bad copy; give the other a chance.
    [fileManager removeItemAtURL:destinationURL error:nil];
    [_resumeData removeObjectForKey:_downloadURL];
    _downloadAttempts = _stalledAttempts = 0;
    [self _retryDownloadAfterError:error];
    return;
  }
  if (!error) {
    [self _validatePackageAtPath:_downloadDestinationPath error:&error];
  }
  if (error) {
    [fileManager removeItemAtURL:destinationURL error:nil];
    [self _finishDownloadWithPath:nil error:error];
    return;
  }

  [self _finishDownloadWithPath:_downloadDestinationPath error:nil];
}

- (void)URLSession:(NSURLSession *)session
                    task:(NSURLSessionTask *)task
    didCompleteWithError:(NSError *)error {
  // Success is reported by didFinishDownloadingToURL, which runs first.
  if (!error) return;

  NSData *resumeData =
      [[error userInfo] objectForKey:NSURLSessionDownloadTaskResumeData];
  NSInteger statusCode =
      [[task response] isKindOfClass:[NSHTTPURLResponse class]]
          ? [(NSHTTPURLResponse *)[task response] statusCode]
          : 0;
  // resuming an error page would join it to the package
  if (resumeData && statusCode < 400)
    [_resumeData setObject:resumeData forKey:_downloadURL];
  else
    [_resumeData removeObjectForKey:_downloadURL];
  [self _retryDownloadAfterError:error];
}

#pragma mark Install

// Wrap a string as a single-quoted POSIX shell word: the only metacharacter
// left to handle is the single quote itself.
static NSString *CKShellSingleQuote(NSString *value) {
  NSString *escaped = [value stringByReplacingOccurrencesOfString:@"'"
                                                       withString:@"'\\''"];
  return [NSString stringWithFormat:@"'%@'", escaped];
}

// Wrap a string as an AppleScript string literal (backslash and double quote
// are the metacharacters). The shell command we embed is already single-quoted,
// so its single quotes need no further escaping here.
static NSString *CKAppleScriptStringLiteral(NSString *value) {
  NSString *escaped =
      [value stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"];
  escaped = [escaped stringByReplacingOccurrencesOfString:@"\""
                                               withString:@"\\\""];
  return [NSString stringWithFormat:@"\"%@\"", escaped];
}

static void CKSetAdministratorCommand(NSTask *task, NSString *command) {
  NSString *script =
      [NSString stringWithFormat:@"do shell script %@ with administrator "
                                 @"privileges",
                                 CKAppleScriptStringLiteral(command)];
  [task setLaunchPath:@"/usr/bin/osascript"];
  [task setArguments:[NSArray arrayWithObjects:@"-e", script, nil]];
}

// The install target follows the existing install: a bundle under the home
// directory is a per-user install and stays there; anything else lands in the
// system domain.
+ (NSString *)_installTargetForInstalledBundle {
  NSString *bundlePath = [self installedApplicationBundlePath];
  if (![bundlePath length]) return @"/";

  NSString *home = NSHomeDirectory();
  if ([bundlePath isEqualToString:home] ||
      [bundlePath hasPrefix:[home stringByAppendingString:@"/"]]) {
    return @"CurrentUserHomeDirectory";
  }
  return @"/";
}

// The other app can install a newer version while a download waits to retry. The
// same version installs again: its input source may not be registered yet.
- (BOOL)_isNewerVersionInstalled {
  NSString *installed = [[self class] installedApplicationVersion];
  return [installed length] && [_downloadTag length] &&
         [[self class] compareVersion:installed
                            toVersion:_downloadTag] == NSOrderedDescending;
}

- (BOOL)_runInstallTask:(NSTask *)task error:(NSError **)error {
  NSPipe *errorPipe = [NSPipe pipe];
  [task setStandardError:errorPipe];
  [task setStandardOutput:[NSPipe pipe]];

  @try {
    [task launch];
  } @catch (NSException *exception) {
    if (error)
      *error = [NSError errorWithDomain:ChiaKeyUpdateErrorDomain
                                   code:-1
                               userInfo:nil];
    return NO;
  }

  NSData *errorData = [[errorPipe fileHandleForReading] readDataToEndOfFile];
  [task waitUntilExit];
  if ([task terminationStatus] == 0) return YES;

  NSString *stderrText =
      [[[NSString alloc] initWithData:errorData
                             encoding:NSUTF8StringEncoding] autorelease];
  // osascript reports a user-cancelled authorization as AppleScript error -128.
  // Report only a code (-128 cancelled, -1 failure) plus an English fallback;
  // this class is shared by two apps with separate strings files, so each UI
  // layer localizes off the code rather than trusting a message from here.
  BOOL cancelled = [stderrText rangeOfString:@"-128"].location != NSNotFound;
  if (error)
    *error = [NSError
        errorWithDomain:ChiaKeyUpdateErrorDomain
                   code:(cancelled ? -128 : -1)
               userInfo:[NSDictionary
                            dictionaryWithObject:(cancelled
                                                      ? @"Update cancelled."
                                                      : @"The installer could "
                                                        @"not complete the "
                                                        @"update.")
                                          forKey:NSLocalizedDescriptionKey]];
  return NO;
}

- (BOOL)installDownloadedPackageAtPath:(NSString *)path error:(NSError **)error {
  if ([self _isNewerVersionInstalled]) {
    [self _removeDownload];
    return YES;
  }

  NSString *target = [[self class] _installTargetForInstalledBundle];
  // A per-user install (target CurrentUserHomeDirectory) writes only under the
  // home directory, so installer runs as the current user with no authorization
  // prompt — and escalating would be wrong, because as root
  // "CurrentUserHomeDirectory" resolves to root's home, not the user's. A
  // system-domain install needs root, raised through one authorization prompt.
  BOOL needsRoot = ![target isEqualToString:@"CurrentUserHomeDirectory"];

  NSTask *task = [[[NSTask alloc] init] autorelease];

  if (needsRoot) {
    NSString *command =
        [NSString stringWithFormat:@"/usr/sbin/installer -pkg %@ -target %@",
                                   CKShellSingleQuote(path),
                                   CKShellSingleQuote(target)];
    CKSetAdministratorCommand(task, command);
  } else {
    [task setLaunchPath:@"/usr/sbin/installer"];
    [task setArguments:[NSArray arrayWithObjects:@"-pkg", path, @"-target",
                                                 target, nil]];
  }

  if (![self _runInstallTask:task error:error]) return NO;
  // installer has read the package; nothing reinstalls from this copy.
  [self _removeDownload];
  return YES;
}

+ (NSArray *)leftoverSystemCopies {
  // the home directory may be a link to another volume
  NSString *home = [[NSHomeDirectory() stringByResolvingSymlinksInPath]
      stringByAppendingString:@"/"];
  if (![[[[NSBundle mainBundle] bundlePath] stringByResolvingSymlinksInPath]
          hasPrefix:home])
    return [NSArray array];
  // linked to the home directory, these paths would be the copy we keep
  if ([[@"/Library/Input Methods" stringByResolvingSymlinksInPath]
          hasPrefix:home])
    return [NSArray array];

  NSMutableArray *copies = [NSMutableArray array];
  for (NSString *path in @[
         @"/Library/Input Methods/ChiaKey.app",
         @"/Library/Input Methods/千秋輸入法.app"
       ]) {
    if ([[NSFileManager defaultManager] fileExistsAtPath:path])
      [copies addObject:path];
  }
  return copies;
}

- (BOOL)removeSystemCopies:(NSArray *)paths error:(NSError **)error {
  NSMutableString *command = [NSMutableString stringWithString:@"/bin/rm -rf"];
  for (NSString *path in paths)
    [command appendFormat:@" %@", CKShellSingleQuote(path)];

  NSTask *task = [[[NSTask alloc] init] autorelease];
  CKSetAdministratorCommand(task, command);
  return [self _runInstallTask:task error:error];
}

@end
