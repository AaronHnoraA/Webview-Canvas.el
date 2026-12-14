/* egfx_webview_module.c --- Emacs dynamic module & egfx provider for egfx-browser  -*- c-file-style: "linux" -*-

   Registers the GPU-less `"egfx-webview"' native container provider with
   `egfx' (`vtable.render = NULL', `EGFX_GPU_NONE') and routes synchronous
   RPC calls + `<1ms' OS-pipe events between Emacs Lisp and the platform
   WebView backend.

   Copyright (C) 2026  ETAF contributors

   This file is free software: you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by the
   Free Software Foundation, either version 3 of the License, or (at your
   option) any later version.  */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include <emacs-module.h>

#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <direct.h>
#  include <sys/stat.h>
#else
#  include <sys/stat.h>
#  include <time.h>
#  include <unistd.h>
#endif

#include "egfx_abi.h"
#include "egfx_webview_common.h"
#include "egfx_webview_internal.h"

int plugin_is_GPL_compatible;

typedef struct {
	egfx_surface_t        *surf;
	const egfx_host_api_t *host;
	egfx_wv_t             *wv;
	atomic_bool            destroyed;
} egfx_wv_prov_t;

/* -------------------------------------------------------------------------
   Shared platform-neutral utilities for downloads & throttling
   ------------------------------------------------------------------------- */

/* Shared utilities (egfx_wv_now_sec, egfx_wv_default_download_dir,
   egfx_wv_sanitize_filename, egfx_wv_make_unique_path) live in
   egfx_webview_common.c so both the Emacs module and egfx-browser-host share
   one implementation. */

/* -------------------------------------------------------------------------
   Helpers for egfx_val_t argument extraction & result building
   ------------------------------------------------------------------------- */

static bool
val_to_cstr (const egfx_val_t *v, const char **out_ptr, char **out_tmp)
{
	*out_ptr = NULL;
	*out_tmp = NULL;
	if (!v)
		return false;
	if (v->kind == EGFX_VAL_STRING || v->kind == EGFX_VAL_SYMBOL) {
		if (!v->as.str.ptr) {
			*out_ptr = "";
			return true;
		}
		if (v->as.str.len == 0 || v->as.str.ptr[v->as.str.len] == '\0') {
			*out_ptr = v->as.str.ptr;
			return true;
		}
		char *copy = malloc(v->as.str.len + 1);
		if (!copy)
			return false;
		memcpy(copy, v->as.str.ptr, v->as.str.len);
		copy[v->as.str.len] = '\0';
		*out_ptr = copy;
		*out_tmp = copy;
		return true;
	}
	if (v->kind == EGFX_VAL_BYTES) {
		if (!v->as.bytes.ptr || v->as.bytes.len == 0) {
			*out_ptr = "";
			return true;
		}
		char *copy = malloc(v->as.bytes.len + 1);
		if (!copy)
			return false;
		memcpy(copy, v->as.bytes.ptr, v->as.bytes.len);
		copy[v->as.bytes.len] = '\0';
		*out_ptr = copy;
		*out_tmp = copy;
		return true;
	}
	return false;
}

static bool
val_to_bool (const egfx_val_t *v)
{
	if (!v)
		return false;
	switch (v->kind) {
	case EGFX_VAL_NIL:    return false;
	case EGFX_VAL_BOOL:   return v->as.b;
	case EGFX_VAL_INT:    return v->as.i != 0;
	case EGFX_VAL_DOUBLE: return v->as.d != 0.0;
	default:              return true;
	}
}

static double
val_to_double (const egfx_val_t *v, double fallback)
{
	if (!v)
		return fallback;
	if (v->kind == EGFX_VAL_DOUBLE)
		return v->as.d;
	if (v->kind == EGFX_VAL_INT)
		return (double) v->as.i;
	return fallback;
}

static int64_t
val_to_int64 (const egfx_val_t *v, int64_t fallback)
{
	if (!v)
		return fallback;
	if (v->kind == EGFX_VAL_INT)
		return v->as.i;
	if (v->kind == EGFX_VAL_DOUBLE)
		return (int64_t) v->as.d;
	return fallback;
}

static egfx_val_t
mk_bool (bool b)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	v.kind = EGFX_VAL_BOOL;
	v.as.b = b;
	return v;
}

static egfx_val_t
mk_int (int64_t i)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	v.kind = EGFX_VAL_INT;
	v.as.i = i;
	return v;
}

static egfx_val_t
mk_double (double d)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	v.kind = EGFX_VAL_DOUBLE;
	v.as.d = d;
	return v;
}

static egfx_val_t
mk_str_ref (const char *s)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	v.kind = EGFX_VAL_STRING;
	v.as.str.ptr = s ? s : "";
	v.as.str.len = s ? strlen(s) : 0;
	return v;
}

static egfx_val_t
mk_str_owned (char *s)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	if (!s) {
		v.kind = EGFX_VAL_STRING;
		v.as.str.ptr = "";
		v.as.str.len = 0;
		return v;
	}
	v.kind = EGFX_VAL_STRING;
	v.owned = true;
	v.as.str.ptr = s;
	v.as.str.len = strlen(s);
	return v;
}

static egfx_val_t
mk_sym_ref (const char *s)
{
	egfx_val_t v;
	memset(&v, 0, sizeof v);
	v.kind = EGFX_VAL_SYMBOL;
	v.as.str.ptr = s ? s : "nil";
	v.as.str.len = s ? strlen(s) : 3;
	return v;
}

