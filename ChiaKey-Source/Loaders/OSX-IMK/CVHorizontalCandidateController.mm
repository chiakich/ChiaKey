// [AUTO_HEADER]

#import "CVHorizontalCandidateController.h"

#import "NSColor+LFColorExtensions.h"

@implementation CVHorizontalCandidateController

- (void)dealloc {
  [_backgroundColor release];
  [_foregroundColor release];
  [_highlightTextColor release];
  [super dealloc];
}
- (id)init {
  self = [super init];
  if (self != nil) {
    BOOL loaded = [[NSBundle mainBundle] loadNibNamed:@"HorizontalCandidateWindow" owner:self topLevelObjects:nil];
    NSAssert((loaded == YES), @"NIB did not load");
  }
  return self;
}
- (NSImage *)imagePrev:(NSColor *)aColor {
  NSImage *imagePrev;
  imagePrev = [[[NSImage alloc] initWithSize:NSMakeSize(6, 6)] autorelease];
  [imagePrev lockFocus];
  NSBezierPath *b = [NSBezierPath bezierPath];
  [b moveToPoint:NSMakePoint(6, 0)];
  [b lineToPoint:NSMakePoint(0, 3)];
  [b lineToPoint:NSMakePoint(6, 6)];
  [b closePath];
  [aColor setFill];
  [b fill];
  [imagePrev unlockFocus];
  return imagePrev;
}
- (NSImage *)imageNext:(NSColor *)aColor {
  NSImage *imageNext;
  imageNext = [[[NSImage alloc] initWithSize:NSMakeSize(6, 6)] autorelease];
  [imageNext lockFocus];
  NSBezierPath *b = [NSBezierPath bezierPath];
  [b moveToPoint:NSMakePoint(0, 0)];
  [b lineToPoint:NSMakePoint(6, 3)];
  [b lineToPoint:NSMakePoint(0, 6)];
  [b closePath];
  [aColor setFill];
  [b fill];
  [imageNext unlockFocus];
  return imageNext;
}
- (void)awakeFromNib {
  _backgroundColor = [[NSColor blackColor] retain];
  _foregroundColor = [[NSColor whiteColor] retain];
  _highlightTextColor = [[NSColor whiteColor] retain];

  [_background setBackgroundFillColor:_backgroundColor];
  [_background setBorderColor:_foregroundColor];

  [_pageTextField setStringValue:@""];
  [_pageTextField setHidden:YES];
  [_pageTextField setTextColor:_foregroundColor];

  [_promptTextField setDrawsBackground:NO];
  [_promptTextField setBezeled:NO];
  [_promptTextField setBordered:NO];
  [_promptTextField setTextColor:_foregroundColor];
  [_promptTextField setFont:[NSFont systemFontOfSize:9]];

  [_previousButton setHidden:YES];
  [_nextButton setHidden:YES];

  [_candidateControl setTarget:self];
  [_candidateControl setAction:@selector(sendKey:)];
  _sending = NO;
}
- (void)setFontHeight:(float)newHeight {
  _fontHeight = newHeight;
  if (_fontHeight < 20) _fontHeight = 20;
}
- (void)updateDisplay:(PVHorizontalCandidatePanel *)panel
              atPoint:(NSPoint)position {
  // A key has been processed even when selection hides the panel.
  _sending = NO;
  // hide if it's invisible--before update
  if (!panel->isVisible()) {
    [[self window] orderOut:self];
    return;
  }

  NSPoint newPosition = position;

  NSColor *highlightColor = [NSColor highlightGradientFromColor];
  [_previousButton setImage:[self imagePrev:_foregroundColor]];
  [_previousButton setAlternateImage:[self imagePrev:highlightColor]];
  [_nextButton setImage:[self imageNext:_foregroundColor]];
  [_nextButton setAlternateImage:[self imageNext:highlightColor]];

  // update the content
  size_t fromIndex = panel->currentPage() * panel->candidatesPerPage();
  size_t index;
  size_t count = panel->currentPageCandidateCount();
  size_t highlightedIndex = panel->currentHightlightIndex();
  size_t currentPage = panel->currentPage() + 1;
  size_t pageCount = panel->pageCount();
  NSString *pageString =
      [NSString stringWithFormat:@"%zu/%zu", currentPage, pageCount];
  NSString *prompt = [NSString stringWithUTF8String:panel->prompt().c_str()];

  OVCandidateList *list = panel->candidateList();

  NSMutableArray *array = [NSMutableArray array];

  for (index = 0; index < count; index++) {
    string candidate = list->candidateAtIndex(fromIndex + index);
    string keyString = panel->candidateKeyAtIndex(index).receivedString();
    NSDictionary *dictionary = [NSDictionary
        dictionaryWithObjectsAndKeys:
            [NSString stringWithUTF8String:candidate.c_str()], @"candidate",
            [NSString stringWithUTF8String:keyString.c_str()], @"keyString",
            nil];
    [array addObject:dictionary];
  }
  [_candidateControl setArray:array];

  NSSize candidateSize = [_candidateControl autoSize];
  NSRect windowFrame = [[self window] frame];
  windowFrame.size.height = candidateSize.height;
  windowFrame.size.width = candidateSize.width + 40;

  NSRect candidateFrame = [_candidateControl frame];
  candidateFrame.origin = NSMakePoint(20, 0);
  candidateFrame.size = candidateSize;
  [_candidateControl setFrame:candidateFrame];

  NSRect goPrevFrame = [_previousButton frame];
  goPrevFrame.origin = NSMakePoint(2, 4);
  NSRect goNextFrame = [_nextButton frame];
  goNextFrame.origin = NSMakePoint(NSMaxX(candidateFrame), 4);

  if (pageCount > 1) {
    [_previousButton setHidden:NO];
    [_nextButton setHidden:NO];
    [_pageTextField setHidden:NO];
    windowFrame.size.width = candidateSize.width + 80;
    goNextFrame.origin = NSMakePoint(NSMaxX(candidateFrame) + 40, 4);
    [_pageTextField setStringValue:pageString];
    [_pageTextField
        setFrame:NSMakeRect(NSMaxX(candidateFrame) + 10, 4, 30, 18)];
  } else {
    [_previousButton setHidden:YES];
    [_nextButton setHidden:YES];
    [_pageTextField setHidden:YES];
  }

  // a reading's tone marks are hard to tell apart at 9 points
  BOOL reading = !panel->candidatePromptAtIndex(0).empty();
  [_promptTextField setFont:[NSFont systemFontOfSize:reading ? 12 : 9]];
  if ([prompt length]) {
    CGFloat promptHeight = ceil([_promptTextField intrinsicContentSize].height);
    windowFrame.size.height = candidateSize.height + promptHeight + (reading ? 11 : 6);
    [_promptTextField setHidden:NO];
    CGFloat promptWidth = 0;
    // size for every row's prompt, so moving the highlight never resizes
    for (size_t row = 0; row < count; row++) {
      string rowPrompt = panel->candidatePromptAtIndex(fromIndex + row);
      if (rowPrompt.empty()) continue;
      [_promptTextField setStringValue:[NSString stringWithUTF8String:rowPrompt.c_str()]];
      promptWidth = MAX(promptWidth, ceil([[_promptTextField attributedStringValue] size].width));
    }
    [_promptTextField setStringValue:prompt];
    promptWidth = MAX(promptWidth, ceil([[_promptTextField attributedStringValue] size].width));
    windowFrame.size.width = MAX(windowFrame.size.width, promptWidth + 20);
    NSRect promptFrame = [_promptTextField frame];
    promptFrame.size.width = windowFrame.size.width - 20;
    promptFrame.size.height = promptHeight;
    promptFrame.origin = NSMakePoint(10, NSMaxY(candidateFrame) + (reading ? 4 : 2));
    [_promptTextField setFrame:promptFrame];
  } else {
    [_promptTextField setHidden:YES];
  }

  [_previousButton setFrame:goPrevFrame];
  [_nextButton setFrame:goNextFrame];
  [_background
      setFrame:NSMakeRect(0, 0, windowFrame.size.width, windowFrame.size.height)];

  NSRect frame = [[NSScreen mainScreen] visibleFrame];
  NSArray *screens = [NSScreen screens];
  NSUInteger i, c = [screens count];
  if ([screens count] > 1) {
    for (i = 0; i < c; i++) {
      NSScreen *screen = [screens objectAtIndex:i];
      NSRect screenFrame = [screen frame];

      if (newPosition.x >= NSMinX(screenFrame) &&
          newPosition.x <= NSMaxX(screenFrame) &&
          newPosition.y >= NSMinY(screenFrame) &&
          newPosition.y <= NSMaxY(screenFrame)) {
        frame = [screen visibleFrame];
        break;
      }
    }
  }

  // Completion panels prefer the space above the current text line.
  // Cocoa screen coordinates grow upwards; position is the line's bottom.
  BOOL completion = panel->candidateKeyAtIndex(0).receivedString().empty() &&
                    panel->selectionKeyAtIndex(0).keyCode() == OVKeyCode::Tab;
  if (completion) {
    newPosition.y = position.y + _fontHeight + 4;
    if (newPosition.y + windowFrame.size.height > NSMaxY(frame))
      newPosition.y = position.y - windowFrame.size.height - 4;
    newPosition.y = MAX(NSMinY(frame), MIN(newPosition.y,
                                         NSMaxY(frame) - windowFrame.size.height));
  } else {
    if (newPosition.y < NSMinY(frame))
      newPosition.y = NSMinY(frame);
    else if (newPosition.y - windowFrame.size.height < NSMinY(frame))
      newPosition.y = newPosition.y + _fontHeight;
    else if (newPosition.y > NSMaxY(frame))
      newPosition.y = NSMaxY(frame) - windowFrame.size.height;
    else
      newPosition.y = newPosition.y - windowFrame.size.height;
  }

  if (newPosition.x < NSMinX(frame))
    newPosition.x = NSMinX(frame);
  else if (newPosition.x + windowFrame.size.width > NSMaxX(frame))
    newPosition.x = NSMaxX(frame) - windowFrame.size.width;

  windowFrame.origin = newPosition;

  if (panel->isInControl()) {
    [_candidateControl setClickable:YES];
    [_candidateControl setHighlightdeIndex:(int)highlightedIndex];
  } else {
    [_candidateControl setClickable:NO];
  }

  [[self window] setFrame:windowFrame display:YES];

  if (panel->isVisible()) [[self window] makeKeyAndOrderFront:self];
}
- (void)updateContent:(PVHorizontalCandidatePanel *)panel
              atPoint:(NSPoint)position;
{
  [self updateDisplay:panel atPoint:position];
  _panel = panel;
}
- (void)hide {
  [[self window] orderOut:self];
}
- (IBAction)sendKey:(id)sender {
  if (_sending) return;
  int selectedItem = [_candidateControl clickedIndex];
  if (selectedItem < 0) return;
  _panel->setHighlightIndex(selectedItem);
  OVKey selectionKey = _panel->selectionKeyAtIndex(selectedItem);
  string keyString = selectionKey.receivedString();
  if (keyString.empty() && selectionKey.keyCode() == OVKeyCode::Tab)
    keyString = "\t";
  // typeString posts the selection key after a delay. Keep its highlight
  // stable until the resulting panel update acknowledges the selection.
  _sending = YES;
  [_candidateControl setClickable:NO];
  [[CVSendKey sharedSendKey]
      typeString:[NSString stringWithUTF8String:keyString.c_str()]];
}
- (IBAction)gotoNextPage:(id)sender {
  if (_sending) return;
  _panel->goToNextPage();
  NSPoint p = [[self window] frame].origin;
  p.y = NSMaxY([[self window] frame]);
  [self updateDisplay:_panel atPoint:p];
}
- (IBAction)gotoPreviousPage:(id)sender {
  if (_sending) return;
  _panel->goToPreviousPage();
  NSPoint p = [[self window] frame].origin;
  p.y = NSMaxY([[self window] frame]);
  [self updateDisplay:_panel atPoint:p];
}

- (void)setCandidateTextHeight:(float)inTextHeight {
  [_candidateControl setCandidateTextHeight:inTextHeight];
}

@end
