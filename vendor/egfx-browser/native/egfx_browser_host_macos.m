/* egfx_browser_host_macos.m --- macOS AppKit host for egfx-browser-host  -*- ObjC -*-

   Accessory NSApplication (zero Dock icon, zero focus theft, App Nap disabled)
   driven by GCD stdin line source on the main queue.

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#import <Cocoa/Cocoa.h>
#include <dispatch/dispatch.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "egfx_browser_host.h"
#include "egfx_webview_common.h"

static id<NSObject>          g_app_nap_token  = nil;
static id<NSObject>          g_ws_act_obs     = nil;
static NSRunningApplication *g_prev_front_app = nil;
static dispatch_source_t     g_stdin_source   = nil;
static egfx_wv_strbuf_t      g_stdin_buf;
static bool                  g_quitting       = false;

static const CGFloat kEgfxHostBarHeight = 38.0;

@interface EgfxHostWinDelegate : NSObject <NSWindowDelegate, NSTextFieldDelegate>
@property (nonatomic, copy) NSString *tabId;
@property (nonatomic, assign) BOOL programmaticClose;
@property (nonatomic, assign) BOOL pageLoading;
@property (nonatomic, copy) NSString *currentUrl;
@property (nonatomic, weak) NSWindow *hostWindow;
@property (nonatomic, weak) NSView *webContainer;
@property (nonatomic, weak) NSButton *backButton;
@property (nonatomic, weak) NSButton *fwdButton;
@property (nonatomic, weak) NSButton *reloadButton;
@property (nonatomic, weak) NSTextField *urlField;
- (void)egfxHostReturnFocus;
- (void)egfxHostFocusLocationBar;
- (void)onBackClicked:(id)sender;
- (void)onForwardClicked:(id)sender;
- (void)onReloadClicked:(id)sender;
- (void)onUrlSubmitted:(id)sender;
@end

@implementation EgfxHostWinDelegate
- (BOOL)windowShouldClose:(NSWindow *)sender
{
	(void) sender;
	if (self.programmaticClose)
		return YES;
	NSString *tid = self.tabId;
	if (tid && tid.length > 0) {
		dispatch_async(dispatch_get_main_queue(), ^{
			egfx_host_on_user_close_window([tid UTF8String]);
		});
	}
	return NO;
}

- (void)windowDidResize:(NSNotification *)notification
{
	(void) notification;
	NSView *cv = self.webContainer;
	NSString *tid = self.tabId;
	if (!self.programmaticClose && cv && tid && tid.length > 0) {
		NSSize sz = cv.bounds.size;
		if (sz.width > 1.0 && sz.height > 1.0)
			egfx_host_on_window_resize([tid UTF8String], (int) sz.width, (int) sz.height);
	}
}

- (void)egfxHostReturnFocus
{
	if (g_prev_front_app && !g_prev_front_app.terminated
	    && g_prev_front_app.processIdentifier != getpid()) {
		if ([g_prev_front_app activateWithOptions:0])
			return;
	}
	[NSApp hide:nil];
}

- (void)egfxHostFocusLocationBar
{
	if (self.hostWindow && self.urlField) {
		[self.hostWindow makeFirstResponder:self.urlField];
		[self.urlField selectText:nil];
	}
}

- (void)onBackClicked:(id)sender
{
	(void) sender;
	if (self.tabId.length > 0)
		egfx_host_on_user_nav_action([self.tabId UTF8String], "back", "");
}

- (void)onForwardClicked:(id)sender
{
	(void) sender;
	if (self.tabId.length > 0)
		egfx_host_on_user_nav_action([self.tabId UTF8String], "forward", "");
}

- (void)onReloadClicked:(id)sender
{
	(void) sender;
	if (self.tabId.length > 0) {
		egfx_host_on_user_nav_action([self.tabId UTF8String],
		                             self.pageLoading ? "stop" : "reload", "");
	}
}

- (void)onUrlSubmitted:(id)sender
{
	(void) sender;
	if (self.tabId.length > 0 && self.urlField) {
		NSString *val = self.urlField.stringValue ?: @"";
		egfx_host_on_user_nav_action([self.tabId UTF8String], "goto", [val UTF8String]);
	}
}

- (BOOL)control:(NSControl *)control
       textView:(NSTextView *)textView
doCommandBySelector:(SEL)commandSelector
{
	(void) control;
	(void) textView;
	if (commandSelector == @selector(insertNewline:)) {
		[self onUrlSubmitted:nil];
		return YES;
	}
	if (commandSelector == @selector(cancelOperation:)) {
		if (self.urlField)
			self.urlField.stringValue = self.currentUrl ?: @"";
		if (self.tabId.length > 0)
			egfx_host_on_user_nav_action([self.tabId UTF8String], "focus_web", "");
		return YES;
	}
	return NO;
}
@end

struct egfx_host_win {
	__strong NSWindow            *window;
	__strong NSView              *container;
	__strong EgfxHostWinDelegate *delegate;
	bool                          headless;
};

static void
drain_stdin_lines (void)
{
	char chunk[4096];
	for (;;) {
		ssize_t n = read(STDIN_FILENO, chunk, sizeof chunk);
		if (n > 0) {
			egfx_wv_sb_append_n(&g_stdin_buf, chunk, (size_t) n);
			while (g_stdin_buf.buf && g_stdin_buf.len > 0) {
				char *nl = memchr(g_stdin_buf.buf, '\n', g_stdin_buf.len);
				if (!nl)
					break;
				size_t line_len = (size_t) (nl - g_stdin_buf.buf);
				char *line = malloc(line_len + 1);
				if (line) {
					memcpy(line, g_stdin_buf.buf, line_len);
					line[line_len] = '\0';
				}
				size_t remain = g_stdin_buf.len - (line_len + 1);
				if (remain > 0)
					memmove(g_stdin_buf.buf, nl + 1, remain);
				g_stdin_buf.len = remain;
				g_stdin_buf.buf[remain] = '\0';
				if (line) {
					@autoreleasepool {
						egfx_host_handle_stdin_line(line);
					}
					free(line);
				}
				if (g_quitting)
					return;
			}
		} else if (n == 0) {
			if (g_stdin_source) {
				dispatch_source_cancel(g_stdin_source);
				g_stdin_source = nil;
			}
			@autoreleasepool {
				egfx_host_handle_stdin_eof();
			}
			return;
		} else {
			break;
		}
	}
}

bool
egfx_host_platform_init (int *argc, char ***argv)
{
	(void) argc;
	(void) argv;
	@autoreleasepool {
		NSApplication *app = [NSApplication sharedApplication];
		[app setActivationPolicy:NSApplicationActivationPolicyAccessory];
		[app finishLaunching];

		/* Track most recently active external app (e.g. iTerm2 / Ghostty / Emacs)
		   so pressing Esc / C-g in a floating browser window bounces OS focus back. */
		NSRunningApplication *cur_front = [[NSWorkspace sharedWorkspace] frontmostApplication];
		if (cur_front && cur_front.processIdentifier != getpid())
			g_prev_front_app = cur_front;
		g_ws_act_obs = [[[NSWorkspace sharedWorkspace] notificationCenter]
			addObserverForName:NSWorkspaceDidActivateApplicationNotification
			            object:nil
			             queue:[NSOperationQueue mainQueue]
			        usingBlock:^(NSNotification *note) {
				NSRunningApplication *app =
					note.userInfo[NSWorkspaceApplicationKey];
				if (app && app.processIdentifier != getpid())
					g_prev_front_app = app;
			}];

		/* Disable App Nap so background / headless JS timers and WebSockets
		   run at full fidelity even when Emacs is closed. */
		g_app_nap_token = [[NSProcessInfo processInfo]
			beginActivityWithOptions:NSActivityUserInitiatedAllowingIdleSystemSleep
			                  reason:@"egfx-browser persistent WebView host"];

		int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
		if (flags >= 0)
			fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);

		egfx_wv_sb_init(&g_stdin_buf);
		g_stdin_source = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ,
		                                        (uintptr_t) STDIN_FILENO,
		                                        0,
		                                        dispatch_get_main_queue());
		if (!g_stdin_source)
			return false;
		dispatch_source_set_event_handler(g_stdin_source, ^{
			drain_stdin_lines();
		});
		dispatch_resume(g_stdin_source);
		return true;
	}
}