/* -------------------------------------------------------------------------
   Structured init_args parser (backward-compatible with bare profile_dir)
   ------------------------------------------------------------------------- */

static bool
parse_init_args (const char *init_args, egfx_wv_config_t *out,
                 char *prof_buf, size_t prof_cap,
                 char *dl_buf, size_t dl_cap,
                 char *ua_buf, size_t ua_cap,
                 char *proxy_buf, size_t proxy_cap,
                 char *scheme_buf, size_t scheme_cap,
                 char *def_scheme_buf, size_t def_scheme_cap,
                 char **out_overrides)
{
	memset(out, 0, sizeof *out);
	prof_buf[0] = '\0';
	dl_buf[0] = '\0';
	ua_buf[0] = '\0';
	proxy_buf[0] = '\0';
	scheme_buf[0] = '\0';
	def_scheme_buf[0] = '\0';
	if (out_overrides)
		*out_overrides = NULL;

	if (!init_args || !init_args[0])
		return true;

	/* Detect structured `key=value' format (separated by '\n'). */
	bool structured = (strncmp(init_args, "profile=", 8) == 0
	                   || strncmp(init_args, "download_dir=", 13) == 0
	                   || strncmp(init_args, "file_chooser=", 13) == 0
	                   || strncmp(init_args, "application_shortcuts=", 22) == 0
	                   || strncmp(init_args, "ephemeral=", 10) == 0
	                   || strncmp(init_args, "user_agent=", 11) == 0
	                   || strncmp(init_args, "proxy=", 6) == 0
	                   || strncmp(init_args, "color_scheme=", 13) == 0
	                   || strncmp(init_args, "color_scheme_overrides=", 23) == 0
	                   || strstr(init_args, "\nprofile=") != NULL
	                   || strstr(init_args, "\ndownload_dir=") != NULL
	                   || strstr(init_args, "\nfile_chooser=") != NULL
	                   || strstr(init_args, "\napplication_shortcuts=") != NULL
	                   || strstr(init_args, "\nephemeral=") != NULL
	                   || strstr(init_args, "\nuser_agent=") != NULL
	                   || strstr(init_args, "\nproxy=") != NULL
	                   || strstr(init_args, "\ncolor_scheme=") != NULL
	                   || strstr(init_args, "\ncolor_scheme_overrides=") != NULL);
	if (!structured) {
		snprintf(prof_buf, prof_cap, "%s", init_args);
		out->profile_dir = prof_buf;
		return true;
	}

	const char *p = init_args;
	while (*p) {
		const char *nl = strchr(p, '\n');
		size_t len = nl ? (size_t) (nl - p) : strlen(p);
		if (len > 8 && strncmp(p, "profile=", 8) == 0) {
			size_t vlen = len - 8;
			if (vlen >= prof_cap) vlen = prof_cap - 1;
			memcpy(prof_buf, p + 8, vlen);
			prof_buf[vlen] = '\0';
		} else if (len > 13 && strncmp(p, "download_dir=", 13) == 0) {
			size_t vlen = len - 13;
			if (vlen >= dl_cap) vlen = dl_cap - 1;
			memcpy(dl_buf, p + 13, vlen);
			dl_buf[vlen] = '\0';
		} else if (len > 13 && strncmp(p, "file_chooser=", 13) == 0) {
			if (len - 13 == 5 && strncmp(p + 13, "emacs", 5) == 0)
				out->emacs_file_chooser = true;
		} else if (len > 10 && strncmp(p, "ephemeral=", 10) == 0) {
			if ((len - 10 == 1 && p[10] == '1')
			    || (len - 10 == 4 && strncmp(p + 10, "true", 4) == 0))
				out->ephemeral = true;
		} else if (len == sizeof("application_shortcuts=1") - 1
		           && memcmp(p, "application_shortcuts=1", len) == 0) {
			out->application_shortcuts = true;
		} else if (len > 11 && strncmp(p, "user_agent=", 11) == 0) {
			size_t vlen = len - 11;
			if (vlen >= ua_cap) vlen = ua_cap - 1;
			memcpy(ua_buf, p + 11, vlen);
			ua_buf[vlen] = '\0';
		} else if (len > 6 && strncmp(p, "proxy=", 6) == 0) {
			size_t vlen = len - 6;
			if (vlen >= proxy_cap) vlen = proxy_cap - 1;
			memcpy(proxy_buf, p + 6, vlen);
			proxy_buf[vlen] = '\0';
		} else if (len > 13 && strncmp(p, "color_scheme=", 13) == 0) {
			size_t vlen = len - 13;
			if (vlen >= scheme_cap) vlen = scheme_cap - 1;
			memcpy(scheme_buf, p + 13, vlen);
			scheme_buf[vlen] = '\0';
		} else if (len > 21 && strncmp(p, "color_scheme_default=", 21) == 0) {
			size_t vlen = len - 21;
			if (vlen >= def_scheme_cap) vlen = def_scheme_cap - 1;
			memcpy(def_scheme_buf, p + 21, vlen);
			def_scheme_buf[vlen] = '\0';
		} else if (len > 23 && strncmp(p, "color_scheme_overrides=", 23) == 0
		           && out_overrides) {
			size_t vlen = len - 23;
			char *copy = malloc(vlen + 1);
			if (copy) {
				memcpy(copy, p + 23, vlen);
				copy[vlen] = '\0';
				free(*out_overrides);
				*out_overrides = copy;
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	if (prof_buf[0])
		out->profile_dir = prof_buf;
	if (dl_buf[0])
		out->download_dir = dl_buf;
	if (ua_buf[0])
		out->user_agent = ua_buf;
	if (proxy_buf[0])
		out->proxy = proxy_buf;
	if (scheme_buf[0])
		out->color_scheme = scheme_buf;
	if (def_scheme_buf[0])
		out->color_scheme_default = def_scheme_buf;
	if (out_overrides && *out_overrides && (*out_overrides)[0])
		out->color_scheme_overrides = *out_overrides;
	return true;
}

/* -------------------------------------------------------------------------
   Platform callbacks -> egfx custom events (<1ms pipe delivery)
   ------------------------------------------------------------------------- */

static bool
prov_alive (egfx_wv_prov_t *p)
{
	return p && p->host && p->host->emit_event
		&& !atomic_load_explicit(&p->destroyed, memory_order_acquire);
}

static void
cb_nav_changed (void *ctx, const char *url, bool loading,
                double progress, bool can_back, bool can_fwd)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[5] = {
		{ "url",         mk_str_ref(url) },
		{ "loading",     mk_bool(loading) },
		{ "progress",    mk_double(progress) },
		{ "can-back",    mk_bool(can_back) },
		{ "can-forward", mk_bool(can_fwd) },
	};
	p->host->emit_event(p->surf, "nav-changed", kvs, 5);
}

static void
cb_title_changed (void *ctx, const char *title)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[1] = {
		{ "title", mk_str_ref(title) },
	};
	p->host->emit_event(p->surf, "title-changed", kvs, 1);
}

static void
cb_new_window (void *ctx, const char *url)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[1] = {
		{ "url", mk_str_ref(url) },
	};
	p->host->emit_event(p->surf, "new-window", kvs, 1);
}

