/* egfx_browser_host.c --- Standalone persistent WebView host core  -*- c-file-style: "linux" -*-

   Standalone native WebView host (`egfx-browser-host') supervised by
   `egfx_browserd.py' over stdin/stdout NDJSON with zero listening network
   ports.  Hosts both `floating' utility browser windows and `headless'
   offscreen WebViews across Emacs restarts and SIGKILL crashes.

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#  define _POSIX_C_SOURCE 200809L
#endif

#include "egfx_browser_host.h"
#include "egfx_webview_common.h"
#include "egfx_webview_internal.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *
host_strdup (const char *s)
{
	if (!s)
		return NULL;
	size_t n = strlen(s);
	char *p = malloc(n + 1);
	if (p)
		memcpy(p, s, n + 1);
	return p;
}

/* =========================================================================
 * Self-contained C11 JSON DOM parser & serializer (for single-line NDJSON)
 * ========================================================================= */

typedef enum {
	J_NULL = 0,
	J_BOOL,
	J_NUM,
	J_STR,
	J_ARR,
	J_OBJ
} jkind_t;

typedef struct jval jval_t;

typedef struct {
	char   *key;
	jval_t *val;
} jkv_t;

struct jval {
	jkind_t kind;
	union {
		bool   b;
		double n;
		char  *s;
		struct { jval_t **items; size_t len; size_t cap; } arr;
		struct { jkv_t   *items; size_t len; size_t cap; } obj;
	} u;
};

static void
jval_free (jval_t *v)
{
	if (!v)
		return;
	switch (v->kind) {
	case J_STR:
		free(v->u.s);
		break;
	case J_ARR:
		for (size_t i = 0; i < v->u.arr.len; i++)
			jval_free(v->u.arr.items[i]);
		free(v->u.arr.items);
		break;
	case J_OBJ:
		for (size_t i = 0; i < v->u.obj.len; i++) {
			free(v->u.obj.items[i].key);
			jval_free(v->u.obj.items[i].val);
		}
		free(v->u.obj.items);
		break;
	default:
		break;
	}
	free(v);
}

static jval_t *
jval_new (jkind_t k)
{
	jval_t *v = calloc(1, sizeof *v);
	if (v)
		v->kind = k;
	return v;
}

static void
jp_skip_ws (const char **pp)
{
	const char *p = *pp;
	while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
		p++;
	*pp = p;
}

static int
jp_hex4 (const char *p)
{
	int v = 0;
	for (int i = 0; i < 4; i++) {
		char c = p[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (c - 'A' + 10);
		else
			return -1;
	}
	return v;
}

static bool
jp_append_utf8 (egfx_wv_strbuf_t *sb, uint32_t cp)
{
	char u[4];
	size_t n = 0;
	if (cp <= 0x7Fu) {
		u[0] = (char) cp;
		n = 1;
	} else if (cp <= 0x7FFu) {
		u[0] = (char) (0xC0u | (cp >> 6));
		u[1] = (char) (0x80u | (cp & 0x3Fu));
		n = 2;
	} else if (cp <= 0xFFFFu) {
		u[0] = (char) (0xE0u | (cp >> 12));
		u[1] = (char) (0x80u | ((cp >> 6) & 0x3Fu));
		u[2] = (char) (0x80u | (cp & 0x3Fu));
		n = 3;
	} else if (cp <= 0x10FFFFu) {
		u[0] = (char) (0xF0u | (cp >> 18));
		u[1] = (char) (0x80u | ((cp >> 12) & 0x3Fu));
		u[2] = (char) (0x80u | ((cp >> 6) & 0x3Fu));
		u[3] = (char) (0x80u | (cp & 0x3Fu));
		n = 4;
	} else {
		return false;
	}
	return egfx_wv_sb_append_n(sb, u, n);
}

static char *
jp_parse_raw_str (const char **pp)
{
	const char *p = *pp;
	if (*p != '"')
		return NULL;
	p++;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "");
	while (*p && *p != '"') {
		if (*p == '\\') {
			p++;
			char esc = *p;
			if (!esc) {
				egfx_wv_sb_free(&sb);
				return NULL;
			}
			p++;
			switch (esc) {
			case '"':  egfx_wv_sb_append_n(&sb, "\"", 1); break;
			case '\\': egfx_wv_sb_append_n(&sb, "\\", 1); break;
			case '/':  egfx_wv_sb_append_n(&sb, "/", 1);  break;
			case 'b':  egfx_wv_sb_append_n(&sb, "\b", 1); break;
			case 'f':  egfx_wv_sb_append_n(&sb, "\f", 1); break;
			case 'n':  egfx_wv_sb_append_n(&sb, "\n", 1); break;
			case 'r':  egfx_wv_sb_append_n(&sb, "\r", 1); break;
			case 't':  egfx_wv_sb_append_n(&sb, "\t", 1); break;
			case 'u': {
				int hi = jp_hex4(p);
				if (hi < 0) {
					egfx_wv_sb_free(&sb);
					return NULL;
				}
				p += 4;
				uint32_t cp = (uint32_t) hi;
				if (cp >= 0xD800u && cp <= 0xDBFFu && p[0] == '\\' && p[1] == 'u') {
					int lo = jp_hex4(p + 2);
					if (lo >= 0xDC00 && lo <= 0xDFFF) {
						cp = 0x10000u + (((cp - 0xD800u) << 10) | ((uint32_t) lo - 0xDC00u));
						p += 6;
					}
				}
				jp_append_utf8(&sb, cp);
				break;
			}
			default:
				egfx_wv_sb_append_n(&sb, &esc, 1);
				break;
			}
		} else {
			egfx_wv_sb_append_n(&sb, p, 1);
			p++;
		}
	}
	if (*p != '"' || sb.oom) {
		egfx_wv_sb_free(&sb);
		return NULL;
	}
	*pp = p + 1;
	return sb.buf ? sb.buf : host_strdup("");
}

static jval_t *jp_parse_val (const char **pp, int depth);

static jval_t *
jp_parse_arr (const char **pp, int depth)
{
	const char *p = *pp + 1;
	jval_t *arr = jval_new(J_ARR);
	if (!arr)
		return NULL;
	jp_skip_ws(&p);
	if (*p == ']') {
		*pp = p + 1;
		return arr;
	}
	while (*p) {
		jval_t *item = jp_parse_val(&p, depth + 1);
		if (!item) {
			jval_free(arr);
			return NULL;
		}
		if (arr->u.arr.len == arr->u.arr.cap) {
			size_t ncap = arr->u.arr.cap ? arr->u.arr.cap * 2 : 8;
			jval_t **ni = realloc(arr->u.arr.items, ncap * sizeof *ni);
			if (!ni) {
				jval_free(item);
				jval_free(arr);
				return NULL;
			}
			arr->u.arr.items = ni;
			arr->u.arr.cap = ncap;
		}
		arr->u.arr.items[arr->u.arr.len++] = item;
		jp_skip_ws(&p);
		if (*p == ',') {
			p++;
			jp_skip_ws(&p);
			continue;
		}
		if (*p == ']') {
			*pp = p + 1;
			return arr;
		}
		break;
	}
	jval_free(arr);
	return NULL;
}

