/* egfx_webview_macos.m --- Native macOS WKWebView backend for egfx-browser  -*- objc -*-

   Mounts a system multi-process `WKWebView' inside `egfx''s pure native
   `EgfxClipView' container (`EGFX_GPU_NONE').  Provides:
     - Persistent cookies & site storage (`WKWebsiteDataStore')
     - Dual-mode Emacs/Web focus tracking via KVO on `NSWindow.firstResponder'
     - Native macOS IME, trackpad smooth scrolling, hardware video & clipboard
       (`Cmd+C/V/X/A/Z/Shift+Z` routed directly to `WKContentView')
     - Instant escape back to Emacs on `C-g` or unmodified `Esc` (only when
       IME is not composing marked text)
     - Document-start JS bridge (`WKScriptMessageHandler`), counted in-page
       find, hover URL preview, background-tab clicks, and audio/mute control
     - Native downloads (`WKDownloadDelegate`), file upload panels
       (`runOpenPanelWithParameters:` / Emacs minibuffer mode), async JS
       dialogs, HTTP authentication, media capture permissions, and load/crash
       error reporting.

   Copyright (C) 2026  ETAF contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#import <Cocoa/Cocoa.h>
#import <Network/Network.h>
#import <QuartzCore/QuartzCore.h>
#import <WebKit/WebKit.h>
#import <objc/message.h>

#include <fcntl.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "egfx_webview_internal.h"
#include "egfx_webview_common.h"

static void *kEgfxWvKVOContext   = &kEgfxWvKVOContext;
static void *kEgfxWvDlKVOContext = &kEgfxWvDlKVOContext;

@class EgfxWKWebView;
@class EgfxWKDelegate;
@class EgfxInspectorSplitterView;

/* -------------------------------------------------------------------------
   Pending async request wrappers (every completionHandler called exactly once)
   ------------------------------------------------------------------------- */

typedef enum {
	EGFX_DLG_ALERT   = 1,
	EGFX_DLG_CONFIRM = 2,
	EGFX_DLG_PROMPT  = 3
} egfx_dlg_kind_t;

@interface EgfxWKPendingDialog : NSObject
@property (nonatomic, assign) egfx_dlg_kind_t kind;
@property (nonatomic, copy) void (^alertHandler)(void);
@property (nonatomic, copy) void (^confirmHandler)(BOOL);
@property (nonatomic, copy) void (^promptHandler)(NSString * _Nullable);
@property (nonatomic, assign) BOOL completed;
- (void)completeWithOk:(BOOL)ok text:(NSString * _Nullable)text;
@end

@implementation EgfxWKPendingDialog
- (void)completeWithOk:(BOOL)ok text:(NSString * _Nullable)text
{
	if (self.completed)
		return;
	self.completed = YES;
	if (self.kind == EGFX_DLG_ALERT && self.alertHandler) {
		void (^h)(void) = self.alertHandler;
		self.alertHandler = nil;
		h();
	} else if (self.kind == EGFX_DLG_CONFIRM && self.confirmHandler) {
		void (^h)(BOOL) = self.confirmHandler;
		self.confirmHandler = nil;
		h(ok);
	} else if (self.kind == EGFX_DLG_PROMPT && self.promptHandler) {
		void (^h)(NSString * _Nullable) = self.promptHandler;
		self.promptHandler = nil;
		h(ok ? (text ?: @"") : nil);
	}
}
@end

@interface EgfxWKPendingAuth : NSObject
@property (nonatomic, copy) void (^handler)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable);
@property (nonatomic, assign) BOOL completed;
- (void)completeWithOk:(BOOL)ok user:(NSString *)user pass:(NSString *)pass;
@end

@implementation EgfxWKPendingAuth
- (void)completeWithOk:(BOOL)ok user:(NSString *)user pass:(NSString *)pass
{
	if (self.completed)
		return;
	self.completed = YES;
	void (^h)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable) = self.handler;
	self.handler = nil;
	if (!h)
		return;
	if (ok) {
		NSURLCredential *cred = [NSURLCredential credentialWithUser:(user ?: @"")
		                                                   password:(pass ?: @"")
		                                                persistence:NSURLCredentialPersistenceForSession];
		h(NSURLSessionAuthChallengeUseCredential, cred);
	} else {
		h(NSURLSessionAuthChallengeCancelAuthenticationChallenge, nil);
	}
}
@end

@interface EgfxWKPendingPerm : NSObject
@property (nonatomic, copy) void (^handler)(BOOL allow);
@property (nonatomic, assign) BOOL completed;
- (void)completeWithAllow:(BOOL)allow;
@end

@implementation EgfxWKPendingPerm
- (void)completeWithAllow:(BOOL)allow
{
	if (self.completed)
		return;
	self.completed = YES;
	void (^h)(BOOL) = self.handler;
	self.handler = nil;
	if (h)
		h(allow);
}
@end

@interface EgfxWKPendingFileChooser : NSObject
@property (nonatomic, copy) void (^handler)(NSArray<NSURL *> * _Nullable);
@property (nonatomic, assign) BOOL completed;
- (void)completeWithURLs:(NSArray<NSURL *> * _Nullable)urls;
@end

@implementation EgfxWKPendingFileChooser
- (void)completeWithURLs:(NSArray<NSURL *> * _Nullable)urls
{
	if (self.completed)
		return;
	self.completed = YES;
	void (^h)(NSArray<NSURL *> * _Nullable) = self.handler;
	self.handler = nil;
	if (h)
		h(urls);
}
@end

@interface EgfxWKDownloadItem : NSObject
@property (nonatomic, assign) int64_t dlId;
@property (nonatomic, strong) id download; /* WKDownload on macOS 11.3+ */
@property (nonatomic, copy) NSString *url;
@property (nonatomic, copy) NSString *filename;
@property (nonatomic, copy) NSString *path;
@property (nonatomic, assign) int64_t received;
@property (nonatomic, assign) int64_t total;
@property (nonatomic, assign) double lastEmitSec;
@property (nonatomic, assign) BOOL observingProgress;
@property (nonatomic, assign) BOOL canceled;
@end

@implementation EgfxWKDownloadItem
@end

/* Always-on-top floating NSPanel hosting W3C Document Picture-in-Picture. */
@interface EgfxWKDocPipController : NSObject <NSWindowDelegate, WKUIDelegate>
@property (nonatomic, assign) egfx_wv_t *owner;
@property (nonatomic, strong) NSPanel *panel;
@property (nonatomic, strong) WKWebView *pipWebView;
@property (nonatomic, assign) BOOL closing;
- (void)closeNow;
- (void)requestGracefulCloseAndFocusOpener:(BOOL)focusOpener;
- (void)onReturnToTab:(id)sender;
@end

/* Linked NSWindow popup preserving `window.opener' and shared session cookies
   for interactive OAuth / SSO / payment popups (e.g., Sign in with Google). */
@interface EgfxWKPopupController : NSObject <NSWindowDelegate, WKUIDelegate, WKNavigationDelegate>
@property (nonatomic, assign) egfx_wv_t *owner;
@property (nonatomic, strong) NSWindow *window;
@property (nonatomic, strong) WKWebView *popupWebView;
@property (nonatomic, assign) BOOL closing;
- (void)closeNow;
@end

/* -------------------------------------------------------------------------
   Core instance struct
   ------------------------------------------------------------------------- */

struct egfx_wv {
	egfx_wv_callbacks_t cbs;
	void               *cb_ctx;
	__strong EgfxWKWebView  *webview;
	__strong EgfxWKDelegate *delegate;
	__strong WKUserScript   *bootstrap_script;
	__strong EgfxWKDocPipController *doc_pip;
	__strong NSMutableArray<EgfxWKPopupController *> *popups;
	__strong EgfxInspectorSplitterView *inspector_splitter;
	__weak NSView           *parent_view;
	__strong NSMutableDictionary<NSNumber *, EgfxWKDownloadItem *>       *downloads;
	__strong NSMutableDictionary<NSNumber *, EgfxWKPendingDialog *>      *pending_dialogs;
	__strong NSMutableDictionary<NSNumber *, EgfxWKPendingAuth *>        *pending_auths;
	__strong NSMutableDictionary<NSNumber *, EgfxWKPendingPerm *>        *pending_perms;
	__strong NSMutableDictionary<NSNumber *, EgfxWKPendingFileChooser *> *pending_files;
	__strong NSURL          *deferred_url;
	__strong NSString       *last_nav_url;
	char                    *profile_dir;
	char                    *download_dir;
	egfx_wv_scheme_policy_t  scheme_policy;
	int64_t                  next_req_id;
	uint64_t                 rules_gen;
	double                   last_progress_emit_sec;
	int                      last_progress_pct;
	int                      cache_flush_pending;
	int                      doc_pip_w;
	int                      doc_pip_h;
	bool                     doc_pip_armed;
	bool                     doc_pip_disallow_return;
	bool                     has_nav_state;
	bool                     last_nav_loading;
	bool                     last_nav_can_back;
	bool                     last_nav_can_fwd;
	bool                     emacs_file_chooser;
	bool                     ephemeral;
	bool                     deferred_reload_origin;
	bool                     allow_web_focus;
	bool                     last_focused;
	bool                     muted;
	bool                     playing_audio;
	bool                     inspector_pending_detach;
	bool                     inspector_active;
	bool                     inspector_syncing;
	bool                     destroyed;
};

static NSMutableDictionary<NSString *, id> *g_macos_rule_cache = nil;

@implementation EgfxWKDocPipController

- (void)closeNow
{
	self.closing = YES;
	egfx_wv_t *wv = self.owner;
	self.owner = NULL;
	if (wv && wv->doc_pip == self)
		wv->doc_pip = nil;
	WKWebView *pv = self.pipWebView;
	self.pipWebView = nil;
	if (pv) {
		pv.UIDelegate = nil;
		[pv stopLoading];
		[pv removeFromSuperview];
	}
	NSPanel *p = self.panel;
	self.panel = nil;
	if (p) {
		p.delegate = nil;
		[p orderOut:nil];
		[p close];
	}
}

- (void)requestGracefulCloseAndFocusOpener:(BOOL)focusOpener
{
	if (self.closing)
		return;
	self.closing = YES;
	egfx_wv_t *wv = self.owner;
	if (focusOpener && wv && !wv->destroyed && wv->webview) {
		NSWindow *ow = ((NSView *) wv->webview).window;
		if (ow) {
			[ow makeKeyAndOrderFront:nil];
			[NSApp activateIgnoringOtherApps:YES];
		}
	}
	WKWebView *pv = self.pipWebView;
	if (!pv) {
		[self closeNow];
		return;
	}
	__weak EgfxWKDocPipController *weakSelf = self;
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t) (0.35 * NSEC_PER_SEC)),
	               dispatch_get_main_queue(), ^{
		EgfxWKDocPipController *strongSelf = weakSelf;
		if (strongSelf && strongSelf.panel)
			[strongSelf closeNow];
	});
	[pv evaluateJavaScript:
	 @"(function(){try{window.dispatchEvent(new PageTransitionEvent('pagehide',{persisted:false}));}catch(e){}try{window.close();}catch(e){}})();"
	     completionHandler:^(id result, NSError *err) {
		(void) result; (void) err;
		EgfxWKDocPipController *strongSelf = weakSelf;
		if (strongSelf && strongSelf.panel)
			[strongSelf closeNow];
	}];
}

- (void)onReturnToTab:(id)sender
{
	(void) sender;
	[self requestGracefulCloseAndFocusOpener:YES];
}

- (BOOL)windowShouldClose:(NSWindow *)sender
{
	(void) sender;
	[self requestGracefulCloseAndFocusOpener:NO];
	return NO;
}

- (void)webViewDidClose:(WKWebView *)webView
{
	(void) webView;
	[self closeNow];
}

@end

static WKWebView *
egfx_macos_open_linked_popup (egfx_wv_t *wv,
                              WKWebView *openerView,
                              WKWebViewConfiguration *configuration,
                              WKWindowFeatures *windowFeatures)
{
	if (!wv || wv->destroyed || !configuration)
		return nil;
	NSScreen *scr = (openerView && openerView.window && openerView.window.screen)
		? openerView.window.screen : [NSScreen mainScreen];
	NSRect vis = scr ? scr.visibleFrame : NSMakeRect(0, 0, 1280, 800);
	CGFloat pw = (windowFeatures && windowFeatures.width && [windowFeatures.width doubleValue] >= 200.0)
		? (CGFloat) [windowFeatures.width doubleValue] : 520.0;
	CGFloat ph = (windowFeatures && windowFeatures.height && [windowFeatures.height doubleValue] >= 200.0)
		? (CGFloat) [windowFeatures.height doubleValue] : 660.0;
	if (pw < 360.0) pw = 360.0;
	if (ph < 400.0) ph = 400.0;
	if (pw > vis.size.width - 48.0) pw = MAX(360.0, vis.size.width - 48.0);
	if (ph > vis.size.height - 48.0) ph = MAX(400.0, vis.size.height - 48.0);
	CGFloat px = NSMinX(vis) + floor((vis.size.width - pw) * 0.5);
	CGFloat py = NSMinY(vis) + floor((vis.size.height - ph) * 0.5);

	NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
		| NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable;
	NSWindow *win = [[NSWindow alloc] initWithContentRect:NSMakeRect(px, py, pw, ph)
	                                            styleMask:mask
	                                              backing:NSBackingStoreBuffered
	                                                defer:NO];
	win.releasedWhenClosed = NO;
	win.acceptsMouseMovedEvents = YES;
	win.minSize = NSMakeSize(320.0, 320.0);
	win.title = (openerView && openerView.URL.host && openerView.URL.host.length > 0)
		? openerView.URL.host : @"Sign in";

	EgfxWKPopupController *ctrl = [[EgfxWKPopupController alloc] init];
	ctrl.owner = wv;
	ctrl.window = win;

	WKWebView *popWV = [[WKWebView alloc] initWithFrame:win.contentView.bounds
	                                      configuration:configuration];
	popWV.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
	if (openerView && openerView.customUserAgent && openerView.customUserAgent.length > 0)
		popWV.customUserAgent = openerView.customUserAgent;
	popWV.UIDelegate = ctrl;
	popWV.navigationDelegate = ctrl;
	[win.contentView addSubview:popWV];
	ctrl.popupWebView = popWV;
	win.delegate = ctrl;
	if (!wv->popups)
		wv->popups = [[NSMutableArray alloc] init];
	[wv->popups addObject:ctrl];
	[win makeKeyAndOrderFront:nil];
	return popWV;
}

@implementation EgfxWKPopupController

- (void)closeNow
{
	if (self.closing)
		return;
	self.closing = YES;
	egfx_wv_t *wv = self.owner;
	self.owner = NULL;
	if (wv && wv->popups)
		[wv->popups removeObjectIdenticalTo:self];
	WKWebView *pv = self.popupWebView;
	self.popupWebView = nil;
	if (pv) {
		pv.UIDelegate = nil;
		pv.navigationDelegate = nil;
		[pv stopLoading];
		[pv removeFromSuperview];
	}
	NSWindow *w = self.window;
	self.window = nil;
	if (w) {
		w.delegate = nil;
		[w orderOut:nil];
		[w close];
	}
}

- (void)windowWillClose:(NSNotification *)notification
{
	(void) notification;
	[self closeNow];
}

