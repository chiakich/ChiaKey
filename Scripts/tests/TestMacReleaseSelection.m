#import "ChiaKeyUpdateService.h"

@interface ChiaKeyUpdateService (ReleaseTests)
- (ChiaKeyUpdateRelease *)_releaseFromJSON:(NSDictionary *)json;
- (ChiaKeyUpdateRelease *)_releaseFromManifestEntry:(NSDictionary *)entry;
@end

static void Check(BOOL condition, NSString *message) {
  if (!condition) {
    NSLog(@"FAIL: %@", message);
    exit(1);
  }
}

int main(void) {
  @autoreleasepool {
    ChiaKeyUpdateService *service = [[[ChiaKeyUpdateService alloc] init] autorelease];
    NSDictionary *package = @{@"name": @"ChiaKey-1.2.7.pkg",
      @"browser_download_url": @"https://example.invalid/ChiaKey-1.2.7.pkg"};
    for (NSString *tag in @[@"v1.2.7", @"v1.2.7-beta.1"]) {
      Check([service _releaseFromJSON:@{@"tag_name": tag, @"assets": @[package]}] != nil,
            @"stable and beta macOS packages remain selectable");
      Check([service _releaseFromManifestEntry:@{@"tag": tag,
              @"package_url": package[@"browser_download_url"]}] != nil,
            @"stable and beta macOS manifests remain selectable");
    }
    for (id tag in @[@"win-v99.0.0", @"win-v99.0.0-beta.1", @"windows-v99.0.0",
                     @"v1.2.7-invalid", @"v1.2.7-beta.0", @42, [NSNull null]]) {
      Check([service _releaseFromJSON:@{@"tag_name": tag, @"assets": @[package]}] == nil,
            @"foreign or invalid tags are rejected even with a macOS asset");
      Check([service _releaseFromManifestEntry:@{@"tag": tag,
              @"package_url": package[@"browser_download_url"]}] == nil,
            @"foreign or invalid manifest tags are rejected");
    }
    Check([service _releaseFromJSON:@{@"tag_name": @"v99.0.0", @"assets": @[]} ] == nil,
          @"a release without a macOS package cannot hide an older usable release");
    Check([service _releaseFromJSON:@{@"tag_name": @"v99.0.0", @"assets": @[
            @{@"name": @"ChiaKey-Windows-99.0.0-Setup.exe",
              @"browser_download_url": @"https://example.invalid/windows.exe"}]}] == nil,
          @"a Windows installer is not a macOS package");
    NSString *notesURL =
        @"https://cdn.chiaki.ch/chiakey/updates/macos/releases/v1.2.9/release-notes-macos.md";
    NSString *pageURL = @"https://github.com/chiakich/ChiaKey/releases/tag/v1.2.9";
    ChiaKeyUpdateRelease *manifestRelease = [service _releaseFromManifestEntry:@{
      @"tag": @"v1.2.9", @"package_url": package[@"browser_download_url"],
      @"notes_url": notesURL, @"release_url": pageURL}];
    Check([manifestRelease.notesURL isEqual:notesURL] &&
              [manifestRelease.releaseURL isEqual:pageURL],
          @"manifest entries carry their notes and release page links");
    for (NSArray *links in @[
           @[@"https://evil.example/chiakey/notes.md", @"https://evil.example/v1.2.9"],
           @[@"http://cdn.chiaki.ch/chiakey/updates/macos/releases/v1.2.9/n.md",
             @"https://github.com/chiakich/ChiaKey/releases/tag/v1.2.90"],
           @[@"https://cdn.chiaki.ch/chiakey/updates/windows/releases/v1.2.9/n.md",
             @"https://github.com/chiakich/ChiaKey/releases/tag/v1.2.9?x=1"],
           @[@"https://cdn.chiaki.ch/chiakey/updates/macos/releases/v1.2.8/n.md", @42]]) {
      ChiaKeyUpdateRelease *foreign = [service _releaseFromManifestEntry:@{
        @"tag": @"v1.2.9", @"package_url": package[@"browser_download_url"],
        @"notes_url": links[0], @"release_url": links[1]}];
      Check(foreign != nil && foreign.notesURL == nil && foreign.releaseURL == nil,
            @"links outside this release's locations are dropped without rejecting the update");
    }
    NSString *assetURL =
        @"https://github.com/chiakich/ChiaKey/releases/download/v1.2.9/release-notes-macos.md";
    ChiaKeyUpdateRelease *github = [service _releaseFromJSON:@{
      @"tag_name": @"v1.2.9", @"html_url": pageURL, @"assets": @[package,
        @{@"name": @"release-notes-windows.md",
          @"browser_download_url": @"https://github.com/chiakich/ChiaKey/releases/download/v1.2.9/release-notes-windows.md"},
        @{@"name": @"release-notes-macos.md", @"browser_download_url": assetURL}]}];
    Check([github.notesURL isEqual:assetURL] && [github.releaseURL isEqual:pageURL],
          @"GitHub fallback reads only the macOS notes asset");

    NSString *shown = [ChiaKeyUpdateService displayTextForReleaseNotes:
        @"- 新增 **更新內容**\r\n* 修正 `Enter`\n\n<details>\n<summary>完整變更</summary>\n\n"
        @"- fix: raw\n\n</details>\n\n### 尚未簽章\n詳見 [說明](https://example.invalid)"];
    Check([shown isEqual:@"• 新增 更新內容\n• 修正 Enter\n\n尚未簽章\n詳見 說明"],
          [@"notes drop the raw commit block and Markdown: " stringByAppendingString:shown ?: @"(nil)"]);
    Check([ChiaKeyUpdateService displayTextForReleaseNotes:
               @"<details>\n- only raw\n</details>\n"] == nil,
          @"notes with nothing but the raw block show nothing");
    Check([[ChiaKeyUpdateService displayTextForReleaseNotes:
               @"- a<br>b\n\n* * *\n- c\n<details>\n- unclosed raw"]
              isEqual:@"• a\nb\n\n• c"],
          @"line breaks, rules and an unclosed raw block are cleaned up");

    Check([ChiaKeyUpdateService compareVersion:@"win-v0.1.0-beta.1" toVersion:@"v1.2.6"] == NSOrderedAscending,
          @"the current Windows preview sorts below macOS for legacy comparison");
    Check([ChiaKeyUpdateService compareVersion:@"win-v99.0.0-beta.1" toVersion:@"v1.2.6"] == NSOrderedDescending,
          @"a future higher Windows version shows why legacy beta clients need care");
    // the Preferences update pane and the updater both ask a bundle for this
    NSString *bundlePath = [NSTemporaryDirectory()
        stringByAppendingPathComponent:[[NSProcessInfo processInfo] globallyUniqueString]];
    NSString *contents = [bundlePath stringByAppendingPathComponent:@"Contents"];
    [[NSFileManager defaultManager] createDirectoryAtPath:contents
                              withIntermediateDirectories:YES attributes:nil error:NULL];
    [@{@"CFBundleVersion": @"2.0.0", @"ChiaKeyReleaseTag": @"v2.0.0-beta.3"}
        writeToFile:[contents stringByAppendingPathComponent:@"Info.plist"] atomically:YES];
    NSString *installed =
        [ChiaKeyUpdateService releaseVersionOfBundle:[NSBundle bundleWithPath:bundlePath]];
    [[NSFileManager defaultManager] removeItemAtPath:bundlePath error:NULL];
    Check([installed isEqual:@"v2.0.0-beta.3"] &&
              [ChiaKeyUpdateService compareVersion:installed toVersion:@"v2.0.0-beta.4"] == NSOrderedAscending &&
              [ChiaKeyUpdateService compareVersion:installed toVersion:@"v2.0.0"] == NSOrderedAscending,
          @"an installed beta sees the next beta and the final release");
    puts("Mac release selection: OK");
  }
  return 0;
}
