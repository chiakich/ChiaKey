// [AUTO_HEADER]
#import "CVTextDecoration.h"

#import "NSBezierPathAdditions.h"

@implementation CVTextDecoration
+ (CGFloat)keyImageSizeForFontSize:(CGFloat)fontSize {
  // 16 at the default 18-point candidates, the size it always had
  return MAX(12.0, round(fontSize * 16.0 / 18.0));
}
+ (NSImage *)imageWithACharacterInACircle:(NSString *)character
                               foreground:(NSColor *)foregroundColor
                               background:(NSColor *)backgroundColor {
  return [self imageWithACharacterInACircle:character
                                 foreground:foregroundColor
                                 background:backgroundColor
                                       size:16];
}
+ (NSImage *)imageWithACharacterInARectangle:(NSString *)character
                                  foreground:(NSColor *)foregroundColor
                                  background:(NSColor *)backgroundColor {
  return [self imageWithACharacterInARectangle:character
                                    foreground:foregroundColor
                                    background:backgroundColor
                                          size:16];
}
+ (NSImage *)imageWithACharacterInARoundedRectangle:(NSString *)character
                                         foreground:(NSColor *)foregroundColor
                                         background:(NSColor *)backgroundColor {
  return [self imageWithACharacterInARoundedRectangle:character
                                           foreground:foregroundColor
                                           background:backgroundColor
                                                 size:16];
}
+ (NSImage *)imageWithACharacterInACircle:(NSString *)character
                               foreground:(NSColor *)foregroundColor
                               background:(NSColor *)backgroundColor
                                     size:(CGFloat)size {
  NSImage *image =
      [[[NSImage alloc] initWithSize:NSMakeSize(size, size)] autorelease];
  [image lockFocus];
  [backgroundColor setFill];
  NSBezierPath *circle =
      [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(0, 0, size, size)];
  [circle fill];
  NSFont *font = [NSFont fontWithName:@"Helvetica" size:size * 0.75];
  NSMutableParagraphStyle *paragraphStyle =
      [[NSMutableParagraphStyle new] autorelease];
  [paragraphStyle setAlignment:NSTextAlignmentCenter];
  NSDictionary *attributes = [NSDictionary
      dictionaryWithObjectsAndKeys:font, NSFontAttributeName, foregroundColor,
                                   NSForegroundColorAttributeName,
                                   paragraphStyle,
                                   NSParagraphStyleAttributeName, nil];
  [character drawInRect:NSMakeRect(0, size / 32, size, size)
          withAttributes:attributes];
  [image unlockFocus];
  return image;
}
+ (NSImage *)imageWithACharacterInARectangle:(NSString *)character
                                  foreground:(NSColor *)foregroundColor
                                  background:(NSColor *)backgroundColor
                                        size:(CGFloat)size {
  NSImage *image =
      [[[NSImage alloc] initWithSize:NSMakeSize(size, size)] autorelease];
  [image lockFocus];
  [backgroundColor setFill];
  NSBezierPath *rectangle =
      [NSBezierPath bezierPathWithOvalInRect:NSMakeRect(0, 0, size, size)];
  [rectangle fill];
  NSFont *font = [NSFont fontWithName:@"Helvetica" size:size * 0.75];
  NSMutableParagraphStyle *paragraphStyle =
      [[NSMutableParagraphStyle new] autorelease];
  [paragraphStyle setAlignment:NSTextAlignmentCenter];
  NSDictionary *attributes = [NSDictionary
      dictionaryWithObjectsAndKeys:font, NSFontAttributeName, foregroundColor,
                                   NSForegroundColorAttributeName,
                                   paragraphStyle,
                                   NSParagraphStyleAttributeName, nil];
  [character drawInRect:NSMakeRect(0, size / 32, size, size)
          withAttributes:attributes];
  [image unlockFocus];
  return image;
}
+ (NSImage *)imageWithACharacterInARoundedRectangle:(NSString *)character
                                         foreground:(NSColor *)foregroundColor
                                         background:(NSColor *)backgroundColor
                                               size:(CGFloat)size {
  NSImage *image =
      [[[NSImage alloc] initWithSize:NSMakeSize(size, size)] autorelease];
  [image lockFocus];
  [backgroundColor setFill];

#if (MAC_OS_X_VERSION_MAX_ALLOWED >= MAC_OS_X_VERSION_10_5)
  NSBezierPath *rectangle =
      [NSBezierPath bezierPathWithRoundedRect:NSMakeRect(0, 0, size,
                                                         size)
                                      xRadius:size / 4
                                      yRadius:size / 4];
#else
#warning Gee, they have implemented what we'd done with LFExtensions... here again
  NSBezierPath *rectangle =
      [NSBezierPath bezelPathWithRect:NSMakeRect(0, 0, size, size)
                               radius:size / 4];
#endif

  [rectangle fill];
  NSFont *font = [NSFont fontWithName:@"Helvetica" size:size * 0.75];
  NSMutableParagraphStyle *paragraphStyle =
      [[NSMutableParagraphStyle new] autorelease];
  [paragraphStyle setAlignment:NSTextAlignmentCenter];
  NSDictionary *attributes = [NSDictionary
      dictionaryWithObjectsAndKeys:font, NSFontAttributeName, foregroundColor,
                                   NSForegroundColorAttributeName,
                                   paragraphStyle,
                                   NSParagraphStyleAttributeName, nil];
  [character drawInRect:NSMakeRect(0, size / 32, size, size)
          withAttributes:attributes];
  [image unlockFocus];
  return image;
}

@end