static jval_t *
jp_parse_obj (const char **pp, int depth)
{
	const char *p = *pp + 1;
	jval_t *obj = jval_new(J_OBJ);
	if (!obj)
		return NULL;
	jp_skip_ws(&p);
	if (*p == '}') {
		*pp = p + 1;
		return obj;
	}
	while (*p) {
		jp_skip_ws(&p);
		char *k = jp_parse_raw_str(&p);
		if (!k) {
			jval_free(obj);
			return NULL;
		}
		jp_skip_ws(&p);
		if (*p != ':') {
			free(k);
			jval_free(obj);
			return NULL;
		}
		p++;
		jval_t *val = jp_parse_val(&p, depth + 1);
		if (!val) {
			free(k);
			jval_free(obj);
			return NULL;
		}
		if (obj->u.obj.len == obj->u.obj.cap) {
			size_t ncap = obj->u.obj.cap ? obj->u.obj.cap * 2 : 8;
			jkv_t *ni = realloc(obj->u.obj.items, ncap * sizeof *ni);
			if (!ni) {
				free(k);
				jval_free(val);
				jval_free(obj);
				return NULL;
			}
			obj->u.obj.items = ni;
			obj->u.obj.cap = ncap;
		}
		obj->u.obj.items[obj->u.obj.len].key = k;
		obj->u.obj.items[obj->u.obj.len].val = val;
		obj->u.obj.len++;
		jp_skip_ws(&p);
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p == '}') {
			*pp = p + 1;
			return obj;
		}
		break;
	}
	jval_free(obj);
	return NULL;
}

static jval_t *
jp_parse_val (const char **pp, int depth)
{
	if (depth > 48)
		return NULL;
	jp_skip_ws(pp);
	const char *p = *pp;
	if (!*p)
		return NULL;
	if (*p == '{')
		return jp_parse_obj(pp, depth);
	if (*p == '[')
		return jp_parse_arr(pp, depth);
	if (*p == '"') {
		char *s = jp_parse_raw_str(&p);
		if (!s)
			return NULL;
		jval_t *v = jval_new(J_STR);
		if (!v) {
			free(s);
			return NULL;
		}
		v->u.s = s;
		*pp = p;
		return v;
	}
	if (strncmp(p, "true", 4) == 0) {
		jval_t *v = jval_new(J_BOOL);
		if (v)
			v->u.b = true;
		*pp = p + 4;
		return v;
	}
	if (strncmp(p, "false", 5) == 0) {
		jval_t *v = jval_new(J_BOOL);
		if (v)
			v->u.b = false;
		*pp = p + 5;
		return v;
	}
	if (strncmp(p, "null", 4) == 0) {
		*pp = p + 4;
		return jval_new(J_NULL);
	}
	if (*p == '-' || (*p >= '0' && *p <= '9')) {
		char *endp = NULL;
		double d = strtod(p, &endp);
		if (!endp || endp == p)
			return NULL;
		jval_t *v = jval_new(J_NUM);
		if (v)
			v->u.n = d;
		*pp = endp;
		return v;
	}
	return NULL;
}

static jval_t *
json_parse (const char *src)
{
	if (!src)
		return NULL;
	const char *p = src;
	jval_t *v = jp_parse_val(&p, 0);
	if (!v)
		return NULL;
	jp_skip_ws(&p);
	if (*p != '\0') {
		jval_free(v);
		return NULL;
	}
	return v;
}

static const jval_t *
jobj_get (const jval_t *obj, const char *key)
{
	if (!obj || obj->kind != J_OBJ || !key)
		return NULL;
	for (size_t i = 0; i < obj->u.obj.len; i++) {
		if (strcmp(obj->u.obj.items[i].key, key) == 0)
			return obj->u.obj.items[i].val;
	}
	return NULL;
}

static const char *
jobj_str (const jval_t *obj, const char *key, const char *def)
{
	const jval_t *v = jobj_get(obj, key);
	return (v && v->kind == J_STR && v->u.s) ? v->u.s : def;
}

static int64_t
jobj_int (const jval_t *obj, const char *key, int64_t def)
{
	const jval_t *v = jobj_get(obj, key);
	return (v && v->kind == J_NUM) ? (int64_t) v->u.n : def;
}

static double
jobj_num (const jval_t *obj, const char *key, double def)
{
	const jval_t *v = jobj_get(obj, key);
	return (v && v->kind == J_NUM) ? v->u.n : def;
}

static bool
jobj_bool (const jval_t *obj, const char *key, bool def)
{
	const jval_t *v = jobj_get(obj, key);
	if (!v)
		return def;
	if (v->kind == J_BOOL)
		return v->u.b;
	if (v->kind == J_NUM)
		return v->u.n != 0.0;
	return def;
}

static bool
jval_to_json (const jval_t *v, egfx_wv_strbuf_t *sb)
{
	if (!v)
		return egfx_wv_sb_append(sb, "null");
	switch (v->kind) {
	case J_NULL:
		return egfx_wv_sb_append(sb, "null");
	case J_BOOL:
		return egfx_wv_sb_append(sb, v->u.b ? "true" : "false");
	case J_NUM: {
		if (!isfinite(v->u.n))
			return egfx_wv_sb_append(sb, "0");
		char buf[64];
		double iv = 0.0;
		if (modf(v->u.n, &iv) == 0.0 && v->u.n >= -9e15 && v->u.n <= 9e15)
			snprintf(buf, sizeof buf, "%lld", (long long) v->u.n);
		else
			snprintf(buf, sizeof buf, "%.6g", v->u.n);
		return egfx_wv_sb_append(sb, buf);
	}
	case J_STR:
		return egfx_wv_sb_append_json_str(sb, v->u.s ? v->u.s : "");
	case J_ARR:
		if (!egfx_wv_sb_append(sb, "["))
			return false;
		for (size_t i = 0; i < v->u.arr.len; i++) {
			if (i > 0 && !egfx_wv_sb_append(sb, ","))
				return false;
			if (!jval_to_json(v->u.arr.items[i], sb))
				return false;
		}
		return egfx_wv_sb_append(sb, "]");
	case J_OBJ:
		if (!egfx_wv_sb_append(sb, "{"))
			return false;
		for (size_t i = 0; i < v->u.obj.len; i++) {
			if (i > 0 && !egfx_wv_sb_append(sb, ","))
				return false;
			if (!egfx_wv_sb_append_json_str(sb, v->u.obj.items[i].key)
			    || !egfx_wv_sb_append(sb, ":")
			    || !jval_to_json(v->u.obj.items[i].val, sb))
				return false;
		}
		return egfx_wv_sb_append(sb, "}");
	}
	return false;
}

