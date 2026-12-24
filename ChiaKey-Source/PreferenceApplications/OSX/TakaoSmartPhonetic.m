/*
Copyright (c) 2012, Yahoo! Inc.  All rights reserved.
Copyrights licensed under the New BSD License. See the accompanying LICENSE
file for terms.
*/
// [AUTO_HEADER]

#import "TakaoSmartPhonetic.h"

#import "TakaoHelper.h"
#import "TakaoKeyboardLayoutPopUpButton.h"

// the popup's item tags index this list
static NSArray *PunctuationWidthValues(void) {
  return @[ @"Lexicon", @"FullWidth", @"HalfWidth", @"Remembered",
            @"MixedWidth" ];
}

// stands for no keys in the plist, which lets the engine choose
static NSString *SelectionKeysByLayoutTitle(void) {
  return LFLSTR(@"By keyboard layout");
}

@implementation TakaoSmartPhonetic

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

  NSString *clearComposingTextWithEsc =
      [_phoneticDictionary valueForKey:@"ClearComposingTextWithEsc"];
  if ([clearComposingTextWithEsc isEqualToString:@"true"])
    [_clearComposingTextWithEscCheckBox setIntValue:1];
  else
    [_clearComposingTextWithEscCheckBox setIntValue:0];

  NSString *showCandidateListWithSpace =
      [_phoneticDictionary valueForKey:@"ShowCandidateListWithSpace"];
  if ([showCandidateListWithSpace isEqualToString:@"true"])
    [_showCandidateListWithSpaceCheckBox setIntValue:1];
  else
    [_showCandidateListWithSpaceCheckBox setIntValue:0];

  NSString *shiftKeyAlwaysCommitUppercaseCharacters =
      [_phoneticDictionary
          valueForKey:@"ShiftKeyAlwaysCommitUppercaseCharacters"];
  if ([shiftKeyAlwaysCommitUppercaseCharacters isEqualToString:@"true"])
    [_shiftKeyAlwaysCommitUppercaseCharactersCheckBox setIntValue:1];
  else
    [_shiftKeyAlwaysCommitUppercaseCharactersCheckBox setIntValue:0];

  NSString *backtickPunctuationPrefix =
      [_phoneticDictionary valueForKey:@"BacktickPunctuationPrefix"];
  [_backtickPunctuationPrefixCheckBox
      setIntValue:[backtickPunctuationPrefix isEqualToString:@"true"] ? 1 : 0];

  [_toneKeyReplacesPreviousToneCheckBox
      setIntValue:![[_phoneticDictionary
                       valueForKey:@"ToneKeyReplacesPreviousTone"]
                       isEqualToString:@"false"]];
  NSUInteger width = [PunctuationWidthValues()
      indexOfObject:[_phoneticDictionary valueForKey:@"PunctuationWidth"]];
  [_punctuationWidthPopUpButton
      selectItemWithTag:width == NSNotFound ? 0 : (NSInteger)width];

  NSString *learningPaused =
      [_phoneticDictionary valueForKey:@"LearningPaused"];
  // the checkbox shows learning on, the plist keeps the pause flag
  [_smartLearningCheckBox
      setIntValue:[learningPaused isEqualToString:@"true"] ? 0 : 1];

  NSString *candidateCursorAtEndOfTargetBlock =
      [_phoneticDictionary valueForKey:@"CandidateCursorAtEndOfTargetBlock"];
  if ([candidateCursorAtEndOfTargetBlock isEqualToString:@"true"])
    [_candidateCursorAtEndOfTargetBlockMatrix selectCellAtRow:1 column:0];
  else
    [_candidateCursorAtEndOfTargetBlockMatrix selectCellAtRow:0 column:0];

  NSString *useCharactersSupportedByEncoding =
      [_phoneticDictionary valueForKey:@"UseCharactersSupportedByEncoding"];
  if ([useCharactersSupportedByEncoding isEqualToString:@""])
    [_useCharactersSupportedByEncodingCheckBox setIntValue:1];
  else
    [_useCharactersSupportedByEncodingCheckBox setIntValue:0];

  NSString *selectionKeys =
      [_phoneticDictionary valueForKey:@"CandidateSelectionKeys"];
  [_selectionKeyComboBox setStringValue:[selectionKeys length]
                                            ? selectionKeys
                                            : SelectionKeysByLayoutTitle()];

  NSString *composingTextBufferSize =
      [_phoneticDictionary valueForKey:@"ComposingTextBufferSize"];
  int bufferSize = [composingTextBufferSize intValue];
  [_composingTextBufferSizeSlider setIntValue:bufferSize];
}
- (void)awakeFromNib {
  [_selectionKeyComboBox insertItemWithObjectValue:SelectionKeysByLayoutTitle()
                                           atIndex:0];

  _phoneticDictionary = [NSMutableDictionary new];
  [_phoneticDictionary setValue:@"Standard" forKey:@"KeyboardLayout"];
  [_phoneticDictionary setValue:@"" forKey:@"UseCharactersSupportedByEncoding"];
  [_phoneticDictionary setValue:@"false" forKey:@"ClearComposingTextWithEsc"];
  [_phoneticDictionary setValue:@"true" forKey:@"ShowCandidateListWithSpace"];
  [_phoneticDictionary setValue:@"false"
                         forKey:@"ShiftKeyAlwaysCommitUppercaseCharacters"];
  [_phoneticDictionary setValue:@"false" forKey:@"BacktickPunctuationPrefix"];
  [_phoneticDictionary setValue:@"true" forKey:@"ToneKeyReplacesPreviousTone"];
  [_phoneticDictionary setValue:@"Lexicon" forKey:@"PunctuationWidth"];
  [_phoneticDictionary setValue:@"false" forKey:@"LearningPaused"];
  [_phoneticDictionary setValue:@"false"
                         forKey:@"CandidateCursorAtEndOfTargetBlock"];
  [_phoneticDictionary setValue:@"" forKey:@"CandidateSelectionKeys"];
  [_phoneticDictionary setValue:@"20" forKey:@"ComposingTextBufferSize"];
  LFRetainAssign(_preferenceFilePath,
                 [TakaoHelper plistFilePath:PLIST_SMARTPHONETIC_FILENAME]);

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
}
- (void)updateDictionary {
  if (!_phoneticDictionary) _phoneticDictionary = [NSMutableDictionary new];

  [_phoneticDictionary
      setValue:[_keyboardLayoutPopUpButton selectedLayoutIdentifier]
        forKey:@"KeyboardLayout"];

  if ([_clearComposingTextWithEscCheckBox intValue])
    [_phoneticDictionary setValue:@"true" forKey:@"ClearComposingTextWithEsc"];
  else
    [_phoneticDictionary setValue:@"false" forKey:@"ClearComposingTextWithEsc"];

  if ([_showCandidateListWithSpaceCheckBox intValue])
    [_phoneticDictionary setValue:@"true" forKey:@"ShowCandidateListWithSpace"];
  else
    [_phoneticDictionary setValue:@"false"
                           forKey:@"ShowCandidateListWithSpace"];

  if ([_shiftKeyAlwaysCommitUppercaseCharactersCheckBox intValue])
    [_phoneticDictionary
        setValue:@"true"
          forKey:@"ShiftKeyAlwaysCommitUppercaseCharacters"];
  else
    [_phoneticDictionary
        setValue:@"false"
          forKey:@"ShiftKeyAlwaysCommitUppercaseCharacters"];

  [_phoneticDictionary
      setValue:[_backtickPunctuationPrefixCheckBox intValue] ? @"true" : @"false"
        forKey:@"BacktickPunctuationPrefix"];

  NSInteger width = [[_punctuationWidthPopUpButton selectedItem] tag];
  if (width >= 0 && width < (NSInteger)[PunctuationWidthValues() count])
    [_phoneticDictionary setValue:PunctuationWidthValues()[width]
                           forKey:@"PunctuationWidth"];

  [_phoneticDictionary
      setValue:[_toneKeyReplacesPreviousToneCheckBox intValue] ? @"true"
                                                                : @"false"
        forKey:@"ToneKeyReplacesPreviousTone"];

  [_phoneticDictionary
      setValue:[_smartLearningCheckBox intValue] ? @"false" : @"true"
        forKey:@"LearningPaused"];

  if ([[_candidateCursorAtEndOfTargetBlockMatrix selectedCell] tag])
    [_phoneticDictionary setValue:@"true"
                           forKey:@"CandidateCursorAtEndOfTargetBlock"];
  else
    [_phoneticDictionary setValue:@"false"
                           forKey:@"CandidateCursorAtEndOfTargetBlock"];

  if ([_useCharactersSupportedByEncodingCheckBox intValue])
    [_phoneticDictionary setValue:@""
                           forKey:@"UseCharactersSupportedByEncoding"];
  else
    [_phoneticDictionary setValue:@"BIG-5"
                           forKey:@"UseCharactersSupportedByEncoding"];

  NSString *selectionKeys = [_selectionKeyComboBox stringValue];
  if ([selectionKeys isEqualToString:SelectionKeysByLayoutTitle()])
    selectionKeys = @"";
  // Another control can save while this field is still being edited.
  else if ([selectionKeys length] != 8 ||
           ![self validateSelectionKeys:selectionKeys])
    selectionKeys = [_phoneticDictionary valueForKey:@"CandidateSelectionKeys"];
  [_phoneticDictionary setValue:selectionKeys forKey:@"CandidateSelectionKeys"];

  int bufferSize = [_composingTextBufferSizeSlider intValue];
  NSString *bufferSizeString = [NSString stringWithFormat:@"%d", bufferSize];
  [_phoneticDictionary setValue:bufferSizeString
                         forKey:@"ComposingTextBufferSize"];
}
- (BOOL)validateSelectionKeys:(NSString *)selectionKeys {
  if ([selectionKeys length] < 8) return NO;
  // Also turns down a half-edited title of the by-layout item.
  NSCharacterSet *notKeys = [[NSCharacterSet
      characterSetWithRange:NSMakeRange('!', '~' - '!' + 1)] invertedSet];
  if ([selectionKeys rangeOfCharacterFromSet:notKeys].location != NSNotFound)
    return NO;

  int i = 0;
  for (i = 0; i < [selectionKeys length] - 1; i++) {
    char currKey = [selectionKeys characterAtIndex:i];
    int j = i + 1;
    for (j = i + 1; j < [selectionKeys length]; j++) {
      char checkKey = [selectionKeys characterAtIndex:j];
      if (currKey == checkKey) return NO;
    }
  }
  return YES;
}

#pragma mark Interface Builder actions

- (IBAction)setSelectionKey:(id)sender {
  NSString *selectionKeys = [_selectionKeyComboBox stringValue];
  // Leaving the field untouched must not convert keys stored earlier.
  if ([selectionKeys length] &&
      [selectionKeys isEqualToString:[_phoneticDictionary
                                         valueForKey:@"CandidateSelectionKeys"]])
    return;
  if ([selectionKeys length] > 8)
    selectionKeys = [selectionKeys substringToIndex:8];
  if (![self validateSelectionKeys:selectionKeys])
    selectionKeys = SelectionKeysByLayoutTitle();

  [_selectionKeyComboBox setStringValue:selectionKeys];
  [self writePreference:sender];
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
