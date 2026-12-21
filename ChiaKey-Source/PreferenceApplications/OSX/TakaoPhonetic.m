/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/
// [AUTO_HEADER]

#import "TakaoPhonetic.h"

#import "TakaoHelper.h"
#import "TakaoKeyboardLayoutPopUpButton.h"

// the popup's item tags index this list; Menu, the list 傳統注音 always showed, is the default
static NSArray *TraditionalPunctuationWidthValues(void) {
  return @[ @"Lexicon", @"Menu", @"FullWidth", @"HalfWidth" ];
}

@implementation TakaoPhonetic

- (void)dealloc {
  [_preferenceFilePath release];
  [_phoneticDictionary release];
  [super dealloc];
}
- (void)setUI {
  if (!_phoneticDictionary) return;

  [_keyboardLayoutPopUpButton
      selectLayoutIdentifier:[_phoneticDictionary
                                 valueForKey:@"KeyboardLayout"]];

  NSString *useCharactersSupportedByEncoding =
      [_phoneticDictionary valueForKey:@"UseCharactersSupportedByEncoding"];
  if ([useCharactersSupportedByEncoding isEqualToString:@""])
    [_useCharactersSupportedByEncodingCheckBox setIntValue:1];
  else
    [_useCharactersSupportedByEncodingCheckBox setIntValue:0];

  [_extensionBCheckBox
      setIntValue:[[_phoneticDictionary valueForKey:@"ShowExtensionBCharacters"]
                      isEqual:@"true"]];
  // the option only adds to the full character set
  [_extensionBCheckBox
      setEnabled:[_useCharactersSupportedByEncodingCheckBox intValue] != 0];

  NSUInteger width = [TraditionalPunctuationWidthValues()
      indexOfObject:[_phoneticDictionary valueForKey:@"PunctuationWidth"]];
  [_punctuationWidthPopUpButton
      selectItemWithTag:width == NSNotFound ? 1 : (NSInteger)width];
}

- (void)awakeFromNib {
  _phoneticDictionary = [NSMutableDictionary new];
  [_phoneticDictionary setValue:@"Standard" forKey:@"KeyboardLayout"];
  [_phoneticDictionary setValue:@"false"
                         forKey:@"UseCharactersSupportedByEncoding"];

  LFRetainAssign(_preferenceFilePath,
                 [TakaoHelper plistFilePath:PLIST_PHONETIC_FILENAME]);

  NSData *data = [NSData dataWithContentsOfFile:_preferenceFilePath
                                        options:0
                                          error:nil];
  if (data) {
    NSPropertyListFormat format;

    NSMutableDictionary *dictionary = [NSPropertyListSerialization
        propertyListWithData:data
                      options:0
                       format:&format
                        error:nil];
    if (dictionary) [_phoneticDictionary addEntriesFromDictionary:dictionary];
  }  // end data
  [self setUI];
  [self writePreference:self];

  NSDictionary *associatedPhrase = [NSDictionary
      dictionaryWithContentsOfFile:[TakaoHelper plistFilePath:
                                        PLIST_ASSOCIATED_PHRASE_FILENAME]];
  [_associatedPhraseSpaceCheckBox
      setIntValue:[[associatedPhrase valueForKey:@"SpaceInsertsSpace"]
                      isEqual:@"true"]];
}

- (IBAction)writeAssociatedPhrasePreference:(id)sender {
  NSString *path =
      [TakaoHelper plistFilePath:PLIST_ASSOCIATED_PHRASE_FILENAME];
  NSMutableDictionary *dictionary =
      [NSMutableDictionary dictionaryWithContentsOfFile:path];
  if (!dictionary) dictionary = [NSMutableDictionary dictionary];
  [dictionary setValue:([_associatedPhraseSpaceCheckBox intValue] ? @"true"
                                                                 : @"false")
                forKey:@"SpaceInsertsSpace"];
  [dictionary writeToFile:path atomically:YES];
}

- (void)updateDictionary {
  if (!_phoneticDictionary) {
    _phoneticDictionary = [[NSMutableDictionary alloc] init];
  }

  [_phoneticDictionary
      setValue:[_keyboardLayoutPopUpButton selectedLayoutIdentifier]
        forKey:@"KeyboardLayout"];

  if ([_useCharactersSupportedByEncodingCheckBox intValue])
    [_phoneticDictionary setValue:@""
                           forKey:@"UseCharactersSupportedByEncoding"];
  else
    [_phoneticDictionary setValue:@"BIG-5"
                           forKey:@"UseCharactersSupportedByEncoding"];

  [_phoneticDictionary
      setValue:([_extensionBCheckBox intValue] ? @"true" : @"false")
        forKey:@"ShowExtensionBCharacters"];
  [_extensionBCheckBox
      setEnabled:[_useCharactersSupportedByEncodingCheckBox intValue] != 0];

  NSInteger width = [[_punctuationWidthPopUpButton selectedItem] tag];
  if (width >= 0 && width < (NSInteger)[TraditionalPunctuationWidthValues() count])
    [_phoneticDictionary setValue:TraditionalPunctuationWidthValues()[width]
                           forKey:@"PunctuationWidth"];
}
- (IBAction)writePreference:(id)sender {
  [self updateDictionary];
  NSData *data = [NSPropertyListSerialization
      dataWithPropertyList:_phoneticDictionary
                    format:NSPropertyListXMLFormat_v1_0
                   options:0
                     error:nil];

  if (data) {
    [data writeToFile:_preferenceFilePath atomically:YES];
  }
}
@end
