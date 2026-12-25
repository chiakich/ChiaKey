// Runs the real download code against a loopback server that hangs up partway.
#import "ChiaKeyUpdateService.h"

#include <arpa/inet.h>
#include <pthread.h>
#include <signal.h>
#include <sys/socket.h>
#include <unistd.h>

@interface ChiaKeyUpdateService (DownloadTests)
- (NSString *)_mirrorOfPackageURL:(NSString *)url;
- (BOOL)_isNewerVersionInstalled;
@end

static NSString *gInstalled;
static NSData *gFile;
static NSMutableArray *gRequests;
static int gListener;
static NSString *gDirectory;

static void Check(BOOL condition, NSString *message) {
  if (!condition) {
    NSLog(@"FAIL: %@ %@", message, gRequests);
    exit(1);
  }
}

@interface TestService : ChiaKeyUpdateService
@property(assign) NSString *mirror;
@end
@implementation TestService
+ (NSString *)installedApplicationVersion {
  return gInstalled;
}
- (BOOL)_validatePackageAtPath:(NSString *)path error:(NSError **)error {
  return YES;
}
- (NSString *)_downloadDirectory {
  return gDirectory;
}
- (NSTimeInterval)_retryDelay {
  return 0.0;
}
- (NSString *)_mirrorOfPackageURL:(NSString *)url {
  return self.mirror ? self.mirror : url;
}
@end

static void SendAll(int fd, const char *bytes, size_t length) {
  while (length > 0) {
    ssize_t sent = send(fd, bytes, length, 0);
    if (sent <= 0) return;
    bytes += sent;
    length -= (size_t)sent;
  }
}

// /drop hangs up twice, /dead always, /missing is a 404, /wrong serves other bytes.
// /late is dead five times, then wrong once;
// /gone loses its first part to a 404, drops again, then is dead four times;
// /drip hangs up 19 times after a little, then ends wrong once.
static void *Serve(void *unused) {
  for (;;) {
    int fd = accept(gListener, NULL, NULL);
    if (fd < 0) return NULL;
    @autoreleasepool {
      char head[8192] = {0};
      size_t used = 0;
      while (used < sizeof(head) - 1 && !strstr(head, "\r\n\r\n")) {
        ssize_t got = recv(fd, head + used, sizeof(head) - 1 - used, 0);
        if (got <= 0) break;
        used += (size_t)got;
      }
      char path[64] = {0};
      sscanf(head, "GET %63s", path);
      const char *range = strcasestr(head, "\r\nRange: bytes=");
      NSUInteger from = range ? strtoul(range + 15, NULL, 10) : 0;
      NSString *name = [NSString stringWithUTF8String:path];
      NSUInteger seen = 0;
      @synchronized(gRequests) {
        [gRequests addObject:[NSString stringWithFormat:@"%@ %lu", name,
                                                        (unsigned long)from]];
        for (NSString *request in gRequests)
          if ([request hasPrefix:name]) seen++;
      }
      NSUInteger rest = [gFile length] - from;
      NSUInteger count = rest;
      if ([name isEqual:@"/drop"] && seen < 3) count = 3000000;
      BOOL dead = [name isEqual:@"/dead"] ||
                  ([name isEqual:@"/late"] && seen < 6) ||
                  ([name isEqual:@"/gone"] && seen > 3 && seen < 8);
      BOOL wrong = [name isEqual:@"/wrong"] ||
                   ([name isEqual:@"/late"] && seen == 6) ||
                   ([name isEqual:@"/drip"] && seen == 20);
      if ([name isEqual:@"/drip"] && seen < 20) count = 200000;
      if (dead) count = 0;
      if ([name isEqual:@"/gone"] && seen == 1) count = 6000000;
      if ([name isEqual:@"/gone"] && seen == 3) count = 3000000;
      NSString *status =
          [name isEqual:@"/missing"] || ([name isEqual:@"/gone"] && seen == 2)
              ? @"404 Not Found"
              : (from ? [NSString stringWithFormat:
                                      @"206 Partial Content\r\nContent-Range: "
                                      @"bytes %lu-%lu/%lu",
                                      (unsigned long)from,
                                      (unsigned long)[gFile length] - 1,
                                      (unsigned long)[gFile length]]
                      : @"200 OK");
      NSString *header = [NSString
          stringWithFormat:@"HTTP/1.1 %@\r\nContent-Length: %lu\r\nETag: "
                           @"\"one\"\r\nAccept-Ranges: bytes\r\nLast-Modified: "
                           @"Wed, 23 Dec 2026 09:48:17 GMT\r\nConnection: "
                           @"close\r\n\r\n",
                           status, (unsigned long)rest];
      // without a header the system itself asks again
      if (![name isEqual:@"/dead"])
        SendAll(fd, [header UTF8String], strlen([header UTF8String]));
      NSData *body = gFile;
      if (wrong)
        body = [NSMutableData dataWithLength:[gFile length]];
      SendAll(fd, (const char *)[body bytes] + from, count);
    }
    close(fd);
  }
}