static void
cb_focus_changed (void *ctx, bool focused)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[1] = {
		{ "focused", mk_bool(focused) },
	};
	p->host->emit_event(p->surf, "focus-changed", kvs, 1);
}

static void
cb_js_result (void *ctx, int64_t req_id, bool ok, const char *result)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[3] = {
		{ "id",    mk_int(req_id) },
		{ "ok",    mk_bool(ok) },
		{ "value", mk_str_ref(result) },
	};
	p->host->emit_event(p->surf, "js-result", kvs, 3);
}

static void
cb_find_result (void *ctx, bool found, int count, int active_index)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[3] = {
		{ "found", mk_bool(found) },
		{ "count", mk_int(count) },
		{ "index", mk_int(active_index) },
	};
	p->host->emit_event(p->surf, "find-result", kvs, 3);
}

static void
cb_web_message (void *ctx, const char *message)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[1] = {
		{ "message", mk_str_ref(message) },
	};
	p->host->emit_event(p->surf, "web-message", kvs, 1);
}

static void
cb_load_error (void *ctx, const char *url, int code,
               const char *message, bool is_tls, bool is_crash)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[5] = {
		{ "url",     mk_str_ref(url) },
		{ "code",    mk_int(code) },
		{ "message", mk_str_ref(message) },
		{ "tls",     mk_bool(is_tls) },
		{ "crash",   mk_bool(is_crash) },
	};
	p->host->emit_event(p->surf, "load-error", kvs, 5);
}

static void
cb_download (void *ctx, int64_t dl_id, const char *state,
             const char *url, const char *filename, const char *path,
             int64_t received, int64_t total, const char *error)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[8] = {
		{ "id",       mk_int(dl_id) },
		{ "state",    mk_sym_ref(state ? state : "started") },
		{ "url",      mk_str_ref(url) },
		{ "filename", mk_str_ref(filename) },
		{ "path",     mk_str_ref(path) },
		{ "received", mk_int(received) },
		{ "total",    mk_int(total) },
		{ "error",    mk_str_ref(error) },
	};
	p->host->emit_event(p->surf, "download-updated", kvs, 8);
}

static void
cb_permission_request (void *ctx, int64_t req_id,
                       const char *origin, const char *kind)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[3] = {
		{ "id",     mk_int(req_id) },
		{ "origin", mk_str_ref(origin) },
		{ "kind",   mk_sym_ref(kind ? kind : "other") },
	};
	p->host->emit_event(p->surf, "permission-requested", kvs, 3);
}

static void
cb_auth_request (void *ctx, int64_t req_id,
                 const char *host, const char *realm, bool is_proxy)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[4] = {
		{ "id",    mk_int(req_id) },
		{ "host",  mk_str_ref(host) },
		{ "realm", mk_str_ref(realm) },
		{ "proxy", mk_bool(is_proxy) },
	};
	p->host->emit_event(p->surf, "auth-requested", kvs, 4);
}

static void
cb_js_dialog (void *ctx, int64_t req_id, const char *kind,
              const char *message, const char *default_text)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[4] = {
		{ "id",      mk_int(req_id) },
		{ "kind",    mk_sym_ref(kind ? kind : "alert") },
		{ "message", mk_str_ref(message) },
		{ "default", mk_str_ref(default_text) },
	};
	p->host->emit_event(p->surf, "js-dialog", kvs, 4);
}

