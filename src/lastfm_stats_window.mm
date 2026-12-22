//
//  lastfm_stats_window.mm
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#import "stdafx.h"

#include "lastfm_stats.h"

@interface LastfmStatsController : NSWindowController <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSSegmentedControl* tabs;
@property(nonatomic, strong) NSPopUpButton* period;
@property(nonatomic, strong) NSTableView* table;
@end

@implementation LastfmStatsController
{
    std::vector<LastfmStatsRow> rows;
}

- (instancetype)init
{
    self = [super initWithWindow:[[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 460)
                                                             styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                               backing:NSBackingStoreBuffered
                                                                 defer:YES]];
    self.window.title = @"Last.fm Statistics";
    self.window.styleMask |= NSWindowStyleMaskResizable;
    self.window.contentMinSize = self.window.contentView.frame.size;
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    [self.window center];

    NSMutableArray<NSString*>* labels = [NSMutableArray array];
    for (const auto& tab : LASTFM_STATS_TABS)
        [labels addObject:@(tab[0])];
    self.tabs = [NSSegmentedControl segmentedControlWithLabels:labels
                                                  trackingMode:NSSegmentSwitchTrackingSelectOne
                                                        target:self
                                                        action:@selector(onChange:)];
    self.tabs.selectedSegment = 0;

    self.period = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const auto& period : LASTFM_STATS_PERIODS)
        [self.period addItemWithTitle:@(period[1])];
    self.period.target = self;
    self.period.action = @selector(onChange:);

    NSButton* refresh = [NSButton buttonWithTitle:@"Refresh" target:self action:@selector(onRefresh:)];
    NSStackView* bar = [NSStackView stackViewWithViews:@[ self.tabs, self.period, refresh ]];
    bar.frame = NSMakeRect(12, 420, 576, 28);
    bar.translatesAutoresizingMaskIntoConstraints = YES;
    bar.autoresizingMask = NSViewMinYMargin;

    self.table = [NSTableView new];
    const CGFloat widths[] = {32, 100, 120};
    for (NSUInteger i = 0; i < 3; ++i)
    {
        NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:@(i).stringValue];
        column.width = widths[i];
        column.headerCell.alignment = i == 1 ? NSTextAlignmentNatural : NSTextAlignmentRight;
        [self.table addTableColumn:column];
    }
    self.table.tableColumns[0].resizingMask = NSTableColumnUserResizingMask;
    self.table.columnAutoresizingStyle = NSTableViewReverseSequentialColumnAutoresizingStyle;
    self.table.allowsColumnReordering = NO;
    self.table.selectionHighlightStyle = NSTableViewSelectionHighlightStyleNone;
    self.table.focusRingType = NSFocusRingTypeNone;
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.target = self;
    self.table.action = @selector(onClick:);

    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(12, 34, 576, 374)];
    scroll.documentView = self.table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;

    NSDictionary* link = @{
        NSLinkAttributeName : [NSURL URLWithString:@(LASTFM_STATS_CREDIT[1])],
        NSFontAttributeName : [NSFont systemFontOfSize:NSFont.smallSystemFontSize]
    };
    NSTextField* credit = [NSTextField
        labelWithAttributedString:[[NSAttributedString alloc] initWithString:@(LASTFM_STATS_CREDIT[0]) attributes:link]];
    credit.allowsEditingTextAttributes = YES;
    credit.selectable = YES;
    [credit sizeToFit];
    [credit setFrameOrigin:NSMakePoint(588 - NSWidth(credit.frame), 12)];
    credit.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;

    [self.window.contentView addSubview:bar];
    [self.window.contentView addSubview:scroll];
    [self.window.contentView addSubview:credit];
    return self;
}

- (void)reload
{
    if (!self.window.visible && !NSApp.hidden)
        return;
    __weak LastfmStatsController* weakSelf = self;
    const int tab = (int)self.tabs.selectedSegment;
    const int period = (int)self.period.indexOfSelectedItem;
    self.period.enabled = tab > 0;
    self.table.tableColumns[0].hidden = tab == 0;
    for (NSUInteger i = 0; i < 3; ++i)
        self.table.tableColumns[i].title = @(LASTFM_STATS_TABS[tab][i + 1]);
    rows = lastfmStatsRows(tab, period, [weakSelf] { [weakSelf reload]; });
    [self.table reloadData];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView
{
    return (NSInteger)rows.size();
}

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row
{
    const NSUInteger index = [tableView.tableColumns indexOfObject:column];
    const LastfmStatsRow& item = rows[(size_t)row];
    NSTextField* field =
        [NSTextField labelWithString:@((index == 0 ? item.rank : index == 1 ? item.text : item.value).c_str()) ?: @""];
    field.alignment = index == 1 ? NSTextAlignmentNatural : NSTextAlignmentRight;
    field.lineBreakMode = NSLineBreakByTruncatingTail;
    field.allowsExpansionToolTips = YES;
    if (index == 1 && !item.url.empty())
        field.textColor = NSColor.linkColor;
    return field;
}

- (void)onClick:(NSTableView*)sender
{
    NSURL* url = sender.clickedRow < 0 ? nil : [NSURL URLWithString:@(rows[(size_t)sender.clickedRow].url.c_str())];
    if (url.host)
        [NSWorkspace.sharedWorkspace openURL:url];
}

- (void)onChange:(id)sender
{
    [self reload];
}

- (void)onRefresh:(id)sender
{
    lastfmStatsClear();
    [self reload];
}

- (void)windowDidBecomeKey:(NSNotification*)notification
{
    [self reload];
}

- (void)windowWillClose:(NSNotification*)notification
{
    lastfmStatsClear();
}

@end

void lastfmShowStatsWindow()
{
    static LastfmStatsController* controller = [LastfmStatsController new];
    lastfmStatsClear();
    [controller showWindow:nil];
    [controller reload];
}