- (void)webViewDidClose:(WKWebView *)webView
{
	(void) webView;
	[self closeNow];
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation
{
	(void) navigation;
	if (self.window) {
		NSString *t = webView.title;
		if (t && t.length > 0)
			self.window.title = t;
		else if (webView.URL.host && webView.URL.host.length > 0)
			self.window.title = webView.URL.host;
	}
}

- (WKWebView *)webView:(WKWebView *)webView
createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
   forNavigationAction:(WKNavigationAction *)navigationAction
        windowFeatures:(WKWindowFeatures *)windowFeatures
{
	egfx_wv_t *wv = self.owner;
	if (wv && !wv->destroyed)
		return egfx_macos_open_linked_popup(wv, webView, configuration, windowFeatures);
	if (navigationAction.request.URL)
		[webView loadRequest:navigationAction.request];
	return nil;
}

@end

static void
egfx_macos_apply_proxy (WKWebsiteDataStore *store, const char *proxy_str)
{
	if (!store)
		return;
	if (@available(macOS 14.0, *)) {
		if (![store respondsToSelector:@selector(setProxyConfigurations:)])
			return;
		if (!proxy_str || !proxy_str[0]) {
			if (store.proxyConfigurations && store.proxyConfigurations.count > 0)
				store.proxyConfigurations = nil;
			return;
		}
		if (strcmp(proxy_str, "direct") == 0) {
			store.proxyConfigurations = @[];
			return;
		}
		NSString *ns = [NSString stringWithUTF8String:proxy_str];
		NSURL *u = ns ? [NSURL URLWithString:ns] : nil;
		if (!u || !u.host || u.host.length == 0)
			return;
		NSString *scheme = [u.scheme lowercaseString] ?: @"http";
		BOOL is_socks = [scheme isEqualToString:@"socks5"] || [scheme isEqualToString:@"socks5h"];
		NSInteger port_val = u.port ? [u.port integerValue]
			: (is_socks ? 1080
			   : ([scheme isEqualToString:@"https"] ? 443 : 8080));
		char port_buf[16];
		snprintf(port_buf, sizeof port_buf, "%ld", (long) port_val);
		const char *host_c = [u.host UTF8String];
		if (!host_c || !host_c[0])
			return;
		nw_endpoint_t ep = nw_endpoint_create_host(host_c, port_buf);
		if (!ep)
			return;
		nw_proxy_config_t pc = nil;
		if (is_socks) {
			pc = nw_proxy_config_create_socksv5(ep);
		} else if ([scheme isEqualToString:@"https"]) {
			nw_protocol_options_t tls = nw_tls_create_options();
			pc = nw_proxy_config_create_http_connect(ep, tls);
		} else {
			pc = nw_proxy_config_create_http_connect(ep, nil);
		}
		if (pc) {
			if (u.user && u.user.length > 0) {
				nw_proxy_config_set_username_and_password(
					pc, [u.user UTF8String],
					u.password ? [u.password UTF8String] : "");
			}
			store.proxyConfigurations = @[ pc ];
		}
	}
}

static char *
egfx_nsstr_dup (NSString *s)
{
	const char *u = s ? [s UTF8String] : "";
	if (!u)
		u = "";
	size_t n = strlen(u);
	char *out = malloc(n + 1);
	if (out)
		memcpy(out, u, n + 1);
	return out;
}

static char *
egfx_cstr_dup (const char *s)
{
	if (!s)
		return NULL;
	size_t n = strlen(s) + 1;
	char *out = malloc(n);
	if (out)
		memcpy(out, s, n);
	return out;
}

static void
egfx_macos_restore_emacs_focus (NSView *view)
{
	if (!view || !view.window)
		return;
	NSWindow *win = view.window;
	NSResponder *target = win.contentView;
	id del = win.delegate;
	if ([del isKindOfClass:[NSView class]]
	    && [(NSView *) del isDescendantOf:win.contentView])
		target = (NSResponder *) del;
	[win makeFirstResponder:target];
}

static NSUUID *
egfx_uuid_from_profile (const char *profile_dir)
{
	uint64_t h1 = 14695981039346656037ULL;
	uint64_t h2 = 1099511628211ULL ^ 0x9e3779b97f4a7c15ULL;
	if (profile_dir) {
		size_t len = strlen(profile_dir);
		while (len > 1 && profile_dir[len - 1] == '/')
			len--;
		for (size_t i = 0; i < len; i++) {
			unsigned char ch = (unsigned char) profile_dir[i];
			h1 ^= (uint64_t) ch;
			h1 *= 1099511628211ULL;
			h2 ^= (uint64_t) (ch + 31u);
			h2 *= 1099511628211ULL;
		}
	}
	unsigned char bytes[16];
	for (int i = 0; i < 8; i++) {
		bytes[i]     = (unsigned char) ((h1 >> (i * 8)) & 0xffu);
		bytes[i + 8] = (unsigned char) ((h2 >> (i * 8)) & 0xffu);
	}
	bytes[6] = (unsigned char) ((bytes[6] & 0x0fu) | 0x50u); /* UUID v5 */
	bytes[8] = (unsigned char) ((bytes[8] & 0x3fu) | 0x80u); /* RFC 4122 */
	return [[NSUUID alloc] initWithUUIDBytes:bytes];
}

static void egfx_wv_sync_focus_state (egfx_wv_t *wv);
static void egfx_wv_emit_nav (egfx_wv_t *wv);
static void egfx_wv_emit_download (egfx_wv_t *wv, EgfxWKDownloadItem *item,
                                   const char *state, const char *err);

/* -------------------------------------------------------------------------
   EgfxWKWebView subclass: focus KVO + clipboard & Emacs-escape key routing
   ------------------------------------------------------------------------- */

@interface NSObject (EgfxHostWindowDelegate)
- (void)egfxHostReturnFocus;
- (void)egfxHostFocusLocationBar;
@end

@interface EgfxWKWebView : WKWebView
@property (nonatomic, assign) egfx_wv_t *owner;
@property (nonatomic, unsafe_unretained) NSWindow *observedWindow;
@property (nonatomic, assign) BOOL observingWindow;
@property (nonatomic, assign) BOOL applicationShortcuts;
- (BOOL)egfxIsFocusedInWindow;
- (BOOL)egfxInStandaloneHost;
- (BOOL)egfxInExternalFullscreen;
- (void)egfxDetachWindowObserver;
@end

/* -------------------------------------------------------------------------
   Native macOS WebKit Web Inspector (_WKInspector) helpers
   ------------------------------------------------------------------------- */

static NSMutableArray<NSValue *> *g_macos_inspector_wvs = nil;
static id g_macos_inspector_key_monitor = nil;

static id
egfx_macos_inspector (WKWebView *view)
{
	if (!view)
		return nil;
	SEL sel = NSSelectorFromString(@"_inspector");
	if (![view respondsToSelector:sel])
		return nil;
	@try {
		return ((id (*)(id, SEL)) objc_msgSend)(view, sel);
	} @catch (NSException *ex) {
		(void) ex;
		return nil;
	}
}

static BOOL
egfx_macos_inspector_bool (id insp, NSString *sel_name)
{
	if (!insp || !sel_name)
		return NO;
	SEL sel = NSSelectorFromString(sel_name);
	if (![insp respondsToSelector:sel])
		return NO;
	@try {
		return ((BOOL (*)(id, SEL)) objc_msgSend)(insp, sel);
	} @catch (NSException *ex) {
		(void) ex;
		return NO;
	}
}

static BOOL
egfx_macos_inspector_void (id insp, NSString *sel_name)
{
	if (!insp || !sel_name)
		return NO;
	SEL sel = NSSelectorFromString(sel_name);
	if (![insp respondsToSelector:sel])
		return NO;
	@try {
		((void (*)(id, SEL)) objc_msgSend)(insp, sel);
		return YES;
	} @catch (NSException *ex) {
		(void) ex;
		return NO;
	}
}

static NSView *
egfx_macos_inspector_view (id insp)
{
	if (!insp)
		return nil;
	SEL sel = NSSelectorFromString(@"inspectorWebView");
	if (![insp respondsToSelector:sel])
		return nil;
	@try {
		id v = ((id (*)(id, SEL)) objc_msgSend)(insp, sel);
		return [v isKindOfClass:[NSView class]] ? (NSView *) v : nil;
	} @catch (NSException *ex) {
		(void) ex;
		return nil;
	}
}

static NSView *
egfx_macos_inspector_attached_view (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return nil;
	id insp = egfx_macos_inspector(wv->webview);
	NSView *iv = egfx_macos_inspector_view(insp);
	if (iv && iv.superview == wv->parent_view)
		return iv;
	return nil;
}

static BOOL
egfx_macos_view_has_focus (NSView *view)
{
	if (!view || !view.window)
		return NO;
	NSResponder *fr = view.window.firstResponder;
	if (!fr)
		return NO;
	return fr == view
		|| ([fr isKindOfClass:[NSView class]]
		    && [(NSView *) fr isDescendantOf:view]);
}

static void
egfx_macos_sync_inspector_appearance (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return;
	id insp = egfx_macos_inspector(wv->webview);
	NSView *iv = egfx_macos_inspector_view(insp);
	if (!iv)
		return;
	NSWindow *iwin = iv.window;
	if (iwin && iwin != wv->webview.window) {
		if (!iwin.acceptsMouseMovedEvents)
			iwin.acceptsMouseMovedEvents = YES;
	}
	NSAppearance *app = wv->webview.appearance;
	if (!app && wv->webview.window)
		app = wv->webview.window.effectiveAppearance;
	if (app) {
		if (!iv.appearance || ![iv.appearance.name isEqualToString:app.name])
			iv.appearance = app;
		if (iwin && iwin != wv->webview.window) {
			if (!iwin.appearance || ![iwin.appearance.name isEqualToString:app.name])
				iwin.appearance = app;
		}
	}
}

/* Native draggable resize handle straddling the seam between WKWebView and
   an attached WKInspectorWKWebView (WebKit's built-in #docked-resizer is only
   3px inside the inspector edge with zero overlap onto the page side). */
static const CGFloat kEgfxInspectorSplitterThickness = 8.0;

@interface EgfxInspectorSplitterView : NSView
@property (nonatomic, assign) egfx_wv_t *owner;
@property (nonatomic, assign) BOOL horizontal; /* YES = left/right dock (vertical bar) */
@property (nonatomic, assign) BOOL onLeft;     /* YES = inspector on left of page */
@property (nonatomic, assign) BOOL hovered;
@property (nonatomic, assign) BOOL dragging;
@property (nonatomic, assign) BOOL cursorPushed;
@property (nonatomic, assign) NSPoint dragStartScreen;
@property (nonatomic, assign) CGFloat dragStartSize;
@property (nonatomic, assign) CGFloat lastAppliedSize;
@property (nonatomic, assign) double lastJsSyncSec;
@property (nonatomic, strong) NSTrackingArea *trackingArea;
- (void)egfxTeardown;
@end

static void egfx_macos_sync_splitter (egfx_wv_t *wv);
static void egfx_macos_apply_inspector_size (egfx_wv_t *wv, CGFloat target_size,
                                             BOOL horizontal, BOOL on_left,
                                             BOOL notify_webkit);

@implementation EgfxInspectorSplitterView

- (BOOL)isOpaque { return NO; }
- (BOOL)acceptsFirstResponder { return NO; }
- (BOOL)mouseDownCanMoveWindow { return NO; }
- (BOOL)acceptsFirstMouse:(NSEvent *)ev { (void) ev; return YES; }

- (NSCursor *)egfxResizeCursor
{
	return self.horizontal ? [NSCursor resizeLeftRightCursor] : [NSCursor resizeUpDownCursor];
}

- (void)egfxTeardown
{
	if (self.cursorPushed) {
		[NSCursor pop];
		self.cursorPushed = NO;
	}
	self.dragging = NO;
	self.hovered = NO;
	self.owner = NULL;
	if (self.trackingArea) {
		[self removeTrackingArea:self.trackingArea];
		self.trackingArea = nil;
	}
	[self removeFromSuperview];
}

- (void)updateTrackingAreas
{
	[super updateTrackingAreas];
	if (self.trackingArea) {
		[self removeTrackingArea:self.trackingArea];
		self.trackingArea = nil;
	}
	NSTrackingAreaOptions opts =
		NSTrackingMouseEnteredAndExited
		| NSTrackingCursorUpdate
		| NSTrackingActiveInActiveApp
		| NSTrackingInVisibleRect;
	self.trackingArea = [[NSTrackingArea alloc] initWithRect:NSZeroRect
	                                                 options:opts
	                                                   owner:self
	                                                userInfo:nil];
	[self addTrackingArea:self.trackingArea];
}

- (void)resetCursorRects
{
	[super resetCursorRects];
	[self addCursorRect:self.bounds cursor:[self egfxResizeCursor]];
}

- (void)cursorUpdate:(NSEvent *)ev
{
	(void) ev;
	[[self egfxResizeCursor] set];
}

- (void)mouseEntered:(NSEvent *)ev
{
	(void) ev;
	self.hovered = YES;
	[[self egfxResizeCursor] set];
	[self setNeedsDisplay:YES];
}

- (void)mouseExited:(NSEvent *)ev
{
	(void) ev;
	self.hovered = NO;
	if (!self.dragging)
		[[NSCursor arrowCursor] set];
	[self setNeedsDisplay:YES];
}

- (void)drawRect:(NSRect)dirtyRect
{
	(void) dirtyRect;
	NSRect b = self.bounds;
	NSColor *stroke = nil;
	CGFloat thick = 1.0;
	if (self.dragging) {
		stroke = [[NSColor controlAccentColor] colorWithAlphaComponent:0.85];
		thick = 3.0;
	} else if (self.hovered) {
		stroke = [[NSColor controlAccentColor] colorWithAlphaComponent:0.50];
		thick = 3.0;
	} else {
		stroke = [[NSColor separatorColor] colorWithAlphaComponent:0.35];
		thick = 1.0;
	}
	[stroke setFill];
	if (self.horizontal) {
		CGFloat x = floor((b.size.width - thick) * 0.5);
		NSRectFillUsingOperation(NSMakeRect(x, 0.0, thick, b.size.height),
		                         NSCompositingOperationSourceOver);
	} else {
		CGFloat y = floor((b.size.height - thick) * 0.5);
		NSRectFillUsingOperation(NSMakeRect(0.0, y, b.size.width, thick),
		                         NSCompositingOperationSourceOver);
	}
}

- (void)mouseDown:(NSEvent *)ev
{
	(void) ev;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return;
	NSView *iv = egfx_macos_inspector_attached_view(wv);
	if (!iv)
		return;
	self.dragging = YES;
	self.dragStartScreen = [NSEvent mouseLocation];
	self.dragStartSize = self.horizontal ? iv.frame.size.width : iv.frame.size.height;
	self.lastAppliedSize = self.dragStartSize;
	self.lastJsSyncSec = 0.0;
	[[self egfxResizeCursor] push];
	self.cursorPushed = YES;
	[self setNeedsDisplay:YES];
}

- (void)mouseDragged:(NSEvent *)ev
{
	(void) ev;
	egfx_wv_t *wv = self.owner;
	if (!self.dragging || !wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return;
	NSPoint cur = [NSEvent mouseLocation];
	CGFloat next_size;
	if (self.horizontal) {
		CGFloat dx = cur.x - self.dragStartScreen.x;
		next_size = self.onLeft ? (self.dragStartSize + dx) : (self.dragStartSize - dx);
	} else {
		CGFloat dy = cur.y - self.dragStartScreen.y;
		next_size = self.dragStartSize + dy;
	}
	double now = egfx_wv_now_sec();
	BOOL sync_js = (now - self.lastJsSyncSec >= 0.06);
	if (sync_js)
		self.lastJsSyncSec = now;
	egfx_macos_apply_inspector_size(wv, next_size, self.horizontal, self.onLeft, sync_js);
}

- (void)mouseUp:(NSEvent *)ev
{
	(void) ev;
	if (!self.dragging)
		return;
	self.dragging = NO;
	if (self.cursorPushed) {
		[NSCursor pop];
		self.cursorPushed = NO;
	}
	egfx_wv_t *wv = self.owner;
	if (wv && !wv->destroyed && wv->webview && wv->parent_view) {
		egfx_macos_apply_inspector_size(wv, self.lastAppliedSize,
		                                self.horizontal, self.onLeft, YES);
		__weak EgfxInspectorSplitterView *weakSelf = self;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t) (80 * NSEC_PER_MSEC)),
		               dispatch_get_main_queue(), ^{
			EgfxInspectorSplitterView *strongSelf = weakSelf;
			egfx_wv_t *live = strongSelf ? strongSelf.owner : NULL;
			if (live && !live->destroyed)
				egfx_macos_sync_splitter(live);
		});
	}
	[self setNeedsDisplay:YES];
}

@end

static void
egfx_macos_inspector_orientation (NSRect b, NSRect wf, NSRect rf,
                                  BOOL *out_horizontal, BOOL *out_on_left)
{
	BOOL horiz = (rf.size.width < b.size.width - 2.0
	              && rf.size.height >= b.size.height * 0.5)
		|| (wf.size.width < b.size.width - 2.0
		    && wf.origin.y < 1.0 && rf.origin.y < 1.0);
	BOOL left = horiz && (wf.origin.x > rf.origin.x + 1.0);
	if (out_horizontal) *out_horizontal = horiz;
	if (out_on_left) *out_on_left = left;
}

static void
egfx_macos_apply_inspector_size (egfx_wv_t *wv, CGFloat target_size,
                                 BOOL horizontal, BOOL on_left,
                                 BOOL notify_webkit)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return;
	NSView *parent = wv->parent_view;
	NSView *iv = egfx_macos_inspector_attached_view(wv);
	if (!iv)
		return;
	NSRect b = parent.bounds;
	if (b.size.width < 1.0 || b.size.height < 1.0)
		return;
	CGFloat t = kEgfxInspectorSplitterThickness;
	wv->inspector_syncing = true;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	CGFloat clamped = target_size;
	if (horizontal) {
		/* Match WebKit's attached minimum (500pt) while staying usable in narrow splits. */
		CGFloat min_insp = fmin(500.0, floor(b.size.width * 0.65));
		CGFloat min_page = fmin(200.0, floor(b.size.width * 0.25));
		CGFloat max_insp = fmax(min_insp, b.size.width - min_page);
		if (clamped < min_insp) clamped = min_insp;
		if (clamped > max_insp) clamped = max_insp;
		clamped = floor(clamped);
		CGFloat ww = b.size.width - clamped;
		iv.frame = on_left
			? NSMakeRect(0.0, 0.0, clamped, b.size.height)
			: NSMakeRect(ww, 0.0, clamped, b.size.height);
		wv->webview.frame = on_left
			? NSMakeRect(clamped, 0.0, ww, b.size.height)
			: NSMakeRect(0.0, 0.0, ww, b.size.height);
		if (wv->inspector_splitter) {
			CGFloat seam_x = on_left ? clamped : ww;
			wv->inspector_splitter.frame =
				NSMakeRect(round(seam_x - t * 0.5), 0.0, t, b.size.height);
		}
	} else {
		CGFloat min_insp = fmin(250.0, floor(b.size.height * 0.65));
		CGFloat min_page = fmin(140.0, floor(b.size.height * 0.25));
		CGFloat max_insp = fmax(min_insp, b.size.height - min_page);
		if (clamped < min_insp) clamped = min_insp;
		if (clamped > max_insp) clamped = max_insp;
		clamped = floor(clamped);
		CGFloat wh = b.size.height - clamped;
		iv.frame = NSMakeRect(0.0, 0.0, b.size.width, clamped);
		wv->webview.frame = NSMakeRect(0.0, clamped, b.size.width, wh);
		if (wv->inspector_splitter) {
			wv->inspector_splitter.frame =
				NSMakeRect(0.0, round(clamped - t * 0.5), b.size.width, t);
		}
	}
	[CATransaction commit];
	wv->inspector_syncing = false;
	if (wv->inspector_splitter)
		wv->inspector_splitter.lastAppliedSize = clamped;
	if (notify_webkit && [iv isKindOfClass:[WKWebView class]]) {
		NSString *js = [NSString stringWithFormat:
			@"if(window.InspectorFrontendHost)InspectorFrontendHost.%@(%.0f);",
			horizontal ? @"setAttachedWindowWidth" : @"setAttachedWindowHeight",
			clamped];
		[(WKWebView *) iv evaluateJavaScript:js completionHandler:nil];
	}
}

static void
egfx_macos_sync_splitter (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return;
	if (wv->inspector_splitter && wv->inspector_splitter.dragging)
		return;
	NSView *parent = wv->parent_view;
	NSView *iv = egfx_macos_inspector_attached_view(wv);
	if (!iv) {
		if (wv->inspector_splitter) {
			[wv->inspector_splitter egfxTeardown];
			wv->inspector_splitter = nil;
		}
		return;
	}
	NSRect b = parent.bounds;
	if (b.size.width < 1.0 || b.size.height < 1.0)
		return;
	BOOL horiz = NO, on_left = NO;
	egfx_macos_inspector_orientation(b, wv->webview.frame, iv.frame, &horiz, &on_left);
	EgfxInspectorSplitterView *sp = wv->inspector_splitter;
	if (!sp) {
		sp = [[EgfxInspectorSplitterView alloc] initWithFrame:NSZeroRect];
		sp.owner = wv;
		wv->inspector_splitter = sp;
	}
	BOOL orient_changed = (sp.horizontal != horiz || sp.onLeft != on_left);
	sp.horizontal = horiz;
	sp.onLeft = on_left;
	CGFloat t = kEgfxInspectorSplitterThickness;
	NSRect next_sp;
	if (horiz) {
		CGFloat seam_x = on_left ? NSMaxX(iv.frame) : iv.frame.origin.x;
		next_sp = NSMakeRect(round(seam_x - t * 0.5), 0.0, t, b.size.height);
	} else {
		CGFloat seam_y = NSMaxY(iv.frame);
		next_sp = NSMakeRect(0.0, round(seam_y - t * 0.5), b.size.width, t);
	}
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	if (sp.superview != parent) {
		[sp removeFromSuperview];
		[parent addSubview:sp positioned:NSWindowAbove relativeTo:nil];
	} else if (parent.subviews.lastObject != sp) {
		[parent addSubview:sp positioned:NSWindowAbove relativeTo:nil];
	}
	if (!NSEqualRects(sp.frame, next_sp))
		sp.frame = next_sp;
	[CATransaction commit];
	if (orient_changed) {
		if (sp.window)
			[sp.window invalidateCursorRectsForView:sp];
		[sp setNeedsDisplay:YES];
	}
}

static void
egfx_macos_sync_layout (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->parent_view)
		return;
	if (wv->inspector_splitter && wv->inspector_splitter.dragging)
		return;
	NSView *parent = wv->parent_view;
	NSRect b = parent.bounds;
	if (b.size.width < 1.0 || b.size.height < 1.0)
		return;
	NSView *iv = egfx_macos_inspector_attached_view(wv);
	wv->inspector_syncing = true;
	[CATransaction begin];
	[CATransaction setDisableActions:YES];
	if (!iv) {
		if (!NSEqualRects(wv->webview.frame, b))
			wv->webview.frame = b;
	} else {
		NSRect wf = wv->webview.frame;
		NSRect rf = iv.frame;
		BOOL horizontal = NO, on_left = NO;
		egfx_macos_inspector_orientation(b, wf, rf, &horizontal, &on_left);
		if (horizontal) {
			CGFloat min_page = fmin(120.0, b.size.width * 0.35);
			CGFloat min_insp = fmin(240.0, b.size.width * 0.5);
			CGFloat iw = rf.size.width;
			if (iw < min_insp) iw = min_insp;
			if (iw > b.size.width - min_page) iw = fmax(0.0, b.size.width - min_page);
			iw = floor(iw);
			CGFloat ww = b.size.width - iw;
			NSRect next_iv = on_left
				? NSMakeRect(0.0, 0.0, iw, b.size.height)
				: NSMakeRect(ww, 0.0, iw, b.size.height);
			NSRect next_wv = on_left
				? NSMakeRect(iw, 0.0, ww, b.size.height)
				: NSMakeRect(0.0, 0.0, ww, b.size.height);
			if (!NSEqualRects(iv.frame, next_iv))
				iv.frame = next_iv;
			if (!NSEqualRects(wv->webview.frame, next_wv))
				wv->webview.frame = next_wv;
		} else {
			CGFloat min_page = fmin(120.0, b.size.height * 0.35);
			CGFloat min_insp = fmin(160.0, b.size.height * 0.5);
			CGFloat ih = rf.size.height;
			if (ih < min_insp) ih = min_insp;
			if (ih > b.size.height - min_page) ih = fmax(0.0, b.size.height - min_page);
			ih = floor(ih);
			CGFloat wh = b.size.height - ih;
			NSRect next_iv = NSMakeRect(0.0, 0.0, b.size.width, ih);
			NSRect next_wv = NSMakeRect(0.0, ih, b.size.width, wh);
			if (!NSEqualRects(iv.frame, next_iv))
				iv.frame = next_iv;
			if (!NSEqualRects(wv->webview.frame, next_wv))
				wv->webview.frame = next_wv;
		}
	}
	[CATransaction commit];
	wv->inspector_syncing = false;
	egfx_macos_sync_splitter(wv);
}

static void egfx_macos_inspector_unregister (egfx_wv_t *wv);

static void
egfx_macos_close_inspector (egfx_wv_t *wv)
{
	if (!wv || !wv->webview)
		return;
	wv->inspector_pending_detach = false;
	id insp = egfx_macos_inspector(wv->webview);
	NSView *iv = egfx_macos_inspector_view(insp);
	BOOL attached = (iv && wv->parent_view && iv.superview == wv->parent_view);
	if (attached && egfx_macos_view_has_focus(iv))
		egfx_macos_restore_emacs_focus(wv->parent_view);
	if (wv->inspector_splitter) {
		[wv->inspector_splitter egfxTeardown];
		wv->inspector_splitter = nil;
	}
	if (insp)
		egfx_macos_inspector_void(insp, @"close");
	egfx_macos_inspector_unregister(wv);
}

static NSEvent *
egfx_macos_handle_inspector_keydown (NSEvent *ev)
{
	if (!ev || !g_macos_inspector_wvs || g_macos_inspector_wvs.count == 0)
		return ev;
	NSWindow *win = ev.window;
	NSResponder *fr = win ? win.firstResponder : nil;
	if (!fr)
		return ev;

	egfx_wv_t *matched = NULL;
	NSView *matched_iv = nil;
	for (NSValue *val in [g_macos_inspector_wvs copy]) {
		egfx_wv_t *cand = (egfx_wv_t *) [val pointerValue];
		if (!cand || cand->destroyed || !cand->webview)
			continue;
		NSView *iv = egfx_macos_inspector_view(egfx_macos_inspector(cand->webview));
		if (iv && iv.window == win
		    && (fr == iv
		        || ([fr isKindOfClass:[NSView class]]
		            && [(NSView *) fr isDescendantOf:iv]))) {
			matched = cand;
			matched_iv = iv;
			break;
		}
	}
	if (!matched || !matched_iv)
		return ev;

	BOOL has_marked = NO;
	if ([fr conformsToProtocol:@protocol(NSTextInputClient)]) {
		if ([(id<NSTextInputClient>) fr hasMarkedText])
			has_marked = YES;
	}
	NSEventModifierFlags mods = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
	BOOL has_cmd = (mods & NSEventModifierFlagCommand) != 0;
	BOOL has_ctrl = (mods & NSEventModifierFlagControl) != 0;
	BOOL has_opt = (mods & NSEventModifierFlagOption) != 0;
	BOOL has_shift = (mods & NSEventModifierFlagShift) != 0;
	NSString *ch = [ev.charactersIgnoringModifiers lowercaseString];
	BOOL attached = (matched->parent_view && matched_iv.superview == matched->parent_view);

	/* Route standard macOS editing chords to WKInspectorWKWebView even though
	   Emacs owns the top-level macOS menu bar. */
	if (has_cmd && !has_ctrl && !has_opt) {
		SEL act = NULL;
		if ([ch isEqualToString:@"c"] && !has_shift)
			act = @selector(copy:);
		else if ([ch isEqualToString:@"v"] && !has_shift)
			act = @selector(paste:);
		else if ([ch isEqualToString:@"x"] && !has_shift)
			act = @selector(cut:);
		else if ([ch isEqualToString:@"a"] && !has_shift)
			act = @selector(selectAll:);
		else if ([ch isEqualToString:@"z"] && !has_shift)
			act = @selector(undo:);
		else if ([ch isEqualToString:@"z"] && has_shift)
			act = @selector(redo:);
		if (act && [NSApp sendAction:act to:nil from:matched_iv])
			return nil;
	}

	/* Unmodified F12 closes Web Inspector from inside the inspector itself. */
	if (ev.keyCode == 111 && !has_cmd && !has_ctrl && !has_opt && !has_shift
	    && !has_marked) {
		egfx_macos_close_inspector(matched);
		return nil;
	}

	/* Inside a docked inspector, Ctrl+g returns focus to Emacs (leaving Esc
	   available for Web Inspector's built-in split console drawer). */
	if (attached && has_ctrl && !has_cmd && !has_opt && [ch isEqualToString:@"g"]) {
		if (has_marked && [fr isKindOfClass:[NSView class]]
		    && [(NSView *) fr inputContext])
			[[(NSView *) fr inputContext] discardMarkedText];
		egfx_macos_restore_emacs_focus(matched->parent_view ?: matched->webview);
		return nil;
	}

	/* Forward core Emacs chords (C-x, M-x, C-TAB) out of a docked inspector. */
	if (attached && !has_marked) {
		BOOL emacs_chord =
			(!has_cmd && has_ctrl && !has_opt && ([ch isEqualToString:@"x"] || ev.keyCode == 48))
			|| (!has_cmd && !has_ctrl && has_opt && [ch isEqualToString:@"x"]);
		if (emacs_chord) {
			egfx_macos_restore_emacs_focus(matched->parent_view ?: matched->webview);
			if (win && win.firstResponder
			    && [win.firstResponder respondsToSelector:@selector(keyDown:)]) {
				[win.firstResponder keyDown:ev];
				return nil;
			}
		}
	}

	return ev;
}