static void
cb_file_chooser (void *ctx, int64_t req_id, bool multiple, bool directories)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[3] = {
		{ "id",          mk_int(req_id) },
		{ "multiple",    mk_bool(multiple) },
		{ "directories", mk_bool(directories) },
	};
	p->host->emit_event(p->surf, "file-chooser", kvs, 3);
}

static void
cb_audio_changed (void *ctx, bool playing, bool muted)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[2] = {
		{ "playing", mk_bool(playing) },
		{ "muted",   mk_bool(muted) },
	};
	p->host->emit_event(p->surf, "audio-changed", kvs, 2);
}

static void
cb_export_result (void *ctx, int64_t req_id, bool ok,
                  const char *kind, const char *path, const char *error)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[5] = {
		{ "id",    mk_int(req_id) },
		{ "ok",    mk_bool(ok) },
		{ "kind",  mk_sym_ref(kind ? kind : "export") },
		{ "path",  mk_str_ref(path) },
		{ "error", mk_str_ref(error) },
	};
	p->host->emit_event(p->surf, "export-result", kvs, 5);
}

static void
cb_cookies_result (void *ctx, int64_t req_id, bool ok,
                   int count, const char *error)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[4] = {
		{ "id",    mk_int(req_id) },
		{ "ok",    mk_bool(ok) },
		{ "count", mk_int(count) },
		{ "error", mk_str_ref(error) },
	};
	p->host->emit_event(p->surf, "cookies-result", kvs, 4);
}

static void
cb_site_data_cleared (void *ctx, int64_t req_id, bool ok, const char *error)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[3] = {
		{ "id",    mk_int(req_id) },
		{ "ok",    mk_bool(ok) },
		{ "error", mk_str_ref(error) },
	};
	p->host->emit_event(p->surf, "site-data-cleared", kvs, 3);
}

static void
cb_cookies_list (void *ctx, int64_t req_id, bool ok,
                 const char *json, const char *error)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) ctx;
	if (!prov_alive(p))
		return;
	egfx_kv_t kvs[4] = {
		{ "id",    mk_int(req_id) },
		{ "ok",    mk_bool(ok) },
		{ "json",  mk_str_ref(json ? json : "[]") },
		{ "error", mk_str_ref(error) },
	};
	p->host->emit_event(p->surf, "cookies-list", kvs, 4);
}

/* Cookie payloads use egfx_wv_parse_cookie_records from egfx_webview_common.c. */

/* -------------------------------------------------------------------------
   egfx Provider VTable (`render = NULL' => pure native container mode)
   ------------------------------------------------------------------------- */

static void *
wv_prov_create (egfx_surface_t *surf, const egfx_host_api_t *host,
                const egfx_gpu_desc_t *gpu, const char *init_args)
{
	(void) gpu;
	if (!surf || !host || !host->get_raw_handle)
		return NULL;
	egfx_raw_window_handle_t raw;
	memset(&raw, 0, sizeof raw);
	if (!host->get_raw_handle(surf, &raw))
		return NULL;

	egfx_wv_prov_t *p = calloc(1, sizeof *p);
	if (!p)
		return NULL;
	p->surf = surf;
	p->host = host;
	atomic_init(&p->destroyed, false);

	char prof_buf[1024];
	char dl_buf[1024];
	char ua_buf[1024];
	char proxy_buf[512];
	char scheme_buf[32];
	char def_scheme_buf[32];
	char *overrides_buf = NULL;
	egfx_wv_config_t cfg;
	parse_init_args(init_args, &cfg,
	                prof_buf, sizeof prof_buf,
	                dl_buf, sizeof dl_buf,
	                ua_buf, sizeof ua_buf,
	                proxy_buf, sizeof proxy_buf,
	                scheme_buf, sizeof scheme_buf,
	                def_scheme_buf, sizeof def_scheme_buf,
	                &overrides_buf);

	egfx_wv_callbacks_t cbs = {
		.on_nav_changed        = cb_nav_changed,
		.on_title_changed      = cb_title_changed,
		.on_new_window         = cb_new_window,
		.on_focus_changed      = cb_focus_changed,
		.on_js_result          = cb_js_result,
		.on_find_result        = cb_find_result,
		.on_web_message        = cb_web_message,
		.on_load_error         = cb_load_error,
		.on_download           = cb_download,
		.on_permission_request = cb_permission_request,
		.on_auth_request       = cb_auth_request,
		.on_js_dialog          = cb_js_dialog,
		.on_file_chooser       = cb_file_chooser,
		.on_audio_changed      = cb_audio_changed,
		.on_export_result      = cb_export_result,
		.on_cookies_result     = cb_cookies_result,
		.on_site_data_cleared  = cb_site_data_cleared,
		.on_cookies_list       = cb_cookies_list,
	};
	p->wv = egfx_wv_create(&raw, &cfg, &cbs, p);
	free(overrides_buf);
	if (!p->wv) {
		free(p);
		return NULL;
	}
	return p;
}

static void
wv_prov_resize (void *user, int phys_w, int phys_h, double scale)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) user;
	if (!p || !p->wv || atomic_load_explicit(&p->destroyed, memory_order_acquire))
		return;
	egfx_wv_resize(p->wv, phys_w, phys_h, scale);
}

static void
wv_prov_destroy (void *user)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) user;
	if (!p)
		return;
	atomic_store_explicit(&p->destroyed, true, memory_order_release);
	if (p->wv) {
		egfx_wv_destroy(p->wv);
		p->wv = NULL;
	}
	free(p);
}

