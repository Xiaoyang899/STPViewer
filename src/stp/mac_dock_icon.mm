#include "mac_dock_icon.h"
#import <AppKit/AppKit.h>

// Draw the original alpha artwork, never an icon already composited by Finder.
@interface STPAemeDockView : NSView
@property(nonatomic, strong) NSImage* artwork;
@end

@implementation STPAemeDockView
- (BOOL)isOpaque { return NO; }

- (void)drawRect:(NSRect)dirtyRect
{
    NSRectFillUsingOperation(dirtyRect, NSCompositingOperationClear);
    const NSRect bounds = self.bounds;
    const CGFloat size = MIN(NSWidth(bounds), NSHeight(bounds)) * 0.86;
    const NSRect rect = NSMakeRect(NSMidX(bounds) - size / 2, NSMidY(bounds) - size / 2, size, size);
    [self.artwork drawInRect:rect fromRect:NSZeroRect operation:NSCompositingOperationSourceOver
                    fraction:1.0 respectFlipped:YES hints:@{NSImageHintInterpolation: @(NSImageInterpolationHigh)}];
}

#if !__has_feature(objc_arc)
- (void)dealloc
{
    [_artwork release];
    [super dealloc];
}
#endif
@end

void Stp::installMacDockIcon()
{
    @autoreleasepool {
        NSURL* url = [NSBundle.mainBundle URLForResource:@"stpviewer-aeme" withExtension:@"png"];
        if (!url) return;
        NSImage* artwork = [[NSImage alloc] initWithContentsOfURL:url];
        if (artwork.isValid) {
            NSApp.applicationIconImage = artwork;
            NSDockTile* tile = NSApp.dockTile;
            STPAemeDockView* view = [[STPAemeDockView alloc] initWithFrame:NSMakeRect(0, 0, tile.size.width, tile.size.height)];
            view.artwork = artwork;
            tile.contentView = view;
            [tile display];
#if !__has_feature(objc_arc)
            [view release];
#endif
        }
#if !__has_feature(objc_arc)
        [artwork release];
#endif
    }
}