/* =========================================================================
 * NDJSON stdout emitter
 * ========================================================================= */

static void
emit_sb (egfx_wv_strbuf_t *sb)
{
	if (sb && !sb->oom && sb->buf) {
		fputs(sb->buf, stdout);
		fputc('\n', stdout);
		fflush(stdout);
	}
	if (sb)
		egfx_wv_sb_free(sb);
}

static void
reply_ok_simple (int64_t rpc_id, const char *extra_key, const char *extra_str)
{
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	char head[64];
	snprintf(head, sizeof head, "{\"id\":%lld,\"ok\":true", (long long) rpc_id);
	egfx_wv_sb_append(&sb, head);
	if (extra_key && extra_str) {
		egfx_wv_sb_append(&sb, ",");
		egfx_wv_sb_append_json_str(&sb, extra_key);
		egfx_wv_sb_append(&sb, ":");
		egfx_wv_sb_append_json_str(&sb, extra_str);
	}
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

static void
reply_err (int64_t rpc_id, const char *err)
{
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	char head[64];
	snprintf(head, sizeof head, "{\"id\":%lld,\"ok\":false,\"error\":", (long long) rpc_id);
	egfx_wv_sb_append(&sb, head);
	egfx_wv_sb_append_json_str(&sb, (err && err[0]) ? err : "unknown error");
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

/* =========================================================================
 * Hosted tabs & pending async operations
 * ========================================================================= */

typedef enum {
	OP_SPAWN_COOKIES = 1,
	OP_EVAL_JS       = 2,
	OP_COOKIES_LIST  = 3,
	OP_EXPORT        = 4,
	OP_FRAME         = 5,
	OP_SET_COOKIES   = 6
} host_op_kind_t;

typedef struct host_tab host_tab_t;

typedef struct host_op {
	int64_t         op_id;
	int64_t         rpc_id;
	host_op_kind_t  kind;
	host_tab_t     *tab;
	struct host_op *next;
} host_op_t;

struct host_tab {
	char            *tab_id;
	bool             headless;
	egfx_host_win_t *win;
	egfx_wv_t       *wv;
	char            *pending_url;
	char            *pending_checkpoint_json;
	int              width;
	int              height;
	int              last_sx;
	int              last_sy;
	double           last_ratio;
	bool             closing;
	host_tab_t      *next;
};

static host_tab_t *g_tabs       = NULL;
static host_op_t  *g_ops        = NULL;
static int64_t     g_next_op_id = 1;

static int64_t
register_op (host_tab_t *tab, host_op_kind_t kind, int64_t rpc_id)
{
	host_op_t *op = calloc(1, sizeof *op);
	if (!op)
		return 0;
	op->op_id  = g_next_op_id++;
	op->rpc_id = rpc_id;
	op->kind   = kind;
	op->tab    = tab;
	op->next   = g_ops;
	g_ops      = op;
	return op->op_id;
}

static bool
take_op (int64_t op_id, host_op_t *out)
{
	host_op_t **pp = &g_ops;
	while (*pp) {
		host_op_t *cur = *pp;
		if (cur->op_id == op_id) {
			*pp = cur->next;
			if (out)
				*out = *cur;
			free(cur);
			return true;
		}
		pp = &cur->next;
	}
	return false;
}

static void
fail_tab_ops (host_tab_t *tab, const char *reason)
{
	host_op_t **pp = &g_ops;
	while (*pp) {
		host_op_t *cur = *pp;
		if (cur->tab == tab) {
			*pp = cur->next;
			reply_err(cur->rpc_id, reason);
			free(cur);
		} else {
			pp = &cur->next;
		}
	}
}

static host_tab_t *
find_tab (const char *tab_id)
{
	if (!tab_id || !tab_id[0])
		return NULL;
	for (host_tab_t *t = g_tabs; t; t = t->next) {
		if (strcmp(t->tab_id, tab_id) == 0)
			return t;
	}
	return NULL;
}

static void
destroy_tab_entry (host_tab_t *tab)
{
	if (!tab || tab->closing)
		return;
	tab->closing = true;
	host_tab_t **pp = &g_tabs;
	while (*pp) {
		if (*pp == tab) {
			*pp = tab->next;
			break;
		}
		pp = &(*pp)->next;
	}
	fail_tab_ops(tab, "tab destroyed");
	if (tab->wv) {
		egfx_wv_destroy(tab->wv);
		tab->wv = NULL;
	}
	if (tab->win) {
		egfx_host_win_destroy(tab->win);
		tab->win = NULL;
	}
	free(tab->pending_url);
	free(tab->pending_checkpoint_json);
	free(tab->tab_id);
	free(tab);
}

/* =========================================================================
 * WebView async callbacks -> NDJSON events & RPC replies
 * ========================================================================= */

static void
emit_blocked_event (host_tab_t *tab, const char *kind, const char *message)
{
	if (!tab || tab->closing)
		return;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"blocked_event\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, ",\"kind\":");
	egfx_wv_sb_append_json_str(&sb, kind ? kind : "dialog");
	egfx_wv_sb_append(&sb, ",\"message\":");
	egfx_wv_sb_append_json_str(&sb, message ? message : "");
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

static void
cb_nav_changed (void *ctx, const char *url, bool loading,
                double progress, bool can_back, bool can_fwd)
{
	(void) progress;
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;

	if (tab->win && !tab->headless)
		egfx_host_win_set_nav_state(tab->win, url ? url : "", loading, can_back, can_fwd);

	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"nav_changed\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, ",\"url\":");
	egfx_wv_sb_append_json_str(&sb, url ? url : "");
	egfx_wv_sb_append(&sb, loading ? ",\"loading\":true}" : ",\"loading\":false}");
	emit_sb(&sb);

	if (!loading && tab->pending_checkpoint_json && url && url[0]
	    && strcmp(url, "about:blank") != 0) {
		egfx_wv_strbuf_t js;
		egfx_wv_sb_init(&js);
		egfx_wv_sb_append(&js,
			"if(window.__egfxBridge&&window.__egfxBridge.restoreCheckpoint)"
			"window.__egfxBridge.restoreCheckpoint(");
		egfx_wv_sb_append_json_str(&js, tab->pending_checkpoint_json);
		egfx_wv_sb_append(&js, ");");
		free(tab->pending_checkpoint_json);
		tab->pending_checkpoint_json = NULL;
		if (!js.oom && js.buf && tab->wv)
			egfx_wv_eval_js(tab->wv, -1, js.buf);
		egfx_wv_sb_free(&js);
	}
}

static void
cb_title_changed (void *ctx, const char *title)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	if (tab->win && !tab->headless && title && title[0])
		egfx_host_win_set_title(tab->win, title);
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"title_changed\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, ",\"title\":");
	egfx_wv_sb_append_json_str(&sb, title ? title : "");
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