static bool
wv_prov_call (void *user, const char *method,
              const egfx_val_t *args, size_t nargs,
              egfx_val_t *out_result, char *err_buf, size_t err_cap)
{
	egfx_wv_prov_t *p = (egfx_wv_prov_t *) user;
	if (!p || !p->wv || !method
	    || atomic_load_explicit(&p->destroyed, memory_order_acquire)) {
		snprintf(err_buf, err_cap, "WebView instance is not live");
		return false;
	}

	if (strcmp(method, "load-url") == 0) {
		const char *url = NULL;
		char *tmp = NULL;
		if (nargs < 1 || !val_to_cstr(&args[0], &url, &tmp)) {
			snprintf(err_buf, err_cap, "load-url requires a URL string");
			return false;
		}
		bool ok = egfx_wv_load_url(p->wv, url);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "load-html") == 0) {
		const char *html = NULL;
		const char *base = NULL;
		char *tmp_html = NULL;
		char *tmp_base = NULL;
		if (nargs < 1 || !val_to_cstr(&args[0], &html, &tmp_html)) {
			snprintf(err_buf, err_cap, "load-html requires an HTML string");
			return false;
		}
		if (nargs >= 2 && args[1].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[1], &base, &tmp_base);
		bool ok = egfx_wv_load_html(p->wv, html, base);
		free(tmp_html);
		free(tmp_base);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "back") == 0) {
		*out_result = mk_bool(egfx_wv_go_back(p->wv));
		return true;
	}

	if (strcmp(method, "forward") == 0) {
		*out_result = mk_bool(egfx_wv_go_forward(p->wv));
		return true;
	}

	if (strcmp(method, "reload") == 0) {
		*out_result = mk_bool(egfx_wv_reload(p->wv));
		return true;
	}

	if (strcmp(method, "reload-bypass-cache") == 0) {
		*out_result = mk_bool(egfx_wv_reload_bypass_cache(p->wv));
		return true;
	}

	if (strcmp(method, "stop") == 0) {
		*out_result = mk_bool(egfx_wv_stop(p->wv));
		return true;
	}

	if (strcmp(method, "set-zoom") == 0) {
		if (nargs < 1) {
			snprintf(err_buf, err_cap, "set-zoom requires a numeric factor");
			return false;
		}
		double z = val_to_double(&args[0], 1.0);
		*out_result = mk_bool(egfx_wv_set_zoom(p->wv, z));
		return true;
	}

	if (strcmp(method, "scroll-wheel") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "scroll-wheel requires (dx dy [page [x y]])");
			return false;
		}
		double dx = val_to_double(&args[0], 0.0);
		double dy = val_to_double(&args[1], 0.0);
		bool page = nargs >= 3 && val_to_bool(&args[2]);
		double x = nargs >= 5 ? val_to_double(&args[3], -1.0) : -1.0;
		double y = nargs >= 5 ? val_to_double(&args[4], -1.0) : -1.0;
		*out_result = mk_bool(egfx_wv_scroll_wheel(p->wv, dx, dy, page, x, y));
		return true;
	}

	if (strcmp(method, "eval-js") == 0) {
		const char *script = NULL;
		char *tmp = NULL;
		int64_t req_id = 0;
		if (nargs >= 2) {
			req_id = val_to_int64(&args[0], 0);
			if (!val_to_cstr(&args[1], &script, &tmp)) {
				snprintf(err_buf, err_cap, "eval-js requires (req-id script)");
				return false;
			}
		} else if (nargs == 1 && val_to_cstr(&args[0], &script, &tmp)) {
			req_id = 0;
		} else {
			snprintf(err_buf, err_cap, "eval-js requires a script string");
			return false;
		}
		bool ok = egfx_wv_eval_js(p->wv, req_id, script);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "find") == 0) {
		const char *query = NULL;
		char *tmp = NULL;
		if (nargs < 1 || !val_to_cstr(&args[0], &query, &tmp)) {
			snprintf(err_buf, err_cap, "find requires a query string");
			return false;
		}
		bool backward = nargs >= 2 ? val_to_bool(&args[1]) : false;
		bool case_sens = nargs >= 3 ? val_to_bool(&args[2]) : false;
		bool ok = egfx_wv_find(p->wv, query, backward, case_sens);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "find-clear") == 0) {
		*out_result = mk_bool(egfx_wv_find_clear(p->wv));
		return true;
	}

	if (strcmp(method, "focus") == 0) {
		bool web_p = nargs >= 1 ? val_to_bool(&args[0]) : true;
		*out_result = mk_bool(egfx_wv_focus(p->wv, web_p));
		return true;
	}

	if (strcmp(method, "set-application-shortcuts") == 0) {
#ifdef __APPLE__
		*out_result = mk_bool(egfx_wv_set_application_shortcuts(
			p->wv, nargs && val_to_bool(&args[0])));
#else
		*out_result = mk_bool(true);
#endif
		return true;
	}

	if (strcmp(method, "focused-p") == 0) {
		*out_result = mk_bool(egfx_wv_is_focused(p->wv));
		return true;
	}

	if (strcmp(method, "url") == 0) {
		*out_result = mk_str_owned(egfx_wv_copy_url(p->wv));
		return true;
	}

	if (strcmp(method, "title") == 0) {
		*out_result = mk_str_owned(egfx_wv_copy_title(p->wv));
		return true;
	}

	if (strcmp(method, "engine") == 0) {
		*out_result = mk_sym_ref(egfx_wv_backend_name());
		return true;
	}

	if (strcmp(method, "capabilities") == 0) {
		*out_result = mk_str_ref(egfx_wv_capabilities());
		return true;
	}

	if (strcmp(method, "download-cancel") == 0) {
		if (nargs < 1) {
			snprintf(err_buf, err_cap, "download-cancel requires a download id");
			return false;
		}
		int64_t dl_id = val_to_int64(&args[0], 0);
		*out_result = mk_bool(egfx_wv_download_cancel(p->wv, dl_id));
		return true;
	}

	if (strcmp(method, "file-chooser-respond") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "file-chooser-respond requires (req-id ok &rest paths)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		bool ok_flag = val_to_bool(&args[1]);
		size_t npaths = nargs > 2 ? nargs - 2 : 0;
		const char **paths = NULL;
		char **tmps = NULL;
		char *packed_mut = NULL;
		if (npaths == 1 && args[2].kind != EGFX_VAL_NIL) {
			const char *s = NULL;
			char *t = NULL;
			if (val_to_cstr(&args[2], &s, &t) && s && strchr(s, '\n')) {
				size_t slen = strlen(s);
				packed_mut = malloc(slen + 1);
				if (!packed_mut) {
					free(t);
					snprintf(err_buf, err_cap, "out of memory");
					return false;
				}
				memcpy(packed_mut, s, slen + 1);
				free(t);
				size_t cap = 1;
				for (size_t k = 0; k < slen; k++)
					if (packed_mut[k] == '\n') cap++;
				paths = calloc(cap, sizeof *paths);
				if (!paths) {
					free(packed_mut);
					snprintf(err_buf, err_cap, "out of memory");
					return false;
				}
				size_t actual = 0;
				char *p_cur = packed_mut;
				while (p_cur && *p_cur) {
					char *nl = strchr(p_cur, '\n');
					if (nl) *nl = '\0';
					if (*p_cur)
						paths[actual++] = p_cur;
					p_cur = nl ? (nl + 1) : NULL;
				}
				npaths = actual;
			} else {
				if (s && s[0]) {
					paths = calloc(1, sizeof *paths);
					tmps  = calloc(1, sizeof *tmps);
					if (!paths || !tmps) {
						free(t); free(paths); free(tmps);
						snprintf(err_buf, err_cap, "out of memory");
						return false;
					}
					paths[0] = s;
					tmps[0] = t;
					npaths = 1;
				} else {
					free(t);
					npaths = 0;
				}
			}
		} else if (npaths > 0) {
			paths = calloc(npaths, sizeof *paths);
			tmps  = calloc(npaths, sizeof *tmps);
			if (!paths || !tmps) {
				free(paths);
				free(tmps);
				snprintf(err_buf, err_cap, "out of memory");
				return false;
			}
			size_t actual = 0;
			for (size_t i = 0; i < npaths; i++) {
				const char *s = NULL;
				char *t = NULL;
				if (args[2 + i].kind != EGFX_VAL_NIL && val_to_cstr(&args[2 + i], &s, &t) && s && s[0]) {
					paths[actual] = s;
					tmps[actual]  = t;
					actual++;
				} else {
					free(t);
				}
			}
			npaths = actual;
		}
		bool ok = egfx_wv_file_chooser_respond(p->wv, req_id, ok_flag, paths, npaths);
		if (tmps) {
			for (size_t i = 0; i < npaths; i++)
				free(tmps[i]);
		}
		free(tmps);
		free(packed_mut);
		free(paths);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "permission-respond") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "permission-respond requires (req-id allow)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		bool allow = val_to_bool(&args[1]);
		*out_result = mk_bool(egfx_wv_permission_respond(p->wv, req_id, allow));
		return true;
	}

	if (strcmp(method, "auth-respond") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "auth-respond requires (req-id ok &optional user pass)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		bool ok_flag = val_to_bool(&args[1]);
		const char *user = "";
		const char *pass = "";
		char *tmp_u = NULL;
		char *tmp_p = NULL;
		if (nargs >= 3 && args[2].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[2], &user, &tmp_u);
		if (nargs >= 4 && args[3].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[3], &pass, &tmp_p);
		bool ok = egfx_wv_auth_respond(p->wv, req_id, ok_flag, user, pass);
		free(tmp_u);
		free(tmp_p);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "dialog-respond") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "dialog-respond requires (req-id ok &optional text)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		bool ok_flag = val_to_bool(&args[1]);
		const char *text = NULL;
		char *tmp_t = NULL;
		if (nargs >= 3 && args[2].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[2], &text, &tmp_t);
		bool ok = egfx_wv_dialog_respond(p->wv, req_id, ok_flag, text);
		free(tmp_t);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-muted") == 0) {
		bool muted = nargs >= 1 ? val_to_bool(&args[0]) : true;
		*out_result = mk_bool(egfx_wv_set_muted(p->wv, muted));
		return true;
	}

	if (strcmp(method, "set-user-agent") == 0) {
		const char *ua = NULL;
		char *tmp = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &ua, &tmp);
		bool ok = egfx_wv_set_user_agent(p->wv, ua);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-content-rules") == 0) {
		const char *rules = NULL;
		char *tmp = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &rules, &tmp);
		bool ok = egfx_wv_set_content_rules(p->wv, rules);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "clear-data") == 0) {
		const char *types = "all";
		char *tmp = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &types, &tmp);
		double since = nargs >= 2 ? val_to_double(&args[1], 0.0) : 0.0;
		bool ok = egfx_wv_clear_data(p->wv, types, since);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "clear-site-data") == 0) {
		int64_t req_id = nargs >= 1 ? val_to_int64(&args[0], 0) : 0;
		const char *origin = "";
		const char *domain = "";
		const char *types = "all";
		char *tmp_o = NULL, *tmp_d = NULL, *tmp_t = NULL;
		if (nargs >= 2 && args[1].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[1], &origin, &tmp_o);
		if (nargs >= 3 && args[2].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[2], &domain, &tmp_d);
		if (nargs >= 4 && args[3].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[3], &types, &tmp_t);
		bool ok = egfx_wv_clear_site_data(p->wv, req_id, origin, domain, types);
		free(tmp_o);
		free(tmp_d);
		free(tmp_t);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "get-cookies") == 0
	    || strcmp(method, "export-cookies") == 0) {
		int64_t req_id = nargs >= 1 ? val_to_int64(&args[0], 0) : 0;
		const char *target = "";
		char *tmp = NULL;
		if (nargs >= 2 && args[1].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[1], &target, &tmp);
		bool ok = (strcmp(method, "export-cookies") == 0)
			? egfx_wv_export_cookies(p->wv, req_id, target)
			: egfx_wv_get_cookies(p->wv, req_id, target);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-cookies") == 0) {
		int64_t req_id = 0;
		const char *payload = NULL;
		char *tmp = NULL;
		if (nargs >= 2) {
			req_id = val_to_int64(&args[0], 0);
			if (!val_to_cstr(&args[1], &payload, &tmp) || !payload) {
				free(tmp);
				snprintf(err_buf, err_cap, "set-cookies requires a cookie payload string");
				return false;
			}
		} else if (nargs == 1) {
			if (!val_to_cstr(&args[0], &payload, &tmp) || !payload) {
				free(tmp);
				snprintf(err_buf, err_cap, "set-cookies requires a cookie payload string");
				return false;
			}
		} else {
			snprintf(err_buf, err_cap, "set-cookies requires ([req-id] payload)");
			return false;
		}
		char *mut = tmp;
		if (!mut) {
			size_t len = strlen(payload);
			mut = malloc(len + 1);
			if (!mut) {
				snprintf(err_buf, err_cap, "out of memory");
				return false;
			}
			memcpy(mut, payload, len + 1);
		}
		egfx_wv_cookie_t *cookies = NULL;
		size_t ncookies = egfx_wv_parse_cookie_records(mut, &cookies);
		bool ok = egfx_wv_set_cookies(p->wv, req_id, cookies, ncookies);
		free(cookies);
		free(mut);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-user-scripts") == 0) {
		const char *start_js = NULL;
		const char *end_js = NULL;
		char *tmp_s = NULL;
		char *tmp_e = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &start_js, &tmp_s);
		if (nargs >= 2 && args[1].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[1], &end_js, &tmp_e);
		bool ok = egfx_wv_set_user_scripts(p->wv, start_js, end_js);
		free(tmp_s);
		free(tmp_e);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-color-scheme") == 0) {
		const char *scheme = "auto";
		char *tmp = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &scheme, &tmp);
		bool ok = egfx_wv_set_color_scheme(p->wv, scheme);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "set-color-scheme-policy") == 0) {
		const char *def_scheme = "auto";
		const char *overrides = NULL;
		char *tmp_d = NULL;
		char *tmp_o = NULL;
		if (nargs >= 1 && args[0].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[0], &def_scheme, &tmp_d);
		if (nargs >= 2 && args[1].kind != EGFX_VAL_NIL)
			val_to_cstr(&args[1], &overrides, &tmp_o);
		bool ok = egfx_wv_set_color_scheme_policy(p->wv, def_scheme, overrides);
		free(tmp_d);
		free(tmp_o);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "print") == 0) {
		*out_result = mk_bool(egfx_wv_print(p->wv));
		return true;
	}

	if (strcmp(method, "export-pdf") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "export-pdf requires (req-id path)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		const char *path = NULL;
		char *tmp = NULL;
		if (!val_to_cstr(&args[1], &path, &tmp) || !path || !path[0]) {
			free(tmp);
			snprintf(err_buf, err_cap, "export-pdf requires a file path string");
			return false;
		}
		bool ok = egfx_wv_export_pdf(p->wv, req_id, path);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "screenshot") == 0) {
		if (nargs < 2) {
			snprintf(err_buf, err_cap, "screenshot requires (req-id path &optional full-page)");
			return false;
		}
		int64_t req_id = val_to_int64(&args[0], 0);
		const char *path = NULL;
		char *tmp = NULL;
		if (!val_to_cstr(&args[1], &path, &tmp) || !path || !path[0]) {
			free(tmp);
			snprintf(err_buf, err_cap, "screenshot requires a file path string");
			return false;
		}
		bool full_page = nargs >= 3 ? val_to_bool(&args[2]) : false;
		bool ok = egfx_wv_screenshot(p->wv, req_id, path, full_page);
		free(tmp);
		*out_result = mk_bool(ok);
		return true;
	}

	if (strcmp(method, "open-devtools") == 0) {
		bool detach = nargs >= 1 ? val_to_bool(&args[0]) : false;
		int st = egfx_wv_open_devtools(p->wv, detach);
		switch (st) {
		case EGFX_WV_DEVTOOLS_OPENED:   *out_result = mk_sym_ref("opened");   break;
		case EGFX_WV_DEVTOOLS_CLOSED:   *out_result = mk_sym_ref("closed");   break;
		case EGFX_WV_DEVTOOLS_DETACHED: *out_result = mk_sym_ref("detached"); break;
		case EGFX_WV_DEVTOOLS_ATTACHED: *out_result = mk_sym_ref("attached"); break;
		default:                        *out_result = mk_bool(false);         break;
		}
		return true;
	}

	snprintf(err_buf, err_cap, "Unknown egfx-webview method: %s", method);
	return false;
}