static NSString *SHA256(NSData *data) {
  NSString *path = [NSTemporaryDirectory()
      stringByAppendingPathComponent:[[NSUUID UUID] UUIDString]];
  [data writeToFile:path atomically:NO];
  NSTask *task = [[[NSTask alloc] init] autorelease];
  NSPipe *pipe = [NSPipe pipe];
  [task setLaunchPath:@"/usr/bin/shasum"];
  [task setArguments:@[ @"-a", @"256", path ]];
  [task setStandardOutput:pipe];
  [task launch];
  NSData *output = [[pipe fileHandleForReading] readDataToEndOfFile];
  [task waitUntilExit];
  unlink([path fileSystemRepresentation]);
  return [[[[NSString alloc] initWithData:output
                                 encoding:NSUTF8StringEncoding] autorelease]
      substringToIndex:64];
}

static NSString *gBase;

static TestService *gService;
static NSString *gPath;

static NSData *Fetch(NSString *path, NSString *mirror, NSMutableArray *progress,
                     NSError **error) {
  [gRequests removeAllObjects];
  TestService *service = [[TestService alloc] init];
  gService = service;
  if (mirror) service.mirror = [gBase stringByAppendingString:mirror];
  ChiaKeyUpdateRelease *release =
      [[[ChiaKeyUpdateRelease alloc] init] autorelease];
  [release setTag:@"v9.9.9"];
  [release setPackageName:@"ChiaKey-9.9.9.pkg"];
  [release setPackageURL:[gBase stringByAppendingString:path]];
  [release setPackageSHA256:SHA256(gFile)];
  __block BOOL done = NO;
  __block NSData *result = nil;
  __block NSError *failure = nil;
  [service downloadPackageForRelease:release
      progress:^(double fraction) {
        [progress addObject:[NSNumber numberWithDouble:fraction]];
      }
      completion:^(NSString *file, NSError *problem) {
        result = file ? [[NSData alloc] initWithContentsOfFile:file] : nil;
        failure = [problem retain];
        gPath = [file copy];
        done = YES;
      }];
  NSDate *limit = [NSDate dateWithTimeIntervalSinceNow:30.0];
  while (!done && [limit timeIntervalSinceNow] > 0)
    [[NSRunLoop currentRunLoop]
        runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
  Check(done, [@"the download ended: " stringByAppendingString:path]);
  if (error) *error = [failure autorelease];
  return [result autorelease];
}

int main(int argc, char **argv) {
  signal(SIGPIPE, SIG_IGN);
  @autoreleasepool {
    // never the directory a real update downloads into
    if (argc != 2) return 2;
    gDirectory = [[NSString alloc] initWithFormat:@"%s/downloads", argv[1]];
    ChiaKeyUpdateService *plain =
        [[[ChiaKeyUpdateService alloc] init] autorelease];
    NSString *cdn = @"https://cdn.chiaki.ch/chiakey/releases/v9.9.9/a.pkg";
    NSString *github =
        @"https://github.com/chiakich/ChiaKey/releases/download/v9.9.9/a.pkg";
    gRequests = [[NSMutableArray alloc] init];
    Check([[plain _mirrorOfPackageURL:cdn] isEqual:github] &&
              [[plain _mirrorOfPackageURL:github] isEqual:cdn],
          @"each source mirrors the other");

    NSMutableData *file = [NSMutableData dataWithLength:8000000];
    arc4random_buf([file mutableBytes], [file length]);
    gFile = [file retain];
    gListener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {0};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t size = sizeof(address);
    Check(bind(gListener, (struct sockaddr *)&address, size) == 0 &&
              listen(gListener, 8) == 0 &&
              getsockname(gListener, (struct sockaddr *)&address, &size) == 0,
          @"the server listens");
    gBase = [[NSString alloc]
        initWithFormat:@"http://127.0.0.1:%d", ntohs(address.sin_port)];
    pthread_t thread;
    pthread_create(&thread, NULL, Serve, NULL);

    NSMutableArray *progress = [NSMutableArray array];
    NSError *error = nil;
    Check([Fetch(@"/drop", nil, progress, &error) isEqual:gFile],
          @"a connection dropped twice still yields the whole file");
    Check([gRequests count] == 3 && ![gRequests[1] isEqual:@"/drop 0"] &&
              ![gRequests[2] isEqual:@"/drop 0"],
          @"a dropped download carries on where it stopped");
    Check([[progress lastObject] doubleValue] == 1.0,
          @"progress reaches the end");
    for (NSUInteger i = 1; i < [progress count]; ++i)
      Check([progress[i] doubleValue] >= [progress[i - 1] doubleValue],
            @"a resumed download never steps back");

    Check([Fetch(@"/dead", @"/good", nil, &error) isEqual:gFile],
          @"an unreachable source gives way to its mirror");
    Check([Fetch(@"/missing", @"/good", nil, &error) isEqual:gFile] &&
              [gRequests count] == 2,
          @"a missing file gives way to its mirror");
    Check([Fetch(@"/wrong", @"/good", nil, &error) isEqual:gFile],
          @"the mirror replaces a wrong file");
    Check(Fetch(@"/wrong", nil, nil, &error) == nil && error &&
              [gRequests count] == 2,
          @"a file wrong at both sources is refused");
    Check([Fetch(@"/late", nil, nil, &error) isEqual:gFile] &&
              [gRequests count] == 7,
          @"a wrong file after a run of drops leaves one more try");
    Check([Fetch(@"/drip", nil, nil, &error) isEqual:gFile] &&
              [gRequests count] == 21,
          @"a wrong file on the last attempt leaves one more try");
    [progress removeAllObjects];
    Check([Fetch(@"/gone", nil, progress, &error) isEqual:gFile] &&
              [gRequests count] == 8,
          @"progress after starting over counts again");
    Check([progress[0] doubleValue] > 0.0 &&
              [progress containsObject:[NSNumber numberWithDouble:-1.0]] &&
              [[progress lastObject] doubleValue] == 1.0,
          @"starting over clears the percentage");
    Check(Fetch(@"/dead", nil, nil, &error) == nil && error,
          @"a dead network is reported");

    Fetch(@"/good", nil, nil, &error);
    TestService *first = gService;
    NSString *firstPath = gPath;
    Check([Fetch(@"/good", nil, nil, &error) isEqual:gFile] &&
              ![gPath isEqual:firstPath] &&
              [[NSData dataWithContentsOfFile:firstPath] isEqual:gFile],
          @"a second download leaves the first one's package alone");
    gInstalled = @"9.9.8";
    Check(![first _isNewerVersionInstalled], @"an older version is updated");
    gInstalled = nil;
    Check(![first _isNewerVersionInstalled], @"an unknown version is updated");
    gInstalled = @"9.9.9-beta.2";
    Check(![first _isNewerVersionInstalled], @"a beta is updated to its final");
    gInstalled = @"9.9.9";
    Check(![first _isNewerVersionInstalled],
          @"the same version installs again to finish its setup");
    gInstalled = @"10.0.0-beta.1";
    Check([first _isNewerVersionInstalled],
          @"a waiting download never replaces a newer version");
    // returns before any installer runs
    Check([first installDownloadedPackageAtPath:firstPath error:&error] &&
              ![[NSFileManager defaultManager] fileExistsAtPath:firstPath] &&
              [[NSFileManager defaultManager] fileExistsAtPath:gPath],
          @"finishing removes only its own package");

    NSString *stale = [gDirectory stringByAppendingPathComponent:@"stale"];
    [[NSFileManager defaultManager] createDirectoryAtPath:stale
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:NULL];
    [[NSFileManager defaultManager]
        setAttributes:@{
          NSFileModificationDate : [NSDate dateWithTimeIntervalSinceNow:-90000]
        }
         ofItemAtPath:stale
                error:NULL];
    NSString *recentPath = gPath;
    Fetch(@"/good", nil, nil, &error);
    Check(![[NSFileManager defaultManager] fileExistsAtPath:stale] &&
              [[NSFileManager defaultManager] fileExistsAtPath:recentPath],
          @"only an abandoned download is cleared");
    printf("macOS package download checks passed\n");
  }
  return 0;
}