static void
cb_new_window (void *ctx, const char *url)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing || !url || !url[0])
		return;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"new_window\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, ",\"url\":");
	egfx_wv_sb_append_json_str(&sb, url);
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

static void
cb_audio_changed (void *ctx, bool playing, bool muted)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"audio_changed\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, playing ? ",\"playing\":true" : ",\"playing\":false");
	egfx_wv_sb_append(&sb, muted ? ",\"muted\":true}" : ",\"muted\":false}");
	emit_sb(&sb);
}

static void
cb_web_message (void *ctx, const char *message)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing || !message)
		return;
	int sx = 0, sy = 0;
	double ratio = 0.0;
	if (egfx_wv_parse_scroll_message(message, &sx, &sy, &ratio)) {
		tab->last_sx = sx;
		tab->last_sy = sy;
		tab->last_ratio = ratio;
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		egfx_wv_sb_append(&sb, "{\"event\":\"scroll_changed\",\"tab_id\":");
		egfx_wv_sb_append_json_str(&sb, tab->tab_id);
		char tail[96];
		snprintf(tail, sizeof tail, ",\"sx\":%d,\"sy\":%d,\"ratio\":%.4f}",
		         sx, sy, ratio);
		egfx_wv_sb_append(&sb, tail);
		emit_sb(&sb);
		return;
	}
	if (strncmp(message, "egfx:", 5) == 0) {
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		egfx_wv_sb_append(&sb, "{\"event\":\"web_message\",\"tab_id\":");
		egfx_wv_sb_append_json_str(&sb, tab->tab_id);
		egfx_wv_sb_append(&sb, ",\"message\":");
		egfx_wv_sb_append_json_str(&sb, message);
		egfx_wv_sb_append(&sb, "}");
		emit_sb(&sb);
	}
}

static void
cb_load_error (void *ctx, const char *url, int code,
               const char *message, bool is_tls, bool is_crash)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	egfx_wv_sb_append(&sb, "{\"event\":\"load_error\",\"tab_id\":");
	egfx_wv_sb_append_json_str(&sb, tab->tab_id);
	egfx_wv_sb_append(&sb, ",\"url\":");
	egfx_wv_sb_append_json_str(&sb, url ? url : "");
	char mid[96];
	snprintf(mid, sizeof mid, ",\"code\":%d,\"tls\":%s,\"crash\":%s,\"message\":",
	         code, is_tls ? "true" : "false", is_crash ? "true" : "false");
	egfx_wv_sb_append(&sb, mid);
	egfx_wv_sb_append_json_str(&sb, message ? message : "Navigation failed");
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
	if (is_tls || is_crash)
		emit_blocked_event(tab, is_tls ? "tls" : "crash", message);
}

static void
cb_permission_request (void *ctx, int64_t req_id,
                       const char *origin, const char *kind)
{
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	char msg[256];
	snprintf(msg, sizeof msg, "%s requested %s",
	         origin ? origin : "page", kind ? kind : "permission");
	emit_blocked_event(tab, "permission", msg);
	if (tab->wv)
		egfx_wv_permission_respond(tab->wv, req_id, false);
}

static void
cb_auth_request (void *ctx, int64_t req_id,
                 const char *host, const char *realm, bool is_proxy)
{
	(void) is_proxy;
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	char msg[256];
	snprintf(msg, sizeof msg, "HTTP auth required for %s (%s)",
	         host ? host : "host", realm ? realm : "realm");
	emit_blocked_event(tab, "auth", msg);
	if (tab->wv)
		egfx_wv_auth_respond(tab->wv, req_id, false, "", "");
}

static void
cb_js_dialog (void *ctx, int64_t req_id, const char *kind,
              const char *message, const char *default_text)
{
	(void) default_text;
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	char msg[256];
	snprintf(msg, sizeof msg, "JS %s: %s",
	         kind ? kind : "dialog", message ? message : "");
	emit_blocked_event(tab, "dialog", msg);
	if (tab->wv)
		egfx_wv_dialog_respond(tab->wv, req_id, false, "");
}

static void
cb_file_chooser (void *ctx, int64_t req_id, bool multiple, bool directories)
{
	(void) multiple;
	(void) directories;
	host_tab_t *tab = ctx;
	if (!tab || tab->closing)
		return;
	emit_blocked_event(tab, "file_chooser", "File upload chooser requested");
	if (tab->wv)
		egfx_wv_file_chooser_respond(tab->wv, req_id, false, NULL, 0);
}

static void
cb_js_result (void *ctx, int64_t req_id, bool ok, const char *result)
{
	(void) ctx;
	if (req_id < 0)
		return;
	host_op_t op;
	if (!take_op(req_id, &op))
		return;
	if (!ok) {
		reply_err(op.rpc_id, result ? result : "eval_js failed");
		return;
	}
	reply_ok_simple(op.rpc_id, "value", result ? result : "");
}

static void
cb_cookies_result (void *ctx, int64_t req_id, bool ok,
                   int count, const char *error)
{
	host_tab_t *tab = ctx;
	host_op_t op;
	if (!take_op(req_id, &op))
		return;
	if (op.kind == OP_SPAWN_COOKIES && tab && !tab->closing) {
		if (tab->pending_url) {
			char *u = tab->pending_url;
			tab->pending_url = NULL;
			if (tab->wv && u[0])
				egfx_wv_load_url(tab->wv, u);
			free(u);
		}
		reply_ok_simple(op.rpc_id, "tab_id", tab->tab_id);
	} else if (op.kind == OP_SET_COOKIES) {
		if (!ok) {
			reply_err(op.rpc_id, (error && error[0]) ? error : "set_cookies failed");
			return;
		}
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		char out[96];
		snprintf(out, sizeof out, "{\"id\":%lld,\"ok\":true,\"count\":%d}",
		         (long long) op.rpc_id, count);
		egfx_wv_sb_append(&sb, out);
		emit_sb(&sb);
	}
}

static void
cb_cookies_list (void *ctx, int64_t req_id, bool ok,
                 const char *json, const char *error)
{
	(void) ctx;
	host_op_t op;
	if (!take_op(req_id, &op))
		return;
	if (!ok) {
		reply_err(op.rpc_id, error ? error : "cookies query failed");
		return;
	}
	reply_ok_simple(op.rpc_id, "cookies", json ? json : "[]");
}