static const egfx_provider_vtable_t g_wv_vtable = {
	.abi_version  = EGFX_ABI_VERSION,
	.name         = "egfx-webview",
	.create       = wv_prov_create,
	.resize       = wv_prov_resize,
	.render       = NULL, /* Pure OS native child-view container (EGFX_GPU_NONE) */
	.grab_rgba    = NULL,
	.on_input     = NULL,
	.destroy      = wv_prov_destroy,
	.needs_redraw = NULL,
	.call         = wv_prov_call,
};

/* -------------------------------------------------------------------------
   Emacs dynamic module entry points
   ------------------------------------------------------------------------- */

static emacs_value
e_sym (emacs_env *env, const char *name)
{
	return env->intern(env, name);
}

static emacs_value
f_native_available_p (emacs_env *env, ptrdiff_t nargs, emacs_value *args, void *data)
{
	(void) nargs; (void) args; (void) data;
	return e_sym(env, egfx_wv_backend_available() ? "t" : "nil");
}

static emacs_value
f_native_engine (emacs_env *env, ptrdiff_t nargs, emacs_value *args, void *data)
{
	(void) nargs; (void) args; (void) data;
	return e_sym(env, egfx_wv_backend_name());
}

static emacs_value
f_native_capabilities (emacs_env *env, ptrdiff_t nargs, emacs_value *args, void *data)
{
	(void) nargs; (void) args; (void) data;
	const char *caps = egfx_wv_capabilities();
	if (!caps)
		caps = "";
	return env->make_string(env, caps, (ptrdiff_t) strlen(caps));
}

