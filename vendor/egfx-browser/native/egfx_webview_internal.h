/* egfx_webview_internal.h --- Platform-neutral native WebView contract  -*- c-file-style: "linux" -*-

   Each desktop OS implements this thin contract on top of its built-in
   multi-process system browser engine, mounted directly inside the child
   container view supplied by `egfx' (`EGFX_GPU_NONE' / `native-container'):
     - macOS:   WKWebView (`WebKit.framework')
     - Linux:   WebKitGTK (`libwebkit2gtk-4.1.so.0` loaded via `dlopen')
     - Windows: Edge WebView2 (pure C COM + runtime loader / Registry discovery)

   Copyright (C) 2026  ETAF contributors

   This file is free software: you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by the
   Free Software Foundation, either version 3 of the License, or (at your
   option) any later version.  */

#ifndef EGFX_WEBVIEW_INTERNAL_H
#define EGFX_WEBVIEW_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "egfx_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct egfx_wv egfx_wv_t;

typedef struct {
	const char *profile_dir;
	const char *download_dir;
	const char *user_agent;
	const char *proxy;
	const char *color_scheme;
	const char *color_scheme_default;
	const char *color_scheme_overrides;
	bool        emacs_file_chooser;
	bool        ephemeral;
	bool        application_shortcuts;
} egfx_wv_config_t;

typedef struct {
	void (*on_nav_changed)(void *ctx, const char *url, bool loading,
	                       double progress, bool can_back, bool can_fwd);
	void (*on_title_changed)(void *ctx, const char *title);
	void (*on_new_window)(void *ctx, const char *url);
	void (*on_focus_changed)(void *ctx, bool focused);
	void (*on_js_result)(void *ctx, int64_t req_id, bool ok, const char *result);
	void (*on_find_result)(void *ctx, bool found, int count, int active_index);
	void (*on_web_message)(void *ctx, const char *message);
	void (*on_load_error)(void *ctx, const char *url, int code,
	                      const char *message, bool is_tls, bool is_crash);
	void (*on_download)(void *ctx, int64_t dl_id, const char *state,
	                    const char *url, const char *filename, const char *path,
	                    int64_t received, int64_t total, const char *error);
	void (*on_permission_request)(void *ctx, int64_t req_id,
	                              const char *origin, const char *kind);
	void (*on_auth_request)(void *ctx, int64_t req_id,
	                        const char *host, const char *realm, bool is_proxy);
	void (*on_js_dialog)(void *ctx, int64_t req_id, const char *kind,
	                     const char *message, const char *default_text);
	void (*on_file_chooser)(void *ctx, int64_t req_id,
	                        bool multiple, bool directories);
	void (*on_audio_changed)(void *ctx, bool playing, bool muted);
	void (*on_export_result)(void *ctx, int64_t req_id, bool ok,
	                         const char *kind, const char *path,
	                         const char *error);
	void (*on_cookies_result)(void *ctx, int64_t req_id, bool ok,
	                          int count, const char *error);
	void (*on_site_data_cleared)(void *ctx, int64_t req_id, bool ok,
	                             const char *error);
	void (*on_cookies_list)(void *ctx, int64_t req_id, bool ok,
	                        const char *json, const char *error);
	void (*on_frame_captured)(void *ctx, int64_t req_id, bool ok,
	                          const char *format, int width, int height,
	                          uint64_t hash, bool unchanged,
	                          const uint8_t *bytes, size_t len,
	                          const char *shm_name, const char *error);
} egfx_wv_callbacks_t;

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

/* Shared utility helpers implemented in egfx_webview_module.c */
#define EGFX_WV_NAV_PROGRESS_INTERVAL_SEC 0.12

void        egfx_wv_sanitize_filename (const char *in, char *out, size_t cap);
char       *egfx_wv_make_unique_path (const char *dir, const char *suggested_name);
double      egfx_wv_now_sec (void);
const char *egfx_wv_default_download_dir (char *buf, size_t cap);

/* Platform backend contract */
bool        egfx_wv_backend_available (void);
const char *egfx_wv_backend_name (void);
const char *egfx_wv_capabilities (void);

egfx_wv_t  *egfx_wv_create (const egfx_raw_window_handle_t *raw,
                            const egfx_wv_config_t *cfg,
                            const egfx_wv_callbacks_t *cbs,
                            void *cb_ctx);
void        egfx_wv_resize (egfx_wv_t *wv, int phys_w, int phys_h, double scale);
void        egfx_wv_destroy (egfx_wv_t *wv);

