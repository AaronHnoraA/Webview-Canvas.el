/* egfx_webview_stub.c --- Unsupported-platform fallback stub  -*- c-file-style: "linux" -*-

   Copyright (C) 2026  ETAF contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#include <stdlib.h>

#include "egfx_webview_internal.h"

bool egfx_wv_backend_available (void) { return false; }
const char *egfx_wv_backend_name (void) { return "unsupported"; }
const char *egfx_wv_capabilities (void) { return ""; }

egfx_wv_t *
egfx_wv_create (const egfx_raw_window_handle_t *raw, const egfx_wv_config_t *cfg,
                const egfx_wv_callbacks_t *cbs, void *cb_ctx)
{
	(void) raw; (void) cfg; (void) cbs; (void) cb_ctx;
	return NULL;
}

void egfx_wv_resize (egfx_wv_t *wv, int phys_w, int phys_h, double scale)
{
	(void) wv; (void) phys_w; (void) phys_h; (void) scale;
}

void egfx_wv_destroy (egfx_wv_t *wv) { (void) wv; }
bool egfx_wv_load_url (egfx_wv_t *wv, const char *url) { (void) wv; (void) url; return false; }
bool egfx_wv_load_html (egfx_wv_t *wv, const char *html, const char *base_url) { (void) wv; (void) html; (void) base_url; return false; }
bool egfx_wv_go_back (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_go_forward (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_reload (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_reload_bypass_cache (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_stop (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_set_zoom (egfx_wv_t *wv, double zoom) { (void) wv; (void) zoom; return false; }
bool egfx_wv_scroll_wheel (egfx_wv_t *wv, double dx, double dy, bool page, double x, double y) { (void) wv; (void) dx; (void) dy; (void) page; (void) x; (void) y; return false; }
bool egfx_wv_eval_js (egfx_wv_t *wv, int64_t req_id, const char *script) { (void) wv; (void) req_id; (void) script; return false; }
bool egfx_wv_find (egfx_wv_t *wv, const char *query, bool backward, bool case_sensitive) { (void) wv; (void) query; (void) backward; (void) case_sensitive; return false; }
bool egfx_wv_find_clear (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_focus (egfx_wv_t *wv, bool focus_web) { (void) wv; (void) focus_web; return false; }
bool egfx_wv_is_focused (egfx_wv_t *wv) { (void) wv; return false; }
char *egfx_wv_copy_url (egfx_wv_t *wv) { (void) wv; return NULL; }
char *egfx_wv_copy_title (egfx_wv_t *wv) { (void) wv; return NULL; }
bool egfx_wv_download_cancel (egfx_wv_t *wv, int64_t dl_id) { (void) wv; (void) dl_id; return false; }
bool egfx_wv_file_chooser_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *const *paths, size_t npaths) { (void) wv; (void) req_id; (void) ok; (void) paths; (void) npaths; return false; }
bool egfx_wv_permission_respond (egfx_wv_t *wv, int64_t req_id, bool allow) { (void) wv; (void) req_id; (void) allow; return false; }
bool egfx_wv_auth_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *user, const char *pass) { (void) wv; (void) req_id; (void) ok; (void) user; (void) pass; return false; }
bool egfx_wv_dialog_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *text) { (void) wv; (void) req_id; (void) ok; (void) text; return false; }
bool egfx_wv_set_muted (egfx_wv_t *wv, bool muted) { (void) wv; (void) muted; return false; }
bool egfx_wv_set_user_agent (egfx_wv_t *wv, const char *ua) { (void) wv; (void) ua; return false; }
bool egfx_wv_set_content_rules (egfx_wv_t *wv, const char *rules_json) { (void) wv; (void) rules_json; return false; }
bool egfx_wv_clear_data (egfx_wv_t *wv, const char *types_csv, double since_epoch) { (void) wv; (void) types_csv; (void) since_epoch; return false; }
bool egfx_wv_clear_site_data (egfx_wv_t *wv, int64_t req_id, const char *origin, const char *domain, const char *types_csv) { (void) wv; (void) req_id; (void) origin; (void) domain; (void) types_csv; return false; }
bool egfx_wv_get_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain) { (void) wv; (void) req_id; (void) url_or_domain; return false; }
bool egfx_wv_export_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain) { (void) wv; (void) req_id; (void) url_or_domain; return false; }
bool egfx_wv_delete_profile_store (const char *profile_dir) { (void) profile_dir; return false; }
bool egfx_wv_set_cookies (egfx_wv_t *wv, int64_t req_id, const egfx_wv_cookie_t *cookies, size_t ncookies) { (void) wv; (void) req_id; (void) cookies; (void) ncookies; return false; }
bool egfx_wv_set_user_scripts (egfx_wv_t *wv, const char *start_js, const char *end_js) { (void) wv; (void) start_js; (void) end_js; return false; }
bool egfx_wv_set_color_scheme (egfx_wv_t *wv, const char *scheme) { (void) wv; (void) scheme; return false; }
bool egfx_wv_set_color_scheme_policy (egfx_wv_t *wv, const char *default_scheme, const char *overrides) { (void) wv; (void) default_scheme; (void) overrides; return false; }
bool egfx_wv_print (egfx_wv_t *wv) { (void) wv; return false; }
bool egfx_wv_export_pdf (egfx_wv_t *wv, int64_t req_id, const char *path) { (void) wv; (void) req_id; (void) path; return false; }
bool egfx_wv_screenshot (egfx_wv_t *wv, int64_t req_id, const char *path, bool full_page) { (void) wv; (void) req_id; (void) path; (void) full_page; return false; }
bool egfx_wv_capture_frame (egfx_wv_t *wv, int64_t req_id, const char *format, int quality, int max_width, uint64_t prev_hash, const char *shm_name) { (void) wv; (void) req_id; (void) format; (void) quality; (void) max_width; (void) prev_hash; (void) shm_name; return false; }
int  egfx_wv_open_devtools (egfx_wv_t *wv, bool detach) { (void) wv; (void) detach; return EGFX_WV_DEVTOOLS_UNAVAILABLE; }