static emacs_value
f_native_register_egfx (emacs_env *env, ptrdiff_t nargs, emacs_value *args, void *data)
{
	(void) data;
	if (nargs < 1 || !env->is_not_nil(env, args[0]))
		return e_sym(env, "nil");
	const egfx_host_api_t *api =
		(const egfx_host_api_t *) env->get_user_ptr(env, args[0]);
	if (!api || api->abi_version != EGFX_ABI_VERSION || !api->register_provider)
		return e_sym(env, "nil");
	bool ok = api->register_provider(&g_wv_vtable);
	return e_sym(env, ok ? "t" : "nil");
}

static emacs_value
f_native_delete_profile_store (emacs_env *env, ptrdiff_t nargs, emacs_value *args, void *data)
{
	(void) data;
	if (nargs < 1 || !env->is_not_nil(env, args[0]))
		return e_sym(env, "nil");
	ptrdiff_t sz = 0;
	if (!env->copy_string_contents(env, args[0], NULL, &sz) || sz <= 0)
		return e_sym(env, "nil");
	char *buf = malloc((size_t) sz);
	if (!buf)
		return e_sym(env, "nil");
	bool ok = false;
	if (env->copy_string_contents(env, args[0], buf, &sz))
		ok = egfx_wv_delete_profile_store(buf);
	free(buf);
	return e_sym(env, ok ? "t" : "nil");
}