static void
cb_export_result (void *ctx, int64_t req_id, bool ok,
                  const char *kind, const char *path, const char *error)
{
	(void) ctx;
	(void) kind;
	host_op_t op;
	if (!take_op(req_id, &op))
		return;
	if (!ok) {
		reply_err(op.rpc_id, error ? error : "export failed");
		return;
	}
	reply_ok_simple(op.rpc_id, "path", path ? path : "");
}

static void
append_base64 (egfx_wv_strbuf_t *sb, const uint8_t *data, size_t len)
{
	static const char tbl[65] =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	char chunk[4096];
	size_t out_n = 0;
	for (size_t i = 0; i < len; i += 3) {
		uint32_t v = ((uint32_t) data[i]) << 16;
		if (i + 1 < len)
			v |= ((uint32_t) data[i + 1]) << 8;
		if (i + 2 < len)
			v |= (uint32_t) data[i + 2];
		chunk[out_n++] = tbl[(v >> 18) & 63u];
		chunk[out_n++] = tbl[(v >> 12) & 63u];
		chunk[out_n++] = (i + 1 < len) ? tbl[(v >> 6) & 63u] : '=';
		chunk[out_n++] = (i + 2 < len) ? tbl[v & 63u] : '=';
		if (out_n >= sizeof(chunk) - 4) {
			egfx_wv_sb_append_n(sb, chunk, out_n);
			out_n = 0;
		}
	}
	if (out_n > 0)
		egfx_wv_sb_append_n(sb, chunk, out_n);
}

static void
cb_frame_captured (void *ctx, int64_t req_id, bool ok,
                   const char *format, int width, int height,
                   uint64_t hash, bool unchanged,
                   const uint8_t *bytes, size_t len,
                   const char *shm_name, const char *error)
{
	(void) ctx;
	host_op_t op;
	if (!take_op(req_id, &op))
		return;
	if (!ok) {
		reply_err(op.rpc_id, (error && error[0]) ? error : "frame capture failed");
		return;
	}
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	char head[256];
	snprintf(head, sizeof head,
	         "{\"id\":%lld,\"ok\":true,\"width\":%d,\"height\":%d,"
	         "\"hash\":\"%016llx\",\"unchanged\":%s,\"size\":%zu,\"format\":",
	         (long long) op.rpc_id, width, height,
	         (unsigned long long) hash,
	         unchanged ? "true" : "false",
	         len);
	egfx_wv_sb_append(&sb, head);
	egfx_wv_sb_append_json_str(&sb, (format && format[0]) ? format : "jpeg");
	if (!unchanged) {
		if (shm_name && shm_name[0]) {
			egfx_wv_sb_append(&sb, ",\"shm_name\":");
			egfx_wv_sb_append_json_str(&sb, shm_name);
		} else if (bytes && len > 0) {
			egfx_wv_sb_append(&sb, ",\"b64\":\"");
			append_base64(&sb, bytes, len);
			egfx_wv_sb_append(&sb, "\"");
		}
	}
	egfx_wv_sb_append(&sb, "}");
	emit_sb(&sb);
}

static const egfx_wv_callbacks_t g_host_wv_cbs = {
	.on_nav_changed        = cb_nav_changed,
	.on_title_changed      = cb_title_changed,
	.on_new_window         = cb_new_window,
	.on_focus_changed      = NULL,
	.on_js_result          = cb_js_result,
	.on_find_result        = NULL,
	.on_web_message        = cb_web_message,
	.on_load_error         = cb_load_error,
	.on_download           = NULL,
	.on_permission_request = cb_permission_request,
	.on_auth_request       = cb_auth_request,
	.on_js_dialog          = cb_js_dialog,
	.on_file_chooser       = cb_file_chooser,
	.on_audio_changed      = cb_audio_changed,
	.on_export_result      = cb_export_result,
	.on_cookies_result     = cb_cookies_result,
	.on_site_data_cleared  = NULL,
	.on_cookies_list       = cb_cookies_list,
	.on_frame_captured     = cb_frame_captured,
};

static size_t
parse_cookie_jval_array (const jval_t *cks, const char *fallback_host,
                         egfx_wv_cookie_t **out_arr)
{
	*out_arr = NULL;
	if (!cks || cks->kind != J_ARR || cks->u.arr.len == 0)
		return 0;
	size_t cap = cks->u.arr.len;
	egfx_wv_cookie_t *arr = calloc(cap, sizeof *arr);
	if (!arr)
		return 0;
	size_t n = 0;
	for (size_t i = 0; i < cap; i++) {
		const jval_t *c = cks->u.arr.items[i];
		if (!c || c->kind != J_OBJ)
			continue;
		const char *cname = jobj_str(c, "name", "");
		if (!cname[0])
			continue;
		const char *cdom = jobj_str(c, "domain", "");
		if (!cdom[0])
			cdom = fallback_host ? fallback_host : "";
		if (!cdom[0])
			continue;
		bool is_sess = jobj_bool(c, "session", false);
		double exp   = is_sess ? 0.0 : jobj_num(c, "expires", 0.0);
		bool ho      = jobj_get(c, "httpOnly")
			? jobj_bool(c, "httpOnly", false)
			: jobj_bool(c, "http_only", false);
		const char *ss = jobj_get(c, "sameSite")
			? jobj_str(c, "sameSite", "")
			: jobj_str(c, "same_site", "");

		arr[n].name      = cname;
		arr[n].value     = jobj_str(c, "value", "");
		arr[n].domain    = cdom;
		arr[n].path      = jobj_str(c, "path", "/");
		arr[n].expires   = exp;
		arr[n].secure    = jobj_bool(c, "secure", false);
		arr[n].http_only = ho;
		arr[n].same_site = ss;
		n++;
	}
	if (n == 0) {
		free(arr);
		return 0;
	}
	*out_arr = arr;
	return n;
}

/* =========================================================================
 * Command Handlers
 * ========================================================================= */