bool        egfx_wv_load_url (egfx_wv_t *wv, const char *url);
bool        egfx_wv_load_html (egfx_wv_t *wv, const char *html, const char *base_url);
bool        egfx_wv_go_back (egfx_wv_t *wv);
bool        egfx_wv_go_forward (egfx_wv_t *wv);
bool        egfx_wv_reload (egfx_wv_t *wv);
bool        egfx_wv_reload_bypass_cache (egfx_wv_t *wv);
bool        egfx_wv_stop (egfx_wv_t *wv);

bool        egfx_wv_set_zoom (egfx_wv_t *wv, double zoom);
bool        egfx_wv_scroll_wheel (egfx_wv_t *wv, double dx, double dy, bool page,
                                  double x, double y);

bool        egfx_wv_eval_js (egfx_wv_t *wv, int64_t req_id, const char *script);
bool        egfx_wv_find (egfx_wv_t *wv, const char *query,
                          bool backward, bool case_sensitive);
bool        egfx_wv_find_clear (egfx_wv_t *wv);

bool        egfx_wv_focus (egfx_wv_t *wv, bool focus_web);
bool        egfx_wv_is_focused (egfx_wv_t *wv);
#ifdef __APPLE__
bool        egfx_wv_set_application_shortcuts (egfx_wv_t *wv, bool enabled);
#endif

char       *egfx_wv_copy_url (egfx_wv_t *wv);
char       *egfx_wv_copy_title (egfx_wv_t *wv);

bool        egfx_wv_download_cancel (egfx_wv_t *wv, int64_t dl_id);

bool        egfx_wv_file_chooser_respond (egfx_wv_t *wv, int64_t req_id,
                                          bool ok, const char *const *paths,
                                          size_t npaths);

bool        egfx_wv_permission_respond (egfx_wv_t *wv, int64_t req_id, bool allow);
bool        egfx_wv_auth_respond (egfx_wv_t *wv, int64_t req_id,
                                  bool ok, const char *user, const char *pass);
bool        egfx_wv_dialog_respond (egfx_wv_t *wv, int64_t req_id,
                                    bool ok, const char *text);

bool        egfx_wv_set_muted (egfx_wv_t *wv, bool muted);

bool        egfx_wv_set_user_agent (egfx_wv_t *wv, const char *ua);
bool        egfx_wv_set_content_rules (egfx_wv_t *wv, const char *rules_json);
bool        egfx_wv_clear_data (egfx_wv_t *wv, const char *types_csv,
                                double since_epoch);
bool        egfx_wv_clear_site_data (egfx_wv_t *wv, int64_t req_id,
                                     const char *origin, const char *domain,
                                     const char *types_csv);
bool        egfx_wv_get_cookies (egfx_wv_t *wv, int64_t req_id,
                                 const char *url_or_domain);
bool        egfx_wv_export_cookies (egfx_wv_t *wv, int64_t req_id,
                                    const char *url_or_domain);
bool        egfx_wv_delete_profile_store (const char *profile_dir);
bool        egfx_wv_set_cookies (egfx_wv_t *wv, int64_t req_id,
                                 const egfx_wv_cookie_t *cookies,
                                 size_t ncookies);

bool        egfx_wv_set_user_scripts (egfx_wv_t *wv, const char *start_js,
                                      const char *end_js);
bool        egfx_wv_set_color_scheme (egfx_wv_t *wv, const char *scheme);
bool        egfx_wv_set_color_scheme_policy (egfx_wv_t *wv,
                                             const char *default_scheme,
                                             const char *overrides);
bool        egfx_wv_print (egfx_wv_t *wv);
bool        egfx_wv_export_pdf (egfx_wv_t *wv, int64_t req_id, const char *path);
bool        egfx_wv_screenshot (egfx_wv_t *wv, int64_t req_id, const char *path,
                                bool full_page);
bool        egfx_wv_capture_frame (egfx_wv_t *wv, int64_t req_id,
                                   const char *format, int quality,
                                   int max_width, uint64_t prev_hash,
                                   const char *shm_name);
typedef enum {
	EGFX_WV_DEVTOOLS_UNAVAILABLE = 0,
	EGFX_WV_DEVTOOLS_OPENED      = 1,
	EGFX_WV_DEVTOOLS_CLOSED      = 2,
	EGFX_WV_DEVTOOLS_DETACHED    = 3,
	EGFX_WV_DEVTOOLS_ATTACHED    = 4
} egfx_wv_devtools_state_t;

int         egfx_wv_open_devtools (egfx_wv_t *wv, bool detach);

#ifdef __cplusplus
}
#endif

#endif /* EGFX_WEBVIEW_INTERNAL_H */