static void
bind_fn (emacs_env *env, const char *name, ptrdiff_t min_a, ptrdiff_t max_a,
         emacs_value (*fn)(emacs_env *, ptrdiff_t, emacs_value *, void *),
         const char *doc)
{
	emacs_value f = env->make_function(env, min_a, max_a, fn, doc, NULL);
	emacs_value a[2] = { e_sym(env, name), f };
	env->funcall(env, e_sym(env, "fset"), 2, a);
}

int
emacs_module_init (struct emacs_runtime *ert)
{
	if ((size_t) ert->size < sizeof *ert)
		return 1;
	emacs_env *env = ert->get_environment(ert);
	if (!env)
		return 1;

	bind_fn(env, "egfx-browser--native-available-p", 0, 0,
	        f_native_available_p,
	        "Return non-nil when the platform native WebView engine is available.");
	bind_fn(env, "egfx-browser--native-engine", 0, 0,
	        f_native_engine,
	        "Return the platform native WebView engine symbol.");
	bind_fn(env, "egfx-browser--native-capabilities", 0, 0,
	        f_native_capabilities,
	        "Return a comma-separated string of capabilities supported by the native WebView module.");
	bind_fn(env, "egfx-browser--native-register-egfx", 1, 1,
	        f_native_register_egfx,
	        "Register the `egfx-webview' container provider with `egfx' via ABI-HANDLE.");
	bind_fn(env, "egfx-browser--native-delete-profile-store", 1, 1,
	        f_native_delete_profile_store,
	        "Delete the OS-level persistent WebView data store for PROFILE-DIR.");

	emacs_value feat[1] = { e_sym(env, "egfx-browser-webview") };
	env->funcall(env, e_sym(env, "provide"), 1, feat);
	return 0;
}