static void
egfx_macos_inspector_register (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || wv->inspector_active)
		return;
	if (!g_macos_inspector_wvs)
		g_macos_inspector_wvs = [[NSMutableArray alloc] init];
	[g_macos_inspector_wvs addObject:[NSValue valueWithPointer:wv]];
	wv->inspector_active = true;
	if (!g_macos_inspector_key_monitor) {
		g_macos_inspector_key_monitor = [NSEvent
			addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown
			                             handler:^NSEvent *(NSEvent *ev) {
				return egfx_macos_handle_inspector_keydown(ev);
			}];
	}
}

static void
egfx_macos_inspector_unregister (egfx_wv_t *wv)
{
	if (!wv || !wv->inspector_active)
		return;
	wv->inspector_active = false;
	if (g_macos_inspector_wvs) {
		for (NSInteger i = (NSInteger) g_macos_inspector_wvs.count - 1; i >= 0; i--) {
			if ([g_macos_inspector_wvs[(NSUInteger) i] pointerValue] == wv)
				[g_macos_inspector_wvs removeObjectAtIndex:(NSUInteger) i];
		}
		if (g_macos_inspector_wvs.count == 0 && g_macos_inspector_key_monitor) {
			[NSEvent removeMonitor:g_macos_inspector_key_monitor];
			g_macos_inspector_key_monitor = nil;
		}
	}
}

static void
egfx_wv_emit_nav (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->cbs.on_nav_changed)
		return;
	WKWebView *v = wv->webview;
	NSString *url_ns = v.URL.absoluteString ?: @"";
	bool loading = v.isLoading ? true : false;
	double progress = (double) v.estimatedProgress;
	bool can_back = v.canGoBack ? true : false;
	bool can_fwd = v.canGoForward ? true : false;
	int pct = (int) (progress * 100.0 + 0.5);
	if (pct < 0)
		pct = 0;
	if (pct > 100)
		pct = 100;

	bool state_changed = !wv->has_nav_state
	                     || loading != wv->last_nav_loading
	                     || can_back != wv->last_nav_can_back
	                     || can_fwd != wv->last_nav_can_fwd
	                     || !wv->last_nav_url
	                     || ![url_ns isEqualToString:wv->last_nav_url];
	double now = egfx_wv_now_sec();
	if (!state_changed) {
		if (pct == wv->last_progress_pct)
			return;
		if (progress < 0.999
		    && (now - wv->last_progress_emit_sec) < EGFX_WV_NAV_PROGRESS_INTERVAL_SEC)
			return;
	}
	wv->has_nav_state = true;
	wv->last_nav_url = [url_ns copy];
	wv->last_nav_loading = loading;
	wv->last_nav_can_back = can_back;
	wv->last_nav_can_fwd = can_fwd;
	wv->last_progress_pct = pct;
	wv->last_progress_emit_sec = now;

	const char *url = [url_ns UTF8String];
	wv->cbs.on_nav_changed(
		wv->cb_ctx,
		url ? url : "",
		loading,
		progress,
		can_back,
		can_fwd);
}

static void
egfx_wv_emit_download (egfx_wv_t *wv, EgfxWKDownloadItem *item,
                       const char *state, const char *err)
{
	if (!wv || wv->destroyed || !item || !wv->cbs.on_download)
		return;
	const char *u = item.url ? [item.url UTF8String] : "";
	const char *fn = item.filename ? [item.filename UTF8String] : "";
	const char *p = item.path ? [item.path UTF8String] : "";
	wv->cbs.on_download(wv->cb_ctx, item.dlId, state,
	                    u ? u : "", fn ? fn : "", p ? p : "",
	                    item.received, item.total, err ? err : "");
}

static void
egfx_wv_sync_focus_state (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return;
	NSWindow *win = wv->webview.window;
	NSResponder *fr = win ? win.firstResponder : nil;
	bool focused = false;
	if (fr) {
		if (fr == wv->webview)
			focused = true;
		else if ([fr isKindOfClass:[NSView class]]
		         && [(NSView *) fr isDescendantOf:wv->webview])
			focused = true;
	}
	/* Reject programmatic focus hijacks (<input autofocus> / JS el.focus())
	   while Emacs owns keyboard mode (`allow_web_focus == false'), except when
	   hosted inside standalone `egfx-browser-host' or external fullscreen. */
	if ([wv->webview egfxInStandaloneHost])
		wv->allow_web_focus = true;
	if (focused && !wv->allow_web_focus) {
		if ([wv->webview egfxInExternalFullscreen]) {
			wv->allow_web_focus = true;
		} else {
			NSEvent *cev = [NSApp currentEvent];
			BOOL user_click = cev && cev.window == win
			                  && (cev.type == NSEventTypeLeftMouseDown
			                      || cev.type == NSEventTypeRightMouseDown
			                      || cev.type == NSEventTypeOtherMouseDown)
			                  && NSPointInRect(
			                         [wv->webview convertPoint:cev.locationInWindow
			                                          fromView:nil],
			                         wv->webview.bounds);
			if (user_click) {
				wv->allow_web_focus = true;
			} else {
				EgfxWKWebView *view = wv->webview;
				dispatch_async(dispatch_get_main_queue(), ^{
					egfx_wv_t *live = view.owner;
					if (live && !live->destroyed && !live->allow_web_focus
					    && ![view egfxInExternalFullscreen]
					    && [view egfxIsFocusedInWindow]) {
						egfx_macos_restore_emacs_focus(view);
					}
				});
				return;
			}
		}
	}
	if (!focused && ![wv->webview egfxInStandaloneHost])
		wv->allow_web_focus = false;
	if (focused != wv->last_focused) {
		wv->last_focused = focused;
		if (wv->cbs.on_focus_changed)
			wv->cbs.on_focus_changed(wv->cb_ctx, focused);
	}
}

static BOOL
egfx_macos_host_shortcut (NSString *character, unsigned short key_code,
                          NSEventModifierFlags mod, BOOL application_shortcuts)
{
	BOOL cmd = (mod & NSEventModifierFlagCommand) != 0;
	BOOL opt = (mod & NSEventModifierFlagOption) != 0;
	BOOL ctrl = (mod & NSEventModifierFlagControl) != 0;
	BOOL shift = (mod & NSEventModifierFlagShift) != 0;
	NSString *ch = [character lowercaseString];
	BOOL forward = NO;

	if (cmd && !opt && !ctrl) {
		BOOL arrow = key_code >= 123 && key_code <= 126;
		forward = (!shift && arrow)
			|| [ch isEqualToString:@"w"]
			|| [ch isEqualToString:@"t"]
			|| [ch isEqualToString:@"l"];
		if (application_shortcuts) {
			/* Noema owns brackets, completion digits, find, reference,
			   formatting, export and zoom. Window commands go to Emacs. */
			forward |= [ch isEqualToString:@"q"] || [ch isEqualToString:@"o"];
		} else if (ch.length == 1) {
			forward |= [@"0123456789bdfgpr[]{}=+-「」【】［］〔〕"
				rangeOfString:ch].location != NSNotFound;
		}
	} else if (!application_shortcuts && cmd && opt && !ctrl && !shift) {
		forward = [ch isEqualToString:@"b"];
	} else if (ctrl && !cmd && !opt) {
		forward = !shift && [ch isEqualToString:@"x"];
		if (!application_shortcuts)
			forward |= key_code == 48
				|| (!shift && [@[@"s", @"r"] containsObject:ch]);
	} else if (!application_shortcuts && opt && !ctrl && !cmd && !shift) {
		forward = [ch isEqualToString:@"x"];
	}
	return forward;
}

@implementation EgfxWKWebView

- (BOOL)acceptsFirstResponder
{
	if (!self.owner || self.owner->destroyed)
		return NO;
	if (self.owner->allow_web_focus || [self egfxInStandaloneHost]) {
		self.owner->allow_web_focus = true;
		return [super acceptsFirstResponder];
	}
	NSEvent *cev = [NSApp currentEvent];
	if (cev && cev.window == self.window
	    && (cev.type == NSEventTypeLeftMouseDown
	        || cev.type == NSEventTypeRightMouseDown
	        || cev.type == NSEventTypeOtherMouseDown)
	    && NSPointInRect([self convertPoint:cev.locationInWindow fromView:nil],
	                     self.bounds)) {
		self.owner->allow_web_focus = true;
		return [super acceptsFirstResponder];
	}
	return NO;
}

- (NSView *)hitTest:(NSPoint)point
{
	NSView *hit = [super hitTest:point];
	if (hit && self.owner && !self.owner->destroyed) {
		NSEvent *cev = [NSApp currentEvent];
		if (cev && cev.window == self.window
		    && (cev.type == NSEventTypeLeftMouseDown
		        || cev.type == NSEventTypeRightMouseDown
		        || cev.type == NSEventTypeOtherMouseDown)) {
			self.owner->allow_web_focus = true;
		}
	}
	return hit;
}

- (BOOL)egfxIsFocusedInWindow
{
	NSWindow *win = self.window;
	if (!win)
		return NO;
	NSResponder *fr = win.firstResponder;
	if (!fr)
		return NO;
	return fr == self
		|| ([fr isKindOfClass:[NSView class]]
		    && [(NSView *) fr isDescendantOf:self]);
}

- (BOOL)egfxHasMarkedText
{
	NSResponder *fr = self.window ? self.window.firstResponder : nil;
	if (fr && [fr conformsToProtocol:@protocol(NSTextInputClient)]) {
		if ([(id<NSTextInputClient>) fr hasMarkedText])
			return YES;
	}
	return NO;
}

- (BOOL)egfxInStandaloneHost
{
	NSWindow *win = self.window;
	return win && win.delegate
		&& [win.delegate respondsToSelector:@selector(egfxHostReturnFocus)];
}

- (BOOL)egfxInExternalFullscreen
{
	NSWindow *win = self.window;
	if (!win || !self.owner || !self.owner->parent_view)
		return NO;
	NSWindow *hostWin = self.owner->parent_view.window;
	return (hostWin != nil && win != hostWin);
}

- (void)egfxDetachWindowObserver
{
	if (self.observingWindow && self.observedWindow) {
		NSWindow *win = self.observedWindow;
		[[NSNotificationCenter defaultCenter] removeObserver:self
		                                                name:NSWindowWillCloseNotification
		                                              object:win];
		@try {
			[win removeObserver:self
			         forKeyPath:@"firstResponder"
			            context:kEgfxWvKVOContext];
		} @catch (NSException *ex) {
			(void) ex;
		}
	}
	self.observingWindow = NO;
	self.observedWindow = nil;
}

- (void)egfxWindowWillClose:(NSNotification *)note
{
	(void) note;
	[self egfxDetachWindowObserver];
}

- (void)dealloc
{
	[self egfxDetachWindowObserver];
}

- (void)viewWillMoveToWindow:(NSWindow *)newWindow
{
	[self egfxDetachWindowObserver];
	[super viewWillMoveToWindow:newWindow];
}

- (void)viewDidMoveToWindow
{
	[super viewDidMoveToWindow];
	NSWindow *win = self.window;
	if (win && self.owner && !self.owner->destroyed) {
		[win addObserver:self
		      forKeyPath:@"firstResponder"
		         options:NSKeyValueObservingOptionNew
		         context:kEgfxWvKVOContext];
		[[NSNotificationCenter defaultCenter] addObserver:self
		                                         selector:@selector(egfxWindowWillClose:)
		                                             name:NSWindowWillCloseNotification
		                                           object:win];
		self.observedWindow = win;
		self.observingWindow = YES;
	}
	if (self.owner)
		egfx_wv_sync_focus_state(self.owner);
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context
{
	if (context == kEgfxWvKVOContext) {
		if ([keyPath isEqualToString:@"firstResponder"] && self.owner) {
			egfx_wv_sync_focus_state(self.owner);
		}
		return;
	}
	[super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
}

- (BOOL)egfxHandleEscapeKey:(NSEvent *)ev
{
	if (![self egfxIsFocusedInWindow])
		return NO;
	if ([self egfxInExternalFullscreen])
		return NO;
	NSEventModifierFlags mods = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
	BOOL has_cmd = (mods & NSEventModifierFlagCommand) != 0;
	BOOL has_ctrl = (mods & NSEventModifierFlagControl) != 0;
	BOOL has_opt = (mods & NSEventModifierFlagOption) != 0;
	BOOL has_shift = (mods & NSEventModifierFlagShift) != 0;

	NSString *ch = [ev.charactersIgnoringModifiers lowercaseString];
	BOOL quit = has_ctrl && !has_cmd && !has_opt && [ch isEqualToString:@"g"];
	BOOL return_to_emacs = ![self egfxInStandaloneHost] && has_cmd
		&& !has_ctrl && !has_opt && !has_shift && [ch isEqualToString:@"."];
	/* Embedded Emacs uses Cmd+. to leave WebKit. Ctrl+g also works in the standalone host. */
	if (quit || return_to_emacs) {
		if ([self egfxHasMarkedText]) {
			NSResponder *fr = self.window ? self.window.firstResponder : nil;
			if ([fr isKindOfClass:[NSView class]] && [(NSView *) fr inputContext])
				[[(NSView *) fr inputContext] discardMarkedText];
			else if ([self inputContext])
				[[self inputContext] discardMarkedText];
		}
		[self evaluateJavaScript:[NSString stringWithUTF8String:egfx_wv_escape_active_js(false)]
		       completionHandler:nil];
		if ([self egfxInStandaloneHost]) {
			[(id) self.window.delegate egfxHostReturnFocus];
		} else {
			if (self.owner)
				self.owner->allow_web_focus = false;
			egfx_macos_restore_emacs_focus(self);
		}
		return YES;
	}

	/* A page embedded in Emacs receives Escape as a real WebKit key event. */
	if ([self egfxInStandaloneHost] && ev.keyCode == 53
	    && !has_cmd && !has_ctrl && !has_opt && !has_shift
	    && ![self egfxHasMarkedText]) {
		NSWindow *hostWin = self.window;
		[self evaluateJavaScript:
		 @"(function(){var a=document.activeElement;"
		  "var ed=!!(a&&(a.tagName==='INPUT'||a.tagName==='TEXTAREA'||a.tagName==='SELECT'||a.isContentEditable));"
		  "var dlg=!!document.querySelector('dialog[open],[role=\"dialog\"][aria-modal=\"true\"]');"
		  "if(window.__egfxBridge&&window.__egfxBridge.escapeActive)window.__egfxBridge.escapeActive(true);"
		  "else if(ed&&a.blur)a.blur();"
		  "return (ed||dlg)?'1':'0';})()"
		       completionHandler:^(id res, NSError *err) {
			(void) err;
			if (![res isKindOfClass:[NSString class]]
			    || ![(NSString *) res isEqualToString:@"1"]) {
				if (hostWin && hostWin.delegate
				    && [hostWin.delegate respondsToSelector:@selector(egfxHostReturnFocus)]) {
					[(id) hostWin.delegate egfxHostReturnFocus];
				}
			}
		}];
		return YES;
	}
	return NO;
}

- (BOOL)egfxForwardHostKey:(NSEvent *)ev
{
	if ([self egfxInStandaloneHost] || [self egfxInExternalFullscreen]
	    || [self egfxHasMarkedText])
		return NO;
	if (!egfx_macos_host_shortcut(ev.charactersIgnoringModifiers, ev.keyCode,
	                              ev.modifierFlags, self.applicationShortcuts))
		return NO;

	NSWindow *win = self.window;
	if (self.owner)
		self.owner->allow_web_focus = false;
	egfx_macos_restore_emacs_focus(self);
	if (!win.firstResponder || [self egfxIsFocusedInWindow])
		return NO;
	[NSApp postEvent:ev atStart:YES];
	return YES;
}

- (BOOL)performKeyEquivalent:(NSEvent *)ev
{
	if (ev.type == NSEventTypeKeyDown && [self egfxIsFocusedInWindow]) {
		if ([self egfxHandleEscapeKey:ev] || [self egfxForwardHostKey:ev])
			return YES;

		NSEventModifierFlags mods = ev.modifierFlags & NSEventModifierFlagDeviceIndependentFlagsMask;
		BOOL has_cmd = (mods & NSEventModifierFlagCommand) != 0;
		BOOL has_ctrl = (mods & NSEventModifierFlagControl) != 0;
		BOOL has_opt = (mods & NSEventModifierFlagOption) != 0;
		BOOL has_shift = (mods & NSEventModifierFlagShift) != 0;

		/* Keep document shortcuts on WebKit's DOM event path. */
		NSString *character = [ev.charactersIgnoringModifiers lowercaseString];
		if (self.applicationShortcuts && has_cmd && !has_ctrl && !has_opt
		    && (has_shift || !([character isEqualToString:@"c"]
		                       || [character isEqualToString:@"v"])))
			return [super performKeyEquivalent:ev];

		/* Route standard macOS editing chords natively to WKContentView
		   even though Emacs owns the top-level macOS menu bar. */
		if (has_cmd && !has_ctrl && !has_opt) {
			NSString *ch = [ev.charactersIgnoringModifiers lowercaseString];
			SEL act = NULL;
			if ([ch isEqualToString:@"c"] && !has_shift)
				act = @selector(copy:);
			else if ([ch isEqualToString:@"v"] && !has_shift)
				act = @selector(paste:);
			else if ([ch isEqualToString:@"x"] && !has_shift)
				act = @selector(cut:);
			else if ([ch isEqualToString:@"a"] && !has_shift)
				act = @selector(selectAll:);
			else if ([ch isEqualToString:@"z"] && !has_shift)
				act = @selector(undo:);
			else if ([ch isEqualToString:@"z"] && has_shift)
				act = @selector(redo:);

			if (act && [NSApp sendAction:act to:nil from:self])
				return YES;

			if ([self egfxInStandaloneHost]
			    && ![self egfxInExternalFullscreen]
			    && ![self egfxHasMarkedText]) {
				if ([ch isEqualToString:@"l"] && !has_shift) {
					if ([self.window.delegate respondsToSelector:@selector(egfxHostFocusLocationBar)])
						[(id) self.window.delegate egfxHostFocusLocationBar];
					return YES;
				}
				if ([ch isEqualToString:@"r"]) {
					if (has_shift)
						[self reloadFromOrigin];
					else
						[self reload];
					return YES;
				}
				if ([ch isEqualToString:@"["] && !has_shift) {
					if ([self canGoBack])
						[self goBack];
					return YES;
				}
				if ([ch isEqualToString:@"]"] && !has_shift) {
					if ([self canGoForward])
						[self goForward];
					return YES;
				}
				if ([ch isEqualToString:@"w"] && !has_shift) {
					[self.window performClose:nil];
					return YES;
				}
				if ([ch isEqualToString:@"="] || [ch isEqualToString:@"+"]) {
					if (self.owner)
						egfx_wv_set_zoom(self.owner, fmin(3.0, self.pageZoom + 0.1));
					return YES;
				}
				if ([ch isEqualToString:@"-"] && !has_shift) {
					if (self.owner)
						egfx_wv_set_zoom(self.owner, fmax(0.3, self.pageZoom - 0.1));
					return YES;
				}
				if ([ch isEqualToString:@"0"] && !has_shift) {
					if (self.owner)
						egfx_wv_set_zoom(self.owner, 1.0);
					return YES;
				}
			}

		}
	}
	return [super performKeyEquivalent:ev];
}

- (void)keyDown:(NSEvent *)ev
{
	if ([self egfxHandleEscapeKey:ev]
	    || ([self egfxIsFocusedInWindow] && [self egfxForwardHostKey:ev]))
		return;
	NSEventModifierFlags flags = NSEventModifierFlagCommand | NSEventModifierFlagControl
		| NSEventModifierFlagOption | NSEventModifierFlagShift;
	if (ev.keyCode == 111 && !(ev.modifierFlags & flags)
	    && [self egfxIsFocusedInWindow] && ![self egfxInExternalFullscreen]
	    && ![self egfxHasMarkedText] && self.owner) {
		egfx_wv_open_devtools(self.owner, false);
		return;
	}
	[super keyDown:ev];
}

- (void)cancelOperation:(id)sender
{
	(void) sender;
	if ([self egfxInStandaloneHost] && [self egfxIsFocusedInWindow]
	    && ![self egfxInExternalFullscreen] && ![self egfxHasMarkedText]) {
		[(id) self.window.delegate egfxHostReturnFocus];
	}
	/* WKWebView can ask for the default Escape command after DOM dispatch.
	   It has no superclass implementation of cancelOperation:. */
}

@end

/* -------------------------------------------------------------------------
   Navigation / UI / ScriptMessage / Download / KVO delegate
   ------------------------------------------------------------------------- */

@interface EgfxWKDelegate : NSObject <WKNavigationDelegate, WKUIDelegate, WKScriptMessageHandler, WKDownloadDelegate>
@property (nonatomic, assign) egfx_wv_t *owner;
- (void)detachDownloadProgress:(EgfxWKDownloadItem *)item;
@end

static BOOL
egfx_macos_is_tls_error (NSError *err)
{
	if (!err || ![err.domain isEqualToString:NSURLErrorDomain])
		return NO;
	NSInteger c = err.code;
	return (c == NSURLErrorSecureConnectionFailed
	        || c == NSURLErrorServerCertificateHasBadDate
	        || c == NSURLErrorServerCertificateUntrusted
	        || c == NSURLErrorServerCertificateHasUnknownRoot
	        || c == NSURLErrorServerCertificateNotYetValid
	        || c == NSURLErrorClientCertificateRejected
	        || c == NSURLErrorClientCertificateRequired);
}

static BOOL
egfx_macos_should_ignore_nav_error (NSError *err)
{
	if (!err)
		return YES;
	if ([err.domain isEqualToString:NSURLErrorDomain] && err.code == NSURLErrorCancelled)
		return YES;
	/* WebKitErrorDomain: 102 = FrameLoadInterruptedByPolicyChange (e.g. download),
	   204 = PlugInWillHandleLoad. */
	if ([err.domain isEqualToString:@"WebKitErrorDomain"]
	    && (err.code == 102 || err.code == 204))
		return YES;
	return NO;
}

static void
egfx_macos_schedule_inspector_sync (EgfxWKDelegate *del, BOOL include_late_tick)
{
	if (!del)
		return;
	const int64_t delays_ms[3] = { 0, 200, 650 };
	int count = include_late_tick ? 3 : 2;
	for (int i = 0; i < count; i++) {
		int64_t ms = delays_ms[i];
		void (^blk)(void) = ^{
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed)
				return;
			egfx_macos_sync_inspector_appearance(live);
			egfx_macos_sync_layout(live);
		};
		if (ms == 0)
			dispatch_async(dispatch_get_main_queue(), blk);
		else
			dispatch_after(dispatch_time(DISPATCH_TIME_NOW, ms * NSEC_PER_MSEC),
			               dispatch_get_main_queue(), blk);
	}
}

@implementation EgfxWKDelegate

- (void)detachDownloadProgress:(EgfxWKDownloadItem *)item
{
	if (!item || !item.observingProgress)
		return;
	if (@available(macOS 11.3, *)) {
		WKDownload *dl = (WKDownload *) item.download;
		if (dl && dl.progress) {
			@try {
				[dl.progress removeObserver:self
				                 forKeyPath:@"completedUnitCount"
				                    context:kEgfxWvDlKVOContext];
			} @catch (NSException *ex) {
				(void) ex;
			}
		}
	}
	item.observingProgress = NO;
}

- (EgfxWKDownloadItem *)findDownloadItem:(id)download
{
	egfx_wv_t *wv = self.owner;
	if (!wv || !wv->downloads || !download)
		return nil;
	for (NSNumber *k in wv->downloads) {
		EgfxWKDownloadItem *it = wv->downloads[k];
		if (it.download == download)
			return it;
	}
	return nil;
}

- (void)attachDownload:(id)download API_AVAILABLE(macos(11.3))
{
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !download)
		return;
	WKDownload *dl = (WKDownload *) download;
	EgfxWKDownloadItem *item = [[EgfxWKDownloadItem alloc] init];
	item.dlId = ++wv->next_req_id;
	item.download = dl;
	item.url = dl.originalRequest.URL.absoluteString ?: @"";
	item.filename = @"";
	item.path = @"";
	item.received = 0;
	item.total = -1;
	item.lastEmitSec = 0.0;
	wv->downloads[@(item.dlId)] = item;
	dl.delegate = self;
	if (dl.progress) {
		[dl.progress addObserver:self
		              forKeyPath:@"completedUnitCount"
		                 options:NSKeyValueObservingOptionNew
		                 context:kEgfxWvDlKVOContext];
		item.observingProgress = YES;
	}
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context
{
	if (context == kEgfxWvDlKVOContext) {
		egfx_wv_t *wv = self.owner;
		if (!wv || wv->destroyed || !wv->downloads)
			return;
		if (@available(macOS 11.3, *)) {
			NSProgress *prog = [object isKindOfClass:[NSProgress class]] ? (NSProgress *) object : nil;
			if (!prog)
				return;
			for (NSNumber *k in [wv->downloads allKeys]) {
				EgfxWKDownloadItem *it = wv->downloads[k];
				WKDownload *dl = (WKDownload *) it.download;
				if (dl && dl.progress == prog) {
					int64_t rcv = (int64_t) prog.completedUnitCount;
					int64_t tot = prog.totalUnitCount > 0 ? (int64_t) prog.totalUnitCount : it.total;
					it.received = rcv;
					it.total = tot;
					double now = egfx_wv_now_sec();
					if (now - it.lastEmitSec >= 0.1 || (tot > 0 && rcv >= tot)) {
						it.lastEmitSec = now;
						egfx_wv_emit_download(wv, it, "progress", "");
					}
					break;
				}
			}
		}
		return;
	}
	if (context != kEgfxWvKVOContext) {
		[super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
		return;
	}
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->webview)
		return;
	if ([keyPath isEqualToString:@"title"]) {
		if (wv->cbs.on_title_changed) {
			const char *t = wv->webview.title ? [wv->webview.title UTF8String] : "";
			wv->cbs.on_title_changed(wv->cb_ctx, t ? t : "");
		}
	} else {
		egfx_wv_emit_nav(wv);
	}
}

/* --- WKScriptMessageHandler --- */

- (void)userContentController:(WKUserContentController *)userContentController
      didReceiveScriptMessage:(WKScriptMessage *)message
{
	(void) userContentController;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !message)
		return;
	NSString *body = [message.body isKindOfClass:[NSString class]]
		? (NSString *) message.body
		: [message.body description];
	if (!body)
		return;
	const char *u = [body UTF8String];
	if (!u)
		return;

	egfx_wv_web_msg_t parsed;
	switch (egfx_wv_parse_web_message(u, &parsed)) {
	case EGFX_WV_MSG_FIND:
		if (wv->cbs.on_find_result)
			wv->cbs.on_find_result(wv->cb_ctx, parsed.as.find.found,
			                       parsed.as.find.total, parsed.as.find.active_index);
		return;
	case EGFX_WV_MSG_AUDIO: {
		bool pl = parsed.as.audio.playing;
		bool mu = (parsed.as.audio.has_muted && parsed.as.audio.muted) || wv->muted;
		if (pl != wv->playing_audio || mu != wv->muted) {
			wv->playing_audio = pl;
			wv->muted = mu;
			if (wv->cbs.on_audio_changed)
				wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
		}
		return;
	}
	case EGFX_WV_MSG_CARET:
	case EGFX_WV_MSG_MALFORMED:
		return;
	case EGFX_WV_MSG_STATE:
	case EGFX_WV_MSG_CUSTOM:
		if (wv->cbs.on_web_message)
			wv->cbs.on_web_message(wv->cb_ctx, u);
		return;
	}
}