egfx_host_win_t *
egfx_host_win_create (const char *tab_id,
                      bool headless,
                      const char *title,
                      int width,
                      int height,
                      egfx_raw_window_handle_t *out_raw)
{
	if (width < 64)
		width = 1280;
	if (height < 64)
		height = 800;
	@autoreleasepool {
		egfx_host_win_t *hw = calloc(1, sizeof *hw);
		if (!hw)
			return NULL;
		hw->headless = headless;

		NSWindowStyleMask mask = headless
			? NSWindowStyleMaskBorderless
			: (NSWindowStyleMaskTitled
			   | NSWindowStyleMaskClosable
			   | NSWindowStyleMaskMiniaturizable
			   | NSWindowStyleMaskResizable);
		NSRect rect = headless
			? NSMakeRect(-16000.0, -16000.0, (CGFloat) width, (CGFloat) height)
			: NSMakeRect(160.0, 140.0, (CGFloat) width, (CGFloat) height);

		NSWindow *win = [[NSWindow alloc] initWithContentRect:rect
		                                            styleMask:mask
		                                              backing:NSBackingStoreBuffered
		                                                defer:NO];
		[win setReleasedWhenClosed:NO];

		NSView *root = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, width, height)];
		root.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
		[win setContentView:root];

		EgfxHostWinDelegate *del = [[EgfxHostWinDelegate alloc] init];
		del.tabId = [NSString stringWithUTF8String:(tab_id ? tab_id : "")];
		del.hostWindow = win;
		win.delegate = del;

		NSView *content = nil;
		if (headless) {
			content = root;
			[win setAlphaValue:0.0];
			[win setIgnoresMouseEvents:YES];
			[win setHasShadow:NO];
			[win setExcludedFromWindowsMenu:YES];
			[win setCollectionBehavior:(NSWindowCollectionBehaviorCanJoinAllSpaces
			                            | NSWindowCollectionBehaviorStationary
			                            | NSWindowCollectionBehaviorIgnoresCycle)];
			[win orderBack:nil];
		} else {
			win.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
			win.backgroundColor = [NSColor colorWithSRGBRed:0.11 green:0.12 blue:0.15 alpha:1.0];

			CGFloat barH = kEgfxHostBarHeight;
			CGFloat webH = fmax(64.0, (CGFloat) height - barH);
			NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(0, webH, (CGFloat) width, barH)];
			bar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
			bar.wantsLayer = YES;
			bar.layer.backgroundColor =
				[[NSColor colorWithSRGBRed:0.12 green:0.13 blue:0.16 alpha:1.0] CGColor];

			NSButton * (^makeNavBtn)(NSString *, CGFloat, SEL) =
				^NSButton *(NSString *sym, CGFloat x, SEL action) {
					NSButton *b = [NSButton buttonWithTitle:sym target:del action:action];
					b.frame = NSMakeRect(x, 6.0, 28.0, 26.0);
					b.bezelStyle = NSBezelStyleTexturedRounded;
					b.bordered = NO;
					b.font = [NSFont systemFontOfSize:16.0 weight:NSFontWeightMedium];
					b.autoresizingMask = NSViewMaxXMargin;
					[bar addSubview:b];
					return b;
				};

			NSButton *backBtn = makeNavBtn(@"‹", 8.0, @selector(onBackClicked:));
			NSButton *fwdBtn  = makeNavBtn(@"›", 38.0, @selector(onForwardClicked:));
			NSButton *relBtn  = makeNavBtn(@"↻", 68.0, @selector(onReloadClicked:));
			backBtn.enabled = NO;
			fwdBtn.enabled  = NO;

			CGFloat urlX = 104.0;
			CGFloat urlW = fmax(120.0, (CGFloat) width - urlX - 12.0);
			NSTextField *urlField = [[NSTextField alloc] initWithFrame:NSMakeRect(urlX, 6.0, urlW, 26.0)];
			urlField.autoresizingMask = NSViewWidthSizable;
			urlField.placeholderString = @"Search or enter URL (Cmd+L) · Esc returns to terminal";
			urlField.font = [NSFont monospacedSystemFontOfSize:12.5 weight:NSFontWeightRegular];
			urlField.drawsBackground = YES;
			urlField.backgroundColor = [NSColor colorWithSRGBRed:0.07 green:0.08 blue:0.10 alpha:1.0];
			urlField.textColor = [NSColor colorWithSRGBRed:0.90 green:0.92 blue:0.95 alpha:1.0];
			urlField.bezeled = YES;
			urlField.bezelStyle = NSTextFieldRoundedBezel;
			urlField.focusRingType = NSFocusRingTypeExterior;
			urlField.lineBreakMode = NSLineBreakByTruncatingTail;
			urlField.usesSingleLineMode = YES;
			urlField.delegate = del;
			[bar addSubview:urlField];

			content = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, (CGFloat) width, webH)];
			content.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
			[root addSubview:content];
			[root addSubview:bar];

			del.backButton   = backBtn;
			del.fwdButton    = fwdBtn;
			del.reloadButton = relBtn;
			del.urlField     = urlField;

			NSString *ns_title = [NSString stringWithUTF8String:(title && title[0]) ? title : "egfx-browser"];
			[win setTitle:(ns_title ?: @"egfx-browser")];
			[win center];
			/* Display floating window without stealing keyboard focus from Emacs. */
			[win orderFront:nil];
		}

		del.webContainer = content;
		hw->window    = win;
		hw->container = content;
		hw->delegate  = del;

		if (out_raw) {
			memset(out_raw, 0, sizeof *out_raw);
			out_raw->platform = EGFX_PLATFORM_MACOS;
			out_raw->handle.macos.ns_view = (__bridge void *) content;
		}
		return hw;
	}
}

