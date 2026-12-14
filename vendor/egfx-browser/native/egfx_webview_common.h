/* egfx_webview_common.h --- Pure-C shared WebView protocol & JS helpers  -*- c-file-style: "linux" -*-

   Zero-dependency ISO C11 utilities shared across macOS WKWebView, Linux
   WebKitGTK, and Windows Edge WebView2 backends so web-message parsing,
   bootstrap script assembly, find/mute JS snippets, and rule hashing
   never diverge across operating systems.

   Copyright (C) 2026  ETAF contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#ifndef EGFX_WEBVIEW_COMMON_H
#define EGFX_WEBVIEW_COMMON_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Structured classification of incoming JS -> native `egfx' web messages. */
typedef enum {
	EGFX_WV_MSG_CUSTOM = 0,
	EGFX_WV_MSG_FIND,
	EGFX_WV_MSG_AUDIO,
	EGFX_WV_MSG_STATE,
	EGFX_WV_MSG_CARET,
	EGFX_WV_MSG_MALFORMED
} egfx_wv_msg_kind_t;

typedef struct {
	egfx_wv_msg_kind_t kind;
	union {
		struct {
			bool found;
			int  active_index;
			int  total;
		} find;
		struct {
			bool playing;
			bool muted;
			bool has_muted;
		} audio;
		struct {
			bool editable;
			bool selection;
			bool user_initiated;
			bool widget;
		} state;
		struct {
			bool active;
			int  x;
			int  y;
			int  w;
			int  h;
			int  viewport_w;
		} caret;
	} as;
} egfx_wv_web_msg_t;

/* Parse an incoming web-message string from the page JS bridge:
     - `egfx:find:<found>:<idx>:<total>' or `egfx:find:<idx>:<total>'
     - `egfx:audio:<playing>:<muted>' or `egfx:audio:<playing>'
     - `egfx:st:<ed><sel>[<user>[<widget>]]' or colon-separated form
     - `egfx:caret:none' or `egfx:caret:<x>:<y>:<w>:<h>:<viewport_w>'
     - Any other non-NULL string -> EGFX_WV_MSG_CUSTOM (pass-through)
     - NULL or malformed internal message -> EGFX_WV_MSG_MALFORMED
   OUT may be NULL if only the classification kind is needed. */
egfx_wv_msg_kind_t egfx_wv_parse_web_message (const char *msg,
                                              egfx_wv_web_msg_t *out);

/* Resolved GTK/IME cursor rectangle in WebView client-window coordinates. */
typedef struct {
	int x;
	int y;
	int w;
	int h;
} egfx_wv_im_rect_t;

/* Compute client-window-local IME cursor rectangle for Linux WebKitGTK.
   When HAS_DOM_CARET is true and DOM_VW / ALLOC_W / ALLOC_H are positive,
   converts DOM CSS viewport pixels (DOM_X, DOM_Y, DOM_W, DOM_H) using the
   live scale factor ALLOC_W / DOM_VW (covering page zoom + DPI scaling) and
   clamps inside the WebView viewport.  Otherwise falls back to WebKitGTK's
   (WK_X, WK_Y, WK_W, WK_H), removing double allocation offset when the host
   container does not isolate WebKitWebView's GdkWindow at (0, 0). */
void egfx_wv_compute_im_cursor_rect (bool has_dom_caret,
                                     int dom_x, int dom_y,
                                     int dom_w, int dom_h, int dom_vw,
                                     int wk_x, int wk_y,
                                     int wk_w, int wk_h,
                                     int alloc_x, int alloc_y,
                                     int alloc_w, int alloc_h,
                                     bool gdk_win_at_origin,
                                     egfx_wv_im_rect_t *out);

/* Assemble the complete 5-part document-start bootstrap JS into a newly
   allocated NUL-terminated buffer (caller frees).  Writes byte length into
   *OUT_LEN when non-NULL.  Returns NULL on allocation failure. */
char       *egfx_wv_build_bootstrap_js (size_t *out_len);

/* Build a JS expression invoking `window.__egfxBridge.find(query, back, cs)'
   with safe JS string literal escaping (quotes, backslashes, controls, and
   UTF-8 U+2028/U+2029 separators; other UTF-8 preserved verbatim).
   Returns a malloc'd string (caller frees), or NULL when QUERY is NULL or
   allocation fails.  Evaluates to boolean true when the bridge handled find,
   or false if `__egfxBridge' is absent (allowing native fallback). */
char       *egfx_wv_build_find_js (const char *query,
                                   bool backward,
                                   bool case_sensitive);

/* Static JS snippet clearing in-page find highlights and selection. */
const char *egfx_wv_find_clear_js (void);

/* Static JS snippet toggling HTMLMediaElement mute via `__egfxBridge'. */
const char *egfx_wv_set_muted_js (bool muted);

/* Static JS snippet dismissing active web focus on Escape / C-g.
   When DISPATCH_ESC is true, dispatches an Escape keydown/keyup (and closes
   an uncancelled native `<dialog open>') when a popup/menu/dialog is active
   before blurring the active element. */