static void
cmd_spawn_tab (int64_t rpc_id, const jval_t *req)
{
	const char *tab_id = jobj_str(req, "tab_id", "");
	if (!tab_id[0]) {
		reply_err(rpc_id, "spawn_tab missing tab_id");
		return;
	}
	host_tab_t *existing = find_tab(tab_id);
	if (existing)
		destroy_tab_entry(existing);

	const char *mode  = jobj_str(req, "mode", "headless");
	const char *url   = jobj_str(req, "url", "about:blank");
	const char *title = jobj_str(req, "title", url);
	const char *pdir  = jobj_str(req, "profile_dir", "");
	const char *proxy = jobj_str(req, "proxy", "");
	const char *ua    = jobj_str(req, "user_agent", "");
	double      zoom  = jobj_num(req, "zoom", 1.0);
	bool        muted = jobj_bool(req, "muted", false);
	bool        activate = jobj_bool(req, "activate", false);
	int         width  = (int) jobj_int(req, "width", 1280);
	int         height = (int) jobj_int(req, "height", 800);
	if (width < 200)
		width = 1280;
	if (width > 3840)
		width = 3840;
	if (height < 160)
		height = 800;
	if (height > 2160)
		height = 2160;
	bool        headless = (strcmp(mode, "floating") != 0);

	host_tab_t *tab = calloc(1, sizeof *tab);
	if (!tab) {
		reply_err(rpc_id, "out of memory");
		return;
	}
	tab->tab_id   = host_strdup(tab_id);
	tab->headless = headless;
	tab->width    = width;
	tab->height   = height;

	egfx_raw_window_handle_t raw;
	memset(&raw, 0, sizeof raw);
	tab->win = egfx_host_win_create(tab_id, headless, title, width, height, &raw);
	if (!tab->win) {
		free(tab->tab_id);
		free(tab);
		reply_err(rpc_id, "failed to create native host window");
		return;
	}

	char dl_buf[1024];
	egfx_wv_config_t cfg;
	memset(&cfg, 0, sizeof cfg);
	cfg.profile_dir        = pdir[0] ? pdir : NULL;
	cfg.download_dir       = egfx_wv_default_download_dir(dl_buf, sizeof dl_buf);
	cfg.user_agent         = ua[0] ? ua : NULL;
	cfg.proxy              = proxy[0] ? proxy : NULL;
	cfg.color_scheme       = "dark";
	cfg.emacs_file_chooser = headless;
	cfg.ephemeral          = false;

	tab->wv = egfx_wv_create(&raw, &cfg, &g_host_wv_cbs, tab);
	if (!tab->wv) {
		egfx_host_win_destroy(tab->win);
		free(tab->tab_id);
		free(tab);
		reply_err(rpc_id, "failed to create native WebView");
		return;
	}

	const char *us_start = jobj_str(req, "user_script_start", "");
	if (!us_start[0])
		us_start = jobj_str(req, "start_js", "");
	const char *us_end   = jobj_str(req, "user_script_end", "");
	if (!us_end[0])
		us_end = jobj_str(req, "end_js", "");
	if (us_start[0] || us_end[0]) {
		egfx_wv_set_user_scripts(tab->wv,
		                         us_start[0] ? us_start : NULL,
		                         us_end[0] ? us_end : NULL);
	}

	if (!headless) {
		if (activate)
			egfx_host_win_focus(tab->win);
		egfx_wv_focus(tab->wv, true);
	}

	tab->next = g_tabs;
	g_tabs    = tab;

	if (zoom > 0.1 && fabs(zoom - 1.0) > 1e-4)
		egfx_wv_set_zoom(tab->wv, zoom);
	if (muted)
		egfx_wv_set_muted(tab->wv, true);

	const jval_t *ckpt = jobj_get(req, "checkpoint");
	if (ckpt && ckpt->kind == J_OBJ && ckpt->u.obj.len > 0) {
		tab->last_sx    = (int) jobj_int(ckpt, "sx", 0);
		tab->last_sy    = (int) jobj_int(ckpt, "sy", 0);
		tab->last_ratio = jobj_num(ckpt, "ratio", 0.0);
		egfx_wv_strbuf_t csb;
		egfx_wv_sb_init(&csb);
		if (jval_to_json(ckpt, &csb) && !csb.oom)
			tab->pending_checkpoint_json = csb.buf;
		else
			egfx_wv_sb_free(&csb);
	}

	/* Cookie handoff write barrier: import cookies into isolated worker store
	   BEFORE issuing the initial load_url so HttpOnly session cookies are
	   sent on the very first HTTP request. */
	const jval_t *cks = jobj_get(req, "cookies");
	if (cks && cks->kind == J_ARR && cks->u.arr.len > 0) {
		char url_host[256] = {0};
		egfx_wv_extract_host(url, url_host, sizeof url_host);
		egfx_wv_cookie_t *arr = NULL;
		size_t n = parse_cookie_jval_array(cks, url_host, &arr);
		if (n > 0) {
			tab->pending_url = host_strdup(url);
			int64_t op_id = register_op(tab, OP_SPAWN_COOKIES, rpc_id);
			if (op_id > 0 && egfx_wv_set_cookies(tab->wv, op_id, arr, n)) {
				free(arr);
				return;
			}
			host_op_t dropped;
			take_op(op_id, &dropped);
			free(tab->pending_url);
			tab->pending_url = NULL;
		}
		free(arr);
	}

	if (url[0]) {
		if (!headless && tab->win)
			egfx_host_win_set_nav_state(tab->win, url, true, false, false);
		egfx_wv_load_url(tab->wv, url);
	}
	reply_ok_simple(rpc_id, "tab_id", tab->tab_id);
}

