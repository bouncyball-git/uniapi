// Copyright (C) 2026 bouncyball
// Licensed under the Apache License, Version 2.0; see the LICENSE file at the project's root.
// SPDX-License-Identifier: Apache-2.0

// macOS side of the desktop test: a drag of files taken through the window's view as AppKit takes
// one (the mouse stays the person's), and the clipboard as other programs see it (pbcopy, pbpaste). Objective-C++ so main.cpp
// stays C++.

#import <Cocoa/Cocoa.h>

#include <cstdio>
#include <string>
#include <vector>

// What AppKit tells a view about a drag from the Finder.
@interface TestDrag : NSObject <NSDraggingInfo>
@property(nonatomic, strong) NSPasteboard* files;
@property(nonatomic, strong) NSWindow* over;
@property(nonatomic, assign) NSPoint at;
@end
@implementation TestDrag
@synthesize draggingFormation, animatesToDestination, numberOfValidItemsForDrop;
- (NSWindow*)draggingDestinationWindow { return self.over; }
- (NSDragOperation)draggingSourceOperationMask { return NSDragOperationCopy | NSDragOperationLink | NSDragOperationGeneric; }
- (NSPoint)draggingLocation { return self.at; }
- (NSPoint)draggedImageLocation { return self.at; }
- (NSImage*)draggedImage { return nil; }
- (NSPasteboard*)draggingPasteboard { return self.files; }
- (id)draggingSource { return nil; }  // another program's
- (NSInteger)draggingSequenceNumber { return 1; }
- (void)slideDraggedImageTo:(NSPoint)point {}
- (NSSpringLoadingHighlight)springLoadingHighlight { return NSSpringLoadingHighlightNone; }
- (void)resetSpringLoading {}
- (void)enumerateDraggingItemsWithOptions:(NSDraggingItemEnumerationOptions)options
                                  forView:(NSView*)view
                                  classes:(NSArray<Class>*)classes
                            searchOptions:(NSDictionary<NSPasteboardReadingOptionKey, id>*)search
                               usingBlock:(void (^)(NSDraggingItem*, NSInteger, BOOL*))block {}
@end

// The files dragged over the window with this title and let go at (x, y). As with a real drag, the
// view is asked first whether it takes them; if it says no, nothing is dropped. False if there is
// no such window.
bool Drop(const std::string& title, const std::vector<std::string>& paths, int x, int y) {
    NSString* wanted = [NSString stringWithUTF8String:title.c_str()];
    for (NSWindow* window in NSApp.windows) {
        if (![window.title isEqualToString:wanted]) continue;
        NSView* view = window.contentView;
        NSMutableArray<NSURL*>* urls = [NSMutableArray array];
        for (const std::string& path : paths) [urls addObject:[NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]]];
        TestDrag* drag = [TestDrag new];
        drag.files = [NSPasteboard pasteboardWithUniqueName];
        [drag.files writeObjects:urls];
        drag.over = window;
        drag.at = [view convertPoint:NSMakePoint(x, view.isFlipped ? y : NSHeight(view.bounds) - y) toView:nil];
        NSDragOperation takes = [view draggingEntered:drag];
        for (int i = 0; i < 10; ++i) {  // WebKit asks the page, and answers a moment later
            [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.02]];
            takes = [view draggingUpdated:drag];
        }
        if (takes == NSDragOperationNone) {
            std::printf("  (the window doesn't take the files)\n");
            [view draggingExited:drag];
        } else if ([view prepareForDragOperation:drag] && [view performDragOperation:drag]) {
            [view concludeDragOperation:drag];
        }
        [drag.files releaseGlobally];
        return true;
    }
    return false;
}

bool HasSystemClipboard() { return true; }

bool SystemClipboardGet(std::string& text) {
    FILE* pipe = popen("/usr/bin/pbpaste", "r");
    if (!pipe) return false;
    text.clear();
    char chunk[4096];
    size_t n;
    while ((n = std::fread(chunk, 1, sizeof chunk, pipe)) > 0) text.append(chunk, n);
    return pclose(pipe) == 0;
}

bool SystemClipboardSet(const std::string& text) {
    FILE* pipe = popen("/usr/bin/pbcopy", "w");
    if (!pipe) return false;
    std::fwrite(text.data(), 1, text.size(), pipe);
    return pclose(pipe) == 0;
}