/* --- WKNavigationDelegate --- */

- (void)webView:(WKWebView *)webView
decidePolicyForNavigationAction:(WKNavigationAction *)navigationAction
decisionHandler:(void (^)(WKNavigationActionPolicy))decisionHandler
{
	(void) webView;
	if (@available(macOS 11.3, *)) {
		if (navigationAction.shouldPerformDownload) {
			decisionHandler(WKNavigationActionPolicyDownload);
			return;
		}
	}
	NSURL *url = navigationAction.request.URL;
	NSString *scheme = [url.scheme lowercaseString];
	if (!scheme || [scheme isEqualToString:@"http"] || [scheme isEqualToString:@"https"]
	    || [scheme isEqualToString:@"file"] || [scheme isEqualToString:@"about"]
	    || [scheme isEqualToString:@"data"] || [scheme isEqualToString:@"blob"]) {
		egfx_wv_t *wv = self.owner;
		if (wv && !wv->destroyed && navigationAction.targetFrame.isMainFrame
		    && url.absoluteString.length > 0) {
			const char *u = [url.absoluteString UTF8String];
			if (u && *u)
				egfx_wv_set_color_scheme(
					wv, egfx_wv_scheme_policy_resolve(&wv->scheme_policy, u));
		}
		decisionHandler(WKNavigationActionPolicyAllow);
		return;
	}
	if (url && navigationAction.targetFrame.isMainFrame
	    && navigationAction.navigationType == WKNavigationTypeLinkActivated)
		[[NSWorkspace sharedWorkspace] openURL:url];
	decisionHandler(WKNavigationActionPolicyCancel);
}

- (void)webView:(WKWebView *)webView
decidePolicyForNavigationResponse:(WKNavigationResponse *)navigationResponse
decisionHandler:(void (^)(WKNavigationResponsePolicy))decisionHandler
{
	(void) webView;
	BOOL force_dl = !navigationResponse.canShowMIMEType;
	if (!force_dl && [navigationResponse.response isKindOfClass:[NSHTTPURLResponse class]]) {
		NSHTTPURLResponse *hr = (NSHTTPURLResponse *) navigationResponse.response;
		NSString *cd = [hr valueForHTTPHeaderField:@"Content-Disposition"];
		if ([cd isKindOfClass:[NSString class]]) {
			NSString *low = [[cd stringByTrimmingCharactersInSet:
			                  [NSCharacterSet whitespaceAndNewlineCharacterSet]] lowercaseString];
			if ([low hasPrefix:@"attachment"])
				force_dl = YES;
		}
	}
	if (force_dl) {
		if (@available(macOS 11.3, *)) {
			decisionHandler(WKNavigationResponsePolicyDownload);
			return;
		}
	}
	decisionHandler(WKNavigationResponsePolicyAllow);
}

- (void)webView:(WKWebView *)webView
navigationAction:(WKNavigationAction *)navigationAction
didBecomeDownload:(WKDownload *)download API_AVAILABLE(macos(11.3))
{
	(void) webView; (void) navigationAction;
	[self attachDownload:download];
}

- (void)webView:(WKWebView *)webView
navigationResponse:(WKNavigationResponse *)navigationResponse
didBecomeDownload:(WKDownload *)download API_AVAILABLE(macos(11.3))
{
	(void) webView; (void) navigationResponse;
	[self attachDownload:download];
}

- (void)webView:(WKWebView *)webView didCommitNavigation:(WKNavigation *)navigation
{
	(void) navigation;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	if (webView.URL.absoluteString.length > 0) {
		const char *u = [webView.URL.absoluteString UTF8String];
		if (u && *u)
			egfx_wv_set_color_scheme(
				wv, egfx_wv_scheme_policy_resolve(&wv->scheme_policy, u));
	}
	if (wv->muted) {
		NSString *js = [NSString stringWithUTF8String:egfx_wv_set_muted_js(true)];
		if (js)
			[webView evaluateJavaScript:js completionHandler:nil];
	}
}

- (void)webView:(WKWebView *)webView didFinishNavigation:(WKNavigation *)navigation
{
	(void) navigation;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	if (wv->muted) {
		NSString *js = [NSString stringWithUTF8String:egfx_wv_set_muted_js(true)];
		if (js)
			[webView evaluateJavaScript:js completionHandler:nil];
	}
}

- (void)webView:(WKWebView *)webView
didFailProvisionalNavigation:(WKNavigation *)navigation
withError:(NSError *)error
{
	(void) navigation;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error || egfx_macos_should_ignore_nav_error(error))
		return;
	NSString *failUrl = error.userInfo[NSURLErrorFailingURLStringErrorKey];
	if (!failUrl || failUrl.length == 0)
		failUrl = webView.URL.absoluteString ?: @"";
	const char *u = [failUrl UTF8String] ?: "";
	const char *m = error.localizedDescription ? [error.localizedDescription UTF8String] : "Navigation failed";
	wv->cbs.on_load_error(wv->cb_ctx, u, (int) error.code, m ? m : "",
	                      egfx_macos_is_tls_error(error) ? true : false, false);
}

- (void)webView:(WKWebView *)webView
didFailNavigation:(WKNavigation *)navigation
withError:(NSError *)error
{
	(void) navigation;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error || egfx_macos_should_ignore_nav_error(error))
		return;
	NSString *failUrl = error.userInfo[NSURLErrorFailingURLStringErrorKey];
	if (!failUrl || failUrl.length == 0)
		failUrl = webView.URL.absoluteString ?: @"";
	const char *u = [failUrl UTF8String] ?: "";
	const char *m = error.localizedDescription ? [error.localizedDescription UTF8String] : "Navigation failed";
	wv->cbs.on_load_error(wv->cb_ctx, u, (int) error.code, m ? m : "",
	                      egfx_macos_is_tls_error(error) ? true : false, false);
}

- (void)webViewWebContentProcessDidTerminate:(WKWebView *)webView
{
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error)
		return;
	NSString *u = webView.URL.absoluteString ?: @"";
	wv->cbs.on_load_error(wv->cb_ctx, [u UTF8String] ?: "", -1,
	                      "Web content process terminated", false, true);
}

- (void)webView:(WKWebView *)webView
didReceiveAuthenticationChallenge:(NSURLAuthenticationChallenge *)challenge
completionHandler:(void (^)(NSURLSessionAuthChallengeDisposition, NSURLCredential * _Nullable))completionHandler
{
	(void) webView;
	egfx_wv_t *wv = self.owner;
	NSString *method = challenge.protectionSpace.authenticationMethod;
	if (!wv || wv->destroyed || !wv->cbs.on_auth_request
	    || !([method isEqualToString:NSURLAuthenticationMethodHTTPBasic]
	         || [method isEqualToString:NSURLAuthenticationMethodHTTPDigest])) {
		completionHandler(NSURLSessionAuthChallengePerformDefaultHandling, nil);
		return;
	}
	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingAuth *pa = [[EgfxWKPendingAuth alloc] init];
	pa.handler = completionHandler;
	wv->pending_auths[@(req_id)] = pa;

	NSString *host = challenge.protectionSpace.host ?: @"";
	NSString *realm = challenge.protectionSpace.realm ?: @"";
	bool is_proxy = challenge.protectionSpace.isProxy ? true : false;
	wv->cbs.on_auth_request(wv->cb_ctx, req_id,
	                        [host UTF8String] ?: "",
	                        [realm UTF8String] ?: "",
	                        is_proxy);
}

/* --- WKDownloadDelegate --- */

- (void)download:(WKDownload *)download
decideDestinationUsingResponse:(NSURLResponse *)response
suggestedFilename:(NSString *)suggestedFilename
completionHandler:(void (^)(NSURL * _Nullable destination))completionHandler API_AVAILABLE(macos(11.3))
{
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed) {
		completionHandler(nil);
		return;
	}
	EgfxWKDownloadItem *item = [self findDownloadItem:download];
	if (!item) {
		[self attachDownload:download];
		item = [self findDownloadItem:download];
	}
	const char *sug = (suggestedFilename && suggestedFilename.length > 0)
		? [suggestedFilename UTF8String] : "download";
	char *dest_c = egfx_wv_make_unique_path(wv->download_dir, sug);
	if (!dest_c) {
		completionHandler(nil);
		return;
	}
	NSString *dest = [NSString stringWithUTF8String:dest_c];
	free(dest_c);
	if (!dest) {
		completionHandler(nil);
		return;
	}
	if (item) {
		if (response.URL.absoluteString.length > 0)
			item.url = response.URL.absoluteString;
		item.filename = [dest lastPathComponent];
		item.path = dest;
		item.total = response.expectedContentLength > 0
			? (int64_t) response.expectedContentLength : -1;
		item.received = 0;
		item.lastEmitSec = egfx_wv_now_sec();
		egfx_wv_emit_download(wv, item, "started", "");
	}
	completionHandler([NSURL fileURLWithPath:dest]);
}

- (void)downloadDidFinish:(WKDownload *)download API_AVAILABLE(macos(11.3))
{
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	EgfxWKDownloadItem *item = [self findDownloadItem:download];
	if (!item)
		return;
	[self detachDownloadProgress:item];
	if (download.progress && download.progress.completedUnitCount > 0)
		item.received = (int64_t) download.progress.completedUnitCount;
	if (item.total <= 0 && item.received > 0)
		item.total = item.received;
	egfx_wv_emit_download(wv, item, "completed", "");
	[wv->downloads removeObjectForKey:@(item.dlId)];
}

- (void)download:(WKDownload *)download
didFailWithError:(NSError *)error
resumeData:(NSData *)resumeData API_AVAILABLE(macos(11.3))
{
	(void) resumeData;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	EgfxWKDownloadItem *item = [self findDownloadItem:download];
	if (!item)
		return;
	[self detachDownloadProgress:item];
	bool is_cancel = item.canceled
		|| ([error.domain isEqualToString:NSURLErrorDomain] && error.code == NSURLErrorCancelled);
	const char *msg = is_cancel ? ""
		: (error.localizedDescription ? [error.localizedDescription UTF8String] : "Download failed");
	egfx_wv_emit_download(wv, item, is_cancel ? "canceled" : "failed", msg ? msg : "");
	[wv->downloads removeObjectForKey:@(item.dlId)];
}

/* --- WKUIDelegate --- */

- (WKWebView *)webView:(WKWebView *)webView
createWebViewWithConfiguration:(WKWebViewConfiguration *)configuration
   forNavigationAction:(WKNavigationAction *)navigationAction
        windowFeatures:(WKWindowFeatures *)windowFeatures
{
	(void) windowFeatures;
	egfx_wv_t *wv = self.owner;
	if (wv && !wv->destroyed && wv->doc_pip_armed) {
		wv->doc_pip_armed = false;
		@try {
			webView.configuration.preferences.javaScriptCanOpenWindowsAutomatically = NO;
		} @catch (NSException *ignored) {
			(void) ignored;
		}
		if (wv->doc_pip) {
			[wv->doc_pip closeNow];
			wv->doc_pip = nil;
		}
		NSScreen *scr = webView.window.screen ?: [NSScreen mainScreen];
		NSRect vis = scr ? scr.visibleFrame : NSMakeRect(0, 0, 1280, 800);
		CGFloat pw = (CGFloat) (wv->doc_pip_w > 0 ? wv->doc_pip_w : 560);
		CGFloat ph = (CGFloat) (wv->doc_pip_h > 0 ? wv->doc_pip_h : 340);
		CGFloat pad = 24.0;
		CGFloat px = NSMaxX(vis) - pw - pad;
		CGFloat py = NSMinY(vis) + pad;
		if (px < NSMinX(vis) + 8.0) px = NSMinX(vis) + 8.0;
		if (py < NSMinY(vis) + 8.0) py = NSMinY(vis) + 8.0;
		NSRect contentRect = NSMakeRect(px, py, pw, ph);
		NSWindowStyleMask mask = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
			| NSWindowStyleMaskResizable;
		NSPanel *panel = [[NSPanel alloc] initWithContentRect:contentRect
		                                            styleMask:mask
		                                              backing:NSBackingStoreBuffered
		                                                defer:NO];
		panel.releasedWhenClosed = NO;
		panel.acceptsMouseMovedEvents = YES;
		panel.floatingPanel = YES;
		panel.hidesOnDeactivate = NO;
		panel.level = NSFloatingWindowLevel;
		panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces
			| NSWindowCollectionBehaviorFullScreenAuxiliary;
		panel.minSize = NSMakeSize(260.0, 160.0);
		panel.title = (webView.URL.host && webView.URL.host.length > 0)
			? webView.URL.host : @"Picture in Picture";
		panel.titlebarAppearsTransparent = YES;
		panel.backgroundColor = [NSColor colorWithRed:0.08 green:0.09 blue:0.11 alpha:1.0];
		panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];

		EgfxWKDocPipController *ctrl = [[EgfxWKDocPipController alloc] init];
		ctrl.owner = wv;
		ctrl.panel = panel;

		if (!wv->doc_pip_disallow_return) {
			@try {
				NSTitlebarAccessoryViewController *acc = [[NSTitlebarAccessoryViewController alloc] init];
				acc.layoutAttribute = NSLayoutAttributeRight;
				NSButton *btn = [NSButton buttonWithTitle:@"↩"
				                                   target:ctrl
				                                   action:@selector(onReturnToTab:)];
				btn.bezelStyle = NSBezelStyleRecessed;
				btn.bordered = NO;
				btn.toolTip = @"Return to tab";
				btn.frame = NSMakeRect(0, 0, 28, 22);
				NSView *box = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, 32, 22)];
				[box addSubview:btn];
				acc.view = box;
				[panel addTitlebarAccessoryViewController:acc];
			} @catch (NSException *ignored) {
				(void) ignored;
			}
		}

		WKWebView *pipWV = [[WKWebView alloc] initWithFrame:panel.contentView.bounds
		                                      configuration:configuration];
		pipWV.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
		pipWV.UIDelegate = ctrl;
		@try {
			[pipWV setValue:@NO forKey:@"drawsBackground"];
		} @catch (NSException *ignored) {
			(void) ignored;
		}
		[panel.contentView addSubview:pipWV];
		ctrl.pipWebView = pipWV;
		panel.delegate = ctrl;
		wv->doc_pip = ctrl;
		[panel orderFrontRegardless];
		return pipWV;
	}
	if (wv && !wv->destroyed) {
		NSString *u = navigationAction.request.URL.absoluteString;
		const char *u_c = (u && u.length > 0) ? [u UTF8String] : "";
		bool has_size = (windowFeatures
		                 && (windowFeatures.width != nil || windowFeatures.height != nil));
		bool has_pos = (windowFeatures
		                && (windowFeatures.x != nil || windowFeatures.y != nil));
		bool show_toolbar = (!windowFeatures || !windowFeatures.toolbarsVisibility
		                     || [windowFeatures.toolbarsVisibility boolValue]);
		bool is_link_click = (navigationAction.navigationType == WKNavigationTypeLinkActivated);
		if (egfx_wv_should_open_popup(u_c, has_size, has_pos, show_toolbar, is_link_click))
			return egfx_macos_open_linked_popup(wv, webView, configuration, windowFeatures);
		if (wv->cbs.on_new_window && u && u.length > 0)
			wv->cbs.on_new_window(wv->cb_ctx, u_c);
	}
	return nil;
}

