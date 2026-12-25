//
//  stats_window.mm
//  foo_scrobbler_mac
//
//  (c) 2025-2026 by Konstantinos Kyriakopoulos
//

#import "stdafx.h"

#include "scrobble_stats.h"

@interface FooScrobblerStatsController
    : NSWindowController <NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
@property(nonatomic, strong) NSSegmentedControl* tabs;
@property(nonatomic, strong) NSPopUpButton* period;
@property(nonatomic, strong) NSTableView* table;
@end

@implementation FooScrobblerStatsController
{
    ScrobbleStats* stats;
    std::vector<StatsRow> rows;
}

- (instancetype)initWithStats:(ScrobbleStats&)source
{
    static NSPoint corner;
    self =
        [super initWithWindow:[[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 460)
                                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                            backing:NSBackingStoreBuffered
                                                              defer:YES]];
    stats = &source;
    self.window.title = @((stats->name + " Statistics").c_str());
    self.window.styleMask |= NSWindowStyleMaskResizable;
    self.window.contentMinSize = self.window.contentView.frame.size;
    self.window.releasedWhenClosed = NO;
    self.window.delegate = self;
    [self.window center];
    corner = [self.window cascadeTopLeftFromPoint:corner];

    NSMutableArray<NSString*>* labels = [NSMutableArray array];
    for (const auto& tab : STATS_TABS)
        [labels addObject:@(tab[0])];
    self.tabs = [NSSegmentedControl segmentedControlWithLabels:labels
                                                  trackingMode:NSSegmentSwitchTrackingSelectOne
                                                        target:self
                                                        action:@selector(onChange:)];
    self.tabs.selectedSegment = 0;

    self.period = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (const auto& period : stats->periods)
        [self.period addItemWithTitle:@(period.label)];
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
        NSLinkAttributeName : [NSURL URLWithString:@(stats->creditUrl)],
        NSFontAttributeName : [NSFont systemFontOfSize:NSFont.smallSystemFontSize]
    };
    NSTextField* credit = [NSTextField
        labelWithAttributedString:[[NSAttributedString alloc] initWithString:@(stats->credit) attributes:link]];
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
    __weak FooScrobblerStatsController* weakSelf = self;
    const int tab = (int)self.tabs.selectedSegment;
    const int period = (int)self.period.indexOfSelectedItem;
    self.period.enabled = tab > 0;
    self.table.tableColumns[0].hidden = tab == 0;
    for (NSUInteger i = 0; i < 3; ++i)
        self.table.tableColumns[i].title = @(STATS_TABS[tab][i + 1]);
    rows = stats->rows(tab, period, [weakSelf] { [weakSelf reload]; });
    [self.table reloadData];
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView
{
    return (NSInteger)rows.size();
}

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row
{
    const NSUInteger index = [tableView.tableColumns indexOfObject:column];
    const StatsRow& item = rows[(size_t)row];
    NSTextField* field = [NSTextField labelWithString:@((index == 0   ? item.rank
                                                         : index == 1 ? item.text
                                                                      : item.value)
                                                            .c_str())
                                                          ?: @""];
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
    stats->clear();
    [self reload];
}

- (void)windowDidBecomeKey:(NSNotification*)notification
{
    [self reload];
}

- (void)windowWillClose:(NSNotification*)notification
{
    stats->clear();
}

@end

void showStatsWindow(ScrobbleStats& stats)
{
    static NSMutableDictionary<NSString*, FooScrobblerStatsController*>* controllers = [NSMutableDictionary new];
    NSString* name = @(stats.name.c_str());
    if (!controllers[name])
        controllers[name] = [[FooScrobblerStatsController alloc] initWithStats:stats];
    FooScrobblerStatsController* controller = controllers[name];
    stats.clear();
    [controller showWindow:nil];
    [controller reload];
}