void
egfx_host_handle_stdin_line (const char *line)
{
	if (!line)
		return;
	while (*line == ' ' || *line == '\t' || *line == '\r' || *line == '\n')
		line++;
	if (!*line)
		return;

	jval_t *req = json_parse(line);
	if (!req || req->kind != J_OBJ) {
		jval_free(req);
		return;
	}
	int64_t     rpc_id = jobj_int(req, "id", 0);
	const char *cmd    = jobj_str(req, "cmd", "");

	if (strcmp(cmd, "quit") == 0) {
		jval_free(req);
		egfx_host_shutdown_all();
		egfx_host_platform_quit();
		return;
	}

	if (strcmp(cmd, "ping") == 0) {
		jval_free(req);
		reply_ok_simple(rpc_id, "backend", egfx_wv_backend_name());
		return;
	}

	if (strcmp(cmd, "spawn_tab") == 0) {
		cmd_spawn_tab(rpc_id, req);
		jval_free(req);
		return;
	}

	const char *tab_id = jobj_str(req, "tab_id", "");
	host_tab_t *tab = find_tab(tab_id);
	if (!tab || !tab->wv) {
		if (strcmp(cmd, "destroy_tab") == 0)
			reply_ok_simple(rpc_id, NULL, NULL);
		else
			reply_err(rpc_id, "tab not found in worker");
		jval_free(req);
		return;
	}

	if (strcmp(cmd, "destroy_tab") == 0) {
		destroy_tab_entry(tab);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "tab_info") == 0) {
		char *u = egfx_wv_copy_url(tab->wv);
		char *t = egfx_wv_copy_title(tab->wv);
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		char head[64];
		snprintf(head, sizeof head, "{\"id\":%lld,\"ok\":true,\"url\":",
		         (long long) rpc_id);
		egfx_wv_sb_append(&sb, head);
		egfx_wv_sb_append_json_str(&sb, u ? u : "");
		egfx_wv_sb_append(&sb, ",\"title\":");
		egfx_wv_sb_append_json_str(&sb, t ? t : "");
		char dims[96];
		snprintf(dims, sizeof dims, ",\"width\":%d,\"height\":%d}",
		         tab->width > 0 ? tab->width : 1280,
		         tab->height > 0 ? tab->height : 800);
		egfx_wv_sb_append(&sb, dims);
		emit_sb(&sb);
		free(u);
		free(t);
	} else if (strcmp(cmd, "resize") == 0) {
		int w = (int) jobj_int(req, "width", tab->width > 0 ? tab->width : 1280);
		int h = (int) jobj_int(req, "height", tab->height > 0 ? tab->height : 800);
		if (w < 200)
			w = 200;
		if (w > 3840)
			w = 3840;
		if (h < 160)
			h = 160;
		if (h > 2160)
			h = 2160;
		tab->width  = w;
		tab->height = h;
		if (tab->win)
			egfx_host_win_resize(tab->win, w, h);
		egfx_wv_resize(tab->wv, w, h, 1.0);
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		char out[128];
		snprintf(out, sizeof out,
		         "{\"id\":%lld,\"ok\":true,\"width\":%d,\"height\":%d}",
		         (long long) rpc_id, w, h);
		egfx_wv_sb_append(&sb, out);
		emit_sb(&sb);
	} else if (strcmp(cmd, "scroll_wheel") == 0) {
		double dx   = jobj_num(req, "dx", 0.0);
		double dy   = jobj_num(req, "dy", 0.0);
		bool   page = jobj_bool(req, "page", false);
		double x    = jobj_num(req, "x", (tab->width > 0 ? tab->width : 1280) * 0.5);
		double y    = jobj_num(req, "y", (tab->height > 0 ? tab->height : 800) * 0.5);
		egfx_wv_scroll_wheel(tab->wv, dx, dy, page, x, y);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "eval_js") == 0) {
		const char *script = jobj_str(req, "script", "");
		int64_t op_id = register_op(tab, OP_EVAL_JS, rpc_id);
		if (op_id <= 0 || !egfx_wv_eval_js(tab->wv, op_id, script)) {
			host_op_t dropped;
			take_op(op_id, &dropped);
			reply_err(rpc_id, "egfx_wv_eval_js failed");
		}
	} else if (strcmp(cmd, "load_url") == 0) {
		const char *url = jobj_str(req, "url", "");
		if (egfx_wv_load_url(tab->wv, url))
			reply_ok_simple(rpc_id, "url", url);
		else
			reply_err(rpc_id, "egfx_wv_load_url failed");
	} else if (strcmp(cmd, "reload") == 0) {
		egfx_wv_reload(tab->wv);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "go_back") == 0) {
		egfx_wv_go_back(tab->wv);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "go_forward") == 0) {
		egfx_wv_go_forward(tab->wv);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "set_zoom") == 0) {
		egfx_wv_set_zoom(tab->wv, jobj_num(req, "zoom", 1.0));
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "set_muted") == 0) {
		egfx_wv_set_muted(tab->wv, jobj_bool(req, "muted", true));
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "set_user_scripts") == 0) {
		const char *us_start = jobj_str(req, "start_js", "");
		if (!us_start[0])
			us_start = jobj_str(req, "user_script_start", "");
		const char *us_end   = jobj_str(req, "end_js", "");
		if (!us_end[0])
			us_end = jobj_str(req, "user_script_end", "");
		bool ok = egfx_wv_set_user_scripts(tab->wv,
		                                   us_start[0] ? us_start : NULL,
		                                   us_end[0] ? us_end : NULL);
		if (ok)
			reply_ok_simple(rpc_id, NULL, NULL);
		else
			reply_err(rpc_id, "egfx_wv_set_user_scripts failed");
	} else if (strcmp(cmd, "set_cookies") == 0) {
		const char *url = jobj_str(req, "url", "");
		char url_host[256] = {0};
		if (url[0]) {
			egfx_wv_extract_host(url, url_host, sizeof url_host);
		} else {
			char *cur_u = egfx_wv_copy_url(tab->wv);
			if (cur_u) {
				egfx_wv_extract_host(cur_u, url_host, sizeof url_host);
				free(cur_u);
			}
		}
		egfx_wv_cookie_t *arr = NULL;
		size_t n = parse_cookie_jval_array(jobj_get(req, "cookies"), url_host, &arr);
		if (n == 0) {
			egfx_wv_strbuf_t sb;
			egfx_wv_sb_init(&sb);
			char out[64];
			snprintf(out, sizeof out, "{\"id\":%lld,\"ok\":true,\"count\":0}",
			         (long long) rpc_id);
			egfx_wv_sb_append(&sb, out);
			emit_sb(&sb);
		} else {
			int64_t op_id = register_op(tab, OP_SET_COOKIES, rpc_id);
			bool ok = (op_id > 0 && egfx_wv_set_cookies(tab->wv, op_id, arr, n));
			free(arr);
			if (!ok) {
				host_op_t dropped;
				take_op(op_id, &dropped);
				reply_err(rpc_id, "set_cookies failed");
			}
		}
	} else if (strcmp(cmd, "focus_window") == 0) {
		if (tab->win)
			egfx_host_win_focus(tab->win);
		if (!tab->headless && tab->wv)
			egfx_wv_focus(tab->wv, true);
		reply_ok_simple(rpc_id, NULL, NULL);
	} else if (strcmp(cmd, "get_cookies") == 0 || strcmp(cmd, "export_cookies") == 0) {
		const char *url = jobj_str(req, "url", "");
		int64_t op_id = register_op(tab, OP_COOKIES_LIST, rpc_id);
		bool ok = (strcmp(cmd, "export_cookies") == 0)
			? egfx_wv_export_cookies(tab->wv, op_id, url)
			: egfx_wv_get_cookies(tab->wv, op_id, url);
		if (op_id <= 0 || !ok) {
			host_op_t dropped;
			take_op(op_id, &dropped);
			reply_err(rpc_id, "cookies query unsupported");
		}
	} else if (strcmp(cmd, "capture_frame") == 0) {
		const char *fmt      = jobj_str(req, "format", "jpeg");
		int         quality  = (int) jobj_int(req, "quality", 82);
		int         max_w    = (int) jobj_int(req, "max_width", 0);
		const char *prev_hex = jobj_str(req, "prev_hash", "");
		const char *shm_name = jobj_str(req, "shm_name", "");
		uint64_t    prev_h   = (prev_hex && prev_hex[0]) ? strtoull(prev_hex, NULL, 16) : 0ULL;
		int64_t     op_id    = register_op(tab, OP_FRAME, rpc_id);
		if (op_id <= 0
		    || !egfx_wv_capture_frame(tab->wv, op_id, fmt, quality, max_w, prev_h, shm_name)) {
			host_op_t dropped;
			take_op(op_id, &dropped);
			reply_err(rpc_id, "capture_frame unsupported");
		}
	} else if (strcmp(cmd, "screenshot") == 0) {
		const char *path = jobj_str(req, "path", "");
		bool full_page   = jobj_bool(req, "full_page", false);
		int64_t op_id    = register_op(tab, OP_EXPORT, rpc_id);
		if (op_id <= 0 || !egfx_wv_screenshot(tab->wv, op_id, path, full_page)) {
			host_op_t dropped;
			take_op(op_id, &dropped);
			reply_err(rpc_id, "screenshot failed");
		}
	} else if (strcmp(cmd, "export_pdf") == 0) {
		const char *path = jobj_str(req, "path", "");
		int64_t op_id    = register_op(tab, OP_EXPORT, rpc_id);
		if (op_id <= 0 || !egfx_wv_export_pdf(tab->wv, op_id, path)) {
			host_op_t dropped;
			take_op(op_id, &dropped);
			reply_err(rpc_id, "export_pdf failed");
		}
	} else {
		reply_err(rpc_id, "unknown worker command");
	}

	jval_free(req);
}