- (void)webView:(WKWebView *)webView
runOpenPanelWithParameters:(WKOpenPanelParameters *)parameters
initiatedByFrame:(WKFrameInfo *)frame
completionHandler:(void (^)(NSArray<NSURL *> * _Nullable URLs))completionHandler
{
	(void) frame;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed) {
		completionHandler(nil);
		return;
	}
	BOOL allow_multi = parameters.allowsMultipleSelection;
	BOOL allow_dirs = NO;
	if ([parameters respondsToSelector:@selector(allowsDirectories)])
		allow_dirs = parameters.allowsDirectories;

	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingFileChooser *pf = [[EgfxWKPendingFileChooser alloc] init];
	pf.handler = completionHandler;
	wv->pending_files[@(req_id)] = pf;

	if (wv->emacs_file_chooser && wv->cbs.on_file_chooser) {
		wv->cbs.on_file_chooser(wv->cb_ctx, req_id,
		                        allow_multi ? true : false,
		                        allow_dirs ? true : false);
		return;
	}

	NSOpenPanel *panel = [NSOpenPanel openPanel];
	panel.canChooseFiles = YES;
	panel.canChooseDirectories = allow_dirs;
	panel.allowsMultipleSelection = allow_multi;
	EgfxWKDelegate *del = self;
	void (^finish)(NSModalResponse) = ^(NSModalResponse resp) {
		egfx_wv_t *live = del.owner;
		EgfxWKPendingFileChooser *item = (live && live->pending_files)
			? live->pending_files[@(req_id)] : pf;
		if (live && live->pending_files)
			[live->pending_files removeObjectForKey:@(req_id)];
		[item completeWithURLs:(resp == NSModalResponseOK ? panel.URLs : nil)];
	};
	if (webView.window)
		[panel beginSheetModalForWindow:webView.window completionHandler:finish];
	else
		[panel beginWithCompletionHandler:finish];
}

- (void)webView:(WKWebView *)webView
runJavaScriptAlertPanelWithMessage:(NSString *)message
initiatedByFrame:(WKFrameInfo *)frame
completionHandler:(void (^)(void))completionHandler
{
	(void) webView; (void) frame;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_js_dialog) {
		completionHandler();
		return;
	}
	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingDialog *pd = [[EgfxWKPendingDialog alloc] init];
	pd.kind = EGFX_DLG_ALERT;
	pd.alertHandler = completionHandler;
	wv->pending_dialogs[@(req_id)] = pd;
	wv->cbs.on_js_dialog(wv->cb_ctx, req_id, "alert",
	                     message ? [message UTF8String] : "", "");
}

- (void)webView:(WKWebView *)webView
runJavaScriptConfirmPanelWithMessage:(NSString *)message
initiatedByFrame:(WKFrameInfo *)frame
completionHandler:(void (^)(BOOL result))completionHandler
{
	(void) webView; (void) frame;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_js_dialog) {
		completionHandler(NO);
		return;
	}
	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingDialog *pd = [[EgfxWKPendingDialog alloc] init];
	pd.kind = EGFX_DLG_CONFIRM;
	pd.confirmHandler = completionHandler;
	wv->pending_dialogs[@(req_id)] = pd;
	wv->cbs.on_js_dialog(wv->cb_ctx, req_id, "confirm",
	                     message ? [message UTF8String] : "", "");
}

- (void)webView:(WKWebView *)webView
runJavaScriptTextInputPanelWithPrompt:(NSString *)prompt
    defaultText:(NSString *)defaultText
initiatedByFrame:(WKFrameInfo *)frame
completionHandler:(void (^)(NSString * _Nullable result))completionHandler
{
	(void) frame;
	egfx_wv_t *wv = self.owner;
	if (wv && !wv->destroyed && prompt && [prompt hasPrefix:@"__EGFX_DOC_PIP_ARM__:"]) {
		int pw = 560, ph = 340, dis = 0;
		const char *spec = [[prompt substringFromIndex:21] UTF8String];
		if (spec)
			sscanf(spec, "%d,%d,%d", &pw, &ph, &dis);
		if (pw < 260) pw = 260;
		if (pw > 1280) pw = 1280;
		if (ph < 160) ph = 160;
		if (ph > 900) ph = 900;
		wv->doc_pip_armed = true;
		wv->doc_pip_w = pw;
		wv->doc_pip_h = ph;
		wv->doc_pip_disallow_return = (dis != 0);
		@try {
			webView.configuration.preferences.javaScriptCanOpenWindowsAutomatically = YES;
		} @catch (NSException *ignored) {
			(void) ignored;
		}
		__weak WKWebView *weakWV = webView;
		EgfxWKDelegate *del = wv->delegate;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t) (2.0 * NSEC_PER_SEC)),
		               dispatch_get_main_queue(), ^{
			egfx_wv_t *live = del.owner;
			if (live && !live->destroyed)
				live->doc_pip_armed = false;
			WKWebView *strongWV = weakWV;
			if (strongWV) {
				@try {
					strongWV.configuration.preferences.javaScriptCanOpenWindowsAutomatically = NO;
				} @catch (NSException *ignored) {
					(void) ignored;
				}
			}
		});
		completionHandler(@"ok");
		return;
	}
	if (!wv || wv->destroyed || !wv->cbs.on_js_dialog) {
		completionHandler(nil);
		return;
	}
	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingDialog *pd = [[EgfxWKPendingDialog alloc] init];
	pd.kind = EGFX_DLG_PROMPT;
	pd.promptHandler = completionHandler;
	wv->pending_dialogs[@(req_id)] = pd;
	wv->cbs.on_js_dialog(wv->cb_ctx, req_id, "prompt",
	                     prompt ? [prompt UTF8String] : "",
	                     defaultText ? [defaultText UTF8String] : "");
}

- (void)webView:(WKWebView *)webView
requestMediaCapturePermissionForOrigin:(WKSecurityOrigin *)origin
initiatedByFrame:(WKFrameInfo *)frame
type:(WKMediaCaptureType)type
decisionHandler:(void (^)(WKPermissionDecision decision))decisionHandler API_AVAILABLE(macos(12.0))
{
	(void) webView; (void) frame;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->cbs.on_permission_request) {
		decisionHandler(WKPermissionDecisionDeny);
		return;
	}
	const char *kind = "other";
	if (type == WKMediaCaptureTypeCamera)
		kind = "camera";
	else if (type == WKMediaCaptureTypeMicrophone)
		kind = "microphone";
	else if (type == WKMediaCaptureTypeCameraAndMicrophone)
		kind = "camera-microphone";

	int64_t req_id = ++wv->next_req_id;
	EgfxWKPendingPerm *pp = [[EgfxWKPendingPerm alloc] init];
	pp.handler = ^(BOOL allow) {
		decisionHandler(allow ? WKPermissionDecisionGrant : WKPermissionDecisionDeny);
	};
	wv->pending_perms[@(req_id)] = pp;

	NSString *orig = [NSString stringWithFormat:@"%@://%@%@",
	                  origin.protocol ?: @"https",
	                  origin.host ?: @"",
	                  origin.port > 0 ? [NSString stringWithFormat:@":%ld", (long) origin.port] : @""];
	wv->cbs.on_permission_request(wv->cb_ctx, req_id, [orig UTF8String] ?: "", kind);
}

/* WKUIDelegatePrivate local Web Inspector lifecycle hooks. */
- (void)_webView:(WKWebView *)webView didAttachLocalInspector:(id)inspector
{
	(void) webView;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	egfx_macos_inspector_register(wv);
	egfx_macos_sync_inspector_appearance(wv);
	BOOL want_detach = wv->inspector_pending_detach;
	wv->inspector_pending_detach = false;
	EgfxWKDelegate *del = self;
	dispatch_async(dispatch_get_main_queue(), ^{
		egfx_wv_t *live = del.owner;
		if (!live || live->destroyed)
			return;
		if (want_detach)
			egfx_macos_inspector_void(inspector, @"detach");
		egfx_macos_sync_inspector_appearance(live);
		egfx_macos_sync_layout(live);
	});
	egfx_macos_schedule_inspector_sync(del, YES);
}

- (void)egfxWebViewFrameDidChange:(NSNotification *)note
{
	(void) note;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed || !wv->inspector_active || wv->inspector_syncing)
		return;
	if (wv->inspector_splitter && wv->inspector_splitter.dragging)
		return;
	EgfxWKDelegate *del = self;
	dispatch_async(dispatch_get_main_queue(), ^{
		egfx_wv_t *live = del.owner;
		if (!live || live->destroyed)
			return;
		egfx_macos_sync_splitter(live);
	});
}

- (void)_webView:(WKWebView *)webView willCloseLocalInspector:(id)inspector
{
	(void) webView; (void) inspector;
	egfx_wv_t *wv = self.owner;
	if (!wv || wv->destroyed)
		return;
	wv->inspector_pending_detach = false;
	if (wv->inspector_splitter) {
		[wv->inspector_splitter egfxTeardown];
		wv->inspector_splitter = nil;
	}
	NSView *iv = egfx_macos_inspector_attached_view(wv);
	if (iv && egfx_macos_view_has_focus(iv))
		egfx_macos_restore_emacs_focus(wv->parent_view ?: wv->webview);
	egfx_macos_inspector_unregister(wv);
	EgfxWKDelegate *del = self;
	dispatch_async(dispatch_get_main_queue(), ^{
		egfx_wv_t *live = del.owner;
		if (!live || live->destroyed)
			return;
		egfx_macos_sync_layout(live);
	});
}

@end

/* -------------------------------------------------------------------------
   Public C backend implementation
   ------------------------------------------------------------------------- */

static NSArray<NSString *> *
egfx_wv_kvo_keys (void)
{
	return @[ @"title", @"URL", @"loading", @"estimatedProgress",
	          @"canGoBack", @"canGoForward" ];
}

bool
egfx_wv_backend_available (void)
{
	return true;
}

const char *
egfx_wv_backend_name (void)
{
	return "wkwebview";
}

const char *
egfx_wv_capabilities (void)
{
	if (@available(macOS 14.0, *))
		return "web-message,downloads,file-chooser,load-error,auth,permission,js-dialog,audio,mute,counted-find,ephemeral,content-blocker,clear-data,clear-site-data,cookies,get-cookies,export-cookies,delete-profile-store,user-agent,proxy,user-scripts,color-scheme,print,pdf,screenshot,devtools,scroll-wheel,application-shortcuts";
	return "web-message,downloads,file-chooser,load-error,auth,permission,js-dialog,audio,mute,counted-find,ephemeral,content-blocker,clear-data,clear-site-data,cookies,get-cookies,export-cookies,user-agent,proxy,user-scripts,color-scheme,print,pdf,screenshot,devtools,scroll-wheel,application-shortcuts";
}

static NSSet<NSString *> *
egfx_macos_cache_data_types (void)
{
	NSMutableSet<NSString *> *types = [NSMutableSet setWithObjects:
		WKWebsiteDataTypeDiskCache,
		WKWebsiteDataTypeMemoryCache,
		WKWebsiteDataTypeOfflineWebApplicationCache,
		nil];
	if (@available(macOS 11.3, *))
		[types addObject:WKWebsiteDataTypeFetchCache];
	return types;
}

static void
egfx_macos_write_ua_stamp (NSString *pdir, NSString *eff)
{
	if (!pdir || pdir.length == 0 || !eff || eff.length == 0)
		return;
	[[NSFileManager defaultManager] createDirectoryAtPath:pdir
	                          withIntermediateDirectories:YES
	                                           attributes:nil
	                                                error:nil];
	NSString *stamp_path = [pdir stringByAppendingPathComponent:@".ua-cache-stamp"];
	[eff writeToFile:stamp_path
	      atomically:YES
	        encoding:NSUTF8StringEncoding
	           error:nil];
}

static void
egfx_macos_finish_cache_flush (EgfxWKWebView *view)
{
	egfx_wv_t *live = view ? view.owner : NULL;
	if (!live || live->destroyed)
		return;
	if (live->cache_flush_pending > 0)
		live->cache_flush_pending--;
	if (live->cache_flush_pending > 0)
		return;
	NSURL *u = live->deferred_url;
	live->deferred_url = nil;
	bool want_reload = live->deferred_reload_origin;
	live->deferred_reload_origin = false;
	if (u) {
		if (u.isFileURL) {
			NSURL *base = (u.path && u.path.length > 0) ? [NSURL fileURLWithPath:u.path] : u;
			NSURL *dir = [base URLByDeletingLastPathComponent];
			[view loadFileURL:u allowingReadAccessToURL:dir ?: base];
		} else {
			NSURLRequest *req = [NSURLRequest requestWithURL:u
			                                     cachePolicy:NSURLRequestReloadIgnoringLocalCacheData
			                                 timeoutInterval:60.0];
			[view loadRequest:req];
		}
	} else if (want_reload) {
		[view reloadFromOrigin];
	}
}

static NSString *
egfx_macos_default_safari_app_name (void)
{
	static NSString *cached = nil;
	static dispatch_once_t once;
	dispatch_once(&once, ^{
		NSString *ver = nil;
		NSBundle *safari = [NSBundle bundleWithPath:@"/Applications/Safari.app"];
		if (safari) {
			id v = [safari objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
			if ([v isKindOfClass:[NSString class]] && [(NSString *) v length] > 0)
				ver = (NSString *) v;
		}
		if (!ver)
			ver = @"18.0";
		cached = [NSString stringWithFormat:@"Version/%@ Safari/605.1.15", ver];
	});
	return cached;
}

egfx_wv_t *
egfx_wv_create (const egfx_raw_window_handle_t *raw,
                const egfx_wv_config_t *cfg_in,
                const egfx_wv_callbacks_t *cbs,
                void *cb_ctx)
{
	if (!raw || raw->platform != EGFX_PLATFORM_MACOS || !raw->handle.macos.ns_view)
		return NULL;
	@autoreleasepool {
		NSView *parent = (__bridge NSView *) raw->handle.macos.ns_view;
		egfx_wv_t *wv = calloc(1, sizeof *wv);
		if (!wv)
			return NULL;
		if (cbs)
			wv->cbs = *cbs;
		wv->cb_ctx = cb_ctx;
		wv->parent_view = parent;
		wv->downloads       = [[NSMutableDictionary alloc] init];
		wv->pending_dialogs = [[NSMutableDictionary alloc] init];
		wv->pending_auths   = [[NSMutableDictionary alloc] init];
		wv->pending_perms   = [[NSMutableDictionary alloc] init];
		wv->pending_files   = [[NSMutableDictionary alloc] init];

		const char *profile_dir = (cfg_in && cfg_in->profile_dir) ? cfg_in->profile_dir : NULL;
		if (profile_dir && profile_dir[0])
			wv->profile_dir = egfx_cstr_dup(profile_dir);
		if (cfg_in && cfg_in->download_dir && cfg_in->download_dir[0])
			wv->download_dir = egfx_cstr_dup(cfg_in->download_dir);
		if (cfg_in) {
			wv->emacs_file_chooser = cfg_in->emacs_file_chooser;
			wv->ephemeral = cfg_in->ephemeral;
		}

		EgfxWKDelegate *del = [[EgfxWKDelegate alloc] init];
		del.owner = wv;

		WKWebViewConfiguration *cfg = [[WKWebViewConfiguration alloc] init];
		cfg.applicationNameForUserAgent = egfx_macos_default_safari_app_name();
		cfg.defaultWebpagePreferences.allowsContentJavaScript = YES;
		cfg.mediaTypesRequiringUserActionForPlayback = WKAudiovisualMediaTypeNone;
		if ([cfg.preferences respondsToSelector:@selector(setElementFullscreenEnabled:)]) {
			if (@available(macOS 12.3, *))
				cfg.preferences.elementFullscreenEnabled = YES;
		}
		/* macOS WKWebView disables HTML5/WebKit Picture-in-Picture by default
		   unless WKPreferences enables allowsPictureInPictureMediaPlayback. */
		@try {
			if ([cfg.preferences respondsToSelector:NSSelectorFromString(@"_setAllowsPictureInPictureMediaPlayback:")])
				[cfg.preferences setValue:@YES forKey:@"allowsPictureInPictureMediaPlayback"];
			if ([cfg.preferences respondsToSelector:NSSelectorFromString(@"_setFullScreenEnabled:")])
				[cfg.preferences setValue:@YES forKey:@"fullScreenEnabled"];
			if ([cfg.preferences respondsToSelector:NSSelectorFromString(@"_setDeveloperExtrasEnabled:")])
				[cfg.preferences setValue:@YES forKey:@"developerExtrasEnabled"];
		} @catch (NSException *ignored) {
			(void) ignored;
		}
		if (wv->ephemeral) {
			cfg.websiteDataStore = [WKWebsiteDataStore nonPersistentDataStore];
		} else if (profile_dir && profile_dir[0]) {
			if (@available(macOS 14.0, *)) {
				if ([WKWebsiteDataStore respondsToSelector:@selector(dataStoreForIdentifier:)]) {
					NSUUID *uuid = egfx_uuid_from_profile(profile_dir);
					cfg.websiteDataStore = [WKWebsiteDataStore dataStoreForIdentifier:uuid];
				} else {
					cfg.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
				}
			} else {
				cfg.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
			}
		} else {
			cfg.websiteDataStore = [WKWebsiteDataStore defaultDataStore];
		}
		egfx_macos_apply_proxy(cfg.websiteDataStore,
		                       (cfg_in && cfg_in->proxy) ? cfg_in->proxy : NULL);

		/* Register shared document-start JS bridge and message handler. */
		WKUserContentController *ucc = cfg.userContentController ?: [[WKUserContentController alloc] init];
		cfg.userContentController = ucc;
		[ucc addScriptMessageHandler:del name:@"egfx"];
		char *full_c = egfx_wv_build_bootstrap_js(NULL);
		if (full_c) {
			NSString *full_js = [NSString stringWithUTF8String:full_c];
			free(full_c);
			if (full_js) {
				NSString *mac_js = [@"window.__egfxHasDocPip=true;\n" stringByAppendingString:full_js];
				WKUserScript *us = [[WKUserScript alloc] initWithSource:mac_js
				                                          injectionTime:WKUserScriptInjectionTimeAtDocumentStart
				                                       forMainFrameOnly:YES];
				wv->bootstrap_script = us;
				[ucc addUserScript:us];
			}
		}

		NSRect bounds = parent.bounds;
		if (bounds.size.width < 1.0 || bounds.size.height < 1.0)
			bounds = NSMakeRect(0, 0, 640, 480);

		EgfxWKWebView *view = [[EgfxWKWebView alloc] initWithFrame:bounds configuration:cfg];
		view.owner = wv;
		view.applicationShortcuts = cfg_in && cfg_in->application_shortcuts;
		view.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
		view.allowsMagnification = YES;
		view.allowsBackForwardNavigationGestures = YES;
		if (@available(macOS 13.3, *)) {
			if ([view respondsToSelector:@selector(setInspectable:)])
				view.inspectable = YES;
		}
		view.navigationDelegate = del;
		view.UIDelegate = del;
		if (cfg_in && cfg_in->user_agent && cfg_in->user_agent[0]) {
			NSString *ua = [NSString stringWithUTF8String:cfg_in->user_agent];
			if (ua && ua.length > 0)
				view.customUserAgent = ua;
		}

		for (NSString *k in egfx_wv_kvo_keys()) {
			[view addObserver:del
			       forKeyPath:k
			          options:NSKeyValueObservingOptionNew
			          context:kEgfxWvKVOContext];
		}
		view.postsFrameChangedNotifications = YES;
		[[NSNotificationCenter defaultCenter] addObserver:del
		                                         selector:@selector(egfxWebViewFrameDidChange:)
		                                             name:NSViewFrameDidChangeNotification
		                                           object:view];

		wv->webview = view;
		wv->delegate = del;
		egfx_wv_scheme_policy_init(&wv->scheme_policy);
		if (cfg_in) {
			const char *def = (cfg_in->color_scheme_default && cfg_in->color_scheme_default[0])
				? cfg_in->color_scheme_default : cfg_in->color_scheme;
			egfx_wv_scheme_policy_set(&wv->scheme_policy, def, cfg_in->color_scheme_overrides);
		}
		if (cfg_in && cfg_in->color_scheme && cfg_in->color_scheme[0])
			egfx_wv_set_color_scheme(wv, cfg_in->color_scheme);
		[parent addSubview:view];

		/* Automatically invalidate stale HTTP disk/memory cache (preserving
		   cookies and logins) whenever the profile's effective UA changes
		   (e.g. upgrading from an older version or macOS Safari update). */
		if (!wv->ephemeral && profile_dir && profile_dir[0]) {
			NSString *pdir = [NSString stringWithUTF8String:profile_dir];
			if (pdir && pdir.length > 0) {
				NSString *eff = (view.customUserAgent && view.customUserAgent.length > 0)
					? view.customUserAgent
					: egfx_macos_default_safari_app_name();
				NSString *stamp_path = [pdir stringByAppendingPathComponent:@".ua-cache-stamp"];
				NSString *prev = [NSString stringWithContentsOfFile:stamp_path
				                                           encoding:NSUTF8StringEncoding
				                                              error:nil];
				NSString *prev_trim = prev
					? [prev stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]]
					: nil;
				if (!prev_trim || ![prev_trim isEqualToString:eff]) {
					WKWebsiteDataStore *store = view.configuration.websiteDataStore;
					if (store) {
						wv->cache_flush_pending++;
						EgfxWKWebView *captured_view = view;
						[store removeDataOfTypes:egfx_macos_cache_data_types()
						           modifiedSince:[NSDate dateWithTimeIntervalSince1970:0.0]
						       completionHandler:^{
							egfx_macos_write_ua_stamp(pdir, eff);
							egfx_macos_finish_cache_flush(captured_view);
						}];
					}
				}
			}
		}
		return wv;
	}
}