void
egfx_host_win_set_title (egfx_host_win_t *win, const char *title)
{
	if (!win || !win->window || win->headless || !title)
		return;
	@autoreleasepool {
		NSString *s = [NSString stringWithUTF8String:title];
		if (s)
			[win->window setTitle:s];
	}
}

void
egfx_host_win_set_nav_state (egfx_host_win_t *win,
                             const char *url,
                             bool loading,
                             bool can_back,
                             bool can_fwd)
{
	if (!win || !win->window || win->headless || !win->delegate)
		return;
	@autoreleasepool {
		EgfxHostWinDelegate *del = win->delegate;
		del.pageLoading = loading ? YES : NO;
		if (del.backButton)
			del.backButton.enabled = can_back ? YES : NO;
		if (del.fwdButton)
			del.fwdButton.enabled = can_fwd ? YES : NO;
		if (del.reloadButton)
			del.reloadButton.title = loading ? @"✕" : @"↻";
		if (url && url[0] && strcmp(url, "about:blank") != 0) {
			NSString *ns_u = [NSString stringWithUTF8String:url];
			if (ns_u) {
				del.currentUrl = ns_u;
				if (del.urlField && win->window.firstResponder != del.urlField.currentEditor)
					del.urlField.stringValue = ns_u;
			}
		}
	}
}