void
egfx_host_on_user_close_window (const char *tab_id)
{
	host_tab_t *tab = find_tab(tab_id);
	if (!tab)
		return;
	int sx = tab->last_sx;
	int sy = tab->last_sy;
	double ratio = tab->last_ratio;
	char *tid_copy = host_strdup(tab->tab_id);
	destroy_tab_entry(tab);

	if (tid_copy) {
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		egfx_wv_sb_append(&sb, "{\"event\":\"window_closed\",\"tab_id\":");
		egfx_wv_sb_append_json_str(&sb, tid_copy);
		char tail[128];
		snprintf(tail, sizeof tail,
		         ",\"checkpoint\":{\"sx\":%d,\"sy\":%d,\"ratio\":%.4f}}",
		         sx, sy, ratio);
		egfx_wv_sb_append(&sb, tail);
		emit_sb(&sb);
		free(tid_copy);
	}
}

static void
append_url_encoded (egfx_wv_strbuf_t *sb, const char *s)
{
	static const char hex[] = "0123456789ABCDEF";
	for (const unsigned char *p = (const unsigned char *) s; *p; p++) {
		unsigned char c = *p;
		if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
			char ch = (char) c;
			egfx_wv_sb_append_n(sb, &ch, 1);
		} else if (c == ' ') {
			egfx_wv_sb_append_n(sb, "+", 1);
		} else {
			char esc[3] = { '%', hex[(c >> 4) & 0xFu], hex[c & 0xFu] };
			egfx_wv_sb_append_n(sb, esc, 3);
		}
	}
}

void
egfx_host_on_user_nav_action (const char *tab_id, const char *action, const char *arg)
{
	host_tab_t *tab = find_tab(tab_id);
	if (!tab || !tab->wv || tab->closing || !action)
		return;
	if (strcmp(action, "back") == 0) {
		egfx_wv_go_back(tab->wv);
		egfx_wv_focus(tab->wv, true);
	} else if (strcmp(action, "forward") == 0) {
		egfx_wv_go_forward(tab->wv);
		egfx_wv_focus(tab->wv, true);
	} else if (strcmp(action, "reload") == 0) {
		egfx_wv_reload(tab->wv);
		egfx_wv_focus(tab->wv, true);
	} else if (strcmp(action, "stop") == 0) {
		egfx_wv_stop(tab->wv);
		egfx_wv_focus(tab->wv, true);
	} else if (strcmp(action, "focus_web") == 0) {
		egfx_wv_focus(tab->wv, true);
	} else if (strcmp(action, "goto") == 0 && arg) {
		while (*arg && isspace((unsigned char) *arg))
			arg++;
		size_t len = strlen(arg);
		while (len > 0 && isspace((unsigned char) arg[len - 1]))
			len--;
		if (len == 0)
			return;
		char *trimmed = malloc(len + 1);
		if (!trimmed)
			return;
		memcpy(trimmed, arg, len);
		trimmed[len] = '\0';

		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		bool has_space = strchr(trimmed, ' ') != NULL;
		if (strstr(trimmed, "://") != NULL
		    || strncmp(trimmed, "about:", 6) == 0
		    || strncmp(trimmed, "data:", 5) == 0
		    || strncmp(trimmed, "file:", 5) == 0) {
			egfx_wv_sb_append(&sb, trimmed);
		} else if (!has_space
		           && (strncmp(trimmed, "localhost", 9) == 0
		               || strncmp(trimmed, "127.0.0.1", 9) == 0)) {
			egfx_wv_sb_append(&sb, "http://");
			egfx_wv_sb_append(&sb, trimmed);
		} else if (!has_space && (strchr(trimmed, '.') != NULL || strchr(trimmed, ':') != NULL)) {
			egfx_wv_sb_append(&sb, "https://");
			egfx_wv_sb_append(&sb, trimmed);
		} else {
			egfx_wv_sb_append(&sb, "https://duckduckgo.com/?q=");
			append_url_encoded(&sb, trimmed);
		}
		free(trimmed);
		if (!sb.oom && sb.buf && sb.buf[0]) {
			if (tab->win && !tab->headless)
				egfx_host_win_set_nav_state(tab->win, sb.buf, true, false, false);
			egfx_wv_load_url(tab->wv, sb.buf);
			egfx_wv_focus(tab->wv, true);
		}
		egfx_wv_sb_free(&sb);
	}
}

void
egfx_host_on_window_resize (const char *tab_id, int phys_w, int phys_h)
{
	host_tab_t *tab = find_tab(tab_id);
	if (tab && tab->wv && !tab->closing)
		egfx_wv_resize(tab->wv, phys_w, phys_h, 1.0);
}

void
egfx_host_shutdown_all (void)
{
	while (g_tabs)
		destroy_tab_entry(g_tabs);
}

void
egfx_host_handle_stdin_eof (void)
{
	egfx_host_shutdown_all();
	egfx_host_platform_quit();
}

int
main (int argc, char **argv)
{
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("egfx-browser-host 0.4.0 (%s)\n", egfx_wv_backend_name());
			return 0;
		}
	}
	if (!egfx_host_platform_init(&argc, &argv)) {
		fprintf(stderr, "egfx-browser-host: platform init failed\n");
		return 1;
	}
	int rc = egfx_host_platform_run();
	egfx_host_shutdown_all();
	return rc;
}