void
egfx_wv_resize (egfx_wv_t *wv, int phys_w, int phys_h, double scale)
{
	(void) phys_w; (void) phys_h; (void) scale;
	if (!wv || wv->destroyed || !wv->webview)
		return;
	@autoreleasepool {
		egfx_macos_sync_layout(wv);
	}
}

void
egfx_wv_destroy (egfx_wv_t *wv)
{
	if (!wv)
		return;
	wv->destroyed = true;
	@autoreleasepool {
		/* Flush all pending completionHandlers so WebKit never asserts on dealloc. */
		for (NSNumber *k in [wv->pending_dialogs allKeys])
			[wv->pending_dialogs[k] completeWithOk:NO text:nil];
		[wv->pending_dialogs removeAllObjects];

		for (NSNumber *k in [wv->pending_auths allKeys])
			[wv->pending_auths[k] completeWithOk:NO user:@"" pass:@""];
		[wv->pending_auths removeAllObjects];

		for (NSNumber *k in [wv->pending_perms allKeys])
			[wv->pending_perms[k] completeWithAllow:NO];
		[wv->pending_perms removeAllObjects];

		for (NSNumber *k in [wv->pending_files allKeys])
			[wv->pending_files[k] completeWithURLs:nil];
		[wv->pending_files removeAllObjects];

		EgfxWKDelegate *del = wv->delegate;
		for (NSNumber *k in [wv->downloads allKeys]) {
			EgfxWKDownloadItem *it = wv->downloads[k];
			if (del)
				[del detachDownloadProgress:it];
			if (@available(macOS 11.3, *)) {
				WKDownload *dl = (WKDownload *) it.download;
				if (dl) {
					dl.delegate = nil;
					[dl cancel:nil];
				}
			}
		}
		[wv->downloads removeAllObjects];

		if (wv->doc_pip) {
			[wv->doc_pip closeNow];
			wv->doc_pip = nil;
		}
		if (wv->popups) {
			NSArray<EgfxWKPopupController *> *plist = [wv->popups copy];
			[wv->popups removeAllObjects];
			for (EgfxWKPopupController *pc in plist)
				[pc closeNow];
			wv->popups = nil;
		}
		egfx_macos_close_inspector(wv);
		EgfxWKWebView *view = wv->webview;
		if (view) {
			if ([view egfxIsFocusedInWindow]
			    || egfx_macos_view_has_focus(wv->parent_view))
				egfx_macos_restore_emacs_focus(wv->parent_view ?: view);
			[view egfxDetachWindowObserver];
			if (del) {
				[[NSNotificationCenter defaultCenter] removeObserver:del];
				for (NSString *k in egfx_wv_kvo_keys()) {
					@try {
						[view removeObserver:del
						          forKeyPath:k
						             context:kEgfxWvKVOContext];
					} @catch (NSException *ex) {
						(void) ex;
					}
				}
			}
			[view.configuration.userContentController removeScriptMessageHandlerForName:@"egfx"];
			[view.configuration.userContentController removeAllUserScripts];
			[view.configuration.userContentController removeAllContentRuleLists];
			if (@available(macOS 12.0, *)) {
				if ([view respondsToSelector:@selector(closeAllMediaPresentationsWithCompletionHandler:)])
					[view closeAllMediaPresentationsWithCompletionHandler:nil];
			}
			[view stopLoading];
			view.navigationDelegate = nil;
			view.UIDelegate = nil;
			view.owner = NULL;
			[view removeFromSuperview];
		}
		if (del)
			del.owner = NULL;
		wv->webview = nil;
		wv->delegate = nil;
		wv->bootstrap_script = nil;
		wv->parent_view = nil;
		wv->downloads = nil;
		wv->pending_dialogs = nil;
		wv->pending_auths = nil;
		wv->pending_perms = nil;
		wv->pending_files = nil;
		wv->deferred_url = nil;
		wv->last_nav_url = nil;
	}
	egfx_wv_scheme_policy_free(&wv->scheme_policy);
	free(wv->profile_dir);
	free(wv->download_dir);
	free(wv);
}

bool
egfx_wv_load_url (egfx_wv_t *wv, const char *url)
{
	if (!wv || wv->destroyed || !wv->webview || !url || !url[0])
		return false;
	egfx_wv_set_color_scheme(wv, egfx_wv_scheme_policy_resolve(&wv->scheme_policy, url));
	@autoreleasepool {
		NSString *str = [NSString stringWithUTF8String:url];
		NSURL *nsurl = str ? [NSURL URLWithString:str] : nil;
		if (!nsurl && str) {
			NSString *enc = [str stringByAddingPercentEncodingWithAllowedCharacters:
			                 [NSCharacterSet URLFragmentAllowedCharacterSet]];
			if (enc)
				nsurl = [NSURL URLWithString:enc];
		}
		if (!nsurl)
			return false;
		if (wv->cache_flush_pending > 0) {
			wv->deferred_url = nsurl;
			return true;
		}
		if (nsurl.isFileURL) {
			NSURL *base = (nsurl.path && nsurl.path.length > 0)
				? [NSURL fileURLWithPath:nsurl.path] : nsurl;
			NSURL *dir = [base URLByDeletingLastPathComponent];
			[wv->webview loadFileURL:nsurl allowingReadAccessToURL:dir ?: base];
		} else {
			NSURLRequest *req = [NSURLRequest requestWithURL:nsurl];
			[wv->webview loadRequest:req];
		}
		return true;
	}
}

bool
egfx_wv_load_html (egfx_wv_t *wv, const char *html, const char *base_url)
{
	if (!wv || wv->destroyed || !wv->webview || !html)
		return false;
	@autoreleasepool {
		NSString *str = [NSString stringWithUTF8String:html];
		if (!str)
			return false;
		NSURL *base = nil;
		if (base_url && base_url[0]) {
			NSString *bs = [NSString stringWithUTF8String:base_url];
			if (bs)
				base = [NSURL URLWithString:bs];
		}
		wv->deferred_url = nil;
		wv->deferred_reload_origin = false;
		[wv->webview loadHTMLString:str baseURL:base];
		return true;
	}
}

bool
egfx_wv_go_back (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (!wv->webview.canGoBack)
			return false;
		wv->deferred_url = nil;
		wv->deferred_reload_origin = false;
		[wv->webview goBack];
		return true;
	}
}

bool
egfx_wv_go_forward (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (!wv->webview.canGoForward)
			return false;
		wv->deferred_url = nil;
		wv->deferred_reload_origin = false;
		[wv->webview goForward];
		return true;
	}
}

bool
egfx_wv_reload (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (wv->cache_flush_pending > 0) {
			wv->deferred_reload_origin = true;
			return true;
		}
		[wv->webview reload];
		return true;
	}
}

bool
egfx_wv_reload_bypass_cache (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (wv->cache_flush_pending > 0) {
			wv->deferred_reload_origin = true;
			return true;
		}
		[wv->webview reloadFromOrigin];
		return true;
	}
}

bool
egfx_wv_stop (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		wv->deferred_url = nil;
		wv->deferred_reload_origin = false;
		[wv->webview stopLoading];
		return true;
	}
}

bool
egfx_wv_set_zoom (egfx_wv_t *wv, double zoom)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	if (zoom < 0.25) zoom = 0.25;
	if (zoom > 5.0)  zoom = 5.0;
	@autoreleasepool {
		wv->webview.pageZoom = (CGFloat) zoom;
		return true;
	}
}

/* Scroll by delivering a synthetic wheel event to the WKWebView, so the
   scroll runs through WebKit's async scrolling like a real mouse wheel.
   Scrolling from JavaScript (`scrollBy') leaves composited overflow
   scrollers, such as a horizontally overflowing <pre>, with stale tiles:
   their text vanishes at some scroll positions.  DX and DY are CSS pixels,
   or with PAGE non-nil fractions of the viewport size.  The event lands at
   viewport point X, Y in CSS pixels, so it scrolls the container there, or
   at the view's centre when either is negative.  */
bool
egfx_wv_scroll_wheel (egfx_wv_t *wv, double dx, double dy, bool page,
                      double x, double y)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		WKWebView *view = wv->webview;
		if (!view.window || [view isHiddenOrHasHiddenAncestor])
			return false;
		NSSize size = view.bounds.size;
		if (size.width <= 0.0 || size.height <= 0.0)
			return false;
		CGFloat zoom = view.pageZoom > 0 ? view.pageZoom : 1.0;
		CGFloat px = page ? dx * size.width : dx * zoom;
		CGFloat py = page ? dy * size.height : dy * zoom;
		/* Wheel deltas are positive towards the top/left of the page.  */
		CGEventRef cg = CGEventCreateScrollWheelEvent2(
			NULL, kCGScrollEventUnitPixel, 2,
			(int32_t) lround(-py), (int32_t) lround(-px), 0);
		if (!cg)
			return false;
		CGEventSetFlags(cg, 0);
		/* The event has no window, so AppKit reports its screen location
		   as `locationInWindow'.  Put it at the target point in window
		   coordinates, which is where WebKit then hit-tests.  CG locations
		   are measured from the top of the primary screen.  */
		NSRect r = [view convertRect:view.bounds toView:nil];
		NSPoint at = NSMakePoint(NSMidX(r), NSMidY(r));
		if (x >= 0 && y >= 0) {
			CGFloat vx = fmax(0.0, fmin(x * zoom, size.width - 1.0));
			CGFloat vy = fmax(0.0, fmin(y * zoom, size.height - 1.0));
			at = [view convertPoint:NSMakePoint(vx, view.isFlipped ? vy : size.height - vy)
			                 toView:nil];
		}
		NSScreen *primary = NSScreen.screens.firstObject;
		CGFloat top = primary ? NSMaxY(primary.frame) : 0.0;
		CGEventSetLocation(cg, CGPointMake(at.x, top - at.y));
		NSEvent *ev = [NSEvent eventWithCGEvent:cg];
		CFRelease(cg);
		if (!ev)
			return false;
		[view scrollWheel:ev];
		return true;
	}
}

static NSString *
egfx_js_result_to_nsstr (id res)
{
	if (!res || res == [NSNull null])
		return @"";
	if ([res isKindOfClass:[NSString class]])
		return (NSString *) res;
	if ([res isKindOfClass:[NSNumber class]]) {
		if (CFGetTypeID((__bridge CFTypeRef) res) == CFBooleanGetTypeID())
			return [(NSNumber *) res boolValue] ? @"true" : @"false";
		return [(NSNumber *) res stringValue];
	}
	if ([NSJSONSerialization isValidJSONObject:res]) {
		NSData *data = [NSJSONSerialization dataWithJSONObject:res options:0 error:nil];
		if (data) {
			NSString *s = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
			if (s)
				return s;
		}
	}
	return [res description] ?: @"";
}

bool
egfx_wv_eval_js (egfx_wv_t *wv, int64_t req_id, const char *script)
{
	if (!wv || wv->destroyed || !wv->webview || !script)
		return false;
	@autoreleasepool {
		NSString *code = [NSString stringWithUTF8String:script];
		if (!code)
			return false;
		/* Match WebKitGTK and WebView2: ID zero requests no result. */
		if (req_id <= 0) {
			[wv->webview evaluateJavaScript:code completionHandler:nil];
			return true;
		}
		EgfxWKDelegate *del = wv->delegate;
		[wv->webview evaluateJavaScript:code completionHandler:^(id result, NSError *error) {
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed || !live->cbs.on_js_result)
				return;
			if (error) {
				const char *msg = error.localizedDescription
					? [error.localizedDescription UTF8String] : "JavaScript error";
				live->cbs.on_js_result(live->cb_ctx, req_id, false, msg ? msg : "");
			} else {
				NSString *s = egfx_js_result_to_nsstr(result);
				const char *u = [s UTF8String];
				live->cbs.on_js_result(live->cb_ctx, req_id, true, u ? u : "");
			}
		}];
		return true;
	}
}

bool
egfx_wv_find (egfx_wv_t *wv, const char *query, bool backward, bool case_sensitive)
{
	if (!wv || wv->destroyed || !wv->webview || !query)
		return false;
	@autoreleasepool {
		NSString *q = [NSString stringWithUTF8String:query];
		if (!q || q.length == 0)
			return egfx_wv_find_clear(wv);
		EgfxWKDelegate *del = wv->delegate;
		char *js_c = egfx_wv_build_find_js(query, backward, case_sensitive);
		if (!js_c)
			return false;
		NSString *js = [NSString stringWithUTF8String:js_c];
		free(js_c);
		if (!js)
			return false;
		[wv->webview evaluateJavaScript:js completionHandler:^(id res, NSError *err) {
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed)
				return;
			BOOL handled = (!err && [res isKindOfClass:[NSNumber class]] && [(NSNumber *) res boolValue]);
			if (!handled) {
				if (@available(macOS 11.0, *)) {
					WKFindConfiguration *fc = [[WKFindConfiguration alloc] init];
					fc.backwards = backward ? YES : NO;
					fc.caseSensitive = case_sensitive ? YES : NO;
					fc.wraps = YES;
					[live->webview findString:q withConfiguration:fc
					        completionHandler:^(WKFindResult *fres) {
						egfx_wv_t *l2 = del.owner;
						if (!l2 || l2->destroyed || !l2->cbs.on_find_result)
							return;
						bool found = fres && fres.matchFound;
						l2->cbs.on_find_result(l2->cb_ctx, found, found ? 1 : 0, found ? 1 : 0);
					}];
				}
			}
		}];
		return true;
	}
}

bool
egfx_wv_find_clear (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		NSString *js = [NSString stringWithUTF8String:egfx_wv_find_clear_js()];
		if (js)
			[wv->webview evaluateJavaScript:js completionHandler:nil];
		return true;
	}
}

bool
egfx_wv_focus (egfx_wv_t *wv, bool focus_web)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		NSWindow *win = wv->webview.window;
		if (!win)
			return false;
		wv->allow_web_focus = focus_web;
		if (focus_web)
			[win makeFirstResponder:wv->webview];
		else if ([wv->webview egfxIsFocusedInWindow]
		         || egfx_macos_view_has_focus(egfx_macos_inspector_attached_view(wv)))
			egfx_macos_restore_emacs_focus(wv->parent_view ?: wv->webview);
		egfx_wv_sync_focus_state(wv);
		return true;
	}
}

bool
egfx_wv_set_application_shortcuts (egfx_wv_t *wv, bool enabled)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	wv->webview.applicationShortcuts = enabled;
	return true;
}

bool
egfx_wv_is_focused (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		return [wv->webview egfxIsFocusedInWindow] ? true : false;
	}
}

char *
egfx_wv_copy_url (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return egfx_nsstr_dup(@"");
	@autoreleasepool {
		return egfx_nsstr_dup(wv->webview.URL.absoluteString ?: @"");
	}
}

char *
egfx_wv_copy_title (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return egfx_nsstr_dup(@"");
	@autoreleasepool {
		return egfx_nsstr_dup(wv->webview.title ?: @"");
	}
}

bool
egfx_wv_download_cancel (egfx_wv_t *wv, int64_t dl_id)
{
	if (!wv || wv->destroyed || !wv->downloads)
		return false;
	@autoreleasepool {
		EgfxWKDownloadItem *item = wv->downloads[@(dl_id)];
		if (!item)
			return false;
		item.canceled = YES;
		if (@available(macOS 11.3, *)) {
			WKDownload *dl = (WKDownload *) item.download;
			if (dl) {
				EgfxWKDelegate *del = wv->delegate;
				[dl cancel:^(NSData *resumeData) {
					(void) resumeData;
					dispatch_async(dispatch_get_main_queue(), ^{
						egfx_wv_t *live = del ? del.owner : NULL;
						if (!live || live->destroyed)
							return;
						[del detachDownloadProgress:item];
						if (live->downloads[@(dl_id)]) {
							[live->downloads removeObjectForKey:@(dl_id)];
							egfx_wv_emit_download(live, item, "canceled", "Canceled");
						}
					});
				}];
				return true;
			}
		}
		return false;
	}
}

bool
egfx_wv_file_chooser_respond (egfx_wv_t *wv, int64_t req_id,
                              bool ok, const char *const *paths, size_t npaths)
{
	if (!wv || wv->destroyed || !wv->pending_files)
		return false;
	@autoreleasepool {
		EgfxWKPendingFileChooser *item = wv->pending_files[@(req_id)];
		if (!item)
			return false;
		[wv->pending_files removeObjectForKey:@(req_id)];
		if (!ok || !paths || npaths == 0) {
			[item completeWithURLs:nil];
			return true;
		}
		NSMutableArray<NSURL *> *urls = [NSMutableArray arrayWithCapacity:npaths];
		for (size_t i = 0; i < npaths; i++) {
			if (!paths[i] || !paths[i][0])
				continue;
			NSString *p = [NSString stringWithUTF8String:paths[i]];
			if (p)
				[urls addObject:[NSURL fileURLWithPath:p]];
		}
		[item completeWithURLs:(urls.count > 0 ? urls : nil)];
		return true;
	}
}

bool
egfx_wv_permission_respond (egfx_wv_t *wv, int64_t req_id, bool allow)
{
	if (!wv || wv->destroyed || !wv->pending_perms)
		return false;
	@autoreleasepool {
		EgfxWKPendingPerm *item = wv->pending_perms[@(req_id)];
		if (!item)
			return false;
		[wv->pending_perms removeObjectForKey:@(req_id)];
		[item completeWithAllow:(allow ? YES : NO)];
		return true;
	}
}

bool
egfx_wv_auth_respond (egfx_wv_t *wv, int64_t req_id,
                      bool ok, const char *user, const char *pass)
{
	if (!wv || wv->destroyed || !wv->pending_auths)
		return false;
	@autoreleasepool {
		EgfxWKPendingAuth *item = wv->pending_auths[@(req_id)];
		if (!item)
			return false;
		[wv->pending_auths removeObjectForKey:@(req_id)];
		NSString *u = user ? [NSString stringWithUTF8String:user] : @"";
		NSString *p = pass ? [NSString stringWithUTF8String:pass] : @"";
		[item completeWithOk:(ok ? YES : NO) user:(u ?: @"") pass:(p ?: @"")];
		return true;
	}
}

bool
egfx_wv_dialog_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *text)
{
	if (!wv || wv->destroyed || !wv->pending_dialogs)
		return false;
	@autoreleasepool {
		EgfxWKPendingDialog *item = wv->pending_dialogs[@(req_id)];
		if (!item)
			return false;
		[wv->pending_dialogs removeObjectForKey:@(req_id)];
		NSString *t = text ? [NSString stringWithUTF8String:text] : nil;
		[item completeWithOk:(ok ? YES : NO) text:t];
		return true;
	}
}

bool
egfx_wv_set_muted (egfx_wv_t *wv, bool muted)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		wv->muted = muted;
		NSString *js = [NSString stringWithUTF8String:egfx_wv_set_muted_js(muted)];
		if (js)
			[wv->webview evaluateJavaScript:js completionHandler:nil];
		if (wv->cbs.on_audio_changed)
			wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
		return true;
	}
}

bool
egfx_wv_set_user_agent (egfx_wv_t *wv, const char *ua)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (!ua || !ua[0]) {
			wv->webview.customUserAgent = nil;
		} else {
			NSString *ns = [NSString stringWithUTF8String:ua];
			wv->webview.customUserAgent = (ns && ns.length > 0) ? ns : nil;
		}
		NSString *pdir = (!wv->ephemeral && wv->profile_dir && wv->profile_dir[0])
			? [NSString stringWithUTF8String:wv->profile_dir] : nil;
		NSString *eff = (wv->webview.customUserAgent && wv->webview.customUserAgent.length > 0)
			? wv->webview.customUserAgent
			: egfx_macos_default_safari_app_name();
		WKWebsiteDataStore *store = wv->webview.configuration.websiteDataStore;
		if (store) {
			wv->cache_flush_pending++;
			EgfxWKWebView *captured_view = wv->webview;
			[store removeDataOfTypes:egfx_macos_cache_data_types()
			           modifiedSince:[NSDate dateWithTimeIntervalSince1970:0.0]
			       completionHandler:^{
				egfx_macos_write_ua_stamp(pdir, eff);
				egfx_macos_finish_cache_flush(captured_view);
			}];
		}
		return true;
	}
}