const char *egfx_wv_escape_active_js (bool dispatch_esc);

/* Deterministic 64-bit FNV-1a hash of NUL-terminated string S (or offset
   basis when S is NULL/empty), used to cache compiled content rule lists. */
uint64_t    egfx_wv_fnv1a_64 (const char *s);

/* Per-WebView color-scheme policy (default scheme + host overrides).
   Resolved synchronously in native navigation hooks before first paint. */
typedef struct {
	char  default_scheme[16]; /* "dark", "light", or "auto" */
	char *overrides;          /* comma/newline-delimited "host=dark" pairs */
} egfx_wv_scheme_policy_t;

void        egfx_wv_scheme_policy_init (egfx_wv_scheme_policy_t *p);
void        egfx_wv_scheme_policy_free (egfx_wv_scheme_policy_t *p);
void        egfx_wv_scheme_policy_set (egfx_wv_scheme_policy_t *p,
                                       const char *default_scheme,
                                       const char *overrides);
bool        egfx_wv_url_scheme_key (const char *url, char *out, size_t out_cap);
const char *egfx_wv_scheme_policy_resolve (const egfx_wv_scheme_policy_t *p,
                                           const char *url);

/* Return true when URL is an interactive OAuth/SSO popup endpoint (e.g.,
   Google Identity Services, OAuth2 authorize, Apple/Microsoft/GitHub login)
   that requires a linked `window.opener` popup rather than a detached tab. */
bool        egfx_wv_is_auth_popup_url (const char *url);

/* Classify whether a new-window request should open as a linked native popup
   window (preserving `window.opener`, `postMessage`, and `window.close()`)
   instead of a detached Emacs browser tab. */
bool        egfx_wv_should_open_popup (const char *url,
                                       bool has_size,
                                       bool has_pos,
                                       bool show_toolbar,
                                       bool is_link_click);

/* Extract normalized lowercase host (without scheme, userinfo, port, or
   brackets) from an HTTP(S) URL or bare hostname / cookie domain. */
bool        egfx_wv_extract_host (const char *url_or_host,
                                  char *out, size_t out_cap);

/* Return true when CANDIDATE host/cookie-domain equals TARGET_DOMAIN or is
   a strict subdomain of it (leading dots and ASCII case ignored). */
bool        egfx_wv_domain_matches (const char *candidate,
                                    const char *target_domain);

#ifndef EGFX_WV_COOKIE_T_DEFINED
#define EGFX_WV_COOKIE_T_DEFINED
typedef struct {
	const char *name;
	const char *value;
	const char *domain;
	const char *path;
	double      expires;
	bool        secure;
	bool        http_only;
	const char *same_site;
} egfx_wv_cookie_t;
#endif

/* Parse `egfx:scroll:<sx>:<sy>[:<ratio>]' reported by the document-start JS
   scroll observer.  OUT_SX, OUT_SY, and OUT_RATIO may each be NULL. */
bool        egfx_wv_parse_scroll_message (const char *msg,
                                          int *out_sx,
                                          int *out_sy,
                                          double *out_ratio);

/* Parse record-separated (\x1e) / unit-separated (\x1f) cookie payload in
   place inside BUF (`name \x1f value \x1f domain \x1f path \x1f expires \x1f
   secure \x1f httpOnly \x1f sameSite') and allocate *OUT_ARR (caller frees). */
size_t      egfx_wv_parse_cookie_records (char *buf,
                                          egfx_wv_cookie_t **out_arr);

/* Lightweight growable buffer for building JSON arrays across OS backends. */
typedef struct {
	char  *buf;
	size_t len;
	size_t cap;
	bool   oom;
} egfx_wv_strbuf_t;

void        egfx_wv_sb_init (egfx_wv_strbuf_t *sb);
void        egfx_wv_sb_free (egfx_wv_strbuf_t *sb);
bool        egfx_wv_sb_append_n (egfx_wv_strbuf_t *sb, const char *s, size_t n);
bool        egfx_wv_sb_append (egfx_wv_strbuf_t *sb, const char *s);
bool        egfx_wv_sb_append_json_str (egfx_wv_strbuf_t *sb, const char *s);
bool        egfx_wv_sb_append_cookie_json (egfx_wv_strbuf_t *sb,
                                           bool *first,
                                           const char *name,
                                           const char *domain,
                                           const char *path,
                                           bool secure,
                                           bool http_only,
                                           bool session,
                                           double expires,
                                           size_t value_len);
bool        egfx_wv_sb_append_cookie_export_json (egfx_wv_strbuf_t *sb,
                                                  bool *first,
                                                  const char *name,
                                                  const char *value,
                                                  const char *domain,
                                                  const char *path,
                                                  bool secure,
                                                  bool http_only,
                                                  bool session,
                                                  double expires,
                                                  const char *same_site);

#ifdef __cplusplus
}
#endif

#endif /* EGFX_WEBVIEW_COMMON_H */
