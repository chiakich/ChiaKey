#import <Cocoa/Cocoa.h>

#import "TakaoHelper.h"
#import "TakaoSmartPhonetic.h"

static NSString *gPlist;

// Keeps the test away from the user's own settings.
@implementation TakaoHelper
+ (NSString *)cacheFolder {
  return [gPlist stringByDeletingLastPathComponent];
}
+ (NSString *)plistFilePath:(NSString *)filename {
  return gPlist;
}
@end

static NSString *const kByLayout = @"By keyboard layout";
static int failures = 0;

static void Expect(NSString *what, NSString *actual, NSString *expected) {
  if ([actual isEqualToString:expected]) return;
  ++failures;
  NSLog(@"FAIL %@: got \"%@\", expected \"%@\"", what, actual, expected);
}

static NSString *Saved(void) {
  return [[NSDictionary dictionaryWithContentsOfFile:gPlist]
      objectForKey:@"CandidateSelectionKeys"];
}

static TakaoSmartPhonetic *Open(NSString *stored, NSComboBox **box) {
  [[NSFileManager defaultManager] removeItemAtPath:gPlist error:nil];
  if (stored)
    [@{@"CandidateSelectionKeys" : stored} writeToFile:gPlist atomically:YES];
  *box = [[[NSComboBox alloc] initWithFrame:NSMakeRect(0, 0, 310, 26)]
      autorelease];
  [*box addItemsWithObjectValues:@[ @"12345678", @"asdfghjk", @"asdfzxcv" ]];
  TakaoSmartPhonetic *pane = [[TakaoSmartPhonetic new] autorelease];
  [pane setValue:*box forKey:@"_selectionKeyComboBox"];
  [pane awakeFromNib];
  return pane;
}

int main(int argc, char **argv) {
  @autoreleasepool {
    [NSApplication sharedApplication];
    gPlist = [[NSString stringWithUTF8String:argv[1]]
        stringByAppendingPathComponent:@"settings.plist"];
    NSComboBox *box = nil;

    Open(nil, &box);
    Expect(@"new user sees", [box stringValue], kByLayout);
    Expect(@"new user saves", Saved(), @"");
    Expect(@"first item", [box itemObjectValueAtIndex:0], kByLayout);

    for (NSString *stored in @[ @"12345678", @"asdfzxcv", @"asdf" ]) {
      Open(stored, &box);
      Expect(@"stored keys are shown", [box stringValue], stored);
      Expect(@"stored keys are kept", Saved(), stored);
    }

    TakaoSmartPhonetic *pane = Open(@"asdf", &box);
    [pane setSelectionKey:box];
    Expect(@"untouched stored keys", Saved(), @"asdf");

    for (NSString *stored in @[ @"", @"asdfzxcv" ]) {
      for (NSString *partial in @[ @"By keyboard layo", @"依鍵盤配", @"", @"asd" ]) {
        pane = Open(stored, &box);
        [box setStringValue:partial];
        [pane writePreference:nil];
        Expect(@"saved by another control mid-edit", Saved(), stored);
      }
    }

    pane = Open(@"12345678", &box);
    NSDictionary *saves = @{
      kByLayout : @"",
      @"" : @"",
      @"a" : @"",
      @"asdf" : @"",
      @"aadfghjk" : @"",
      @"asdfghja" : @"",
      @"By keyboard layout2" : @"",
      @"依鍵盤配置1234" : @"",
      @"asdfjkl;" : @"asdfjkl;",
      @"1234567890" : @"12345678",
      @"12345678901" : @"12345678",
    };
    for (NSString *typed in saves) {
      NSString *expected = saves[typed];
      [box setStringValue:typed];
      [pane setSelectionKey:box];
      Expect(typed, Saved(), expected);
      Expect(typed, [box stringValue],
             [expected length] ? expected : kByLayout);
    }
  }
  if (failures) return 1;
  puts("smart phonetic selection keys");
  return 0;
}