bool
egfx_wv_set_content_rules (egfx_wv_t *wv, const char *rules_json)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		WKUserContentController *ucc = wv->webview.configuration.userContentController;
		if (!ucc)
			return false;
		uint64_t gen = ++wv->rules_gen;
		if (!rules_json || !rules_json[0]) {
			[ucc removeAllContentRuleLists];
			return true;
		}
		NSString *jsonStr = [NSString stringWithUTF8String:rules_json];
		if (!jsonStr || jsonStr.length == 0) {
			[ucc removeAllContentRuleLists];
			return true;
		}
		uint64_t hash = egfx_wv_fnv1a_64(rules_json);
		NSString *ident = [NSString stringWithFormat:@"egfx-rules-%016llx",
		                   (unsigned long long) hash];
		if (!g_macos_rule_cache)
			g_macos_rule_cache = [[NSMutableDictionary alloc] init];
		WKContentRuleList *cached = (WKContentRuleList *) g_macos_rule_cache[ident];
		if (cached) {
			[ucc removeAllContentRuleLists];
			[ucc addContentRuleList:cached];
			return true;
		}
		WKContentRuleListStore *store = [WKContentRuleListStore defaultStore];
		if (!store)
			return false;
		EgfxWKDelegate *del = wv->delegate;
		[store compileContentRuleListForIdentifier:ident
		                    encodedContentRuleList:jsonStr
		                         completionHandler:^(WKContentRuleList *ruleList, NSError *error) {
			(void) error;
			if (!ruleList)
				return;
			if (!g_macos_rule_cache)
				g_macos_rule_cache = [[NSMutableDictionary alloc] init];
			if (g_macos_rule_cache.count > 16)
				[g_macos_rule_cache removeAllObjects];
			g_macos_rule_cache[ident] = ruleList;
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed || !live->webview || live->rules_gen != gen)
				return;
			WKUserContentController *lucc = live->webview.configuration.userContentController;
			if (lucc) {
				[lucc removeAllContentRuleLists];
				[lucc addContentRuleList:ruleList];
			}
		}];
		return true;
	}
}

bool
egfx_wv_clear_data (egfx_wv_t *wv, const char *types_csv, double since_epoch)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		WKWebsiteDataStore *store = wv->webview.configuration.websiteDataStore;
		if (!store)
			return false;
		NSMutableSet<NSString *> *types = [NSMutableSet set];
		bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
		if (want_all) {
			[types unionSet:[WKWebsiteDataStore allWebsiteDataTypes]];
		} else {
			if (strstr(types_csv, "cookies") != NULL)
				[types addObject:WKWebsiteDataTypeCookies];
			if (strstr(types_csv, "cache") != NULL) {
				[types addObject:WKWebsiteDataTypeDiskCache];
				[types addObject:WKWebsiteDataTypeMemoryCache];
				[types addObject:WKWebsiteDataTypeOfflineWebApplicationCache];
				if (@available(macOS 11.3, *))
					[types addObject:WKWebsiteDataTypeFetchCache];
			}
			if (strstr(types_csv, "storage") != NULL) {
				[types addObject:WKWebsiteDataTypeLocalStorage];
				[types addObject:WKWebsiteDataTypeSessionStorage];
				[types addObject:WKWebsiteDataTypeIndexedDBDatabases];
				[types addObject:WKWebsiteDataTypeWebSQLDatabases];
			}
		}
		if (types.count == 0)
			return true;
		NSDate *since = (since_epoch > 0.0)
			? [NSDate dateWithTimeIntervalSince1970:since_epoch]
			: [NSDate dateWithTimeIntervalSince1970:0.0];
		bool touches_cache = want_all || (types_csv && strstr(types_csv, "cache") != NULL);
		if (touches_cache) {
			wv->cache_flush_pending++;
			EgfxWKWebView *captured_view = wv->webview;
			[store removeDataOfTypes:types modifiedSince:since completionHandler:^{
				egfx_macos_finish_cache_flush(captured_view);
			}];
		} else {
			[store removeDataOfTypes:types modifiedSince:since completionHandler:^{}];
		}
		return true;
	}
}

bool
egfx_wv_clear_site_data (egfx_wv_t *wv, int64_t req_id,
                         const char *origin, const char *domain,
                         const char *types_csv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	char target[256];
	if (!((domain && domain[0] && egfx_wv_extract_host(domain, target, sizeof target))
	      || (origin && origin[0] && egfx_wv_extract_host(origin, target, sizeof target))))
		return false;
	@autoreleasepool {
		WKWebsiteDataStore *store = wv->webview.configuration.websiteDataStore;
		if (!store)
			return false;
		NSMutableSet<NSString *> *types = [NSMutableSet set];
		bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
		bool want_cookies = want_all || (types_csv && strstr(types_csv, "cookies") != NULL);
		bool want_cache = want_all || (types_csv && strstr(types_csv, "cache") != NULL);
		bool want_storage = want_all || (types_csv && strstr(types_csv, "storage") != NULL);
		if (want_all) {
			[types unionSet:[WKWebsiteDataStore allWebsiteDataTypes]];
		} else {
			if (want_cookies)
				[types addObject:WKWebsiteDataTypeCookies];
			if (want_cache) {
				[types addObject:WKWebsiteDataTypeDiskCache];
				[types addObject:WKWebsiteDataTypeMemoryCache];
				[types addObject:WKWebsiteDataTypeOfflineWebApplicationCache];
				if (@available(macOS 11.3, *))
					[types addObject:WKWebsiteDataTypeFetchCache];
			}
			if (want_storage) {
				[types addObject:WKWebsiteDataTypeLocalStorage];
				[types addObject:WKWebsiteDataTypeSessionStorage];
				[types addObject:WKWebsiteDataTypeIndexedDBDatabases];
				[types addObject:WKWebsiteDataTypeWebSQLDatabases];
			}
		}
		EgfxWKDelegate *del = wv->delegate;
		if (types.count == 0) {
			if (req_id > 0) {
				dispatch_async(dispatch_get_main_queue(), ^{
					egfx_wv_t *live = del.owner;
					if (live && !live->destroyed && live->cbs.on_site_data_cleared)
						live->cbs.on_site_data_cleared(live->cb_ctx, req_id, true, "");
				});
			}
			return true;
		}
		NSString *matchDomain = [NSString stringWithUTF8String:target];
		if (!matchDomain || matchDomain.length == 0)
			return false;
		dispatch_group_t grp = dispatch_group_create();

		/* 1. Remove matching WKWebsiteDataRecords (cache, storage, cookies). */
		dispatch_group_enter(grp);
		[store fetchDataRecordsOfTypes:types
		             completionHandler:^(NSArray<WKWebsiteDataRecord *> *records) {
			NSMutableArray<WKWebsiteDataRecord *> *matched = [NSMutableArray array];
			const char *dom_c = matchDomain.UTF8String;
			for (WKWebsiteDataRecord *rec in records) {
				const char *dn = rec.displayName.UTF8String;
				if (dn && egfx_wv_domain_matches(dn, dom_c))
					[matched addObject:rec];
			}
			if (matched.count > 0) {
				dispatch_group_enter(grp);
				[store removeDataOfTypes:types
				          forDataRecords:matched
				       completionHandler:^{
					dispatch_group_leave(grp);
				}];
			}
			dispatch_group_leave(grp);
		}];

		/* 2. Also remove matching cookies directly from WKHTTPCookieStore so
		   localhost / IP / freshly injected HttpOnly cookies are always wiped. */
		WKHTTPCookieStore *cookieStore = want_cookies ? store.httpCookieStore : nil;
		if (cookieStore) {
			dispatch_group_enter(grp);
			[cookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
				const char *dom_c = matchDomain.UTF8String;
				for (NSHTTPCookie *c in cookies) {
					const char *cd = c.domain.UTF8String;
					if (cd && egfx_wv_domain_matches(cd, dom_c)) {
						dispatch_group_enter(grp);
						[cookieStore deleteCookie:c completionHandler:^{
							dispatch_group_leave(grp);
						}];
					}
				}
				dispatch_group_leave(grp);
			}];
		}

		if (want_cache)
			wv->cache_flush_pending++;
		EgfxWKWebView *captured_view = want_cache ? wv->webview : nil;
		dispatch_group_notify(grp, dispatch_get_main_queue(), ^{
			if (captured_view)
				egfx_macos_finish_cache_flush(captured_view);
			if (req_id > 0) {
				egfx_wv_t *live = del.owner;
				if (live && !live->destroyed && live->cbs.on_site_data_cleared)
					live->cbs.on_site_data_cleared(live->cb_ctx, req_id, true, "");
			}
		});
		return true;
	}
}

static bool
egfx_macos_query_cookies (egfx_wv_t *wv, int64_t req_id,
                          const char *url_or_domain, bool include_values)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	char filter_host[256];
	bool has_filter = (url_or_domain && url_or_domain[0]
	                   && egfx_wv_extract_host(url_or_domain, filter_host, sizeof filter_host));
	@autoreleasepool {
		WKWebsiteDataStore *store = wv->webview.configuration.websiteDataStore;
		WKHTTPCookieStore *cookieStore = store ? store.httpCookieStore : nil;
		if (!cookieStore)
			return false;
		EgfxWKDelegate *del = wv->delegate;
		NSString *filterStr = has_filter ? [NSString stringWithUTF8String:filter_host] : nil;
		[cookieStore getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed || !live->cbs.on_cookies_list)
				return;
			egfx_wv_strbuf_t sb;
			egfx_wv_sb_init(&sb);
			egfx_wv_sb_append(&sb, "[");
			bool first = true;
			const char *f_c = filterStr ? filterStr.UTF8String : NULL;
			for (NSHTTPCookie *c in cookies) {
				const char *cd = c.domain.UTF8String;
				if (f_c && (!cd || !egfx_wv_domain_matches(cd, f_c)))
					continue;
				const char *cn = c.name.UTF8String;
				const char *cp = c.path.UTF8String;
				double exp = c.expiresDate ? [c.expiresDate timeIntervalSince1970] : 0.0;
				if (include_values) {
					const char *cv = c.value ? c.value.UTF8String : "";
					const char *ss = "";
					if (@available(macOS 10.15, *)) {
						NSHTTPCookieStringPolicy pol = c.sameSitePolicy;
						if (pol) {
							if ([pol isEqualToString:NSHTTPCookieSameSiteStrict])
								ss = "Strict";
							else if ([pol isEqualToString:NSHTTPCookieSameSiteLax])
								ss = "Lax";
							else if ([pol caseInsensitiveCompare:@"None"] == NSOrderedSame)
								ss = "None";
						}
					}
					egfx_wv_sb_append_cookie_export_json(&sb, &first,
					                                     cn ? cn : "",
					                                     cv ? cv : "",
					                                     cd ? cd : "",
					                                     cp ? cp : "/",
					                                     c.isSecure ? true : false,
					                                     c.isHTTPOnly ? true : false,
					                                     c.isSessionOnly ? true : false,
					                                     exp,
					                                     ss);
				} else {
					size_t vlen = c.value ? (size_t) [c.value lengthOfBytesUsingEncoding:NSUTF8StringEncoding] : 0;
					egfx_wv_sb_append_cookie_json(&sb, &first,
					                              cn ? cn : "",
					                              cd ? cd : "",
					                              cp ? cp : "/",
					                              c.isSecure ? true : false,
					                              c.isHTTPOnly ? true : false,
					                              c.isSessionOnly ? true : false,
					                              exp,
					                              vlen);
				}
			}
			egfx_wv_sb_append(&sb, "]");
			if (!sb.oom && sb.buf)
				live->cbs.on_cookies_list(live->cb_ctx, req_id, true, sb.buf, "");
			else
				live->cbs.on_cookies_list(live->cb_ctx, req_id, false, "[]", "out of memory");
			egfx_wv_sb_free(&sb);
		}];
		return true;
	}
}

bool
egfx_wv_get_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return egfx_macos_query_cookies(wv, req_id, url_or_domain, false);
}

bool
egfx_wv_export_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return egfx_macos_query_cookies(wv, req_id, url_or_domain, true);
}

bool
egfx_wv_delete_profile_store (const char *profile_dir)
{
	if (!profile_dir || !profile_dir[0])
		return false;
	/* WebKit's WKWebsiteDataStore API requires a live AppKit GUI session.
	   In headless --batch or TTY Emacs (NSApp == nil), calling it can abort. */
	if (!NSApp)
		return false;
	@autoreleasepool {
		if (@available(macOS 14.0, *)) {
			if ([WKWebsiteDataStore respondsToSelector:@selector(dataStoreForIdentifier:)]
			    && [WKWebsiteDataStore respondsToSelector:@selector(removeDataStoreForIdentifier:completionHandler:)]) {
				NSUUID *uuid = egfx_uuid_from_profile(profile_dir);
				__block BOOL ok = YES;
				void (^doRemove)(void) = ^{
					@try {
						/* First flush both in-memory session cookies and disk data from
						   the store so WebKit's Networking process does not retain live
						   session cookies if a profile with the same name is recreated
						   in the same Emacs session. */
						@autoreleasepool {
							WKWebsiteDataStore *store = [WKWebsiteDataStore dataStoreForIdentifier:uuid];
							if (store) {
								__block BOOL cookiesDone = NO;
								__block BOOL dataDone = NO;
								WKHTTPCookieStore *cs = store.httpCookieStore;
								if (cs) {
									[cs getAllCookies:^(NSArray<NSHTTPCookie *> *cookies) {
										if (cookies.count == 0) {
											cookiesDone = YES;
											return;
										}
										dispatch_group_t grp = dispatch_group_create();
										for (NSHTTPCookie *c in cookies) {
											dispatch_group_enter(grp);
											[cs deleteCookie:c completionHandler:^{
												dispatch_group_leave(grp);
											}];
										}
										dispatch_group_notify(grp, dispatch_get_main_queue(), ^{
											cookiesDone = YES;
										});
									}];
								} else {
									cookiesDone = YES;
								}
								[store removeDataOfTypes:[WKWebsiteDataStore allWebsiteDataTypes]
								           modifiedSince:[NSDate distantPast]
								       completionHandler:^{
									dataDone = YES;
								}];
								NSDate *wipeDeadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
								while ((!cookiesDone || !dataDone) && [wipeDeadline timeIntervalSinceNow] > 0.0) {
									[[NSRunLoop mainRunLoop]
									    runMode:NSDefaultRunLoopMode
									 beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
								}
								store = nil;
							}
						}
						__block BOOL done = NO;
						[WKWebsiteDataStore removeDataStoreForIdentifier:uuid
						                               completionHandler:^(NSError *err) {
							/* Ignore errors when the store is already gone or had not yet been flushed. */
							(void) err;
							done = YES;
						}];
						NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:2.0];
						while (!done && [deadline timeIntervalSinceNow] > 0.0) {
							[[NSRunLoop mainRunLoop]
							    runMode:NSDefaultRunLoopMode
							 beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
						}
					} @catch (NSException *ex) {
						(void) ex;
						ok = NO;
					}
				};
				if ([NSThread isMainThread])
					doRemove();
				else
					dispatch_sync(dispatch_get_main_queue(), doRemove);
				return ok ? true : false;
			}
		}
		return true;
	}
}

static NSHTTPCookie *
egfx_macos_make_cookie (const egfx_wv_cookie_t *c)
{
	if (!c || !c->name || !c->name[0] || !c->domain || !c->domain[0])
		return nil;
	NSString *name = [NSString stringWithUTF8String:c->name];
	NSString *val  = [NSString stringWithUTF8String:(c->value ? c->value : "")];
	NSString *dom  = [NSString stringWithUTF8String:c->domain];
	NSString *path = [NSString stringWithUTF8String:((c->path && c->path[0]) ? c->path : "/")];
	if (!name || name.length == 0 || !dom || dom.length == 0)
		return nil;
	if (!val) val = @"";
	if (!path || path.length == 0) path = @"/";

	double nowSec = [[NSDate date] timeIntervalSince1970];
	if (c->expires > 0.0 && c->expires <= nowSec)
		return nil;

	BOOL want_none = (c->same_site && strcasecmp(c->same_site, "None") == 0);
	BOOL eff_secure = c->secure || want_none;

	NSMutableDictionary<NSHTTPCookiePropertyKey, id> *props = [NSMutableDictionary dictionary];
	props[NSHTTPCookieName] = name;
	props[NSHTTPCookieValue] = val;
	props[NSHTTPCookieDomain] = dom;
	props[NSHTTPCookiePath] = path;
	props[NSHTTPCookieVersion] = @"0";
	if (c->expires > 0.0)
		props[NSHTTPCookieExpires] = [NSDate dateWithTimeIntervalSince1970:c->expires];
	if (eff_secure)
		props[NSHTTPCookieSecure] = @"TRUE";
	if (c->http_only)
		props[@"HttpOnly"] = @"TRUE";
	if (c->same_site && c->same_site[0]) {
		if (@available(macOS 10.15, *)) {
			if (strcasecmp(c->same_site, "Strict") == 0)
				props[NSHTTPCookieSameSitePolicy] = NSHTTPCookieSameSiteStrict;
			else if (strcasecmp(c->same_site, "Lax") == 0)
				props[NSHTTPCookieSameSitePolicy] = NSHTTPCookieSameSiteLax;
		}
	}

	NSHTTPCookie *cookie = [NSHTTPCookie cookieWithProperties:props];
	/* Use Set-Cookie parser when HttpOnly or SameSite=None is required. */
	if ((c->http_only && (!cookie || !cookie.isHTTPOnly)) || want_none) {
		NSString *cleanHost = [dom hasPrefix:@"."] ? [dom substringFromIndex:1] : dom;
		NSString *scheme = eff_secure ? @"https" : @"http";
		NSURL *origin = [NSURL URLWithString:[NSString stringWithFormat:@"%@://%@/", scheme, cleanHost]];
		if (origin) {
			NSMutableString *hdr = [NSMutableString stringWithFormat:@"%@=%@; Path=%@", name, val, path];
			if ([dom hasPrefix:@"."])
				[hdr appendFormat:@"; Domain=%@", dom];
			if (c->expires > 0.0) {
				long long maxAge = (long long) (c->expires - nowSec);
				if (maxAge > 0)
					[hdr appendFormat:@"; Max-Age=%lld", maxAge];
			}
			if (eff_secure)
				[hdr appendString:@"; Secure"];
			if (c->http_only)
				[hdr appendString:@"; HttpOnly"];
			if (c->same_site && c->same_site[0]) {
				if (strcasecmp(c->same_site, "Strict") == 0)
					[hdr appendString:@"; SameSite=Strict"];
				else if (strcasecmp(c->same_site, "Lax") == 0)
					[hdr appendString:@"; SameSite=Lax"];
				else if (want_none)
					[hdr appendString:@"; SameSite=None"];
			}
			NSArray<NSHTTPCookie *> *parsed =
				[NSHTTPCookie cookiesWithResponseHeaderFields:@{ @"Set-Cookie": hdr }
				                                       forURL:origin];
			if (parsed.count > 0)
				cookie = parsed.firstObject;
		}
	}
	return cookie;
}

bool
egfx_wv_set_cookies (egfx_wv_t *wv, int64_t req_id,
                     const egfx_wv_cookie_t *cookies, size_t ncookies)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		WKWebsiteDataStore *store = wv->webview.configuration.websiteDataStore;
		WKHTTPCookieStore *cookieStore = store ? store.httpCookieStore : nil;
		if (!cookieStore)
			return false;
		NSMutableArray<NSHTTPCookie *> *built = [NSMutableArray arrayWithCapacity:ncookies];
		for (size_t i = 0; i < ncookies; i++) {
			NSHTTPCookie *c = egfx_macos_make_cookie(&cookies[i]);
			if (c)
				[built addObject:c];
		}
		EgfxWKDelegate *del = wv->delegate;
		int applied = (int) built.count;
		if (applied == 0) {
			if (req_id > 0) {
				dispatch_async(dispatch_get_main_queue(), ^{
					egfx_wv_t *live = del.owner;
					if (live && !live->destroyed && live->cbs.on_cookies_result)
						live->cbs.on_cookies_result(live->cb_ctx, req_id, true, 0, "");
				});
			}
			return true;
		}
		dispatch_group_t grp = dispatch_group_create();
		for (NSHTTPCookie *c in built) {
			dispatch_group_enter(grp);
			[cookieStore setCookie:c completionHandler:^{
				dispatch_group_leave(grp);
			}];
		}
		if (req_id > 0) {
			dispatch_group_notify(grp, dispatch_get_main_queue(), ^{
				egfx_wv_t *live = del.owner;
				if (live && !live->destroyed && live->cbs.on_cookies_result)
					live->cbs.on_cookies_result(live->cb_ctx, req_id, true, applied, "");
			});
		}
		return true;
	}
}

bool
egfx_wv_set_user_scripts (egfx_wv_t *wv, const char *start_js, const char *end_js)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		WKUserContentController *ucc = wv->webview.configuration.userContentController;
		if (!ucc)
			return false;
		[ucc removeAllUserScripts];
		if (wv->bootstrap_script)
			[ucc addUserScript:wv->bootstrap_script];
		if (start_js && start_js[0]) {
			NSString *s = [NSString stringWithUTF8String:start_js];
			if (s && s.length > 0) {
				WKUserScript *us = [[WKUserScript alloc]
					initWithSource:s
					 injectionTime:WKUserScriptInjectionTimeAtDocumentStart
				      forMainFrameOnly:YES];
				[ucc addUserScript:us];
			}
		}
		if (end_js && end_js[0]) {
			NSString *e = [NSString stringWithUTF8String:end_js];
			if (e && e.length > 0) {
				WKUserScript *us = [[WKUserScript alloc]
					initWithSource:e
					 injectionTime:WKUserScriptInjectionTimeAtDocumentEnd
				      forMainFrameOnly:YES];
				[ucc addUserScript:us];
			}
		}
		return true;
	}
}