void
egfx_host_win_resize (egfx_host_win_t *win, int width, int height)
{
	if (!win || !win->window || width < 64 || height < 64)
		return;
	@autoreleasepool {
		[win->window setContentSize:NSMakeSize((CGFloat) width, (CGFloat) height)];
		if (win->container && win->headless)
			[win->container setFrame:NSMakeRect(0, 0, (CGFloat) width, (CGFloat) height)];
	}
}

void
egfx_host_win_focus (egfx_host_win_t *win)
{
	if (!win || !win->window || win->headless)
		return;
	@autoreleasepool {
		NSRunningApplication *cur_front = [[NSWorkspace sharedWorkspace] frontmostApplication];
		if (cur_front && cur_front.processIdentifier != getpid())
			g_prev_front_app = cur_front;
		[NSApp activateIgnoringOtherApps:YES];
		[win->window makeKeyAndOrderFront:nil];
	}
}

void
egfx_host_win_destroy (egfx_host_win_t *win)
{
	if (!win)
		return;
	@autoreleasepool {
		if (win->delegate)
			win->delegate.programmaticClose = YES;
		if (win->window) {
			win->window.delegate = nil;
			[win->window orderOut:nil];
			[win->window close];
		}
		win->container = nil;
		win->window    = nil;
		win->delegate  = nil;
	}
	free(win);
}

int
egfx_host_platform_run (void)
{
	@autoreleasepool {
		[NSApp run];
	}
	return 0;
}

void
egfx_host_platform_quit (void)
{
	if (g_quitting)
		return;
	g_quitting = true;
	@autoreleasepool {
		if (g_stdin_source) {
			dispatch_source_cancel(g_stdin_source);
			g_stdin_source = nil;
		}
		egfx_wv_sb_free(&g_stdin_buf);
		if (g_ws_act_obs) {
			[[[NSWorkspace sharedWorkspace] notificationCenter] removeObserver:g_ws_act_obs];
			g_ws_act_obs = nil;
		}
		g_prev_front_app = nil;
		if (g_app_nap_token) {
			[[NSProcessInfo processInfo] endActivity:g_app_nap_token];
			g_app_nap_token = nil;
		}
		[NSApp stop:nil];
		NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
		                                   location:NSZeroPoint
		                              modifierFlags:0
		                                  timestamp:0.0
		                               windowNumber:0
		                                    context:nil
		                                    subtype:0
		                                      data1:0
		                                      data2:0];
		if (wake)
			[NSApp postEvent:wake atStart:YES];
	}
}