bool
egfx_wv_set_color_scheme (egfx_wv_t *wv, const char *scheme)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		[CATransaction begin];
		[CATransaction setDisableActions:YES];
		if (scheme && strcmp(scheme, "dark") == 0) {
			NSColor *darkBg = [NSColor colorWithSRGBRed:0.094 green:0.102 blue:0.106 alpha:1.0];
			if (![wv->webview.appearance.name isEqualToString:NSAppearanceNameDarkAqua])
				wv->webview.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
			if (@available(macOS 12.0, *))
				wv->webview.underPageBackgroundColor = darkBg;
			wv->webview.wantsLayer = YES;
			wv->webview.layer.backgroundColor = darkBg.CGColor;
			if (wv->parent_view) {
				wv->parent_view.wantsLayer = YES;
				wv->parent_view.layer.backgroundColor = darkBg.CGColor;
			}
			@try {
				[wv->webview setValue:@NO forKey:@"drawsBackground"];
			} @catch (NSException *ex) {
				(void) ex;
			}
		} else if (scheme && strcmp(scheme, "light") == 0) {
			if (![wv->webview.appearance.name isEqualToString:NSAppearanceNameAqua])
				wv->webview.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
			if (@available(macOS 12.0, *))
				wv->webview.underPageBackgroundColor = [NSColor whiteColor];
			wv->webview.wantsLayer = YES;
			wv->webview.layer.backgroundColor = [NSColor whiteColor].CGColor;
			if (wv->parent_view) {
				wv->parent_view.wantsLayer = YES;
				wv->parent_view.layer.backgroundColor = [NSColor whiteColor].CGColor;
			}
			@try {
				[wv->webview setValue:@YES forKey:@"drawsBackground"];
			} @catch (NSException *ex) {
				(void) ex;
			}
		} else {
			if (wv->webview.appearance != nil)
				wv->webview.appearance = nil;
			if (@available(macOS 12.0, *))
				wv->webview.underPageBackgroundColor = nil;
			if (wv->webview.layer)
				wv->webview.layer.backgroundColor = nil;
			if (wv->parent_view && wv->parent_view.layer)
				wv->parent_view.layer.backgroundColor = nil;
			@try {
				[wv->webview setValue:@YES forKey:@"drawsBackground"];
			} @catch (NSException *ex) {
				(void) ex;
			}
		}
		[CATransaction commit];
		egfx_macos_sync_inspector_appearance(wv);
		return true;
	}
}

bool
egfx_wv_set_color_scheme_policy (egfx_wv_t *wv, const char *default_scheme,
                                 const char *overrides)
{
	if (!wv || wv->destroyed)
		return false;
	egfx_wv_scheme_policy_set(&wv->scheme_policy, default_scheme, overrides);
	return true;
}

bool
egfx_wv_print (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	@autoreleasepool {
		if (@available(macOS 11.0, *)) {
			if ([wv->webview respondsToSelector:@selector(printOperationWithPrintInfo:)]) {
				NSPrintInfo *pi = [[NSPrintInfo sharedPrintInfo] copy];
				NSPrintOperation *op = [wv->webview printOperationWithPrintInfo:pi];
				if (op) {
					op.showsPrintPanel = YES;
					op.showsProgressPanel = YES;
					if (wv->webview.window) {
						[op runOperationModalForWindow:wv->webview.window
						                      delegate:nil
						                didRunSelector:NULL
						                   contextInfo:NULL];
					} else {
						[op runOperation];
					}
					return true;
				}
			}
		}
		[wv->webview evaluateJavaScript:@"window.print();" completionHandler:nil];
		return true;
	}
}

static void
egfx_macos_ensure_parent_dir (NSString *path)
{
	NSString *dir = [path stringByDeletingLastPathComponent];
	if (dir && dir.length > 0) {
		[[NSFileManager defaultManager] createDirectoryAtPath:dir
		                          withIntermediateDirectories:YES
		                                           attributes:nil
		                                                error:nil];
	}
}

bool
egfx_wv_export_pdf (egfx_wv_t *wv, int64_t req_id, const char *path)
{
	if (!wv || wv->destroyed || !wv->webview || !path || !path[0])
		return false;
	@autoreleasepool {
		NSString *nsPath = [NSString stringWithUTF8String:path];
		if (!nsPath || nsPath.length == 0)
			return false;
		egfx_macos_ensure_parent_dir(nsPath);
		EgfxWKDelegate *del = wv->delegate;
		if (@available(macOS 11.0, *)) {
			if ([wv->webview respondsToSelector:@selector(createPDFWithConfiguration:completionHandler:)]) {
				WKPDFConfiguration *pc = [[WKPDFConfiguration alloc] init];
				[wv->webview createPDFWithConfiguration:pc
				                      completionHandler:^(NSData *pdfData, NSError *error) {
					egfx_wv_t *live = del.owner;
					if (!live || live->destroyed || !live->cbs.on_export_result)
						return;
					const char *cp = [nsPath UTF8String] ?: "";
					if (error || !pdfData) {
						const char *em = error.localizedDescription
							? [error.localizedDescription UTF8String] : "PDF export failed";
						live->cbs.on_export_result(live->cb_ctx, req_id, false, "pdf", cp, em ?: "");
						return;
					}
					NSError *werr = nil;
					BOOL wrote = [pdfData writeToFile:nsPath options:NSDataWritingAtomic error:&werr];
					if (!wrote) {
						const char *em = werr.localizedDescription
							? [werr.localizedDescription UTF8String] : "Failed to write PDF file";
						live->cbs.on_export_result(live->cb_ctx, req_id, false, "pdf", cp, em ?: "");
						return;
					}
					live->cbs.on_export_result(live->cb_ctx, req_id, true, "pdf", cp, "");
				}];
				return true;
			}
		}
		return false;
	}
}

static void
egfx_macos_take_snapshot_rect (egfx_wv_t *wv, int64_t req_id, NSString *nsPath,
                               BOOL hasRect, CGRect rect,
                               BOOL restoreScroll, double savedScrollX, double savedScrollY)
{
	if (!wv || wv->destroyed || !wv->webview)
		return;
	EgfxWKDelegate *del = wv->delegate;
	NSRect origFrame = wv->webview.frame;
	BOOL resized = NO;
	if (hasRect && (rect.size.width > origFrame.size.width + 1.0
	                || rect.size.height > origFrame.size.height + 1.0)) {
		/* Temporarily size WKWebView inside its clipping container so WebKit
		   rasterizes off-screen tiles for full-page snapshots. */
		wv->webview.frame = NSMakeRect(origFrame.origin.x, origFrame.origin.y,
		                               MAX(origFrame.size.width, rect.size.width),
		                               MAX(origFrame.size.height, rect.size.height));
		[wv->webview layoutSubtreeIfNeeded];
		resized = YES;
	}
	void (^doSnap)(void) = ^{
		egfx_wv_t *cur = del.owner;
		if (!cur || cur->destroyed || !cur->webview)
			return;
		WKSnapshotConfiguration *sc = [[WKSnapshotConfiguration alloc] init];
		if (hasRect && rect.size.width >= 1.0 && rect.size.height >= 1.0) {
			sc.rect = rect;
			sc.snapshotWidth = @(rect.size.width);
		}
		[cur->webview takeSnapshotWithConfiguration:sc
		                          completionHandler:^(NSImage *image, NSError *error) {
			egfx_wv_t *live = del.owner;
			if (live && !live->destroyed && live->webview) {
				if (resized) {
					if (egfx_macos_inspector_attached_view(live))
						egfx_macos_sync_layout(live);
					else {
						NSView *p = live->parent_view;
						live->webview.frame = (p && p.bounds.size.width >= 1.0 && p.bounds.size.height >= 1.0)
							? p.bounds : origFrame;
					}
					[live->webview layoutSubtreeIfNeeded];
				}
				if (restoreScroll) {
					NSString *rjs = [NSString stringWithFormat:
						@"try{window.scrollTo({left:%.2f,top:%.2f,behavior:'instant'});}catch(e){window.scrollTo(%.2f,%.2f);}",
						savedScrollX, savedScrollY, savedScrollX, savedScrollY];
					[live->webview evaluateJavaScript:rjs completionHandler:nil];
				}
			}
			if (!live || live->destroyed || !live->cbs.on_export_result)
				return;
			const char *cp = [nsPath UTF8String] ?: "";
			if (error || !image) {
				const char *em = error.localizedDescription
					? [error.localizedDescription UTF8String] : "Screenshot failed";
				live->cbs.on_export_result(live->cb_ctx, req_id, false, "screenshot", cp, em ?: "");
				return;
			}
			CGImageRef cg = [image CGImageForProposedRect:NULL context:nil hints:nil];
			NSData *png = nil;
			if (cg) {
				NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
				png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
			} else {
				NSData *tiff = [image TIFFRepresentation];
				if (tiff) {
					NSBitmapImageRep *rep = [NSBitmapImageRep imageRepWithData:tiff];
					png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
				}
			}
			if (!png) {
				live->cbs.on_export_result(live->cb_ctx, req_id, false, "screenshot", cp,
				                           "Failed to encode PNG");
				return;
			}
			NSError *werr = nil;
			BOOL wrote = [png writeToFile:nsPath options:NSDataWritingAtomic error:&werr];
			if (!wrote) {
				const char *em = werr.localizedDescription
					? [werr.localizedDescription UTF8String] : "Failed to write PNG file";
				live->cbs.on_export_result(live->cb_ctx, req_id, false, "screenshot", cp, em ?: "");
				return;
			}
			live->cbs.on_export_result(live->cb_ctx, req_id, true, "screenshot", cp, "");
		}];
	};
	if (resized || restoreScroll) {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(80 * NSEC_PER_MSEC)),
		               dispatch_get_main_queue(), doSnap);
	} else {
		doSnap();
	}
}

bool
egfx_wv_screenshot (egfx_wv_t *wv, int64_t req_id, const char *path, bool full_page)
{
	if (!wv || wv->destroyed || !wv->webview || !path || !path[0])
		return false;
	@autoreleasepool {
		NSString *nsPath = [NSString stringWithUTF8String:path];
		if (!nsPath || nsPath.length == 0)
			return false;
		egfx_macos_ensure_parent_dir(nsPath);
		if (!full_page) {
			egfx_macos_take_snapshot_rect(wv, req_id, nsPath, NO, CGRectNull, NO, 0.0, 0.0);
			return true;
		}
		EgfxWKDelegate *del = wv->delegate;
		NSString *js = @"(function(){"
			"var de=document.documentElement,b=document.body;"
			"var w=Math.max(de?de.scrollWidth:0,b?b.scrollWidth:0,window.innerWidth||800);"
			"var h=Math.max(de?de.scrollHeight:0,b?b.scrollHeight:0,window.innerHeight||600);"
			"var sx=window.scrollX||(de?de.scrollLeft:0)||0;"
			"var sy=window.scrollY||(de?de.scrollTop:0)||0;"
			"if(sx!==0||sy!==0){try{window.scrollTo({left:0,top:0,behavior:'instant'});}catch(e){window.scrollTo(0,0);}}"
			"return JSON.stringify({w:w,h:h,sx:sx,sy:sy});"
			"})()";
		[wv->webview evaluateJavaScript:js completionHandler:^(id result, NSError *error) {
			(void) error;
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed || !live->webview)
				return;
			CGFloat zoom = live->webview.pageZoom;
			if (zoom <= 0.01) zoom = 1.0;
			CGFloat w = live->webview.bounds.size.width;
			CGFloat h = live->webview.bounds.size.height;
			double sx = 0.0, sy = 0.0;
			if ([result isKindOfClass:[NSString class]]) {
				NSData *d = [(NSString *) result dataUsingEncoding:NSUTF8StringEncoding];
				NSDictionary *obj = d ? [NSJSONSerialization JSONObjectWithData:d options:0 error:nil] : nil;
				if ([obj isKindOfClass:[NSDictionary class]]) {
					NSNumber *nw = obj[@"w"];
					NSNumber *nh = obj[@"h"];
					NSNumber *nsx = obj[@"sx"];
					NSNumber *nsy = obj[@"sy"];
					if ([nw isKindOfClass:[NSNumber class]] && [nw doubleValue] >= 1.0)
						w = ceil((CGFloat) [nw doubleValue] * zoom);
					if ([nh isKindOfClass:[NSNumber class]] && [nh doubleValue] >= 1.0)
						h = ceil((CGFloat) [nh doubleValue] * zoom);
					if ([nsx isKindOfClass:[NSNumber class]])
						sx = [nsx doubleValue];
					if ([nsy isKindOfClass:[NSNumber class]])
						sy = [nsy doubleValue];
				}
			}
			if (w > 8192.0) w = 8192.0;
			if (h > 16384.0) h = 16384.0;
			BOOL scrolled = (fabs(sx) >= 0.5 || fabs(sy) >= 0.5);
			egfx_macos_take_snapshot_rect(live, req_id, nsPath, YES, CGRectMake(0, 0, w, h),
			                              scrolled, sx, sy);
		}];
		return true;
	}
}

static uint64_t
egfx_macos_fast_cgimage_hash (CGImageRef cg)
{
	if (!cg)
		return 0;
	CGDataProviderRef prov = CGImageGetDataProvider(cg);
	if (!prov)
		return 0;
	CFDataRef data = CGDataProviderCopyData(prov);
	if (!data)
		return 0;
	const uint8_t *p = CFDataGetBytePtr(data);
	size_t len = (size_t) CFDataGetLength(data);
	uint64_t h = 14695981039346656037ULL;
	h ^= (uint64_t) CGImageGetWidth(cg);
	h *= 1099511628211ULL;
	h ^= (uint64_t) CGImageGetHeight(cg);
	h *= 1099511628211ULL;
	/* Strided 64-bit FNV-1a sampling every 64 bytes across the entire frame (<0.15ms). */
	size_t i = 0;
	for (; i + 8 <= len; i += 64) {
		uint64_t v = 0;
		memcpy(&v, p + i, 8);
		h ^= v;
		h *= 1099511628211ULL;
	}
	if (len >= 8) {
		uint64_t tail = 0;
		memcpy(&tail, p + (len - 8), 8);
		h ^= tail;
		h *= 1099511628211ULL;
	}
	CFRelease(data);
	return h ? h : 1ULL;
}

bool
egfx_wv_capture_frame (egfx_wv_t *wv, int64_t req_id,
                       const char *format, int quality,
                       int max_width, uint64_t prev_hash,
                       const char *shm_name)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->cbs.on_frame_captured)
		return false;
	@autoreleasepool {
		NSString *nsFmt = [NSString stringWithUTF8String:(format && format[0]) ? format : "jpeg"];
		NSString *nsShm = (shm_name && shm_name[0]) ? [NSString stringWithUTF8String:shm_name] : nil;
		int q = (quality >= 10 && quality <= 100) ? quality : 82;
		EgfxWKDelegate *del = wv->delegate;

		WKSnapshotConfiguration *sc = [[WKSnapshotConfiguration alloc] init];
		CGFloat scale = (wv->webview.window && wv->webview.window.backingScaleFactor > 0.5)
			? wv->webview.window.backingScaleFactor : 1.0;
		if (max_width >= 160) {
			CGFloat target_pts = (CGFloat) max_width / scale;
			if (target_pts < 120.0)
				target_pts = 120.0;
			sc.snapshotWidth = @(target_pts);
		} else if (wv->webview.bounds.size.width >= 160.0) {
			sc.snapshotWidth = @(wv->webview.bounds.size.width / scale);
		}

		[wv->webview takeSnapshotWithConfiguration:sc
		                         completionHandler:^(NSImage *image, NSError *error) {
			egfx_wv_t *live = del.owner;
			if (!live || live->destroyed || !live->cbs.on_frame_captured)
				return;
			if (error || !image) {
				const char *em = error.localizedDescription
					? [error.localizedDescription UTF8String] : "Frame capture failed";
				live->cbs.on_frame_captured(live->cb_ctx, req_id, false,
				                            [nsFmt UTF8String] ?: "jpeg",
				                            0, 0, 0, false, NULL, 0, NULL, em ?: "");
				return;
			}
			CGImageRef cg = [image CGImageForProposedRect:NULL context:nil hints:nil];
			if (!cg) {
				live->cbs.on_frame_captured(live->cb_ctx, req_id, false,
				                            [nsFmt UTF8String] ?: "jpeg",
				                            0, 0, 0, false, NULL, 0, NULL,
				                            "Missing CGImage");
				return;
			}
			int pw = (int) CGImageGetWidth(cg);
			int ph = (int) CGImageGetHeight(cg);
			uint64_t h = egfx_macos_fast_cgimage_hash(cg);
			if (prev_hash != 0 && h == prev_hash) {
				live->cbs.on_frame_captured(live->cb_ctx, req_id, true,
				                            [nsFmt UTF8String] ?: "jpeg",
				                            pw, ph, h, true, NULL, 0, NULL, "");
				return;
			}

			/* Zero-base64 POSIX shared memory fast path for local Kitty / Ghostty. */
			if ([nsFmt isEqualToString:@"rgba"] && nsShm && nsShm.length > 1) {
				const char *sname = [nsShm UTF8String];
				size_t bytes_len = (size_t) pw * (size_t) ph * 4u;
				shm_unlink(sname);
				int fd = shm_open(sname, O_CREAT | O_RDWR, 0600);
				if (fd >= 0 && ftruncate(fd, (off_t) bytes_len) == 0) {
					void *ptr = mmap(NULL, bytes_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
					if (ptr != MAP_FAILED) {
						CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
						CGContextRef ctx = CGBitmapContextCreate(
							ptr, (size_t) pw, (size_t) ph, 8, (size_t) pw * 4u, cs,
							kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
						if (ctx) {
							CGContextDrawImage(ctx, CGRectMake(0, 0, pw, ph), cg);
							CGContextRelease(ctx);
							CGColorSpaceRelease(cs);
							munmap(ptr, bytes_len);
							close(fd);
							live->cbs.on_frame_captured(live->cb_ctx, req_id, true,
							                            "rgba-shm", pw, ph, h, false,
							                            NULL, bytes_len, sname, "");
							return;
						}
						CGColorSpaceRelease(cs);
						munmap(ptr, bytes_len);
					}
					close(fd);
					shm_unlink(sname);
				} else if (fd >= 0) {
					close(fd);
					shm_unlink(sname);
				}
			}

			NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithCGImage:cg];
			NSData *encoded = nil;
			const char *out_fmt = "jpeg";
			if ([nsFmt isEqualToString:@"png"]) {
				out_fmt = "png";
				encoded = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
			} else {
				out_fmt = "jpeg";
				encoded = [rep representationUsingType:NSBitmapImageFileTypeJPEG
				                            properties:@{NSImageCompressionFactor: @((double) q / 100.0)}];
			}
			if (!encoded || encoded.length == 0) {
				live->cbs.on_frame_captured(live->cb_ctx, req_id, false,
				                            out_fmt, pw, ph, h, false,
				                            NULL, 0, NULL, "Failed to encode frame");
				return;
			}
			live->cbs.on_frame_captured(live->cb_ctx, req_id, true,
			                            out_fmt, pw, ph, h, false,
			                            (const uint8_t *) encoded.bytes,
			                            (size_t) encoded.length,
			                            NULL, "");
		}];
		return true;
	}
}

int
egfx_wv_open_devtools (egfx_wv_t *wv, bool detach)
{
	if (!wv || wv->destroyed || !wv->webview)
		return EGFX_WV_DEVTOOLS_UNAVAILABLE;
	@autoreleasepool {
		if (@available(macOS 13.3, *)) {
			if ([wv->webview respondsToSelector:@selector(setInspectable:)])
				wv->webview.inspectable = YES;
		}
		@try {
			WKPreferences *prefs = wv->webview.configuration.preferences;
			if (prefs && [prefs respondsToSelector:NSSelectorFromString(@"_setDeveloperExtrasEnabled:")])
				[prefs setValue:@YES forKey:@"developerExtrasEnabled"];
		} @catch (NSException *ex) {
			(void) ex;
		}

		id insp = egfx_macos_inspector(wv->webview);
		if (!insp || ![insp respondsToSelector:NSSelectorFromString(@"show")])
			return EGFX_WV_DEVTOOLS_UNAVAILABLE;

		BOOL vis = egfx_macos_inspector_bool(insp, @"isVisible");
		BOOL conn = egfx_macos_inspector_bool(insp, @"isConnected");
		NSView *iv = egfx_macos_inspector_view(insp);
		BOOL attached = (iv && wv->parent_view && iv.superview == wv->parent_view);
		EgfxWKDelegate *del = wv->delegate;

		if (detach) {
			if (!vis && !conn) {
				wv->inspector_pending_detach = true;
				if (!egfx_macos_inspector_void(insp, @"show")) {
					wv->inspector_pending_detach = false;
					return EGFX_WV_DEVTOOLS_UNAVAILABLE;
				}
				egfx_macos_inspector_register(wv);
				return EGFX_WV_DEVTOOLS_DETACHED;
			}
			wv->inspector_pending_detach = false;
			if (attached) {
				if (egfx_macos_view_has_focus(iv))
					egfx_macos_restore_emacs_focus(wv->parent_view);
				egfx_macos_inspector_void(insp, @"detach");
				egfx_macos_schedule_inspector_sync(del, YES);
				return EGFX_WV_DEVTOOLS_DETACHED;
			}
			egfx_macos_inspector_void(insp, @"attach");
			egfx_macos_schedule_inspector_sync(del, NO);
			return EGFX_WV_DEVTOOLS_ATTACHED;
		}

		if (vis) {
			egfx_macos_close_inspector(wv);
			dispatch_async(dispatch_get_main_queue(), ^{
				egfx_wv_t *live = del.owner;
				if (!live || live->destroyed)
					return;
				egfx_macos_sync_layout(live);
			});
			return EGFX_WV_DEVTOOLS_CLOSED;
		}

		wv->inspector_pending_detach = false;
		if (!egfx_macos_inspector_void(insp, @"show"))
			return EGFX_WV_DEVTOOLS_UNAVAILABLE;
		egfx_macos_inspector_register(wv);
		return EGFX_WV_DEVTOOLS_OPENED;
	}
}
