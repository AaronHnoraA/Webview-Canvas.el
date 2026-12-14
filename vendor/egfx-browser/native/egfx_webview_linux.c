/* egfx_webview_linux.c --- Native Linux WebKitGTK backend (zero -dev headers)  -*- c-file-style: "linux" -*-

   Loads `libwebkit2gtk-4.1.so.0' (fallback `libwebkit2gtk-4.0.so.37'),
   `libgtk-3.so.0', `libgobject-2.0.so.0', and `libglib-2.0.so.0' via runtime
   `dlopen', packing a `WebKitWebView' inside `egfx''s pure native `GtkBox'
   container (`EGFX_PLATFORM_GTK').  Works identically on PGTK Wayland,
   PGTK X11, and X11-GTK3 Emacs builds with zero GPU/Vulkan requirement.

   Copyright (C) 2026  ETAF contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "egfx_webview_internal.h"
#include "egfx_webview_common.h"

/* -------------------------------------------------------------------------
   Minimal GDK / GLib / WebKitGTK ABI definitions (zero -dev headers)
   ------------------------------------------------------------------------- */

enum {
	EGFX_G_SIGNAL_MATCH_DATA = 1 << 4,
	EGFX_G_CONNECT_AFTER     = 1 << 0,
	EGFX_PANGO_ATTR_UNDERLINE       = 11,
	EGFX_PANGO_ATTR_UNDERLINE_COLOR = 18,
	EGFX_GDK_SHIFT_MASK      = 1 << 0,
	EGFX_GDK_CONTROL_MASK    = 1 << 2,
	EGFX_GDK_MOD1_MASK       = 1 << 3,
	EGFX_GDK_KEY_ESCAPE      = 0xff1b,
	EGFX_GDK_KEY_TAB         = 0xff09,
	EGFX_GDK_KEY_RETURN      = 0xff0d,
	EGFX_GDK_KEY_F4          = 0xffc1,
	EGFX_GDK_KEY_F12         = 0xffc9,
	EGFX_GDK_KEY_SPACE       = 0x0020,
	EGFX_WK_COOKIE_SQLITE    = 1,
	EGFX_WK_FIND_CASE_INSENS = 1 << 0,
	EGFX_WK_FIND_BACKWARDS   = 1 << 3,
	EGFX_WK_FIND_WRAP        = 1 << 4,
	EGFX_WK_INJECT_TOP_FRAME = 1,
	EGFX_WK_INJECT_AT_START  = 0,
	EGFX_WK_INJECT_AT_END    = 1,
	EGFX_WK_SNAPSHOT_VISIBLE = 0,
	EGFX_WK_SNAPSHOT_FULL    = 1,
	EGFX_WK_POLICY_NAV       = 0,
	EGFX_WK_POLICY_RESPONSE  = 2,
	EGFX_WK_CRED_SESSION     = 1,
	EGFX_WK_DLG_ALERT        = 0,
	EGFX_WK_DLG_CONFIRM      = 1,
	EGFX_WK_DLG_PROMPT       = 2,
	EGFX_WK_DLG_BEFOREUNLOAD = 3,
	EGFX_WK_ERR_CANCELLED    = 302,
	EGFX_WK_ERR_POLICY_CHG   = 102,
	EGFX_WK_PROXY_DEFAULT    = 0,
	EGFX_WK_PROXY_NO_PROXY   = 1,
	EGFX_WK_PROXY_CUSTOM     = 2,
	EGFX_WK_DATA_MEM_CACHE   = 1 << 0,
	EGFX_WK_DATA_DISK_CACHE  = 1 << 1,
	EGFX_WK_DATA_OFFLINE_APP = 1 << 2,
	EGFX_WK_DATA_SESS_STOR   = 1 << 3,
	EGFX_WK_DATA_LOCAL_STOR  = 1 << 4,
	EGFX_WK_DATA_WEBSQL      = 1 << 5,
	EGFX_WK_DATA_INDEXEDDB   = 1 << 6,
	EGFX_WK_DATA_COOKIES     = 1 << 8,
	EGFX_WK_DATA_ALL         = 0x3FFF
};

typedef struct {
	int      type;
	void    *window;
	int8_t   send_event;
	uint32_t time;
	uint32_t state;
	uint32_t keyval;
	int      length;
	char    *string;
	uint16_t hardware_keycode;
	uint8_t  group;
	uint32_t is_modifier : 1;
} egfx_gdk_event_key_t;

typedef struct {
	uint32_t domain;
	int      code;
	char    *message;
} egfx_gerror_t;

typedef struct {
	size_t g_type;
} egfx_gtype_class_t;

typedef struct {
	egfx_gtype_class_t *g_class;
} egfx_gtype_instance_t;

typedef struct {
	int x;
	int y;
	int width;
	int height;
} egfx_gdk_rect_t;

typedef struct {
	double red;
	double green;
	double blue;
	double alpha;
} egfx_gdk_rgba_t;

typedef struct {
	size_t      type;
	const char *type_name;
	uint32_t    class_size;
	uint32_t    instance_size;
} egfx_gtype_query_t;

typedef struct {
	const void  *klass;
	unsigned int start_index;
	unsigned int end_index;
} egfx_pango_attr_t;

typedef struct {
	egfx_pango_attr_t attr;
	uint16_t          red;
	uint16_t          green;
	uint16_t          blue;
} egfx_pango_attr_color_t;

typedef struct {
	size_t g_type;
	void  *construct_properties;
	void  *(*constructor)(size_t, unsigned int, void *);
	void   (*set_property)(void *, unsigned int, const void *, void *);
	void   (*get_property)(void *, unsigned int, void *, void *);
	void   (*dispose)(void *);
	void   (*finalize)(void *);
	void   (*dispatch_properties_changed)(void *, unsigned int, void **);
	void   (*notify)(void *, void *);
	void   (*constructed)(void *);
	size_t flags;
	size_t n_construct_properties;
	void  *pspecs;
	size_t n_pspecs;
	void  *pdummy[3];
} egfx_gobject_class_t;

typedef struct {
	/* Signals */
	void (*preedit_started)(void *context);
	void (*preedit_changed)(void *context);
	void (*preedit_finished)(void *context);
	void (*committed)(void *context, const char *text);
	void (*delete_surrounding)(void *context, int offset, unsigned int n_chars);
	/* Virtual functions */
	void (*set_enable_preedit)(void *context, int enabled);
	void (*get_preedit)(void *context, char **text, void **underlines, unsigned int *cursor_offset);
	int  (*filter_key_event)(void *context, void *key_event);
	void (*notify_focus_in)(void *context);
	void (*notify_focus_out)(void *context);
	void (*notify_cursor_area)(void *context, int x, int y, int width, int height);
	void (*notify_surrounding)(void *context, const char *text, unsigned int length,
	                           unsigned int cursor_index, unsigned int selection_index);
	void (*reset)(void *context);
} egfx_wk_im_vtable_t;

typedef void (*egfx_g_async_ready_cb)(void *source_object, void *res, void *user_data);

typedef struct {
	bool loaded;
	bool ok;
	bool is_soup3;
	void *lib_wk;
	void *lib_jsc;
	void *lib_gtk;
	void *lib_gdk;
	void *lib_pango;
	void *lib_gobj;
	void *lib_glib;
	void *lib_cairo;
	void *lib_soup;

	/* GLib / GObject */
	void          (*g_free)(void *mem);
	char         *(*g_strdup)(const char *str);
	void         *(*g_list_prepend)(void *list, void *data);
	void          (*g_list_free)(void *list);
	void          (*g_list_free_full)(void *list, void (*free_func)(void *));
	int64_t       (*g_date_time_to_unix)(void *dt);
	void         *(*g_bytes_new)(const void *data, size_t size);
	void          (*g_bytes_unref)(void *bytes);
	size_t        (*g_object_get_type)(void);
	void         *(*g_object_new)(size_t object_type, const char *first_prop, ...);
	void         *(*g_object_ref)(void *obj);
	void          (*g_object_unref)(void *obj);
	void          (*g_object_set)(void *obj, const char *first_prop, ...);
	void          (*g_object_get)(void *obj, const char *first_prop, ...);
	void          (*g_error_free)(egfx_gerror_t *err);
	int           (*g_mkdir_with_parents)(const char *path, int mode);
	char         *(*g_filename_to_uri)(const char *filename, const char *hostname, egfx_gerror_t **err);
	const char   *(*g_type_name)(size_t type);
	void          (*g_type_query)(size_t type, egfx_gtype_query_t *query);
	size_t        (*g_type_register_static_simple)(size_t parent_type, const char *type_name,
	                                               unsigned int class_size,
	                                               void (*class_init)(void *, void *),
	                                               unsigned int instance_size,
	                                               void (*instance_init)(void *, void *),
	                                               int flags);
	void         *(*g_type_class_peek_parent)(void *g_class);
	void          (*g_signal_emit_by_name)(void *instance, const char *detailed_signal, ...);
	unsigned long (*g_signal_connect_data)(void *instance, const char *detailed_signal,
	                                       void *c_handler, void *data,
	                                       void *destroy_data, int connect_flags);
	unsigned int  (*g_signal_handlers_disconnect_matched)(void *instance, int mask,
	                                                      unsigned int signal_id,
	                                                      uint32_t detail,
	                                                      void *closure, void *func,
	                                                      void *data);

	/* GTK3 / GDK3 / Pango */
	void  (*gtk_box_pack_start)(void *box, void *child, int expand, int fill, unsigned int padding);
	void  (*gtk_container_add)(void *container, void *widget);
	void *(*gtk_window_new)(int type);
	void *(*gtk_settings_get_default)(void);
	void *(*gtk_css_provider_new)(void);
	int   (*gtk_css_provider_load_from_data)(void *prov, const char *data,
	                                         ptrdiff_t len, egfx_gerror_t **err);
	void *(*gtk_widget_get_style_context)(void *widget);
	void  (*gtk_style_context_add_provider)(void *ctx, void *prov, unsigned int prio);
	int   (*gtk_widget_get_mapped)(void *widget);
	int   (*gtk_widget_get_realized)(void *widget);
	void *(*gtk_widget_get_window)(void *widget);
	void  (*gtk_widget_get_allocation)(void *widget, egfx_gdk_rect_t *alloc);
	int   (*gtk_widget_get_can_focus)(void *widget);
	void  (*gdk_window_get_position)(void *window, int *x, int *y);
	void *(*gtk_im_multicontext_new)(void);
	void  (*gtk_im_context_set_client_window)(void *ctx, void *gdk_win);
	void  (*gtk_im_context_set_use_preedit)(void *ctx, int use_preedit);
	void  (*gtk_im_context_get_preedit_string)(void *ctx, char **str, void **attrs, int *cursor_pos);
	int   (*gtk_im_context_filter_keypress)(void *ctx, void *ev);
	void  (*gtk_im_context_focus_in)(void *ctx);
	void  (*gtk_im_context_focus_out)(void *ctx);
	void  (*gtk_im_context_set_cursor_location)(void *ctx, const egfx_gdk_rect_t *area);
	void  (*gtk_im_context_set_surrounding)(void *ctx, const char *text, int len, int cursor_index);
	void  (*gtk_im_context_reset)(void *ctx);
	void *(*pango_attr_list_get_iterator)(void *list);
	void  (*pango_attr_list_unref)(void *list);
	void *(*pango_attr_iterator_get)(void *iter, int type);
	void  (*pango_attr_iterator_range)(void *iter, int *start, int *end);
	int   (*pango_attr_iterator_next)(void *iter);
	void  (*pango_attr_iterator_destroy)(void *iter);
	void  (*gtk_window_set_title)(void *window, const char *title);
	void  (*gtk_window_set_default_size)(void *window, int width, int height);
	void  (*gtk_window_set_keep_above)(void *window, int setting);
	void  (*gtk_widget_show)(void *widget);
	void  (*gtk_widget_show_all)(void *widget);
	void  (*gtk_widget_destroy)(void *widget);
	void  (*gtk_widget_set_can_focus)(void *widget, int can_focus);
	void  (*gtk_widget_grab_focus)(void *widget);
	int   (*gtk_widget_has_focus)(void *widget);
	void *(*gtk_widget_get_parent)(void *widget);
	void *(*gtk_widget_get_toplevel)(void *widget);
	void  (*gtk_window_set_focus)(void *window, void *focus);
	int   (*gtk_widget_event)(void *widget, void *event);
	int   (*gtk_show_uri_on_window)(void *parent, const char *uri, uint32_t ts, egfx_gerror_t **err);
	void *(*gtk_print_settings_new)(void);
	void  (*gtk_print_settings_set)(void *settings, const char *key, const char *value);
	void  (*gtk_enumerate_printers)(int (*func)(void *, void *), void *data,
	                                void (*destroy)(void *), int wait);
	const char *(*gtk_printer_get_name)(void *printer);
	void *(*gtk_printer_get_backend)(void *printer);
	int   (*gtk_printer_is_virtual)(void *printer);
	int   (*gtk_printer_accepts_pdf)(void *printer);
	char *(*dgettext_fn)(const char *domain, const char *msgid);

	/* Cairo */
	int   (*cairo_surface_write_to_png)(void *surface, const char *filename);
	void  (*cairo_surface_destroy)(void *surface);

	/* WebKit2GTK Core */
	void       *(*wk_data_mgr_new)(const char *first_prop, ...);
	void       *(*wk_data_mgr_new_ephemeral)(void);
	void        (*wk_data_mgr_set_proxy)(void *mgr, int mode, void *settings);
	void        (*wk_data_mgr_clear)(void *mgr, uint32_t types, int64_t timespan,
	                                 void *cancellable, egfx_g_async_ready_cb cb, void *user_data);
	void        (*wk_data_mgr_fetch)(void *mgr, uint32_t types, void *cancellable,
	                                 egfx_g_async_ready_cb cb, void *user_data);
	void       *(*wk_data_mgr_fetch_finish)(void *mgr, void *res, egfx_gerror_t **err);
	void        (*wk_data_mgr_remove)(void *mgr, uint32_t types, void *website_data,
	                                  void *cancellable, egfx_g_async_ready_cb cb, void *user_data);
	int         (*wk_data_mgr_remove_finish)(void *mgr, void *res, egfx_gerror_t **err);
	const char *(*wk_data_get_name)(void *data);
	void        (*wk_data_unref)(void *data);
	void       *(*wk_proxy_settings_new)(const char *default_uri, const char *const *ignore_hosts);
	void        (*wk_proxy_settings_free)(void *settings);
	void       *(*wk_ctx_new_with_mgr)(void *mgr);
	void       *(*wk_ctx_new_ephemeral)(void);
	void       *(*wk_ctx_get_default)(void);
	void       *(*wk_ctx_get_mgr)(void *ctx);
	void       *(*wk_ctx_get_cookie_mgr)(void *ctx);
	void        (*wk_cookie_set_storage)(void *cm, const char *filename, int storage);
	void        (*wk_cookie_add)(void *cm, void *cookie, void *cancellable,
	                             egfx_g_async_ready_cb cb, void *user_data);
	void        (*wk_cookie_get_cookies)(void *cm, const char *uri, void *cancellable,
	                                     egfx_g_async_ready_cb cb, void *user_data);
	void       *(*wk_cookie_get_cookies_finish)(void *cm, void *res, egfx_gerror_t **err);
	void        (*wk_cookie_get_all_cookies)(void *cm, void *cancellable,
	                                         egfx_g_async_ready_cb cb, void *user_data);
	void       *(*wk_cookie_get_all_cookies_finish)(void *cm, void *res, egfx_gerror_t **err);
	void       *(*soup_cookie_new)(const char *name, const char *value,
	                               const char *domain, const char *path, int max_age);
	void        (*soup_cookie_set_http_only)(void *cookie, int http_only);
	void        (*soup_cookie_set_secure)(void *cookie, int secure);
	void        (*soup_cookie_set_same_site)(void *cookie, int policy);
	int         (*soup_cookie_get_same_site)(void *cookie);
	const char *(*soup_cookie_get_name)(void *cookie);
	const char *(*soup_cookie_get_value)(void *cookie);
	const char *(*soup_cookie_get_domain)(void *cookie);
	const char *(*soup_cookie_get_path)(void *cookie);
	int         (*soup_cookie_get_http_only)(void *cookie);
	int         (*soup_cookie_get_secure)(void *cookie);
	void       *(*soup_cookie_get_expires)(void *cookie);
	time_t      (*soup_date_to_time_t)(void *date);
	void        (*soup_cookie_free)(void *cookie);
	void       *(*wk_view_new_with_ctx)(void *ctx);
	void       *(*wk_view_new_with_related_view)(void *related);
	void       *(*wk_view_new)(void);
	void        (*wk_view_set_bg_color)(void *wv, const void *rgba);
	void       *(*wk_view_get_settings)(void *wv);
	void        (*wk_settings_set_ua)(void *settings, const char *ua);
	void        (*wk_settings_set_dev_extras)(void *settings, int enabled);
	void        (*wk_settings_set_js_open_win)(void *settings, int enabled);
	void       *(*wk_view_get_inspector)(void *wv);
	void        (*wk_inspector_show)(void *inspector);
	void        (*wk_inspector_close)(void *inspector);
	void        (*wk_inspector_attach)(void *inspector);
	void        (*wk_inspector_detach)(void *inspector);
	int         (*wk_inspector_is_attached)(void *inspector);
	void       *(*wk_inspector_get_web_view)(void *inspector);
	void       *(*wk_print_op_new)(void *wv);
	void        (*wk_print_op_set_settings)(void *op, void *settings);
	int         (*wk_print_op_run_dialog)(void *op, void *parent);
	void        (*wk_print_op_print)(void *op);
	void        (*wk_view_get_snapshot)(void *wv, int region, int opts, void *cancellable,
	                                    egfx_g_async_ready_cb cb, void *user_data);
	void       *(*wk_view_get_snapshot_finish)(void *wv, void *res, egfx_gerror_t **err);
	void       *(*wk_view_get_mgr)(void *wv);
	void        (*wk_load_uri)(void *wv, const char *uri);
	void        (*wk_load_html)(void *wv, const char *content, const char *base_uri);
	void        (*wk_go_back)(void *wv);
	void        (*wk_go_forward)(void *wv);
	void        (*wk_reload)(void *wv);
	void        (*wk_reload_bypass_cache)(void *wv);
	void        (*wk_stop_loading)(void *wv);
	int         (*wk_can_go_back)(void *wv);
	int         (*wk_can_go_forward)(void *wv);
	int         (*wk_is_loading)(void *wv);
	const char *(*wk_get_uri)(void *wv);
	const char *(*wk_get_title)(void *wv);
	double      (*wk_get_progress)(void *wv);
	void        (*wk_set_zoom)(void *wv, double zoom);
	void       *(*wk_get_find_ctrl)(void *wv);
	void        (*wk_find_search)(void *fc, const char *text, uint32_t opts, unsigned int max_cnt);
	void        (*wk_find_next)(void *fc);
	void        (*wk_find_prev)(void *fc);
	void        (*wk_find_finish)(void *fc);
	void       *(*wk_nav_get_request)(void *nav_action);
	int         (*wk_nav_get_type)(void *nav_action);
	const char *(*wk_req_get_uri)(void *req);

	/* UserContentManager, Script Messages & Content Filters */
	void *(*wk_get_ucm)(void *wv);
	void *(*wk_user_script_new)(const char *src, int frames, int time,
	                            const char *const *allow, const char *const *block);
	void  (*wk_user_script_unref)(void *script);
	void  (*wk_ucm_add_script)(void *ucm, void *script);
	void  (*wk_ucm_remove_all_scripts)(void *ucm);
	int   (*wk_ucm_reg_handler)(void *ucm, const char *name);
	void  (*wk_ucm_unreg_handler)(void *ucm, const char *name);
	void *(*wk_filter_store_new)(const char *storage_path);
	void  (*wk_filter_store_save)(void *store, const char *ident, void *bytes,
	                              void *cancellable, egfx_g_async_ready_cb cb, void *user_data);
	void *(*wk_filter_store_save_finish)(void *store, void *res, egfx_gerror_t **err);
	void  (*wk_filter_unref)(void *filter);
	void  (*wk_ucm_add_filter)(void *ucm, void *filter);
	void  (*wk_ucm_remove_all_filters)(void *ucm);

	/* Policy decisions */
	void *(*wk_nav_policy_get_action)(void *decision);
	int   (*wk_resp_policy_is_mime_supported)(void *decision);
	void  (*wk_policy_download)(void *decision);
	void  (*wk_policy_ignore)(void *decision);

	/* Downloads */
	void       *(*wk_dl_get_view)(void *dl);
	void       *(*wk_dl_get_req)(void *dl);
	void       *(*wk_dl_get_resp)(void *dl);
	uint64_t    (*wk_resp_get_content_len)(void *resp);
	void        (*wk_dl_set_dest)(void *dl, const char *uri);
	uint64_t    (*wk_dl_get_received)(void *dl);
	void        (*wk_dl_cancel)(void *dl);

	/* File chooser */
	int  (*wk_fc_get_multi)(void *req);
	void (*wk_fc_select_files)(void *req, const char *const *files);
	void (*wk_fc_cancel)(void *req);

	/* Permissions */
	void (*wk_perm_allow)(void *req);
	void (*wk_perm_deny)(void *req);
	int  (*wk_usermedia_is_audio)(void *req);
	int  (*wk_usermedia_is_video)(void *req);

	/* HTTP Authentication */
	const char *(*wk_auth_get_host)(void *req);
	const char *(*wk_auth_get_realm)(void *req);
	int         (*wk_auth_is_proxy)(void *req);
	void       *(*wk_cred_new)(const char *user, const char *pass, int persistence);
	void        (*wk_cred_free)(void *cred);
	void        (*wk_auth_authenticate)(void *req, void *cred);
	void        (*wk_auth_cancel)(void *req);

	/* JS Script Dialogs */
	void       *(*wk_dlg_ref)(void *dlg);
	void        (*wk_dlg_unref)(void *dlg);
	int         (*wk_dlg_get_type)(void *dlg);
	const char *(*wk_dlg_get_message)(void *dlg);
	const char *(*wk_dlg_prompt_get_default)(void *dlg);
	void        (*wk_dlg_confirm_set)(void *dlg, int confirmed);
	void        (*wk_dlg_prompt_set)(void *dlg, const char *text);
	void        (*wk_dlg_close)(void *dlg);

	/* Audio / Mute */
	void (*wk_set_muted)(void *wv, int muted);
	int  (*wk_get_muted)(void *wv);
	int  (*wk_is_playing_audio)(void *wv);

	/* Input Method Context (WebKitGTK 2.28+) */
	void         (*wk_view_set_im_ctx)(void *wv, void *ctx);
	size_t       (*wk_im_ctx_get_type)(void);
	int          (*wk_im_ctx_get_purpose)(void *ctx);
	unsigned int (*wk_im_ctx_get_hints)(void *ctx);
	void        *(*wk_im_underline_new)(unsigned int start_offset, unsigned int end_offset);
	void         (*wk_im_underline_set_color)(void *underline, const egfx_gdk_rgba_t *rgba);

	/* JS eval: modern (WebKitGTK 2.40+) + legacy fallback */
	void  (*wk_eval_js)(void *wv, const char *script, ptrdiff_t len,
	                    const char *world, const char *src_uri,
	                    void *cancellable, egfx_g_async_ready_cb cb, void *user_data);
	void *(*wk_eval_js_finish)(void *wv, void *res, egfx_gerror_t **err);
	void  (*wk_run_js)(void *wv, const char *script, void *cancellable,
	                   egfx_g_async_ready_cb cb, void *user_data);
	void *(*wk_run_js_finish)(void *wv, void *res, egfx_gerror_t **err);
	void *(*wk_js_res_get_val)(void *js_res);
	void  (*wk_js_res_unref)(void *js_res);
	char *(*jsc_value_to_string)(void *val);
	int   (*jsc_value_is_null)(void *val);
	int   (*jsc_value_is_undefined)(void *val);
	int   (*jsc_value_is_object)(void *val);
	int   (*jsc_value_is_array)(void *val);
	char *(*jsc_value_to_json)(void *val, unsigned int indent);
	unsigned int (*g_timeout_add)(unsigned int interval, int (*fn)(void *), void *data);
	unsigned int (*g_idle_add)(int (*fn)(void *), void *data);
} egfx_wk_api_t;

static egfx_wk_api_t g_wk;
#define LX_MAX_CTX_CACHE 16
static struct {
	char  key[1536];
	void *ctx;
} g_ctx_cache[LX_MAX_CTX_CACHE];
static int g_ctx_cache_count = 0;
static bool g_default_ctx_dl_connected = false;
static egfx_wv_t *g_live_wvs = NULL;

static void *
wk_sym (void *lib1, void *lib2, const char *name)
{
	void *p = lib1 ? dlsym(lib1, name) : NULL;
	if (!p && lib2)
		p = dlsym(lib2, name);
	if (!p)
		p = dlsym(RTLD_DEFAULT, name);
	return p;
}

static void
lx_configure_x11_webkit_env (void)
{
	/* Classic X11+GTK3 Emacs (e.g. Debian emacs-gtk, EXWM) installs a fatal
	   Xlib error handler (x_error_quitter).  WebKitGTK 2.42+ defaults to a
	   DMA-BUF/GLX accelerated renderer on X11 whose asynchronous GLXBadWindow
	   errors arrive outside GDK's error trap and abort Emacs on first WebView
	   mount.  Disable DMA-BUF on GdkX11Display unless the user explicitly set
	   WEBKIT_DISABLE_DMABUF_RENDERER, leaving Wayland (GdkWaylandDisplay)
	   untouched. */
	if (getenv("WEBKIT_DISABLE_DMABUF_RENDERER") != NULL)
		return;
	void *gdk = dlopen("libgdk-3.so.0", RTLD_LAZY | RTLD_NOLOAD);
	void *gobj = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_NOLOAD);
	void *(*gdk_display_get_default_fn)(void) = NULL;
	const char *(*g_type_name_fn)(size_t) = NULL;
	*(void **) (&gdk_display_get_default_fn) = wk_sym(gdk, NULL, "gdk_display_get_default");
	*(void **) (&g_type_name_fn) = wk_sym(gobj, NULL, "g_type_name");
	if (gdk_display_get_default_fn && g_type_name_fn) {
		void *dpy = gdk_display_get_default_fn();
		if (dpy) {
			egfx_gtype_instance_t *inst = (egfx_gtype_instance_t *) dpy;
			const char *tn = (inst->g_class && inst->g_class->g_type)
				? g_type_name_fn(inst->g_class->g_type) : NULL;
			if (tn && strstr(tn, "X11") != NULL)
				setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", 0);
		}
	}
	if (gdk)
		dlclose(gdk);
	if (gobj)
		dlclose(gobj);
}

static bool
wk_ensure_loaded (void)
{
	if (g_wk.loaded)
		return g_wk.ok;
	g_wk.loaded = true;

	lx_configure_x11_webkit_env();

	g_wk.lib_wk = dlopen("libwebkit2gtk-4.1.so.0", RTLD_LAZY | RTLD_LOCAL);
	bool is_41 = (g_wk.lib_wk != NULL);
	if (!g_wk.lib_wk)
		g_wk.lib_wk = dlopen("libwebkit2gtk-4.0.so.37", RTLD_LAZY | RTLD_LOCAL);
	if (!g_wk.lib_wk)
		return false;

	g_wk.lib_jsc = dlopen(is_41 ? "libjavascriptcoregtk-4.1.so.0"
	                            : "libjavascriptcoregtk-4.0.so.18",
	                      RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_gtk   = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_gdk   = dlopen("libgdk-3.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_pango = dlopen("libpango-1.0.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_gobj  = dlopen("libgobject-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_glib  = dlopen("libglib-2.0.so.0", RTLD_LAZY | RTLD_LOCAL);
	g_wk.lib_cairo = dlopen("libcairo.so.2", RTLD_LAZY | RTLD_LOCAL);
	g_wk.is_soup3  = is_41;
	g_wk.lib_soup  = dlopen(is_41 ? "libsoup-3.0.so.0" : "libsoup-2.4.so.1",
	                        RTLD_LAZY | RTLD_LOCAL);

#define REQ(field, lib1, lib2, sym)                                    \
	do {                                                           \
		*(void **) (&g_wk.field) = wk_sym(lib1, lib2, sym);    \
		if (!g_wk.field)                                       \
			return false;                                  \
	} while (0)
#define OPT(field, lib1, lib2, sym)                                    \
	(*(void **) (&g_wk.field) = wk_sym(lib1, lib2, sym))

	REQ(g_free, g_wk.lib_glib, NULL, "g_free");
	OPT(g_strdup, g_wk.lib_glib, NULL, "g_strdup");
	OPT(g_list_prepend, g_wk.lib_glib, NULL, "g_list_prepend");
	OPT(g_list_free, g_wk.lib_glib, NULL, "g_list_free");
	OPT(g_list_free_full, g_wk.lib_glib, NULL, "g_list_free_full");
	OPT(g_date_time_to_unix, g_wk.lib_glib, NULL, "g_date_time_to_unix");
	OPT(g_bytes_new, g_wk.lib_glib, NULL, "g_bytes_new");
	OPT(g_bytes_unref, g_wk.lib_glib, NULL, "g_bytes_unref");
	OPT(g_object_get_type, g_wk.lib_gobj, NULL, "g_object_get_type");
	OPT(g_object_new, g_wk.lib_gobj, NULL, "g_object_new");
	OPT(g_object_ref, g_wk.lib_gobj, NULL, "g_object_ref");
	REQ(g_object_unref, g_wk.lib_gobj, NULL, "g_object_unref");
	OPT(g_object_set, g_wk.lib_gobj, NULL, "g_object_set");
	OPT(g_object_get, g_wk.lib_gobj, NULL, "g_object_get");
	REQ(g_error_free, g_wk.lib_glib, NULL, "g_error_free");
	OPT(g_mkdir_with_parents, g_wk.lib_glib, NULL, "g_mkdir_with_parents");
	OPT(g_filename_to_uri, g_wk.lib_glib, NULL, "g_filename_to_uri");
	OPT(g_type_name, g_wk.lib_gobj, NULL, "g_type_name");
	OPT(g_type_query, g_wk.lib_gobj, NULL, "g_type_query");
	OPT(g_type_register_static_simple, g_wk.lib_gobj, NULL, "g_type_register_static_simple");
	OPT(g_type_class_peek_parent, g_wk.lib_gobj, NULL, "g_type_class_peek_parent");
	OPT(g_signal_emit_by_name, g_wk.lib_gobj, NULL, "g_signal_emit_by_name");
	REQ(g_signal_connect_data, g_wk.lib_gobj, NULL, "g_signal_connect_data");
	REQ(g_signal_handlers_disconnect_matched, g_wk.lib_gobj, NULL,
	    "g_signal_handlers_disconnect_matched");

	REQ(gtk_box_pack_start, g_wk.lib_gtk, NULL, "gtk_box_pack_start");
	OPT(gtk_container_add, g_wk.lib_gtk, NULL, "gtk_container_add");
	OPT(gtk_window_new, g_wk.lib_gtk, NULL, "gtk_window_new");
	OPT(gtk_settings_get_default, g_wk.lib_gtk, NULL, "gtk_settings_get_default");
	OPT(gtk_css_provider_new, g_wk.lib_gtk, NULL, "gtk_css_provider_new");
	OPT(gtk_css_provider_load_from_data, g_wk.lib_gtk, NULL, "gtk_css_provider_load_from_data");
	OPT(gtk_widget_get_style_context, g_wk.lib_gtk, NULL, "gtk_widget_get_style_context");
	OPT(gtk_style_context_add_provider, g_wk.lib_gtk, NULL, "gtk_style_context_add_provider");
	OPT(gtk_widget_get_mapped, g_wk.lib_gtk, NULL, "gtk_widget_get_mapped");
	OPT(gtk_widget_get_realized, g_wk.lib_gtk, NULL, "gtk_widget_get_realized");
	OPT(gtk_widget_get_window, g_wk.lib_gtk, NULL, "gtk_widget_get_window");
	OPT(gtk_widget_get_allocation, g_wk.lib_gtk, NULL, "gtk_widget_get_allocation");
	OPT(gtk_widget_get_can_focus, g_wk.lib_gtk, NULL, "gtk_widget_get_can_focus");
	OPT(gdk_window_get_position, g_wk.lib_gdk, g_wk.lib_gtk, "gdk_window_get_position");
	OPT(gtk_im_multicontext_new, g_wk.lib_gtk, NULL, "gtk_im_multicontext_new");
	OPT(gtk_im_context_set_client_window, g_wk.lib_gtk, NULL, "gtk_im_context_set_client_window");
	OPT(gtk_im_context_set_use_preedit, g_wk.lib_gtk, NULL, "gtk_im_context_set_use_preedit");
	OPT(gtk_im_context_get_preedit_string, g_wk.lib_gtk, NULL, "gtk_im_context_get_preedit_string");
	OPT(gtk_im_context_filter_keypress, g_wk.lib_gtk, NULL, "gtk_im_context_filter_keypress");
	OPT(gtk_im_context_focus_in, g_wk.lib_gtk, NULL, "gtk_im_context_focus_in");
	OPT(gtk_im_context_focus_out, g_wk.lib_gtk, NULL, "gtk_im_context_focus_out");
	OPT(gtk_im_context_set_cursor_location, g_wk.lib_gtk, NULL, "gtk_im_context_set_cursor_location");
	OPT(gtk_im_context_set_surrounding, g_wk.lib_gtk, NULL, "gtk_im_context_set_surrounding");
	OPT(gtk_im_context_reset, g_wk.lib_gtk, NULL, "gtk_im_context_reset");
	OPT(pango_attr_list_get_iterator, g_wk.lib_pango, NULL, "pango_attr_list_get_iterator");
	OPT(pango_attr_list_unref, g_wk.lib_pango, NULL, "pango_attr_list_unref");
	OPT(pango_attr_iterator_get, g_wk.lib_pango, NULL, "pango_attr_iterator_get");
	OPT(pango_attr_iterator_range, g_wk.lib_pango, NULL, "pango_attr_iterator_range");
	OPT(pango_attr_iterator_next, g_wk.lib_pango, NULL, "pango_attr_iterator_next");
	OPT(pango_attr_iterator_destroy, g_wk.lib_pango, NULL, "pango_attr_iterator_destroy");
	OPT(gtk_window_set_title, g_wk.lib_gtk, NULL, "gtk_window_set_title");
	OPT(gtk_window_set_default_size, g_wk.lib_gtk, NULL, "gtk_window_set_default_size");
	OPT(gtk_window_set_keep_above, g_wk.lib_gtk, NULL, "gtk_window_set_keep_above");
	REQ(gtk_widget_show, g_wk.lib_gtk, NULL, "gtk_widget_show");
	OPT(gtk_widget_show_all, g_wk.lib_gtk, NULL, "gtk_widget_show_all");
	REQ(gtk_widget_destroy, g_wk.lib_gtk, NULL, "gtk_widget_destroy");
	REQ(gtk_widget_set_can_focus, g_wk.lib_gtk, NULL, "gtk_widget_set_can_focus");
	REQ(gtk_widget_grab_focus, g_wk.lib_gtk, NULL, "gtk_widget_grab_focus");
	REQ(gtk_widget_has_focus, g_wk.lib_gtk, NULL, "gtk_widget_has_focus");
	REQ(gtk_widget_get_parent, g_wk.lib_gtk, NULL, "gtk_widget_get_parent");
	OPT(gtk_widget_get_toplevel, g_wk.lib_gtk, NULL, "gtk_widget_get_toplevel");
	OPT(gtk_window_set_focus, g_wk.lib_gtk, NULL, "gtk_window_set_focus");
	OPT(gtk_widget_event, g_wk.lib_gtk, NULL, "gtk_widget_event");
	OPT(gtk_show_uri_on_window, g_wk.lib_gtk, NULL, "gtk_show_uri_on_window");
	OPT(gtk_print_settings_new, g_wk.lib_gtk, NULL, "gtk_print_settings_new");
	OPT(gtk_print_settings_set, g_wk.lib_gtk, NULL, "gtk_print_settings_set");
	OPT(gtk_enumerate_printers, g_wk.lib_gtk, NULL, "gtk_enumerate_printers");
	OPT(gtk_printer_get_name, g_wk.lib_gtk, NULL, "gtk_printer_get_name");
	OPT(gtk_printer_get_backend, g_wk.lib_gtk, NULL, "gtk_printer_get_backend");
	OPT(gtk_printer_is_virtual, g_wk.lib_gtk, NULL, "gtk_printer_is_virtual");
	OPT(gtk_printer_accepts_pdf, g_wk.lib_gtk, NULL, "gtk_printer_accepts_pdf");
	*(void **) (&g_wk.dgettext_fn) = dlsym(RTLD_DEFAULT, "dgettext");
	OPT(cairo_surface_write_to_png, g_wk.lib_cairo, NULL, "cairo_surface_write_to_png");
	OPT(cairo_surface_destroy, g_wk.lib_cairo, NULL, "cairo_surface_destroy");

	OPT(wk_data_mgr_new, g_wk.lib_wk, NULL, "webkit_website_data_manager_new");
	OPT(wk_data_mgr_new_ephemeral, g_wk.lib_wk, NULL, "webkit_website_data_manager_new_ephemeral");
	OPT(wk_data_mgr_set_proxy, g_wk.lib_wk, NULL, "webkit_website_data_manager_set_network_proxy_settings");
	OPT(wk_data_mgr_clear, g_wk.lib_wk, NULL, "webkit_website_data_manager_clear");
	OPT(wk_data_mgr_fetch, g_wk.lib_wk, NULL, "webkit_website_data_manager_fetch");
	OPT(wk_data_mgr_fetch_finish, g_wk.lib_wk, NULL, "webkit_website_data_manager_fetch_finish");
	OPT(wk_data_mgr_remove, g_wk.lib_wk, NULL, "webkit_website_data_manager_remove");
	OPT(wk_data_mgr_remove_finish, g_wk.lib_wk, NULL, "webkit_website_data_manager_remove_finish");
	OPT(wk_data_get_name, g_wk.lib_wk, NULL, "webkit_website_data_get_name");
	OPT(wk_data_unref, g_wk.lib_wk, NULL, "webkit_website_data_unref");
	OPT(wk_proxy_settings_new, g_wk.lib_wk, NULL, "webkit_network_proxy_settings_new");
	OPT(wk_proxy_settings_free, g_wk.lib_wk, NULL, "webkit_network_proxy_settings_free");
	OPT(wk_ctx_new_with_mgr, g_wk.lib_wk, NULL, "webkit_web_context_new_with_website_data_manager");
	OPT(wk_ctx_new_ephemeral, g_wk.lib_wk, NULL, "webkit_web_context_new_ephemeral");
	OPT(wk_ctx_get_default, g_wk.lib_wk, NULL, "webkit_web_context_get_default");
	OPT(wk_ctx_get_mgr, g_wk.lib_wk, NULL, "webkit_web_context_get_website_data_manager");
	OPT(wk_ctx_get_cookie_mgr, g_wk.lib_wk, NULL, "webkit_web_context_get_cookie_manager");
	OPT(wk_cookie_set_storage, g_wk.lib_wk, NULL, "webkit_cookie_manager_set_persistent_storage");
	OPT(wk_cookie_add, g_wk.lib_wk, NULL, "webkit_cookie_manager_add_cookie");
	OPT(wk_cookie_get_cookies, g_wk.lib_wk, NULL, "webkit_cookie_manager_get_cookies");
	OPT(wk_cookie_get_cookies_finish, g_wk.lib_wk, NULL, "webkit_cookie_manager_get_cookies_finish");
	OPT(wk_cookie_get_all_cookies, g_wk.lib_wk, NULL, "webkit_cookie_manager_get_all_cookies");
	OPT(wk_cookie_get_all_cookies_finish, g_wk.lib_wk, NULL, "webkit_cookie_manager_get_all_cookies_finish");
	OPT(soup_cookie_new, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_new");
	OPT(soup_cookie_set_http_only, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_set_http_only");
	OPT(soup_cookie_set_secure, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_set_secure");
	OPT(soup_cookie_set_same_site, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_set_same_site_policy");
	OPT(soup_cookie_get_same_site, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_same_site_policy");
	OPT(soup_cookie_get_name, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_name");
	OPT(soup_cookie_get_value, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_value");
	OPT(soup_cookie_get_domain, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_domain");
	OPT(soup_cookie_get_path, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_path");
	OPT(soup_cookie_get_http_only, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_http_only");
	OPT(soup_cookie_get_secure, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_secure");
	OPT(soup_cookie_get_expires, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_get_expires");
	OPT(soup_date_to_time_t, g_wk.lib_soup, g_wk.lib_wk, "soup_date_to_time_t");
	OPT(soup_cookie_free, g_wk.lib_soup, g_wk.lib_wk, "soup_cookie_free");
	OPT(wk_view_new_with_ctx, g_wk.lib_wk, NULL, "webkit_web_view_new_with_context");
	OPT(wk_view_new_with_related_view, g_wk.lib_wk, NULL, "webkit_web_view_new_with_related_view");
	REQ(wk_view_new, g_wk.lib_wk, NULL, "webkit_web_view_new");
	OPT(wk_view_set_bg_color, g_wk.lib_wk, NULL, "webkit_web_view_set_background_color");
	OPT(wk_view_get_settings, g_wk.lib_wk, NULL, "webkit_web_view_get_settings");
	OPT(wk_settings_set_ua, g_wk.lib_wk, NULL, "webkit_settings_set_user_agent");
	OPT(wk_settings_set_dev_extras, g_wk.lib_wk, NULL, "webkit_settings_set_enable_developer_extras");
	OPT(wk_settings_set_js_open_win, g_wk.lib_wk, NULL,
	    "webkit_settings_set_javascript_can_open_windows_automatically");
	OPT(wk_view_get_inspector, g_wk.lib_wk, NULL, "webkit_web_view_get_inspector");
	OPT(wk_inspector_show, g_wk.lib_wk, NULL, "webkit_web_inspector_show");
	OPT(wk_inspector_close, g_wk.lib_wk, NULL, "webkit_web_inspector_close");
	OPT(wk_inspector_attach, g_wk.lib_wk, NULL, "webkit_web_inspector_attach");
	OPT(wk_inspector_detach, g_wk.lib_wk, NULL, "webkit_web_inspector_detach");
	OPT(wk_inspector_is_attached, g_wk.lib_wk, NULL, "webkit_web_inspector_is_attached");
	OPT(wk_inspector_get_web_view, g_wk.lib_wk, NULL, "webkit_web_inspector_get_web_view");
	OPT(wk_print_op_new, g_wk.lib_wk, NULL, "webkit_print_operation_new");
	OPT(wk_print_op_set_settings, g_wk.lib_wk, NULL, "webkit_print_operation_set_print_settings");
	OPT(wk_print_op_run_dialog, g_wk.lib_wk, NULL, "webkit_print_operation_run_dialog");
	OPT(wk_print_op_print, g_wk.lib_wk, NULL, "webkit_print_operation_print");
	OPT(wk_view_get_snapshot, g_wk.lib_wk, NULL, "webkit_web_view_get_snapshot");
	OPT(wk_view_get_snapshot_finish, g_wk.lib_wk, NULL, "webkit_web_view_get_snapshot_finish");
	OPT(wk_view_get_mgr, g_wk.lib_wk, NULL, "webkit_web_view_get_website_data_manager");
	REQ(wk_load_uri, g_wk.lib_wk, NULL, "webkit_web_view_load_uri");
	REQ(wk_load_html, g_wk.lib_wk, NULL, "webkit_web_view_load_html");
	REQ(wk_go_back, g_wk.lib_wk, NULL, "webkit_web_view_go_back");
	REQ(wk_go_forward, g_wk.lib_wk, NULL, "webkit_web_view_go_forward");
	REQ(wk_reload, g_wk.lib_wk, NULL, "webkit_web_view_reload");
	OPT(wk_reload_bypass_cache, g_wk.lib_wk, NULL, "webkit_web_view_reload_bypass_cache");
	REQ(wk_stop_loading, g_wk.lib_wk, NULL, "webkit_web_view_stop_loading");
	REQ(wk_can_go_back, g_wk.lib_wk, NULL, "webkit_web_view_can_go_back");
	REQ(wk_can_go_forward, g_wk.lib_wk, NULL, "webkit_web_view_can_go_forward");
	REQ(wk_is_loading, g_wk.lib_wk, NULL, "webkit_web_view_is_loading");
	REQ(wk_get_uri, g_wk.lib_wk, NULL, "webkit_web_view_get_uri");
	REQ(wk_get_title, g_wk.lib_wk, NULL, "webkit_web_view_get_title");
	REQ(wk_get_progress, g_wk.lib_wk, NULL, "webkit_web_view_get_estimated_load_progress");
	REQ(wk_set_zoom, g_wk.lib_wk, NULL, "webkit_web_view_set_zoom_level");
	OPT(wk_get_find_ctrl, g_wk.lib_wk, NULL, "webkit_web_view_get_find_controller");
	OPT(wk_find_search, g_wk.lib_wk, NULL, "webkit_find_controller_search");
	OPT(wk_find_next, g_wk.lib_wk, NULL, "webkit_find_controller_search_next");
	OPT(wk_find_prev, g_wk.lib_wk, NULL, "webkit_find_controller_search_previous");
	OPT(wk_find_finish, g_wk.lib_wk, NULL, "webkit_find_controller_search_finish");
	OPT(wk_nav_get_request, g_wk.lib_wk, NULL, "webkit_navigation_action_get_request");
	OPT(wk_nav_get_type, g_wk.lib_wk, NULL, "webkit_navigation_action_get_navigation_type");
	OPT(wk_req_get_uri, g_wk.lib_wk, NULL, "webkit_uri_request_get_uri");

	OPT(wk_get_ucm, g_wk.lib_wk, NULL, "webkit_web_view_get_user_content_manager");
	OPT(wk_user_script_new, g_wk.lib_wk, NULL, "webkit_user_script_new");
	OPT(wk_user_script_unref, g_wk.lib_wk, NULL, "webkit_user_script_unref");
	OPT(wk_ucm_add_script, g_wk.lib_wk, NULL, "webkit_user_content_manager_add_script");
	OPT(wk_ucm_remove_all_scripts, g_wk.lib_wk, NULL, "webkit_user_content_manager_remove_all_scripts");
	OPT(wk_ucm_reg_handler, g_wk.lib_wk, NULL, "webkit_user_content_manager_register_script_message_handler");
	OPT(wk_ucm_unreg_handler, g_wk.lib_wk, NULL, "webkit_user_content_manager_unregister_script_message_handler");
	OPT(wk_filter_store_new, g_wk.lib_wk, NULL, "webkit_user_content_filter_store_new");
	OPT(wk_filter_store_save, g_wk.lib_wk, NULL, "webkit_user_content_filter_store_save");
	OPT(wk_filter_store_save_finish, g_wk.lib_wk, NULL, "webkit_user_content_filter_store_save_finish");
	OPT(wk_filter_unref, g_wk.lib_wk, NULL, "webkit_user_content_filter_unref");
	OPT(wk_ucm_add_filter, g_wk.lib_wk, NULL, "webkit_user_content_manager_add_filter");
	OPT(wk_ucm_remove_all_filters, g_wk.lib_wk, NULL, "webkit_user_content_manager_remove_all_filters");

	OPT(wk_nav_policy_get_action, g_wk.lib_wk, NULL, "webkit_navigation_policy_decision_get_navigation_action");
	OPT(wk_resp_policy_is_mime_supported, g_wk.lib_wk, NULL, "webkit_response_policy_decision_is_mime_type_supported");
	OPT(wk_policy_download, g_wk.lib_wk, NULL, "webkit_policy_decision_download");
	OPT(wk_policy_ignore, g_wk.lib_wk, NULL, "webkit_policy_decision_ignore");

	OPT(wk_dl_get_view, g_wk.lib_wk, NULL, "webkit_download_get_web_view");
	OPT(wk_dl_get_req, g_wk.lib_wk, NULL, "webkit_download_get_request");
	OPT(wk_dl_get_resp, g_wk.lib_wk, NULL, "webkit_download_get_response");
	OPT(wk_resp_get_content_len, g_wk.lib_wk, NULL, "webkit_uri_response_get_content_length");
	OPT(wk_dl_set_dest, g_wk.lib_wk, NULL, "webkit_download_set_destination");
	OPT(wk_dl_get_received, g_wk.lib_wk, NULL, "webkit_download_get_received_data_length");
	OPT(wk_dl_cancel, g_wk.lib_wk, NULL, "webkit_download_cancel");

	OPT(wk_fc_get_multi, g_wk.lib_wk, NULL, "webkit_file_chooser_request_get_select_multiple");
	OPT(wk_fc_select_files, g_wk.lib_wk, NULL, "webkit_file_chooser_request_select_files");
	OPT(wk_fc_cancel, g_wk.lib_wk, NULL, "webkit_file_chooser_request_cancel");

	OPT(wk_perm_allow, g_wk.lib_wk, NULL, "webkit_permission_request_allow");
	OPT(wk_perm_deny, g_wk.lib_wk, NULL, "webkit_permission_request_deny");
	OPT(wk_usermedia_is_audio, g_wk.lib_wk, NULL, "webkit_user_media_permission_is_for_audio_device");
	OPT(wk_usermedia_is_video, g_wk.lib_wk, NULL, "webkit_user_media_permission_is_for_video_device");

	OPT(wk_auth_get_host, g_wk.lib_wk, NULL, "webkit_authentication_request_get_host");
	OPT(wk_auth_get_realm, g_wk.lib_wk, NULL, "webkit_authentication_request_get_realm");
	OPT(wk_auth_is_proxy, g_wk.lib_wk, NULL, "webkit_authentication_request_is_for_proxy");
	OPT(wk_cred_new, g_wk.lib_wk, NULL, "webkit_credential_new");
	OPT(wk_cred_free, g_wk.lib_wk, NULL, "webkit_credential_free");
	OPT(wk_auth_authenticate, g_wk.lib_wk, NULL, "webkit_authentication_request_authenticate");
	OPT(wk_auth_cancel, g_wk.lib_wk, NULL, "webkit_authentication_request_cancel");

	OPT(wk_dlg_ref, g_wk.lib_wk, NULL, "webkit_script_dialog_ref");
	OPT(wk_dlg_unref, g_wk.lib_wk, NULL, "webkit_script_dialog_unref");
	OPT(wk_dlg_get_type, g_wk.lib_wk, NULL, "webkit_script_dialog_get_dialog_type");
	OPT(wk_dlg_get_message, g_wk.lib_wk, NULL, "webkit_script_dialog_get_message");
	OPT(wk_dlg_prompt_get_default, g_wk.lib_wk, NULL, "webkit_script_dialog_prompt_get_default_text");
	OPT(wk_dlg_confirm_set, g_wk.lib_wk, NULL, "webkit_script_dialog_confirm_set_confirmed");
	OPT(wk_dlg_prompt_set, g_wk.lib_wk, NULL, "webkit_script_dialog_prompt_set_text");
	OPT(wk_dlg_close, g_wk.lib_wk, NULL, "webkit_script_dialog_close");

	OPT(wk_set_muted, g_wk.lib_wk, NULL, "webkit_web_view_set_is_muted");
	OPT(wk_get_muted, g_wk.lib_wk, NULL, "webkit_web_view_get_is_muted");
	OPT(wk_is_playing_audio, g_wk.lib_wk, NULL, "webkit_web_view_is_playing_audio");

	OPT(wk_view_set_im_ctx, g_wk.lib_wk, NULL, "webkit_web_view_set_input_method_context");
	OPT(wk_im_ctx_get_type, g_wk.lib_wk, NULL, "webkit_input_method_context_get_type");
	OPT(wk_im_ctx_get_purpose, g_wk.lib_wk, NULL, "webkit_input_method_context_get_input_purpose");
	OPT(wk_im_ctx_get_hints, g_wk.lib_wk, NULL, "webkit_input_method_context_get_input_hints");
	OPT(wk_im_underline_new, g_wk.lib_wk, NULL, "webkit_input_method_underline_new");
	OPT(wk_im_underline_set_color, g_wk.lib_wk, NULL, "webkit_input_method_underline_set_color");

	OPT(wk_eval_js, g_wk.lib_wk, NULL, "webkit_web_view_evaluate_javascript");
	OPT(wk_eval_js_finish, g_wk.lib_wk, NULL, "webkit_web_view_evaluate_javascript_finish");
	OPT(wk_run_js, g_wk.lib_wk, NULL, "webkit_web_view_run_javascript");
	OPT(wk_run_js_finish, g_wk.lib_wk, NULL, "webkit_web_view_run_javascript_finish");
	OPT(wk_js_res_get_val, g_wk.lib_wk, NULL, "webkit_javascript_result_get_js_value");
	OPT(wk_js_res_unref, g_wk.lib_wk, NULL, "webkit_javascript_result_unref");
	OPT(jsc_value_to_string, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_to_string");
	OPT(jsc_value_is_null, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_is_null");
	OPT(jsc_value_is_undefined, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_is_undefined");
	OPT(jsc_value_is_object, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_is_object");
	OPT(jsc_value_is_array, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_is_array");
	OPT(jsc_value_to_json, g_wk.lib_wk, g_wk.lib_jsc, "jsc_value_to_json");
	OPT(g_timeout_add, g_wk.lib_glib, NULL, "g_timeout_add");
	OPT(g_idle_add, g_wk.lib_glib, NULL, "g_idle_add");

#undef REQ
#undef OPT

	g_wk.ok = true;
	return true;
}

static char *
egfx_strdup_safe (const char *s)
{
	if (!s) s = "";
	size_t n = strlen(s);
	char *out = malloc(n + 1);
	if (out)
		memcpy(out, s, n + 1);
	return out;
}

/* -------------------------------------------------------------------------
   Pending async request & download records
   ------------------------------------------------------------------------- */

typedef enum {
	LX_PEND_FILE = 1,
	LX_PEND_PERM = 2,
	LX_PEND_AUTH = 3,
	LX_PEND_DLG  = 4
} lx_pend_kind_t;

typedef struct lx_pending {
	int64_t            id;
	lx_pend_kind_t     kind;
	int                dlg_type;
	void              *obj;
	struct lx_pending *next;
} lx_pending_t;

typedef struct lx_download {
	int64_t             id;
	egfx_wv_t          *wv;
	void               *dl;
	char               *url;
	char               *filename;
	char               *path;
	int64_t             received;
	int64_t             total;
	double              last_emit_sec;
	bool                canceled;
	bool                failed;
	struct lx_download *next;
} lx_download_t;

typedef struct lx_popup {
	egfx_wv_t       *owner;
	void            *win;
	void            *view;
	struct lx_popup *next;
} lx_popup_t;

struct egfx_wv {
	egfx_wv_callbacks_t cbs;
	void               *cb_ctx;
	void               *gtk_box;
	void               *box_css_provider;
	void               *webview;
	void               *im_ctx;
	bool                dom_caret_valid;
	int                 dom_caret_x;
	int                 dom_caret_y;
	int                 dom_caret_w;
	int                 dom_caret_h;
	int                 dom_caret_vw;
	char                color_scheme[16];
	egfx_wv_scheme_policy_t scheme_policy;
	void               *doc_pip_win;
	void               *doc_pip_view;
	int                 doc_pip_w;
	int                 doc_pip_h;
	bool                doc_pip_armed;
	bool                doc_pip_closing;
	lx_popup_t         *popups;
	void               *ucm;
	void               *bootstrap_script;
	void               *find_ctrl;
	void               *inspector;
	void               *inspector_view;
	void               *ctx;
	void               *ephemeral_ctx;
	void               *filter_store;
	char               *profile_dir;
	char               *last_find;
	char               *download_dir;
	int64_t             next_req_id;
	uint64_t            rules_gen;
	lx_pending_t       *pending;
	lx_download_t      *downloads;
	bool                emacs_file_chooser;
	bool                ephemeral;
	bool                allow_web_focus;
	bool                restoring_focus;
	bool                last_focused;
	bool                muted;
	bool                playing_audio;
	bool                inspector_open;
	bool                inspector_attached;
	bool                inspector_pending_detach;
	bool                destroyed;
	char               *last_nav_url;
	double              last_progress_emit_sec;
	int                 last_progress_pct;
	bool                has_nav_state;
	bool                last_nav_loading;
	bool                last_nav_can_back;
	bool                last_nav_can_fwd;
	struct egfx_wv     *next_live;
};

static bool lx_wv_is_live (egfx_wv_t *wv);
static void lx_set_gtk_prefer_dark (const char *scheme);
static void lx_set_box_bg (egfx_wv_t *wv, const char *scheme);
static void sig_webview_map (void *obj, void *data);
static void lx_im_attach (egfx_wv_t *wv);
static void lx_im_detach (egfx_wv_t *wv);
static void lx_im_sync_client_window (egfx_wv_t *wv, bool realized);
static void lx_im_push_cursor_location (egfx_wv_t *wv, bool force);

typedef struct {
	egfx_wv_t *wv;
	int64_t    req_id;
} egfx_js_req_t;

static lx_pending_t *
lx_pending_add (egfx_wv_t *wv, lx_pend_kind_t kind, void *obj, int dlg_type)
{
	lx_pending_t *node = calloc(1, sizeof *node);
	if (!node)
		return NULL;
	node->id = ++wv->next_req_id;
	node->kind = kind;
	node->dlg_type = dlg_type;
	node->obj = obj;
	node->next = wv->pending;
	wv->pending = node;
	return node;
}

static lx_pending_t *
lx_pending_take (egfx_wv_t *wv, int64_t id, lx_pend_kind_t kind)
{
	lx_pending_t **pp = &wv->pending;
	while (*pp) {
		if ((*pp)->id == id && (*pp)->kind == kind) {
			lx_pending_t *hit = *pp;
			*pp = hit->next;
			hit->next = NULL;
			return hit;
		}
		pp = &(*pp)->next;
	}
	return NULL;
}

static void
lx_pending_cancel_and_free (lx_pending_t *node)
{
	if (!node)
		return;
	if (node->obj) {
		switch (node->kind) {
		case LX_PEND_FILE:
			if (g_wk.wk_fc_cancel) g_wk.wk_fc_cancel(node->obj);
			g_wk.g_object_unref(node->obj);
			break;
		case LX_PEND_PERM:
			if (g_wk.wk_perm_deny) g_wk.wk_perm_deny(node->obj);
			g_wk.g_object_unref(node->obj);
			break;
		case LX_PEND_AUTH:
			if (g_wk.wk_auth_cancel) g_wk.wk_auth_cancel(node->obj);
			g_wk.g_object_unref(node->obj);
			break;
		case LX_PEND_DLG:
			if (g_wk.wk_dlg_close) g_wk.wk_dlg_close(node->obj);
			if (g_wk.wk_dlg_unref) g_wk.wk_dlg_unref(node->obj);
			break;
		}
	}
	free(node);
}

static void
lx_dl_emit (lx_download_t *d, const char *state, const char *err)
{
	if (!d || !d->wv || d->wv->destroyed || !d->wv->cbs.on_download)
		return;
	d->wv->cbs.on_download(
		d->wv->cb_ctx, d->id, state,
		d->url ? d->url : "",
		d->filename ? d->filename : "",
		d->path ? d->path : "",
		d->received, d->total, err ? err : "");
}

static void
lx_dl_remove_and_free (lx_download_t *d)
{
	if (!d)
		return;
	if (d->dl) {
		g_wk.g_signal_handlers_disconnect_matched(
			d->dl, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, d);
		g_wk.g_object_unref(d->dl);
		d->dl = NULL;
	}
	if (d->wv) {
		lx_download_t **pp = &d->wv->downloads;
		while (*pp) {
			if (*pp == d) {
				*pp = d->next;
				break;
			}
			pp = &(*pp)->next;
		}
	}
	free(d->url);
	free(d->filename);
	free(d->path);
	free(d);
}

static void *
lx_find_emacs_ancestor (egfx_wv_t *wv)
{
	if (!wv || !wv->gtk_box || !g_wk.gtk_widget_get_parent)
		return NULL;
	void *p = g_wk.gtk_widget_get_parent(wv->gtk_box);
	void *fallback = NULL;
	for (int depth = 0; p && depth < 12; depth++) {
		if (g_wk.gtk_widget_get_can_focus && g_wk.gtk_widget_get_can_focus(p))
			return p;
		if (!fallback) {
			const char *tn = NULL;
			if (g_wk.g_type_name) {
				egfx_gtype_instance_t *inst = (egfx_gtype_instance_t *) p;
				if (inst->g_class && inst->g_class->g_type)
					tn = g_wk.g_type_name(inst->g_class->g_type);
			}
			if (!tn || strcmp(tn, "GtkEventBox") != 0)
				fallback = p;
		}
		p = g_wk.gtk_widget_get_parent(p);
	}
	return fallback ? fallback : g_wk.gtk_widget_get_parent(wv->gtk_box);
}

static void
lx_restore_emacs_focus (egfx_wv_t *wv)
{
	if (!wv || !wv->gtk_box)
		return;
	void *target = lx_find_emacs_ancestor(wv);
	if (target) {
		g_wk.gtk_widget_grab_focus(target);
		bool still_here = (wv->webview && g_wk.gtk_widget_has_focus(wv->webview))
			|| (wv->inspector_view && g_wk.gtk_widget_has_focus(wv->inspector_view));
		if (!still_here)
			return;
	}
	if (g_wk.gtk_widget_get_toplevel && g_wk.gtk_window_set_focus) {
		void *top = g_wk.gtk_widget_get_toplevel(wv->gtk_box);
		if (top)
			g_wk.gtk_window_set_focus(top, NULL);
	}
}

/* -------------------------------------------------------------------------
   Custom WebKitInputMethodContext subclass (viewport-accurate IME caret)
   ------------------------------------------------------------------------- */

typedef struct {
	egfx_wv_t        *wv;
	void             *gtk_im;
	void             *client_win;
	char             *surrounding_text;
	size_t            surrounding_len;
	unsigned int      surrounding_cursor;
	bool              im_focused;
	bool              has_wk_rect;
	int               wk_x;
	int               wk_y;
	int               wk_w;
	int               wk_h;
	bool              has_sent_rect;
	egfx_wv_im_rect_t last_sent_rect;
} lx_im_priv_t;

static size_t   g_im_type = 0;
static uint32_t g_im_vtable_offset = 0;
static uint32_t g_im_priv_offset = 0;
static void    *g_im_parent_class = NULL;
static bool     g_im_has_gobj_finalize = false;

static inline lx_im_priv_t *
lx_im_priv (void *ctx)
{
	return (lx_im_priv_t *) ((char *) ctx + g_im_priv_offset);
}

static int
lx_to_gtk_input_purpose (int wk_purpose)
{
	switch (wk_purpose) {
	case 1: return 2; /* DIGITS */
	case 2: return 3; /* NUMBER */
	case 3: return 4; /* PHONE */
	case 4: return 5; /* URL */
	case 5: return 6; /* EMAIL */
	case 6: return 8; /* PASSWORD */
	default: return 0; /* FREE_FORM / SEARCH */
	}
}

static unsigned int
lx_to_gtk_input_hints (unsigned int wk_hints)
{
	unsigned int gh = (wk_hints & (1u << 0)) ? (1u << 0) : (1u << 1);
	if (wk_hints & (1u << 1)) gh |= (1u << 3); /* LOWERCASE */
	if (wk_hints & (1u << 2)) gh |= (1u << 4); /* UPPERCASE_CHARS */
	if (wk_hints & (1u << 3)) gh |= (1u << 5); /* UPPERCASE_WORDS */
	if (wk_hints & (1u << 4)) gh |= (1u << 6); /* UPPERCASE_SENTENCES */
	if (wk_hints & (1u << 5)) gh |= (1u << 7); /* INHIBIT_OSK */
	return gh;
}

static void
lx_im_sync_purpose (void *im_ctx, void *pspec, void *data)
{
	(void) pspec; (void) data;
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im || !g_wk.g_object_set || !g_wk.wk_im_ctx_get_purpose)
		return;
	int gp = lx_to_gtk_input_purpose(g_wk.wk_im_ctx_get_purpose(im_ctx));
	g_wk.g_object_set(priv->gtk_im, "input-purpose", gp, (char *) NULL);
}

static void
lx_im_sync_hints (void *im_ctx, void *pspec, void *data)
{
	(void) pspec; (void) data;
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im || !g_wk.g_object_set || !g_wk.wk_im_ctx_get_hints)
		return;
	unsigned int gh = lx_to_gtk_input_hints(g_wk.wk_im_ctx_get_hints(im_ctx));
	g_wk.g_object_set(priv->gtk_im, "input-hints", gh, (char *) NULL);
}

static void
sig_im_preedit_start (void *gtk_im, void *data)
{
	(void) gtk_im;
	if (data && g_wk.g_signal_emit_by_name)
		g_wk.g_signal_emit_by_name(data, "preedit-started");
}

static void
sig_im_preedit_changed (void *gtk_im, void *data)
{
	(void) gtk_im;
	if (data && g_wk.g_signal_emit_by_name)
		g_wk.g_signal_emit_by_name(data, "preedit-changed");
}

static void
sig_im_preedit_end (void *gtk_im, void *data)
{
	(void) gtk_im;
	if (data && g_wk.g_signal_emit_by_name)
		g_wk.g_signal_emit_by_name(data, "preedit-finished");
}

static void
sig_im_commit (void *gtk_im, const char *text, void *data)
{
	(void) gtk_im;
	if (data && g_wk.g_signal_emit_by_name)
		g_wk.g_signal_emit_by_name(data, "committed", text ? text : "");
}

static int
sig_im_retrieve_surrounding (void *gtk_im, void *data)
{
	lx_im_priv_t *priv = data ? lx_im_priv(data) : NULL;
	if (!priv || !gtk_im || !g_wk.gtk_im_context_set_surrounding)
		return 0;
	const char *txt = priv->surrounding_text ? priv->surrounding_text : "";
	g_wk.gtk_im_context_set_surrounding(gtk_im, txt,
	                                    (int) priv->surrounding_len,
	                                    (int) priv->surrounding_cursor);
	return 1;
}

static int
sig_im_delete_surrounding (void *gtk_im, int offset, int n_chars, void *data)
{
	(void) gtk_im;
	if (!data || n_chars <= 0 || !g_wk.g_signal_emit_by_name)
		return 0;
	g_wk.g_signal_emit_by_name(data, "delete-surrounding",
	                           offset, (unsigned int) n_chars);
	return 1;
}

static void
lx_im_push_cursor_location (egfx_wv_t *wv, bool force)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->im_ctx)
		return;
	lx_im_priv_t *priv = lx_im_priv(wv->im_ctx);
	if (!priv || !priv->gtk_im || !priv->client_win)
		return;
	bool active = priv->im_focused
		|| (wv->last_focused && g_wk.gtk_widget_has_focus(wv->webview));
	if (!active)
		return;
	if (!wv->dom_caret_valid && !priv->has_wk_rect)
		return;

	egfx_gdk_rect_t alloc = { 0, 0, 0, 0 };
	g_wk.gtk_widget_get_allocation(wv->webview, &alloc);
	int gx = alloc.x, gy = alloc.y;
	if (g_wk.gdk_window_get_position)
		g_wk.gdk_window_get_position(priv->client_win, &gx, &gy);
	bool gdk_at_origin = (alloc.x == 0 && alloc.y == 0) || (gx == 0 && gy == 0);

	egfx_wv_im_rect_t r;
	egfx_wv_compute_im_cursor_rect(wv->dom_caret_valid,
	                               wv->dom_caret_x, wv->dom_caret_y,
	                               wv->dom_caret_w, wv->dom_caret_h,
	                               wv->dom_caret_vw,
	                               priv->wk_x, priv->wk_y,
	                               priv->wk_w, priv->wk_h,
	                               alloc.x, alloc.y,
	                               alloc.width, alloc.height,
	                               gdk_at_origin, &r);
	if (!force && priv->has_sent_rect
	    && r.x == priv->last_sent_rect.x && r.y == priv->last_sent_rect.y
	    && r.w == priv->last_sent_rect.w && r.h == priv->last_sent_rect.h)
		return;
	priv->has_sent_rect = true;
	priv->last_sent_rect = r;

	egfx_gdk_rect_t gr = { r.x, r.y, r.w, r.h };
	g_wk.gtk_im_context_set_cursor_location(priv->gtk_im, &gr);
}

static void
lx_im_set_enable_preedit (void *im_ctx, int enabled)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (priv && priv->gtk_im)
		g_wk.gtk_im_context_set_use_preedit(priv->gtk_im, enabled);
}

static void
lx_im_get_preedit (void *im_ctx, char **text, void **underlines, unsigned int *cursor_offset)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im) {
		if (text)
			*text = g_wk.g_strdup ? g_wk.g_strdup("") : NULL;
		if (underlines)
			*underlines = NULL;
		if (cursor_offset)
			*cursor_offset = 0;
		return;
	}
	void *attr_list = NULL;
	int offset = 0;
	g_wk.gtk_im_context_get_preedit_string(
		priv->gtk_im, text, underlines ? &attr_list : NULL, &offset);
	if (underlines) {
		*underlines = NULL;
		if (attr_list && g_wk.pango_attr_list_get_iterator
		    && g_wk.pango_attr_iterator_get && g_wk.pango_attr_iterator_range
		    && g_wk.pango_attr_iterator_next && g_wk.pango_attr_iterator_destroy
		    && g_wk.wk_im_underline_new && g_wk.g_list_prepend) {
			void *iter = g_wk.pango_attr_list_get_iterator(attr_list);
			if (iter) {
				do {
					if (!g_wk.pango_attr_iterator_get(iter, EGFX_PANGO_ATTR_UNDERLINE))
						continue;
					int start = 0, end = 0;
					g_wk.pango_attr_iterator_range(iter, &start, &end);
					unsigned int us = start > 0 ? (unsigned int) start : 0u;
					unsigned int ue = end > 0 ? (unsigned int) end : 0u;
					void *ul = g_wk.wk_im_underline_new(us, ue);
					if (ul) {
						if (g_wk.wk_im_underline_set_color) {
							egfx_pango_attr_color_t *ca = (egfx_pango_attr_color_t *)
								g_wk.pango_attr_iterator_get(iter, EGFX_PANGO_ATTR_UNDERLINE_COLOR);
							if (ca) {
								egfx_gdk_rgba_t rgba = {
									ca->red / 65535.0,
									ca->green / 65535.0,
									ca->blue / 65535.0,
									1.0
								};
								g_wk.wk_im_underline_set_color(ul, &rgba);
							}
						}
						*underlines = g_wk.g_list_prepend(*underlines, ul);
					}
				} while (g_wk.pango_attr_iterator_next(iter));
				g_wk.pango_attr_iterator_destroy(iter);
			}
		}
	}
	if (attr_list && g_wk.pango_attr_list_unref)
		g_wk.pango_attr_list_unref(attr_list);
	if (cursor_offset)
		*cursor_offset = offset > 0 ? (unsigned int) offset : 0u;
}

static int
lx_im_filter_key_event (void *im_ctx, void *key_event)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im)
		return 0;
	return g_wk.gtk_im_context_filter_keypress(priv->gtk_im, key_event);
}

static void
lx_im_notify_focus_in (void *im_ctx)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im)
		return;
	priv->im_focused = true;
	priv->has_sent_rect = false;
	g_wk.gtk_im_context_focus_in(priv->gtk_im);
	if (priv->wv)
		lx_im_push_cursor_location(priv->wv, true);
}

static void
lx_im_notify_focus_out (void *im_ctx)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im)
		return;
	priv->im_focused = false;
	g_wk.gtk_im_context_focus_out(priv->gtk_im);
}

static void
lx_im_notify_cursor_area (void *im_ctx, int x, int y, int width, int height)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv || !priv->gtk_im)
		return;
	priv->has_wk_rect = true;
	priv->wk_x = x;
	priv->wk_y = y;
	priv->wk_w = width;
	priv->wk_h = height;
	if (priv->wv) {
		lx_im_push_cursor_location(priv->wv, false);
	} else {
		egfx_gdk_rect_t gr = { x, y, width > 0 ? width : 1, height > 0 ? height : 1 };
		g_wk.gtk_im_context_set_cursor_location(priv->gtk_im, &gr);
	}
}

static void
lx_im_notify_surrounding (void *im_ctx, const char *text, unsigned int length,
                          unsigned int cursor_index, unsigned int selection_index)
{
	(void) selection_index;
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (!priv)
		return;
	free(priv->surrounding_text);
	priv->surrounding_text = NULL;
	priv->surrounding_len = 0;
	priv->surrounding_cursor = 0;
	if (text && length > 0) {
		char *copy = malloc((size_t) length + 1u);
		if (copy) {
			memcpy(copy, text, length);
			copy[length] = '\0';
			priv->surrounding_text = copy;
			priv->surrounding_len = length;
			priv->surrounding_cursor = cursor_index <= length ? cursor_index : length;
		}
	}
}

static void
lx_im_reset (void *im_ctx)
{
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (priv && priv->gtk_im)
		g_wk.gtk_im_context_reset(priv->gtk_im);
}

static void
lx_im_finalize (void *obj)
{
	lx_im_priv_t *priv = lx_im_priv(obj);
	if (priv) {
		if (priv->gtk_im) {
			g_wk.g_signal_handlers_disconnect_matched(
				priv->gtk_im, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, obj);
			g_wk.gtk_im_context_set_client_window(priv->gtk_im, NULL);
			g_wk.g_object_unref(priv->gtk_im);
			priv->gtk_im = NULL;
		}
		free(priv->surrounding_text);
		priv->surrounding_text = NULL;
		priv->wv = NULL;
	}
	if (g_im_parent_class && g_im_has_gobj_finalize) {
		egfx_gobject_class_t *pc = (egfx_gobject_class_t *) g_im_parent_class;
		if (pc->finalize)
			pc->finalize(obj);
	}
}

static void
lx_im_class_init (void *klass, void *class_data)
{
	(void) class_data;
	if (g_wk.g_type_class_peek_parent)
		g_im_parent_class = g_wk.g_type_class_peek_parent(klass);
	if (g_im_has_gobj_finalize) {
		egfx_gobject_class_t *oc = (egfx_gobject_class_t *) klass;
		oc->finalize = lx_im_finalize;
	}
	egfx_wk_im_vtable_t *vt = (egfx_wk_im_vtable_t *) ((char *) klass + g_im_vtable_offset);
	vt->set_enable_preedit = lx_im_set_enable_preedit;
	vt->get_preedit        = lx_im_get_preedit;
	vt->filter_key_event   = lx_im_filter_key_event;
	vt->notify_focus_in    = lx_im_notify_focus_in;
	vt->notify_focus_out   = lx_im_notify_focus_out;
	vt->notify_cursor_area = lx_im_notify_cursor_area;
	vt->notify_surrounding = lx_im_notify_surrounding;
	vt->reset              = lx_im_reset;
}

static void
lx_im_instance_init (void *instance, void *g_class)
{
	(void) g_class;
	memset(lx_im_priv(instance), 0, sizeof(lx_im_priv_t));
}

static size_t
lx_im_ensure_type (void)
{
	if (g_im_type != 0)
		return g_im_type;
	if (!g_wk.wk_view_set_im_ctx || !g_wk.wk_im_ctx_get_type
	    || !g_wk.g_object_get_type || !g_wk.g_type_query
	    || !g_wk.g_type_register_static_simple || !g_wk.g_object_new
	    || !g_wk.g_signal_emit_by_name
	    || !g_wk.gtk_im_multicontext_new
	    || !g_wk.gtk_im_context_set_client_window
	    || !g_wk.gtk_im_context_set_use_preedit
	    || !g_wk.gtk_im_context_get_preedit_string
	    || !g_wk.gtk_im_context_filter_keypress
	    || !g_wk.gtk_im_context_focus_in
	    || !g_wk.gtk_im_context_focus_out
	    || !g_wk.gtk_im_context_set_cursor_location
	    || !g_wk.gtk_im_context_reset
	    || !g_wk.gtk_widget_get_window
	    || !g_wk.gtk_widget_get_allocation)
		return 0;

	size_t obj_t = g_wk.g_object_get_type();
	size_t wk_t = g_wk.wk_im_ctx_get_type();
	if (!obj_t || !wk_t)
		return 0;
	egfx_gtype_query_t obj_q = { 0, NULL, 0, 0 };
	egfx_gtype_query_t wk_q = { 0, NULL, 0, 0 };
	g_wk.g_type_query(obj_t, &obj_q);
	g_wk.g_type_query(wk_t, &wk_q);
	if (obj_q.class_size == 0 || wk_q.instance_size == 0
	    || wk_q.class_size < obj_q.class_size + (uint32_t) sizeof(egfx_wk_im_vtable_t))
		return 0;

	g_im_vtable_offset = obj_q.class_size;
	g_im_priv_offset = (wk_q.instance_size + 15u) & ~15u;
	g_im_has_gobj_finalize = (obj_q.class_size == (uint32_t) sizeof(egfx_gobject_class_t));

	g_im_type = g_wk.g_type_register_static_simple(
		wk_t, "EgfxWebKitIMContext",
		wk_q.class_size, lx_im_class_init,
		g_im_priv_offset + (uint32_t) sizeof(lx_im_priv_t), lx_im_instance_init,
		0);
	return g_im_type;
}

static void
lx_im_sync_client_window (egfx_wv_t *wv, bool realized)
{
	if (!wv || !wv->im_ctx)
		return;
	lx_im_priv_t *priv = lx_im_priv(wv->im_ctx);
	if (!priv || !priv->gtk_im)
		return;
	void *gwin = (realized && !wv->destroyed && wv->webview)
		? g_wk.gtk_widget_get_window(wv->webview) : NULL;
	if (gwin == priv->client_win)
		return;
	priv->client_win = gwin;
	priv->has_sent_rect = false;
	g_wk.gtk_im_context_set_client_window(priv->gtk_im, gwin);
	if (gwin && priv->im_focused)
		lx_im_push_cursor_location(wv, true);
}

static void
sig_webview_realize (void *widget, void *data)
{
	(void) widget;
	lx_im_sync_client_window((egfx_wv_t *) data, true);
}

static void
sig_webview_unrealize (void *widget, void *data)
{
	(void) widget;
	lx_im_sync_client_window((egfx_wv_t *) data, false);
}

static void
lx_im_attach (egfx_wv_t *wv)
{
	if (!wv || !wv->webview || wv->im_ctx)
		return;
	size_t t = lx_im_ensure_type();
	if (!t)
		return;
	void *im_ctx = g_wk.g_object_new(t, (char *) NULL);
	if (!im_ctx)
		return;
	void *gtk_im = g_wk.gtk_im_multicontext_new();
	if (!gtk_im) {
		g_wk.g_object_unref(im_ctx);
		return;
	}
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	priv->wv = wv;
	priv->gtk_im = gtk_im;

	g_wk.g_signal_connect_data(im_ctx, "notify::input-purpose",
	                           (void *) lx_im_sync_purpose, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(im_ctx, "notify::input-hints",
	                           (void *) lx_im_sync_hints, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "preedit-start",
	                           (void *) sig_im_preedit_start, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "preedit-changed",
	                           (void *) sig_im_preedit_changed, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "preedit-end",
	                           (void *) sig_im_preedit_end, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "commit",
	                           (void *) sig_im_commit, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "retrieve-surrounding",
	                           (void *) sig_im_retrieve_surrounding, im_ctx, NULL, 0);
	g_wk.g_signal_connect_data(gtk_im, "delete-surrounding",
	                           (void *) sig_im_delete_surrounding, im_ctx, NULL, 0);
	lx_im_sync_hints(im_ctx, NULL, im_ctx);

	wv->im_ctx = im_ctx;
	g_wk.wk_view_set_im_ctx(wv->webview, im_ctx);
	if (g_wk.gtk_widget_get_realized && g_wk.gtk_widget_get_realized(wv->webview))
		lx_im_sync_client_window(wv, true);
}

static void
lx_im_detach (egfx_wv_t *wv)
{
	if (!wv || !wv->im_ctx)
		return;
	void *im_ctx = wv->im_ctx;
	wv->im_ctx = NULL;
	lx_im_priv_t *priv = lx_im_priv(im_ctx);
	if (priv) {
		bool was_focused = priv->im_focused;
		priv->wv = NULL;
		priv->im_focused = false;
		priv->client_win = NULL;
		g_wk.g_signal_handlers_disconnect_matched(
			im_ctx, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, im_ctx);
		if (priv->gtk_im) {
			g_wk.g_signal_handlers_disconnect_matched(
				priv->gtk_im, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, im_ctx);
			if (was_focused)
				g_wk.gtk_im_context_focus_out(priv->gtk_im);
			g_wk.gtk_im_context_set_client_window(priv->gtk_im, NULL);
			g_wk.g_object_unref(priv->gtk_im);
			priv->gtk_im = NULL;
		}
		free(priv->surrounding_text);
		priv->surrounding_text = NULL;
		priv->surrounding_len = 0;
	}
	if (wv->webview && g_wk.wk_view_set_im_ctx)
		g_wk.wk_view_set_im_ctx(wv->webview, NULL);
	g_wk.g_object_unref(im_ctx);
}

static void
lx_emit_nav (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !wv->cbs.on_nav_changed)
		return;
	const char *uri = g_wk.wk_get_uri(wv->webview);
	if (!uri)
		uri = "";
	bool loading = g_wk.wk_is_loading(wv->webview) != 0;
	double progress = g_wk.wk_get_progress(wv->webview);
	bool can_back = g_wk.wk_can_go_back(wv->webview) != 0;
	bool can_fwd = g_wk.wk_can_go_forward(wv->webview) != 0;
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
	                     || strcmp(uri, wv->last_nav_url) != 0;
	double now = egfx_wv_now_sec();
	if (!state_changed) {
		if (pct == wv->last_progress_pct)
			return;
		if (progress < 0.999
		    && (now - wv->last_progress_emit_sec) < EGFX_WV_NAV_PROGRESS_INTERVAL_SEC)
			return;
	}
	wv->has_nav_state = true;
	if (!wv->last_nav_url || strcmp(uri, wv->last_nav_url) != 0) {
		char *copy = strdup(uri);
		if (copy) {
			free(wv->last_nav_url);
			wv->last_nav_url = copy;
		}
	}
	wv->last_nav_loading = loading;
	wv->last_nav_can_back = can_back;
	wv->last_nav_can_fwd = can_fwd;
	wv->last_progress_pct = pct;
	wv->last_progress_emit_sec = now;

	wv->cbs.on_nav_changed(
		wv->cb_ctx,
		uri,
		loading,
		progress,
		can_back,
		can_fwd);
}

/* -------------------------------------------------------------------------
   Signal handlers
   ------------------------------------------------------------------------- */

static void
sig_notify_title (void *obj, void *pspec, void *data)
{
	(void) obj; (void) pspec;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->webview || !wv->cbs.on_title_changed)
		return;
	const char *title = g_wk.wk_get_title(wv->webview);
	wv->cbs.on_title_changed(wv->cb_ctx, title ? title : "");
}

static void
sig_notify_nav (void *obj, void *pspec, void *data)
{
	(void) obj; (void) pspec;
	lx_emit_nav((egfx_wv_t *) data);
}

static void
sig_notify_audio (void *obj, void *pspec, void *data)
{
	(void) obj; (void) pspec;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->webview)
		return;
	bool playing = g_wk.wk_is_playing_audio ? (g_wk.wk_is_playing_audio(wv->webview) != 0) : wv->playing_audio;
	bool muted = g_wk.wk_get_muted ? (g_wk.wk_get_muted(wv->webview) != 0) : wv->muted;
	if (playing != wv->playing_audio || muted != wv->muted) {
		wv->playing_audio = playing;
		wv->muted = muted;
		if (wv->cbs.on_audio_changed)
			wv->cbs.on_audio_changed(wv->cb_ctx, playing, muted);
	}
}

static void
sig_script_message (void *ucm, void *js_res, void *data)
{
	(void) ucm;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !js_res || !g_wk.wk_js_res_get_val || !g_wk.jsc_value_to_string)
		return;
	void *val = g_wk.wk_js_res_get_val(js_res);
	if (!val)
		return;
	char *msg = g_wk.jsc_value_to_string(val);
	if (!msg)
		return;
	egfx_wv_web_msg_t parsed;
	switch (egfx_wv_parse_web_message(msg, &parsed)) {
	case EGFX_WV_MSG_FIND:
		if (wv->cbs.on_find_result)
			wv->cbs.on_find_result(wv->cb_ctx, parsed.as.find.found,
			                       parsed.as.find.total, parsed.as.find.active_index);
		break;
	case EGFX_WV_MSG_AUDIO:
		if (!g_wk.wk_is_playing_audio) {
			wv->playing_audio = parsed.as.audio.playing;
			if (parsed.as.audio.has_muted)
				wv->muted = parsed.as.audio.muted;
			if (wv->cbs.on_audio_changed)
				wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
		}
		break;
	case EGFX_WV_MSG_CARET:
		if (parsed.as.caret.active) {
			wv->dom_caret_valid = true;
			wv->dom_caret_x = parsed.as.caret.x;
			wv->dom_caret_y = parsed.as.caret.y;
			wv->dom_caret_w = parsed.as.caret.w;
			wv->dom_caret_h = parsed.as.caret.h;
			wv->dom_caret_vw = parsed.as.caret.viewport_w;
			lx_im_push_cursor_location(wv, false);
		} else {
			wv->dom_caret_valid = false;
		}
		break;
	case EGFX_WV_MSG_MALFORMED:
		break;
	case EGFX_WV_MSG_STATE:
	case EGFX_WV_MSG_CUSTOM:
		if (wv->cbs.on_web_message)
			wv->cbs.on_web_message(wv->cb_ctx, msg);
		break;
	}
	g_wk.g_free(msg);
}

static void
sig_load_changed (void *obj, int load_event, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->webview)
		return;
	/* Main-frame only: 0=STARTED, 1=REDIRECTED, 2=COMMITTED. */
	if (load_event != 0 && load_event != 1 && load_event != 2)
		return;
	if (load_event == 0 || load_event == 2)
		wv->dom_caret_valid = false;
	const char *uri = g_wk.wk_get_uri(wv->webview);
	if (!uri || !uri[0])
		return;
	const char *resolved = egfx_wv_scheme_policy_resolve(&wv->scheme_policy, uri);
	if (strcmp(wv->color_scheme, resolved) != 0)
		egfx_wv_set_color_scheme(wv, resolved);
}

static int
sig_decide_policy (void *obj, void *decision, int decision_type, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !decision)
		return 0;
	if (decision_type == EGFX_WK_POLICY_RESPONSE
	    && g_wk.wk_resp_policy_is_mime_supported && g_wk.wk_policy_download) {
		if (!g_wk.wk_resp_policy_is_mime_supported(decision)) {
			g_wk.wk_policy_download(decision);
			return 1;
		}
	}
	if (decision_type == EGFX_WK_POLICY_NAV
	    && g_wk.wk_nav_policy_get_action && g_wk.wk_nav_get_request
	    && g_wk.wk_req_get_uri && g_wk.wk_policy_ignore) {
		void *act = g_wk.wk_nav_policy_get_action(decision);
		void *req = act ? g_wk.wk_nav_get_request(act) : NULL;
		const char *uri = req ? g_wk.wk_req_get_uri(req) : NULL;
		if (uri && uri[0]
		    && strncmp(uri, "http:", 5) != 0 && strncmp(uri, "https:", 6) != 0
		    && strncmp(uri, "file:", 5) != 0 && strncmp(uri, "about:", 6) != 0
		    && strncmp(uri, "data:", 5) != 0 && strncmp(uri, "blob:", 5) != 0) {
			if (g_wk.gtk_show_uri_on_window) {
				void *top = (g_wk.gtk_widget_get_toplevel && wv->gtk_box)
					? g_wk.gtk_widget_get_toplevel(wv->gtk_box) : NULL;
				g_wk.gtk_show_uri_on_window(top, uri, 0, NULL);
			}
			g_wk.wk_policy_ignore(decision);
			return 1;
		}
	}
	return 0;
}

static int
sig_load_failed (void *obj, int load_event, const char *failing_uri,
                 egfx_gerror_t *err, void *data)
{
	(void) obj; (void) load_event;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error)
		return 0;
	int code = err ? err->code : -1;
	if (code == EGFX_WK_ERR_CANCELLED || code == EGFX_WK_ERR_POLICY_CHG)
		return 0;
	const char *msg = (err && err->message) ? err->message : "Navigation failed";
	wv->cbs.on_load_error(wv->cb_ctx, failing_uri ? failing_uri : "",
	                      code, msg, false, false);
	return 1;
}

static int
sig_load_failed_tls (void *obj, const char *failing_uri, void *cert,
                     uint32_t errors, void *data)
{
	(void) obj; (void) cert;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error)
		return 0;
	wv->cbs.on_load_error(wv->cb_ctx, failing_uri ? failing_uri : "",
	                      (int) errors, "TLS certificate verification failed", true, false);
	return 1;
}

static void
sig_process_terminated (void *obj, int reason, void *data)
{
	(void) obj; (void) reason;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->cbs.on_load_error)
		return;
	const char *uri = wv->webview ? g_wk.wk_get_uri(wv->webview) : "";
	wv->cbs.on_load_error(wv->cb_ctx, uri ? uri : "", -1,
	                      "Web content process terminated", false, true);
}

static int
sig_run_file_chooser (void *obj, void *req, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->emacs_file_chooser
	    || !wv->cbs.on_file_chooser || !g_wk.g_object_ref || !g_wk.wk_fc_select_files)
		return 0;
	g_wk.g_object_ref(req);
	lx_pending_t *p = lx_pending_add(wv, LX_PEND_FILE, req, 0);
	if (!p) {
		g_wk.g_object_unref(req);
		return 0;
	}
	bool multi = g_wk.wk_fc_get_multi ? (g_wk.wk_fc_get_multi(req) != 0) : false;
	wv->cbs.on_file_chooser(wv->cb_ctx, p->id, multi, false);
	return 1;
}

static int
sig_permission_request (void *obj, void *req, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->cbs.on_permission_request
	    || !g_wk.g_object_ref || !g_wk.wk_perm_allow || !g_wk.wk_perm_deny)
		return 0;
	const char *kind = "other";
	if (g_wk.g_type_name && req) {
		egfx_gtype_instance_t *inst = (egfx_gtype_instance_t *) req;
		const char *tn = (inst->g_class) ? g_wk.g_type_name(inst->g_class->g_type) : NULL;
		if (tn) {
			if (strstr(tn, "UserMedia")) {
				bool a = g_wk.wk_usermedia_is_audio ? (g_wk.wk_usermedia_is_audio(req) != 0) : false;
				bool v = g_wk.wk_usermedia_is_video ? (g_wk.wk_usermedia_is_video(req) != 0) : false;
				if (a && v) kind = "camera-microphone";
				else if (v) kind = "camera";
				else if (a) kind = "microphone";
			} else if (strstr(tn, "Geolocation")) {
				kind = "geolocation";
			} else if (strstr(tn, "Notification")) {
				kind = "notifications";
			} else if (strstr(tn, "Clipboard")) {
				kind = "clipboard";
			}
		}
	}
	g_wk.g_object_ref(req);
	lx_pending_t *p = lx_pending_add(wv, LX_PEND_PERM, req, 0);
	if (!p) {
		g_wk.g_object_unref(req);
		return 0;
	}
	const char *uri = wv->webview ? g_wk.wk_get_uri(wv->webview) : "";
	wv->cbs.on_permission_request(wv->cb_ctx, p->id, uri ? uri : "", kind);
	return 1;
}

static int
sig_authenticate (void *obj, void *req, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !wv->cbs.on_auth_request
	    || !g_wk.g_object_ref || !g_wk.wk_auth_authenticate || !g_wk.wk_auth_cancel)
		return 0;
	g_wk.g_object_ref(req);
	lx_pending_t *p = lx_pending_add(wv, LX_PEND_AUTH, req, 0);
	if (!p) {
		g_wk.g_object_unref(req);
		return 0;
	}
	const char *host = g_wk.wk_auth_get_host ? g_wk.wk_auth_get_host(req) : "";
	const char *realm = g_wk.wk_auth_get_realm ? g_wk.wk_auth_get_realm(req) : "";
	bool is_proxy = g_wk.wk_auth_is_proxy ? (g_wk.wk_auth_is_proxy(req) != 0) : false;
	wv->cbs.on_auth_request(wv->cb_ctx, p->id, host ? host : "", realm ? realm : "", is_proxy);
	return 1;
}

static int
lx_disarm_doc_pip_cb (void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (lx_wv_is_live(wv) && !wv->destroyed) {
		wv->doc_pip_armed = false;
		if (wv->webview && g_wk.wk_view_get_settings && g_wk.wk_settings_set_js_open_win) {
			void *st = g_wk.wk_view_get_settings(wv->webview);
			if (st)
				g_wk.wk_settings_set_js_open_win(st, 0);
		}
	}
	return 0; /* G_SOURCE_REMOVE */
}

static int
sig_script_dialog (void *obj, void *dlg, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed || !g_wk.wk_dlg_get_type)
		return 0;
	int dt = g_wk.wk_dlg_get_type(dlg);
	const char *msg = g_wk.wk_dlg_get_message ? g_wk.wk_dlg_get_message(dlg) : "";
	if (dt == EGFX_WK_DLG_PROMPT && msg
	    && strncmp(msg, "__EGFX_DOC_PIP_ARM__:", 21) == 0
	    && g_wk.wk_dlg_prompt_set
	    && g_wk.wk_view_new_with_related_view && g_wk.gtk_window_new) {
		int pw = 560, ph = 340, dis = 0;
		sscanf(msg + 21, "%d,%d,%d", &pw, &ph, &dis);
		(void) dis;
		if (pw < 260) pw = 260;
		if (pw > 1280) pw = 1280;
		if (ph < 160) ph = 160;
		if (ph > 900) ph = 900;
		wv->doc_pip_armed = true;
		wv->doc_pip_w = pw;
		wv->doc_pip_h = ph;
		if (g_wk.wk_view_get_settings && g_wk.wk_settings_set_js_open_win) {
			void *st = g_wk.wk_view_get_settings(wv->webview);
			if (st) g_wk.wk_settings_set_js_open_win(st, 1);
		}
		if (g_wk.g_timeout_add)
			g_wk.g_timeout_add(2000, lx_disarm_doc_pip_cb, wv);
		g_wk.wk_dlg_prompt_set(dlg, "ok");
		return 1;
	}
	if (!wv->cbs.on_js_dialog || !g_wk.wk_dlg_ref || !g_wk.wk_dlg_close)
		return 0;
	const char *kind = "alert";
	if (dt == EGFX_WK_DLG_CONFIRM || dt == EGFX_WK_DLG_BEFOREUNLOAD)
		kind = "confirm";
	else if (dt == EGFX_WK_DLG_PROMPT)
		kind = "prompt";

	g_wk.wk_dlg_ref(dlg);
	lx_pending_t *p = lx_pending_add(wv, LX_PEND_DLG, dlg, dt);
	if (!p) {
		if (g_wk.wk_dlg_unref) g_wk.wk_dlg_unref(dlg);
		return 0;
	}
	const char *def = (dt == EGFX_WK_DLG_PROMPT && g_wk.wk_dlg_prompt_get_default)
		? g_wk.wk_dlg_prompt_get_default(dlg) : "";
	wv->cbs.on_js_dialog(wv->cb_ctx, p->id, kind, msg ? msg : "", def ? def : "");
	return 1;
}

/* --- Download signals --- */

static int
sig_dl_decide_dest (void *dl, const char *suggested, void *data)
{
	lx_download_t *d = (lx_download_t *) data;
	if (!d || !d->wv || d->wv->destroyed)
		return 0;
	char *path = egfx_wv_make_unique_path(d->wv->download_dir,
	                                      (suggested && suggested[0]) ? suggested : "download");
	if (!path)
		return 0;
	free(d->path);
	d->path = path;
	const char *base = strrchr(path, '/');
	free(d->filename);
	d->filename = egfx_strdup_safe(base ? base + 1 : path);

	if (g_wk.wk_dl_get_resp && g_wk.wk_resp_get_content_len) {
		void *resp = g_wk.wk_dl_get_resp(dl);
		if (resp) {
			uint64_t cl = g_wk.wk_resp_get_content_len(resp);
			if (cl > 0)
				d->total = (int64_t) cl;
		}
	}
	if (g_wk.wk_dl_set_dest) {
		char *uri = g_wk.g_filename_to_uri ? g_wk.g_filename_to_uri(path, NULL, NULL) : NULL;
		g_wk.wk_dl_set_dest(dl, uri ? uri : path);
		if (uri) g_wk.g_free(uri);
	}
	d->last_emit_sec = egfx_wv_now_sec();
	lx_dl_emit(d, "started", "");
	return 1;
}

static void
sig_dl_received_data (void *dl, uint64_t data_len, void *data)
{
	(void) data_len;
	lx_download_t *d = (lx_download_t *) data;
	if (!d || !d->wv || d->wv->destroyed)
		return;
	if (g_wk.wk_dl_get_received)
		d->received = (int64_t) g_wk.wk_dl_get_received(dl);
	if (d->total <= 0 && g_wk.wk_dl_get_resp && g_wk.wk_resp_get_content_len) {
		void *resp = g_wk.wk_dl_get_resp(dl);
		if (resp) {
			uint64_t cl = g_wk.wk_resp_get_content_len(resp);
			if (cl > 0)
				d->total = (int64_t) cl;
		}
	}
	double now = egfx_wv_now_sec();
	if (now - d->last_emit_sec >= 0.1 || (d->total > 0 && d->received >= d->total)) {
		d->last_emit_sec = now;
		lx_dl_emit(d, "progress", "");
	}
}

static void
sig_dl_failed (void *dl, egfx_gerror_t *err, void *data)
{
	(void) dl;
	lx_download_t *d = (lx_download_t *) data;
	if (!d)
		return;
	d->failed = true;
	const char *msg = (!d->canceled && err && err->message) ? err->message : "";
	lx_dl_emit(d, d->canceled ? "canceled" : "failed", msg);
}

static void
sig_dl_finished (void *dl, void *data)
{
	(void) dl;
	lx_download_t *d = (lx_download_t *) data;
	if (!d)
		return;
	if (!d->failed) {
		if (g_wk.wk_dl_get_received)
			d->received = (int64_t) g_wk.wk_dl_get_received(d->dl);
		if (d->total <= 0 && d->received > 0)
			d->total = d->received;
		lx_dl_emit(d, "completed", "");
	}
	lx_dl_remove_and_free(d);
}

static void
sig_ctx_download_started (void *ctx, void *dl, void *data)
{
	(void) ctx; (void) data;
	if (!dl || !g_wk.g_object_ref)
		return;
	void *dl_view = g_wk.wk_dl_get_view ? g_wk.wk_dl_get_view(dl) : NULL;
	egfx_wv_t *target = NULL;
	for (egfx_wv_t *it = g_live_wvs; it; it = it->next_live) {
		if (!it->destroyed && it->webview == dl_view) {
			target = it;
			break;
		}
	}
	if (!target)
		target = g_live_wvs;
	if (!target || target->destroyed)
		return;

	lx_download_t *d = calloc(1, sizeof *d);
	if (!d)
		return;
	d->id = ++target->next_req_id;
	d->wv = target;
	d->dl = g_wk.g_object_ref(dl);
	d->total = -1;
	if (g_wk.wk_dl_get_req && g_wk.wk_req_get_uri) {
		void *req = g_wk.wk_dl_get_req(dl);
		d->url = egfx_strdup_safe(req ? g_wk.wk_req_get_uri(req) : "");
	} else {
		d->url = egfx_strdup_safe("");
	}
	d->next = target->downloads;
	target->downloads = d;

	g_wk.g_signal_connect_data(dl, "decide-destination",
	                           (void *) sig_dl_decide_dest, d, NULL, 0);
	g_wk.g_signal_connect_data(dl, "received-data",
	                           (void *) sig_dl_received_data, d, NULL, 0);
	g_wk.g_signal_connect_data(dl, "failed",
	                           (void *) sig_dl_failed, d, NULL, 0);
	g_wk.g_signal_connect_data(dl, "finished",
	                           (void *) sig_dl_finished, d, NULL, 0);
}

static void
lx_doc_pip_close_now (egfx_wv_t *wv)
{
	if (!wv)
		return;
	void *pv = wv->doc_pip_view;
	void *win = wv->doc_pip_win;
	wv->doc_pip_view = NULL;
	wv->doc_pip_win = NULL;
	wv->doc_pip_closing = false;
	if (pv)
		g_wk.g_signal_handlers_disconnect_matched(
			pv, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
	if (win) {
		g_wk.g_signal_handlers_disconnect_matched(
			win, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
		g_wk.gtk_widget_destroy(win);
	}
}

static void
sig_doc_pip_ready (void *pv, void *data)
{
	(void) pv;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && !wv->destroyed && wv->doc_pip_win) {
		if (g_wk.gtk_widget_show_all)
			g_wk.gtk_widget_show_all(wv->doc_pip_win);
		else
			g_wk.gtk_widget_show(wv->doc_pip_win);
	}
}

static void
sig_doc_pip_view_close (void *pv, void *data)
{
	(void) pv;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv)
		lx_doc_pip_close_now(wv);
}

static int
sig_doc_pip_win_delete (void *win, void *ev, void *data)
{
	(void) win; (void) ev;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv)
		return 0;
	if (wv->doc_pip_closing) {
		lx_doc_pip_close_now(wv);
		return 0;
	}
	wv->doc_pip_closing = true;
	if (wv->doc_pip_view) {
		const char *js = "(function(){try{window.dispatchEvent(new PageTransitionEvent('pagehide',{persisted:false}));}catch(e){}try{window.close();}catch(e){}})();";
		if (g_wk.wk_eval_js)
			g_wk.wk_eval_js(wv->doc_pip_view, js, -1, NULL, NULL, NULL, NULL, NULL);
		else if (g_wk.wk_run_js)
			g_wk.wk_run_js(wv->doc_pip_view, js, NULL, NULL, NULL);
	}
	return 1;
}

static void
lx_popup_close_one (lx_popup_t *p)
{
	if (!p)
		return;
	egfx_wv_t *wv = p->owner;
	p->owner = NULL;
	if (wv) {
		lx_popup_t **pp = &wv->popups;
		while (*pp) {
			if (*pp == p) {
				*pp = p->next;
				break;
			}
			pp = &(*pp)->next;
		}
	}
	void *pv = p->view;
	void *win = p->win;
	p->view = NULL;
	p->win = NULL;
	if (pv)
		g_wk.g_signal_handlers_disconnect_matched(
			pv, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, p);
	if (win) {
		g_wk.g_signal_handlers_disconnect_matched(
			win, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, p);
		g_wk.gtk_widget_destroy(win);
	}
	free(p);
}

static void
lx_popups_close_all (egfx_wv_t *wv)
{
	if (!wv)
		return;
	while (wv->popups)
		lx_popup_close_one(wv->popups);
}

static void
sig_popup_ready (void *pv, void *data)
{
	(void) pv;
	lx_popup_t *p = (lx_popup_t *) data;
	if (p && p->win) {
		if (g_wk.gtk_widget_show_all)
			g_wk.gtk_widget_show_all(p->win);
		else
			g_wk.gtk_widget_show(p->win);
	}
}

static void
sig_popup_title (void *pv, void *pspec, void *data)
{
	(void) pspec;
	lx_popup_t *p = (lx_popup_t *) data;
	if (p && p->win && pv && g_wk.wk_get_title && g_wk.gtk_window_set_title) {
		const char *t = g_wk.wk_get_title(pv);
		if (t && t[0])
			g_wk.gtk_window_set_title(p->win, t);
	}
}

static void
sig_popup_close (void *pv, void *data)
{
	(void) pv;
	lx_popup_close_one((lx_popup_t *) data);
}

static int
sig_popup_delete (void *win, void *ev, void *data)
{
	(void) win; (void) ev;
	lx_popup_close_one((lx_popup_t *) data);
	return 1;
}

static void *lx_open_linked_popup (egfx_wv_t *wv, void *opener_view, const char *uri);

static void *
sig_popup_create_child (void *obj, void *nav_action, void *data)
{
	lx_popup_t *p = (lx_popup_t *) data;
	if (!p || !p->owner || p->owner->destroyed)
		return NULL;
	const char *uri = NULL;
	if (g_wk.wk_nav_get_request && g_wk.wk_req_get_uri) {
		void *req = g_wk.wk_nav_get_request(nav_action);
		uri = req ? g_wk.wk_req_get_uri(req) : NULL;
	}
	return lx_open_linked_popup(p->owner, obj, uri);
}

static void *
lx_open_linked_popup (egfx_wv_t *wv, void *opener_view, const char *uri)
{
	if (!wv || wv->destroyed || !opener_view
	    || !g_wk.wk_view_new_with_related_view || !g_wk.gtk_window_new
	    || !g_wk.gtk_container_add)
		return NULL;
	void *pv = g_wk.wk_view_new_with_related_view(opener_view);
	if (!pv)
		return NULL;
	void *win = g_wk.gtk_window_new(0);
	if (!win) {
		g_wk.gtk_widget_destroy(pv);
		return NULL;
	}
	lx_popup_t *p = calloc(1, sizeof *p);
	if (!p) {
		g_wk.gtk_widget_destroy(pv);
		g_wk.gtk_widget_destroy(win);
		return NULL;
	}
	p->owner = wv;
	p->win = win;
	p->view = pv;
	p->next = wv->popups;
	wv->popups = p;

	if (g_wk.gtk_window_set_title)
		g_wk.gtk_window_set_title(win, (uri && uri[0]) ? uri : "Sign in");
	if (g_wk.gtk_window_set_default_size)
		g_wk.gtk_window_set_default_size(win, 520, 660);
	g_wk.gtk_container_add(win, pv);
	g_wk.gtk_widget_show(pv);
	g_wk.g_signal_connect_data(pv, "ready-to-show",
	                           (void *) sig_popup_ready, p, NULL, 0);
	g_wk.g_signal_connect_data(pv, "notify::title",
	                           (void *) sig_popup_title, p, NULL, 0);
	g_wk.g_signal_connect_data(pv, "close",
	                           (void *) sig_popup_close, p, NULL, 0);
	g_wk.g_signal_connect_data(pv, "create",
	                           (void *) sig_popup_create_child, p, NULL, 0);
	g_wk.g_signal_connect_data(win, "delete-event",
	                           (void *) sig_popup_delete, p, NULL, 0);
	if (g_wk.gtk_widget_show_all)
		g_wk.gtk_widget_show_all(win);
	else
		g_wk.gtk_widget_show(win);
	return pv;
}

static void *
sig_create_new_window (void *obj, void *nav_action, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && !wv->destroyed && wv->doc_pip_armed
	    && g_wk.wk_view_new_with_related_view && g_wk.gtk_window_new && g_wk.gtk_container_add) {
		wv->doc_pip_armed = false;
		if (g_wk.wk_view_get_settings && g_wk.wk_settings_set_js_open_win) {
			void *st = g_wk.wk_view_get_settings(wv->webview);
			if (st) g_wk.wk_settings_set_js_open_win(st, 0);
		}
		lx_doc_pip_close_now(wv);
		void *pv = g_wk.wk_view_new_with_related_view(wv->webview);
		if (!pv)
			return NULL;
		void *win = g_wk.gtk_window_new(0);
		if (!win) {
			g_wk.gtk_widget_destroy(pv);
			return NULL;
		}
		char title_buf[256] = "Picture in Picture";
		const char *cur_uri = g_wk.wk_get_uri ? g_wk.wk_get_uri(wv->webview) : NULL;
		if (cur_uri) {
			const char *hs = strstr(cur_uri, "://");
			if (hs) {
				hs += 3;
				const char *he = strpbrk(hs, "/:?#");
				size_t hn = he ? (size_t) (he - hs) : strlen(hs);
				if (hn > 0 && hn < sizeof(title_buf)) {
					memcpy(title_buf, hs, hn);
					title_buf[hn] = '\0';
				}
			}
		}
		if (g_wk.gtk_window_set_title)
			g_wk.gtk_window_set_title(win, title_buf);
		if (g_wk.gtk_window_set_default_size)
			g_wk.gtk_window_set_default_size(win,
			                                 wv->doc_pip_w > 0 ? wv->doc_pip_w : 560,
			                                 wv->doc_pip_h > 0 ? wv->doc_pip_h : 340);
		if (g_wk.gtk_window_set_keep_above)
			g_wk.gtk_window_set_keep_above(win, 1);
		g_wk.gtk_container_add(win, pv);
		g_wk.gtk_widget_show(pv);
		wv->doc_pip_win = win;
		wv->doc_pip_view = pv;
		wv->doc_pip_closing = false;
		g_wk.g_signal_connect_data(pv, "ready-to-show",
		                           (void *) sig_doc_pip_ready, wv, NULL, 0);
		g_wk.g_signal_connect_data(pv, "close",
		                           (void *) sig_doc_pip_view_close, wv, NULL, 0);
		g_wk.g_signal_connect_data(win, "delete-event",
		                           (void *) sig_doc_pip_win_delete, wv, NULL, 0);
		if (g_wk.gtk_widget_show_all)
			g_wk.gtk_widget_show_all(win);
		else
			g_wk.gtk_widget_show(win);
		return pv;
	}
	if (wv && !wv->destroyed) {
		const char *uri = NULL;
		if (g_wk.wk_nav_get_request && g_wk.wk_req_get_uri) {
			void *req = g_wk.wk_nav_get_request(nav_action);
			uri = req ? g_wk.wk_req_get_uri(req) : NULL;
		}
		/* WEBKIT_NAVIGATION_TYPE_LINK_CLICKED == 0; JS window.open() is OTHER (5). */
		int nav_type = (g_wk.wk_nav_get_type && nav_action)
			? g_wk.wk_nav_get_type(nav_action) : 0;
		bool is_link_click = (nav_type == 0);
		if (egfx_wv_should_open_popup(uri, false, false, is_link_click, is_link_click)) {
			void *pv = lx_open_linked_popup(wv, wv->webview, uri);
			if (pv)
				return pv;
		}
		if (wv->cbs.on_new_window && uri && uri[0])
			wv->cbs.on_new_window(wv->cb_ctx, uri);
	}
	return NULL;
}

static int
sig_button_press (void *widget, void *ev, void *data)
{
	(void) widget; (void) ev;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && !wv->destroyed)
		wv->allow_web_focus = true;
	return 0;
}

static int
sig_focus_in (void *widget, void *ev, void *data)
{
	(void) widget; (void) ev;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return 0;
	if (!wv->allow_web_focus) {
		if (!wv->restoring_focus) {
			wv->restoring_focus = true;
			lx_restore_emacs_focus(wv);
			wv->restoring_focus = false;
		}
		return 0;
	}
	if (!wv->last_focused) {
		wv->last_focused = true;
		if (wv->cbs.on_focus_changed)
			wv->cbs.on_focus_changed(wv->cb_ctx, true);
	}
	return 0;
}

static int
sig_focus_out (void *widget, void *ev, void *data)
{
	(void) widget; (void) ev;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return 0;
	wv->allow_web_focus = false;
	if (wv->last_focused) {
		wv->last_focused = false;
		if (wv->cbs.on_focus_changed)
			wv->cbs.on_focus_changed(wv->cb_ctx, false);
	}
	return 0;
}

static int
sig_key_press (void *widget, void *raw_ev, void *data)
{
	(void) widget;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	egfx_gdk_event_key_t *ev = (egfx_gdk_event_key_t *) raw_ev;
	if (!wv || wv->destroyed || !ev || ev->is_modifier)
		return 0;
	uint32_t mods = ev->state & (EGFX_GDK_CONTROL_MASK | EGFX_GDK_MOD1_MASK);
	bool has_shift = (ev->state & EGFX_GDK_SHIFT_MASK) != 0;
	if (ev->keyval == EGFX_GDK_KEY_F12 && mods == 0 && !has_shift) {
		egfx_wv_open_devtools(wv, false);
		return 1;
	}
	if (mods == EGFX_GDK_CONTROL_MASK && has_shift
	    && (ev->keyval == 'i' || ev->keyval == 'I')) {
		egfx_wv_open_devtools(wv, false);
		return 1;
	}
	if (ev->keyval == EGFX_GDK_KEY_ESCAPE && mods == 0) {
		wv->allow_web_focus = false;
		egfx_wv_eval_js(wv, 0, egfx_wv_escape_active_js(true));
		lx_restore_emacs_focus(wv);
		return 1;
	}
	if ((mods == EGFX_GDK_CONTROL_MASK) && (ev->keyval == 'g' || ev->keyval == 'G')) {
		wv->allow_web_focus = false;
		egfx_wv_eval_js(wv, 0, egfx_wv_escape_active_js(false));
		lx_restore_emacs_focus(wv);
		return 1;
	}
	bool forward = false;
	if (mods == EGFX_GDK_MOD1_MASK) {
		if (ev->keyval != EGFX_GDK_KEY_F4
		    && ev->keyval != EGFX_GDK_KEY_TAB
		    && ev->keyval != EGFX_GDK_KEY_SPACE
		    && ev->keyval != EGFX_GDK_KEY_ESCAPE
		    && ev->keyval != EGFX_GDK_KEY_RETURN)
			forward = true;
	} else if (mods == EGFX_GDK_CONTROL_MASK) {
		uint32_t k = ev->keyval;
		if (k >= 'A' && k <= 'Z')
			k = k - 'A' + 'a';
		if (k != 'c' && k != 'v' && k != 'x' && k != 'a' && k != 'z' && k != 'y')
			forward = true;
	}
	if (forward && g_wk.gtk_widget_event && wv->gtk_box) {
		void *par = lx_find_emacs_ancestor(wv);
		if (par) {
			wv->allow_web_focus = false;
			lx_restore_emacs_focus(wv);
			g_wk.gtk_widget_event(par, raw_ev);
			return 1;
		}
	}
	return 0;
}

static int
lx_idle_close_inspector (void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (lx_wv_is_live(wv) && !wv->destroyed && wv->inspector)
		egfx_wv_open_devtools(wv, false);
	return 0; /* G_SOURCE_REMOVE */
}

static int
sig_inspector_key_press (void *widget, void *raw_ev, void *data)
{
	(void) widget;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	egfx_gdk_event_key_t *ev = (egfx_gdk_event_key_t *) raw_ev;
	if (!wv || wv->destroyed || !ev || ev->is_modifier)
		return 0;
	uint32_t mods = ev->state & (EGFX_GDK_CONTROL_MASK | EGFX_GDK_MOD1_MASK);
	bool has_shift = (ev->state & EGFX_GDK_SHIFT_MASK) != 0;
	if ((ev->keyval == EGFX_GDK_KEY_F12 && mods == 0 && !has_shift)
	    || (mods == EGFX_GDK_CONTROL_MASK && has_shift
	        && (ev->keyval == 'i' || ev->keyval == 'I'))) {
		/* Defer closing out of the inspector WebView's own key-press emission. */
		if (g_wk.g_idle_add)
			g_wk.g_idle_add(lx_idle_close_inspector, wv);
		else if (g_wk.g_timeout_add)
			g_wk.g_timeout_add(0, lx_idle_close_inspector, wv);
		else
			egfx_wv_open_devtools(wv, false);
		return 1;
	}
	if (!wv->inspector_attached)
		return 0;
	/* Inside a docked inspector, Ctrl+g returns focus to Emacs (leaving Esc
	   available for Web Inspector's built-in split console drawer). */
	if (mods == EGFX_GDK_CONTROL_MASK && (ev->keyval == 'g' || ev->keyval == 'G')) {
		lx_restore_emacs_focus(wv);
		return 1;
	}
	bool emacs_chord =
		(mods == EGFX_GDK_CONTROL_MASK
		 && (ev->keyval == 'x' || ev->keyval == 'X' || ev->keyval == EGFX_GDK_KEY_TAB))
		|| (mods == EGFX_GDK_MOD1_MASK
		    && (ev->keyval == 'x' || ev->keyval == 'X'));
	if (emacs_chord && g_wk.gtk_widget_event && wv->gtk_box) {
		void *par = lx_find_emacs_ancestor(wv);
		if (par) {
			lx_restore_emacs_focus(wv);
			g_wk.gtk_widget_event(par, raw_ev);
			return 1;
		}
	}
	return 0;
}

static void
sig_inspector_view_destroy (void *widget, void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && wv->inspector_view == widget)
		wv->inspector_view = NULL;
}

static void
lx_inspector_unbind_view (egfx_wv_t *wv)
{
	if (!wv || !wv->inspector_view)
		return;
	void *iv = wv->inspector_view;
	wv->inspector_view = NULL;
	g_wk.g_signal_handlers_disconnect_matched(
		iv, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
}

static void
lx_inspector_bind_view (egfx_wv_t *wv, void *insp)
{
	if (!wv || wv->destroyed || !insp || !g_wk.wk_inspector_get_web_view)
		return;
	void *iv = g_wk.wk_inspector_get_web_view(insp);
	if (iv == wv->inspector_view)
		return;
	lx_inspector_unbind_view(wv);
	if (iv) {
		wv->inspector_view = iv;
		g_wk.g_signal_connect_data(iv, "key-press-event",
		                           (void *) sig_inspector_key_press, wv, NULL, 0);
		g_wk.g_signal_connect_data(iv, "destroy",
		                           (void *) sig_inspector_view_destroy, wv, NULL, 0);
	}
}

static int
lx_idle_detach_inspector (void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (lx_wv_is_live(wv) && !wv->destroyed && wv->inspector
	    && wv->inspector_open && g_wk.wk_inspector_detach) {
		bool attached = g_wk.wk_inspector_is_attached
			? (g_wk.wk_inspector_is_attached(wv->inspector) != 0)
			: wv->inspector_attached;
		if (attached)
			g_wk.wk_inspector_detach(wv->inspector);
	}
	return 0; /* G_SOURCE_REMOVE */
}

static int
sig_inspector_attach (void *insp, void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return 0;
	wv->inspector_open = true;
	wv->inspector_attached = true;
	lx_inspector_bind_view(wv, insp);
	if (wv->inspector_pending_detach) {
		wv->inspector_pending_detach = false;
		if (g_wk.g_idle_add)
			g_wk.g_idle_add(lx_idle_detach_inspector, wv);
		else if (g_wk.g_timeout_add)
			g_wk.g_timeout_add(10, lx_idle_detach_inspector, wv);
	}
	return 0; /* Let WebKitGTK run its default inline docked container. */
}

static int
sig_inspector_detach (void *insp, void *data)
{
	(void) insp;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return 0;
	if (wv->inspector_view && g_wk.gtk_widget_has_focus(wv->inspector_view))
		lx_restore_emacs_focus(wv);
	wv->inspector_attached = false;
	return 0;
}

static int
sig_inspector_open_window (void *insp, void *data)
{
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return 0;
	wv->inspector_open = true;
	wv->inspector_attached = false;
	wv->inspector_pending_detach = false;
	lx_inspector_bind_view(wv, insp);
	return 0; /* Let WebKitGTK open its native standalone inspector window. */
}

static void
sig_inspector_closed (void *insp, void *data)
{
	(void) insp;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return;
	if (wv->inspector_attached && wv->inspector_view
	    && g_wk.gtk_widget_has_focus(wv->inspector_view))
		lx_restore_emacs_focus(wv);
	lx_inspector_unbind_view(wv);
	wv->inspector_open = false;
	wv->inspector_attached = false;
	wv->inspector_pending_detach = false;
}

static void *
lx_ensure_inspector (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !g_wk.wk_view_get_inspector)
		return NULL;
	if (!wv->inspector) {
		void *insp = g_wk.wk_view_get_inspector(wv->webview);
		if (!insp)
			return NULL;
		wv->inspector = insp;
		g_wk.g_signal_connect_data(insp, "attach",
		                           (void *) sig_inspector_attach, wv, NULL, 0);
		g_wk.g_signal_connect_data(insp, "detach",
		                           (void *) sig_inspector_detach, wv, NULL, 0);
		g_wk.g_signal_connect_data(insp, "open-window",
		                           (void *) sig_inspector_open_window, wv, NULL, 0);
		g_wk.g_signal_connect_data(insp, "closed",
		                           (void *) sig_inspector_closed, wv, NULL, 0);
	}
	return wv->inspector;
}

static void
sig_found_text (void *fc, unsigned int match_count, void *data)
{
	(void) fc;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && !wv->destroyed && wv->cbs.on_find_result)
		wv->cbs.on_find_result(wv->cb_ctx, true, (int) match_count, 0);
}

static void
sig_failed_find (void *fc, void *data)
{
	(void) fc;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (wv && !wv->destroyed && wv->cbs.on_find_result)
		wv->cbs.on_find_result(wv->cb_ctx, false, 0, 0);
}

static void
lx_apply_proxy_to_mgr (void *mgr, const char *proxy)
{
	if (!mgr || !proxy || !proxy[0] || !g_wk.wk_data_mgr_set_proxy)
		return;
	if (strcmp(proxy, "direct") == 0) {
		g_wk.wk_data_mgr_set_proxy(mgr, EGFX_WK_PROXY_NO_PROXY, NULL);
	} else if (g_wk.wk_proxy_settings_new && g_wk.wk_proxy_settings_free) {
		char norm_buf[512];
		const char *eff = proxy;
		if (strncmp(proxy, "socks5h://", 10) == 0) {
			snprintf(norm_buf, sizeof norm_buf, "socks5://%s", proxy + 10);
			eff = norm_buf;
		}
		void *ps = g_wk.wk_proxy_settings_new(eff, NULL);
		if (ps) {
			g_wk.wk_data_mgr_set_proxy(mgr, EGFX_WK_PROXY_CUSTOM, ps);
			g_wk.wk_proxy_settings_free(ps);
		}
	}
}

static void *
lx_get_or_create_context (const char *profile_dir, const char *proxy, bool ephemeral, bool *out_owned)
{
	*out_owned = false;
	if (ephemeral) {
		void *ctx = NULL;
		if (g_wk.wk_data_mgr_new_ephemeral && g_wk.wk_ctx_new_with_mgr) {
			void *mgr = g_wk.wk_data_mgr_new_ephemeral();
			if (mgr) {
				lx_apply_proxy_to_mgr(mgr, proxy);
				ctx = g_wk.wk_ctx_new_with_mgr(mgr);
				g_wk.g_object_unref(mgr);
			}
		} else if (g_wk.wk_ctx_new_ephemeral) {
			ctx = g_wk.wk_ctx_new_ephemeral();
			if (ctx && proxy && proxy[0] && g_wk.wk_ctx_get_mgr)
				lx_apply_proxy_to_mgr(g_wk.wk_ctx_get_mgr(ctx), proxy);
		}
		if (ctx) {
			g_wk.g_signal_connect_data(ctx, "download-started",
			                           (void *) sig_ctx_download_started, NULL, NULL, 0);
			*out_owned = true;
			return ctx;
		}
	}
	if (profile_dir && profile_dir[0]
	    && g_wk.wk_data_mgr_new && g_wk.wk_ctx_new_with_mgr) {
		char key[1536];
		snprintf(key, sizeof key, "%s\n%s", profile_dir, (proxy && proxy[0]) ? proxy : "");
		for (int i = 0; i < g_ctx_cache_count; i++) {
			if (strcmp(g_ctx_cache[i].key, key) == 0)
				return g_ctx_cache[i].ctx;
		}

		char data_dir[1100], cache_dir[1100], cookie_path[1100];
		snprintf(data_dir, sizeof data_dir, "%s/data", profile_dir);
		snprintf(cache_dir, sizeof cache_dir, "%s/cache", profile_dir);
		snprintf(cookie_path, sizeof cookie_path, "%s/cookies.sqlite", profile_dir);
		if (g_wk.g_mkdir_with_parents) {
			g_wk.g_mkdir_with_parents(data_dir, 0700);
			g_wk.g_mkdir_with_parents(cache_dir, 0700);
		}
		void *mgr = g_wk.wk_data_mgr_new(
			"base-data-directory", data_dir,
			"base-cache-directory", cache_dir,
			(char *) NULL);
		if (mgr) {
			lx_apply_proxy_to_mgr(mgr, proxy);
			void *ctx = g_wk.wk_ctx_new_with_mgr(mgr);
			g_wk.g_object_unref(mgr);
			if (ctx) {
				if (g_wk.wk_ctx_get_cookie_mgr && g_wk.wk_cookie_set_storage) {
					void *cm = g_wk.wk_ctx_get_cookie_mgr(ctx);
					if (cm)
						g_wk.wk_cookie_set_storage(cm, cookie_path, EGFX_WK_COOKIE_SQLITE);
				}
				g_wk.g_signal_connect_data(ctx, "download-started",
				                           (void *) sig_ctx_download_started, NULL, NULL, 0);
				if (g_ctx_cache_count < LX_MAX_CTX_CACHE) {
					snprintf(g_ctx_cache[g_ctx_cache_count].key,
					         sizeof g_ctx_cache[g_ctx_cache_count].key, "%s", key);
					g_ctx_cache[g_ctx_cache_count].ctx = ctx;
					g_ctx_cache_count++;
				}
				return ctx;
			}
		}
	}
	void *def = g_wk.wk_ctx_get_default ? g_wk.wk_ctx_get_default() : NULL;
	if (def && !g_default_ctx_dl_connected) {
		g_wk.g_signal_connect_data(def, "download-started",
		                           (void *) sig_ctx_download_started, NULL, NULL, 0);
		g_default_ctx_dl_connected = true;
	}
	return def;
}

/* -------------------------------------------------------------------------
   Public C backend implementation
   ------------------------------------------------------------------------- */

bool
egfx_wv_backend_available (void)
{
	return wk_ensure_loaded();
}

const char *
egfx_wv_backend_name (void)
{
	return wk_ensure_loaded() ? "webkitgtk" : "unsupported";
}

const char *
egfx_wv_capabilities (void)
{
	return wk_ensure_loaded()
		? "web-message,downloads,file-chooser,load-error,auth,permission,js-dialog,audio,mute,counted-find,ephemeral,content-blocker,clear-data,clear-site-data,cookies,get-cookies,export-cookies,delete-profile-store,user-agent,proxy,user-scripts,color-scheme,print,pdf,screenshot,devtools"
		: "";
}

egfx_wv_t *
egfx_wv_create (const egfx_raw_window_handle_t *raw,
                const egfx_wv_config_t *cfg_in,
                const egfx_wv_callbacks_t *cbs,
                void *cb_ctx)
{
	if (!raw || raw->platform != EGFX_PLATFORM_GTK || !raw->handle.gtk.gtk_widget)
		return NULL;
	if (!wk_ensure_loaded())
		return NULL;
	lx_configure_x11_webkit_env();

	egfx_wv_t *wv = calloc(1, sizeof *wv);
	if (!wv)
		return NULL;
	if (cbs)
		wv->cbs = *cbs;
	wv->cb_ctx = cb_ctx;
	wv->gtk_box = raw->handle.gtk.gtk_widget;
	if (cfg_in && cfg_in->download_dir && cfg_in->download_dir[0])
		wv->download_dir = egfx_strdup_safe(cfg_in->download_dir);
	if (cfg_in) {
		wv->emacs_file_chooser = cfg_in->emacs_file_chooser;
		wv->ephemeral = cfg_in->ephemeral;
	}

	const char *profile_dir = (cfg_in && cfg_in->profile_dir) ? cfg_in->profile_dir : NULL;
	const char *proxy = (cfg_in && cfg_in->proxy) ? cfg_in->proxy : NULL;
	if (profile_dir && profile_dir[0])
		wv->profile_dir = egfx_strdup_safe(profile_dir);
	bool owned_ctx = false;
	void *ctx = lx_get_or_create_context(profile_dir, proxy, wv->ephemeral, &owned_ctx);
	wv->ctx = ctx;
	if (owned_ctx)
		wv->ephemeral_ctx = ctx;

	egfx_wv_scheme_policy_init(&wv->scheme_policy);
	if (cfg_in) {
		const char *def = (cfg_in->color_scheme_default && cfg_in->color_scheme_default[0])
			? cfg_in->color_scheme_default : cfg_in->color_scheme;
		egfx_wv_scheme_policy_set(&wv->scheme_policy, def, cfg_in->color_scheme_overrides);
	}
	/* Apply GTK dark preference and container background BEFORE spawning
	   WebKitWebView/WebProcess so cold first-open initializes with the right
	   `prefers-color-scheme' and never flashes a light GTK container box. */
	if (cfg_in && cfg_in->color_scheme && cfg_in->color_scheme[0]) {
		snprintf(wv->color_scheme, sizeof wv->color_scheme, "%s", cfg_in->color_scheme);
		lx_set_gtk_prefer_dark(cfg_in->color_scheme);
		lx_set_box_bg(wv, cfg_in->color_scheme);
	}

	wv->webview = (ctx && g_wk.wk_view_new_with_ctx)
		? g_wk.wk_view_new_with_ctx(ctx)
		: g_wk.wk_view_new();
	if (!wv->webview) {
		egfx_wv_scheme_policy_free(&wv->scheme_policy);
		if (wv->box_css_provider)
			g_wk.g_object_unref(wv->box_css_provider);
		if (wv->ephemeral_ctx)
			g_wk.g_object_unref(wv->ephemeral_ctx);
		free(wv->profile_dir);
		free(wv->download_dir);
		free(wv);
		return NULL;
	}
	if (g_wk.wk_view_get_settings) {
		void *st = g_wk.wk_view_get_settings(wv->webview);
		if (st) {
			if (g_wk.wk_settings_set_dev_extras)
				g_wk.wk_settings_set_dev_extras(st, 1);
			if (cfg_in && cfg_in->user_agent && cfg_in->user_agent[0]
			    && g_wk.wk_settings_set_ua)
				g_wk.wk_settings_set_ua(st, cfg_in->user_agent);
		}
	}
	if (cfg_in && cfg_in->color_scheme && cfg_in->color_scheme[0])
		egfx_wv_set_color_scheme(wv, cfg_in->color_scheme);

	/* Link into active instance list for download routing. */
	wv->next_live = g_live_wvs;
	g_live_wvs = wv;

	/* Inject shared document-start JS bridge and register message handler. */
	if (g_wk.wk_get_ucm && g_wk.wk_ucm_reg_handler) {
		wv->ucm = g_wk.wk_get_ucm(wv->webview);
		if (wv->ucm) {
			g_wk.wk_ucm_reg_handler(wv->ucm, "egfx");
			g_wk.g_signal_connect_data(wv->ucm, "script-message-received::egfx",
			                           (void *) sig_script_message, wv, NULL, 0);
			if (g_wk.wk_user_script_new && g_wk.wk_ucm_add_script) {
				size_t full_len = 0;
				char *full = egfx_wv_build_bootstrap_js(&full_len);
				if (full) {
					const char *pre = (g_wk.wk_view_new_with_related_view && g_wk.gtk_window_new)
						? "window.__egfxHasDocPip=true;window.__egfxTrackCaret=true;\n"
						: "window.__egfxTrackCaret=true;\n";
					size_t plen = strlen(pre);
					char *comb = malloc(plen + full_len + 1);
					const char *src = full;
					if (comb) {
						memcpy(comb, pre, plen);
						memcpy(comb + plen, full, full_len + 1);
						src = comb;
					}
					void *us = g_wk.wk_user_script_new(
						src, EGFX_WK_INJECT_TOP_FRAME,
						EGFX_WK_INJECT_AT_START, NULL, NULL);
					free(comb);
					free(full);
					if (us) {
						g_wk.wk_ucm_add_script(wv->ucm, us);
						wv->bootstrap_script = us;
					}
				}
			}
		}
	}

	g_wk.gtk_widget_set_can_focus(wv->webview, 1);
	g_wk.gtk_box_pack_start(wv->gtk_box, wv->webview, 1, 1, 0);
	g_wk.gtk_widget_show(wv->webview);

	g_wk.g_signal_connect_data(wv->webview, "notify::title",
	                           (void *) sig_notify_title, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "notify::uri",
	                           (void *) sig_notify_nav, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "notify::is-loading",
	                           (void *) sig_notify_nav, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "notify::estimated-load-progress",
	                           (void *) sig_notify_nav, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "notify::is-playing-audio",
	                           (void *) sig_notify_audio, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "notify::is-muted",
	                           (void *) sig_notify_audio, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "create",
	                           (void *) sig_create_new_window, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "load-changed",
	                           (void *) sig_load_changed, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "decide-policy",
	                           (void *) sig_decide_policy, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "load-failed",
	                           (void *) sig_load_failed, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "load-failed-with-tls-errors",
	                           (void *) sig_load_failed_tls, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "web-process-terminated",
	                           (void *) sig_process_terminated, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "run-file-chooser",
	                           (void *) sig_run_file_chooser, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "permission-request",
	                           (void *) sig_permission_request, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "authenticate",
	                           (void *) sig_authenticate, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "script-dialog",
	                           (void *) sig_script_dialog, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "button-press-event",
	                           (void *) sig_button_press, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "focus-in-event",
	                           (void *) sig_focus_in, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "focus-out-event",
	                           (void *) sig_focus_out, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "key-press-event",
	                           (void *) sig_key_press, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "map",
	                           (void *) sig_webview_map, wv, NULL, 0);
	g_wk.g_signal_connect_data(wv->webview, "realize",
	                           (void *) sig_webview_realize, wv, NULL, EGFX_G_CONNECT_AFTER);
	g_wk.g_signal_connect_data(wv->webview, "unrealize",
	                           (void *) sig_webview_unrealize, wv, NULL, 0);
	lx_im_attach(wv);

	if (g_wk.wk_get_find_ctrl) {
		wv->find_ctrl = g_wk.wk_get_find_ctrl(wv->webview);
		if (wv->find_ctrl) {
			g_wk.g_signal_connect_data(wv->find_ctrl, "found-text",
			                           (void *) sig_found_text, wv, NULL, 0);
			g_wk.g_signal_connect_data(wv->find_ctrl, "failed-to-find-text",
			                           (void *) sig_failed_find, wv, NULL, 0);
		}
	}
	lx_ensure_inspector(wv);
	return wv;
}

void
egfx_wv_resize (egfx_wv_t *wv, int phys_w, int phys_h, double scale)
{
	(void) wv; (void) phys_w; (void) phys_h; (void) scale;
}

void
egfx_wv_destroy (egfx_wv_t *wv)
{
	if (!wv)
		return;
	wv->destroyed = true;
	lx_doc_pip_close_now(wv);
	lx_popups_close_all(wv);

	/* Unlink from active list. */
	egfx_wv_t **lp = &g_live_wvs;
	while (*lp) {
		if (*lp == wv) {
			*lp = wv->next_live;
			break;
		}
		lp = &(*lp)->next_live;
	}

	while (wv->pending) {
		lx_pending_t *p = wv->pending;
		wv->pending = p->next;
		lx_pending_cancel_and_free(p);
	}
	while (wv->downloads) {
		lx_download_t *d = wv->downloads;
		if (d->dl && g_wk.wk_dl_cancel)
			g_wk.wk_dl_cancel(d->dl);
		lx_dl_remove_and_free(d);
	}
	if (wv->ucm) {
		g_wk.g_signal_handlers_disconnect_matched(
			wv->ucm, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
		if (g_wk.wk_ucm_remove_all_scripts)
			g_wk.wk_ucm_remove_all_scripts(wv->ucm);
		if (g_wk.wk_ucm_remove_all_filters)
			g_wk.wk_ucm_remove_all_filters(wv->ucm);
		if (g_wk.wk_ucm_unreg_handler)
			g_wk.wk_ucm_unreg_handler(wv->ucm, "egfx");
		wv->ucm = NULL;
	}
	if (wv->bootstrap_script) {
		if (g_wk.wk_user_script_unref)
			g_wk.wk_user_script_unref(wv->bootstrap_script);
		wv->bootstrap_script = NULL;
	}
	if (wv->filter_store) {
		g_wk.g_object_unref(wv->filter_store);
		wv->filter_store = NULL;
	}
	if (wv->inspector_view) {
		if (wv->inspector_attached && g_wk.gtk_widget_has_focus(wv->inspector_view))
			lx_restore_emacs_focus(wv);
		lx_inspector_unbind_view(wv);
	}
	if (wv->inspector) {
		g_wk.g_signal_handlers_disconnect_matched(
			wv->inspector, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
		bool insp_open = wv->inspector_open
			|| (g_wk.wk_inspector_get_web_view
			    && g_wk.wk_inspector_get_web_view(wv->inspector) != NULL);
		if (insp_open && g_wk.wk_inspector_close)
			g_wk.wk_inspector_close(wv->inspector);
		wv->inspector = NULL;
		wv->inspector_open = false;
		wv->inspector_attached = false;
		wv->inspector_pending_detach = false;
	}
	if (wv->find_ctrl) {
		g_wk.g_signal_handlers_disconnect_matched(
			wv->find_ctrl, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
		wv->find_ctrl = NULL;
	}
	if (wv->webview) {
		if (g_wk.gtk_widget_has_focus(wv->webview))
			lx_restore_emacs_focus(wv);
		lx_im_detach(wv);
		g_wk.g_signal_handlers_disconnect_matched(
			wv->webview, EGFX_G_SIGNAL_MATCH_DATA, 0, 0, NULL, NULL, wv);
		g_wk.wk_stop_loading(wv->webview);
		g_wk.gtk_widget_destroy(wv->webview);
		wv->webview = NULL;
	}
	if (wv->box_css_provider) {
		g_wk.g_object_unref(wv->box_css_provider);
		wv->box_css_provider = NULL;
	}
	if (wv->ephemeral_ctx) {
		g_wk.g_object_unref(wv->ephemeral_ctx);
		wv->ephemeral_ctx = NULL;
	}
	egfx_wv_scheme_policy_free(&wv->scheme_policy);
	free(wv->profile_dir);
	free(wv->last_find);
	free(wv->download_dir);
	free(wv->last_nav_url);
	free(wv);
}

bool
egfx_wv_load_url (egfx_wv_t *wv, const char *url)
{
	if (!wv || wv->destroyed || !wv->webview || !url || !url[0])
		return false;
	const char *resolved = egfx_wv_scheme_policy_resolve(&wv->scheme_policy, url);
	if (strcmp(wv->color_scheme, resolved) != 0)
		egfx_wv_set_color_scheme(wv, resolved);
	g_wk.wk_load_uri(wv->webview, url);
	return true;
}

bool
egfx_wv_load_html (egfx_wv_t *wv, const char *html, const char *base_url)
{
	if (!wv || wv->destroyed || !wv->webview || !html)
		return false;
	g_wk.wk_load_html(wv->webview, html, base_url);
	return true;
}

bool egfx_wv_go_back (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !g_wk.wk_can_go_back(wv->webview))
		return false;
	g_wk.wk_go_back(wv->webview);
	return true;
}

bool egfx_wv_go_forward (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview || !g_wk.wk_can_go_forward(wv->webview))
		return false;
	g_wk.wk_go_forward(wv->webview);
	return true;
}

bool egfx_wv_reload (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	g_wk.wk_reload(wv->webview);
	return true;
}

bool egfx_wv_reload_bypass_cache (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	if (g_wk.wk_reload_bypass_cache)
		g_wk.wk_reload_bypass_cache(wv->webview);
	else
		g_wk.wk_reload(wv->webview);
	return true;
}

bool egfx_wv_stop (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	g_wk.wk_stop_loading(wv->webview);
	return true;
}

/* Native wheel injection is macOS-only; callers fall back to JavaScript.  */
bool egfx_wv_scroll_wheel (egfx_wv_t *wv, double dx, double dy, bool page,
                           double x, double y)
{
	(void) wv; (void) dx; (void) dy; (void) page; (void) x; (void) y;
	return false;
}

bool egfx_wv_set_zoom (egfx_wv_t *wv, double zoom)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	if (zoom < 0.25) zoom = 0.25;
	if (zoom > 5.0)  zoom = 5.0;
	g_wk.wk_set_zoom(wv->webview, zoom);
	if (wv->dom_caret_valid)
		egfx_wv_eval_js(wv, 0, "if(window.__egfxBridge&&window.__egfxBridge.syncCaret)window.__egfxBridge.syncCaret();");
	return true;
}

static char *
lx_jsc_val_to_str (void *val)
{
	if (!val)
		return NULL;
	if ((g_wk.jsc_value_is_null && g_wk.jsc_value_is_null(val))
	    || (g_wk.jsc_value_is_undefined && g_wk.jsc_value_is_undefined(val)))
		return NULL;
	if (g_wk.jsc_value_to_json
	    && ((g_wk.jsc_value_is_array && g_wk.jsc_value_is_array(val))
	        || (g_wk.jsc_value_is_object && g_wk.jsc_value_is_object(val)))) {
		char *j = g_wk.jsc_value_to_json(val, 0);
		if (j)
			return j;
	}
	return g_wk.jsc_value_to_string ? g_wk.jsc_value_to_string(val) : NULL;
}

static void
on_eval_js_done (void *source, void *res, void *user_data)
{
	egfx_js_req_t *req = (egfx_js_req_t *) user_data;
	if (!req)
		return;
	egfx_wv_t *wv = req->wv;
	int64_t req_id = req->req_id;
	free(req);

	egfx_gerror_t *err = NULL;
	void *jsc_val = g_wk.wk_eval_js_finish(source, res, &err);
	if (err) {
		if (lx_wv_is_live(wv) && !wv->destroyed && req_id > 0 && wv->cbs.on_js_result)
			wv->cbs.on_js_result(wv->cb_ctx, req_id, false,
			                     err->message ? err->message : "JavaScript error");
		g_wk.g_error_free(err);
		return;
	}
	char *str = lx_jsc_val_to_str(jsc_val);
	if (lx_wv_is_live(wv) && !wv->destroyed && req_id > 0 && wv->cbs.on_js_result)
		wv->cbs.on_js_result(wv->cb_ctx, req_id, true, str ? str : "");
	if (str)
		g_wk.g_free(str);
	if (jsc_val)
		g_wk.g_object_unref(jsc_val);
}

static void
on_run_js_done (void *source, void *res, void *user_data)
{
	egfx_js_req_t *req = (egfx_js_req_t *) user_data;
	if (!req)
		return;
	egfx_wv_t *wv = req->wv;
	int64_t req_id = req->req_id;
	free(req);

	egfx_gerror_t *err = NULL;
	void *js_res = g_wk.wk_run_js_finish(source, res, &err);
	if (err) {
		if (lx_wv_is_live(wv) && !wv->destroyed && req_id > 0 && wv->cbs.on_js_result)
			wv->cbs.on_js_result(wv->cb_ctx, req_id, false,
			                     err->message ? err->message : "JavaScript error");
		g_wk.g_error_free(err);
		return;
	}
	char *str = NULL;
	if (js_res && g_wk.wk_js_res_get_val) {
		void *val = g_wk.wk_js_res_get_val(js_res);
		str = lx_jsc_val_to_str(val);
	}
	if (lx_wv_is_live(wv) && !wv->destroyed && req_id > 0 && wv->cbs.on_js_result)
		wv->cbs.on_js_result(wv->cb_ctx, req_id, true, str ? str : "");
	if (str)
		g_wk.g_free(str);
	if (js_res && g_wk.wk_js_res_unref)
		g_wk.wk_js_res_unref(js_res);
}

bool
egfx_wv_eval_js (egfx_wv_t *wv, int64_t req_id, const char *script)
{
	if (!wv || wv->destroyed || !wv->webview || !script)
		return false;
	egfx_js_req_t *req = calloc(1, sizeof *req);
	if (!req)
		return false;
	req->wv = wv;
	req->req_id = req_id;
	if (g_wk.wk_eval_js && g_wk.wk_eval_js_finish) {
		g_wk.wk_eval_js(wv->webview, script, -1, NULL, NULL, NULL, on_eval_js_done, req);
		return true;
	}
	if (g_wk.wk_run_js && g_wk.wk_run_js_finish) {
		g_wk.wk_run_js(wv->webview, script, NULL, on_run_js_done, req);
		return true;
	}
	free(req);
	return false;
}

bool
egfx_wv_find (egfx_wv_t *wv, const char *query, bool backward, bool case_sensitive)
{
	if (!wv || wv->destroyed || !wv->webview || !query)
		return false;
	if (!query[0])
		return egfx_wv_find_clear(wv);
	if (wv->ucm && (g_wk.wk_eval_js || g_wk.wk_run_js)) {
		char *js = egfx_wv_build_find_js(query, backward, case_sensitive);
		if (js) {
			bool ok = egfx_wv_eval_js(wv, 0, js);
			free(js);
			if (ok)
				return true;
		}
	}
	if (!wv->find_ctrl || !g_wk.wk_find_search)
		return false;
	if (wv->last_find && strcmp(wv->last_find, query) == 0) {
		if (backward && g_wk.wk_find_prev) {
			g_wk.wk_find_prev(wv->find_ctrl);
			return true;
		}
		if (!backward && g_wk.wk_find_next) {
			g_wk.wk_find_next(wv->find_ctrl);
			return true;
		}
	}
	free(wv->last_find);
	wv->last_find = egfx_strdup_safe(query);
	uint32_t opts = EGFX_WK_FIND_WRAP;
	if (!case_sensitive) opts |= EGFX_WK_FIND_CASE_INSENS;
	if (backward)        opts |= EGFX_WK_FIND_BACKWARDS;
	g_wk.wk_find_search(wv->find_ctrl, query, opts, 1000u);
	return true;
}

bool
egfx_wv_find_clear (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed)
		return false;
	if (wv->ucm)
		egfx_wv_eval_js(wv, 0, egfx_wv_find_clear_js());
	if (wv->find_ctrl && g_wk.wk_find_finish) {
		free(wv->last_find);
		wv->last_find = NULL;
		g_wk.wk_find_finish(wv->find_ctrl);
	}
	return true;
}

bool
egfx_wv_focus (egfx_wv_t *wv, bool focus_web)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	wv->allow_web_focus = focus_web;
	if (focus_web)
		g_wk.gtk_widget_grab_focus(wv->webview);
	else
		lx_restore_emacs_focus(wv);
	return true;
}

bool
egfx_wv_is_focused (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	return g_wk.gtk_widget_has_focus(wv->webview) != 0;
}

char *
egfx_wv_copy_url (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return egfx_strdup_safe("");
	return egfx_strdup_safe(g_wk.wk_get_uri(wv->webview));
}

char *
egfx_wv_copy_title (egfx_wv_t *wv)
{
	if (!wv || wv->destroyed || !wv->webview)
		return egfx_strdup_safe("");
	return egfx_strdup_safe(g_wk.wk_get_title(wv->webview));
}

bool
egfx_wv_download_cancel (egfx_wv_t *wv, int64_t dl_id)
{
	if (!wv || wv->destroyed || !g_wk.wk_dl_cancel)
		return false;
	for (lx_download_t *d = wv->downloads; d; d = d->next) {
		if (d->id == dl_id && d->dl) {
			d->canceled = true;
			g_wk.wk_dl_cancel(d->dl);
			return true;
		}
	}
	return false;
}

bool
egfx_wv_file_chooser_respond (egfx_wv_t *wv, int64_t req_id,
                              bool ok, const char *const *paths, size_t npaths)
{
	if (!wv || wv->destroyed)
		return false;
	lx_pending_t *p = lx_pending_take(wv, req_id, LX_PEND_FILE);
	if (!p)
		return false;
	if (ok && paths && npaths > 0 && g_wk.wk_fc_select_files) {
		const char **arr = calloc(npaths + 1, sizeof *arr);
		if (arr) {
			for (size_t i = 0; i < npaths; i++)
				arr[i] = paths[i];
			arr[npaths] = NULL;
			g_wk.wk_fc_select_files(p->obj, arr);
			free(arr);
		} else if (g_wk.wk_fc_cancel) {
			g_wk.wk_fc_cancel(p->obj);
		}
	} else if (g_wk.wk_fc_cancel) {
		g_wk.wk_fc_cancel(p->obj);
	}
	g_wk.g_object_unref(p->obj);
	free(p);
	return true;
}

bool
egfx_wv_permission_respond (egfx_wv_t *wv, int64_t req_id, bool allow)
{
	if (!wv || wv->destroyed)
		return false;
	lx_pending_t *p = lx_pending_take(wv, req_id, LX_PEND_PERM);
	if (!p)
		return false;
	if (allow && g_wk.wk_perm_allow)
		g_wk.wk_perm_allow(p->obj);
	else if (g_wk.wk_perm_deny)
		g_wk.wk_perm_deny(p->obj);
	g_wk.g_object_unref(p->obj);
	free(p);
	return true;
}

bool
egfx_wv_auth_respond (egfx_wv_t *wv, int64_t req_id,
                      bool ok, const char *user, const char *pass)
{
	if (!wv || wv->destroyed)
		return false;
	lx_pending_t *p = lx_pending_take(wv, req_id, LX_PEND_AUTH);
	if (!p)
		return false;
	if (ok && g_wk.wk_cred_new && g_wk.wk_auth_authenticate) {
		void *cred = g_wk.wk_cred_new(user ? user : "", pass ? pass : "", EGFX_WK_CRED_SESSION);
		if (cred) {
			g_wk.wk_auth_authenticate(p->obj, cred);
			if (g_wk.wk_cred_free)
				g_wk.wk_cred_free(cred);
		} else if (g_wk.wk_auth_cancel) {
			g_wk.wk_auth_cancel(p->obj);
		}
	} else if (g_wk.wk_auth_cancel) {
		g_wk.wk_auth_cancel(p->obj);
	}
	g_wk.g_object_unref(p->obj);
	free(p);
	return true;
}

bool
egfx_wv_dialog_respond (egfx_wv_t *wv, int64_t req_id, bool ok, const char *text)
{
	if (!wv || wv->destroyed)
		return false;
	lx_pending_t *p = lx_pending_take(wv, req_id, LX_PEND_DLG);
	if (!p)
		return false;
	if ((p->dlg_type == EGFX_WK_DLG_CONFIRM || p->dlg_type == EGFX_WK_DLG_BEFOREUNLOAD)
	    && g_wk.wk_dlg_confirm_set) {
		g_wk.wk_dlg_confirm_set(p->obj, ok ? 1 : 0);
	} else if (p->dlg_type == EGFX_WK_DLG_PROMPT && g_wk.wk_dlg_prompt_set) {
		g_wk.wk_dlg_prompt_set(p->obj, ok ? (text ? text : "") : NULL);
	}
	if (g_wk.wk_dlg_close)
		g_wk.wk_dlg_close(p->obj);
	if (g_wk.wk_dlg_unref)
		g_wk.wk_dlg_unref(p->obj);
	free(p);
	return true;
}

bool
egfx_wv_set_muted (egfx_wv_t *wv, bool muted)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	wv->muted = muted;
	if (g_wk.wk_set_muted)
		g_wk.wk_set_muted(wv->webview, muted ? 1 : 0);
	else
		egfx_wv_eval_js(wv, 0, egfx_wv_set_muted_js(muted));
	if (wv->cbs.on_audio_changed)
		wv->cbs.on_audio_changed(wv->cb_ctx, wv->playing_audio, wv->muted);
	return true;
}

bool
egfx_wv_set_user_agent (egfx_wv_t *wv, const char *ua)
{
	if (!wv || wv->destroyed || !wv->webview
	    || !g_wk.wk_view_get_settings || !g_wk.wk_settings_set_ua)
		return false;
	void *st = g_wk.wk_view_get_settings(wv->webview);
	if (!st)
		return false;
	g_wk.wk_settings_set_ua(st, (ua && ua[0]) ? ua : NULL);
	return true;
}

typedef struct {
	egfx_wv_t *wv;
	uint64_t   gen;
} lx_filter_req_t;

static void
on_lx_filter_saved (void *source, void *res, void *user_data)
{
	lx_filter_req_t *req = (lx_filter_req_t *) user_data;
	if (!req)
		return;
	egfx_wv_t *wv = req->wv;
	uint64_t gen = req->gen;
	free(req);

	egfx_gerror_t *err = NULL;
	void *filter = g_wk.wk_filter_store_save_finish
		? g_wk.wk_filter_store_save_finish(source, res, &err) : NULL;
	if (err) {
		g_wk.g_error_free(err);
		return;
	}
	if (!filter)
		return;
	bool still_live = false;
	for (egfx_wv_t *it = g_live_wvs; it; it = it->next_live) {
		if (it == wv && !it->destroyed && it->rules_gen == gen && it->ucm) {
			still_live = true;
			break;
		}
	}
	if (still_live && g_wk.wk_ucm_remove_all_filters && g_wk.wk_ucm_add_filter) {
		g_wk.wk_ucm_remove_all_filters(wv->ucm);
		g_wk.wk_ucm_add_filter(wv->ucm, filter);
	}
	if (g_wk.wk_filter_unref)
		g_wk.wk_filter_unref(filter);
}

bool
egfx_wv_set_content_rules (egfx_wv_t *wv, const char *rules_json)
{
	if (!wv || wv->destroyed || !wv->ucm)
		return false;
	uint64_t gen = ++wv->rules_gen;
	if (!rules_json || !rules_json[0]) {
		if (g_wk.wk_ucm_remove_all_filters)
			g_wk.wk_ucm_remove_all_filters(wv->ucm);
		return true;
	}
	if (!g_wk.g_bytes_new || !g_wk.g_bytes_unref
	    || !g_wk.wk_filter_store_new || !g_wk.wk_filter_store_save
	    || !g_wk.wk_filter_store_save_finish)
		return false;
	if (!wv->filter_store) {
		char fdir[1100];
		if (wv->profile_dir && wv->profile_dir[0])
			snprintf(fdir, sizeof fdir, "%s/filters", wv->profile_dir);
		else
			snprintf(fdir, sizeof fdir, "/tmp/egfx-browser-filters");
		if (g_wk.g_mkdir_with_parents)
			g_wk.g_mkdir_with_parents(fdir, 0700);
		wv->filter_store = g_wk.wk_filter_store_new(fdir);
		if (!wv->filter_store)
			return false;
	}
	lx_filter_req_t *req = calloc(1, sizeof *req);
	if (!req)
		return false;
	req->wv = wv;
	req->gen = gen;
	char ident[48];
	snprintf(ident, sizeof ident, "egfx-rules-%016llx",
	         (unsigned long long) egfx_wv_fnv1a_64(rules_json));
	void *bytes = g_wk.g_bytes_new(rules_json, strlen(rules_json));
	if (!bytes) {
		free(req);
		return false;
	}
	g_wk.wk_filter_store_save(wv->filter_store, ident, bytes, NULL,
	                          on_lx_filter_saved, req);
	g_wk.g_bytes_unref(bytes);
	return true;
}

bool
egfx_wv_clear_data (egfx_wv_t *wv, const char *types_csv, double since_epoch)
{
	if (!wv || wv->destroyed || !wv->webview || !g_wk.wk_data_mgr_clear)
		return false;
	void *mgr = NULL;
	if (g_wk.wk_view_get_mgr)
		mgr = g_wk.wk_view_get_mgr(wv->webview);
	if (!mgr && wv->ctx && g_wk.wk_ctx_get_mgr)
		mgr = g_wk.wk_ctx_get_mgr(wv->ctx);
	if (!mgr)
		return false;
	uint32_t mask = 0;
	bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
	if (want_all) {
		mask = EGFX_WK_DATA_ALL;
	} else {
		if (strstr(types_csv, "cookies") != NULL)
			mask |= EGFX_WK_DATA_COOKIES;
		if (strstr(types_csv, "cache") != NULL)
			mask |= EGFX_WK_DATA_MEM_CACHE | EGFX_WK_DATA_DISK_CACHE | EGFX_WK_DATA_OFFLINE_APP;
		if (strstr(types_csv, "storage") != NULL)
			mask |= EGFX_WK_DATA_SESS_STOR | EGFX_WK_DATA_LOCAL_STOR
				| EGFX_WK_DATA_WEBSQL | EGFX_WK_DATA_INDEXEDDB;
	}
	if (mask == 0)
		return true;
	int64_t timespan = 0;
	if (since_epoch > 0.0) {
		double diff = (double) time(NULL) - since_epoch;
		if (diff < 1.0) diff = 1.0;
		timespan = (int64_t) (diff * 1000000.0);
	}
	g_wk.wk_data_mgr_clear(mgr, mask, timespan, NULL, NULL, NULL);
	return true;
}

typedef struct egfx_glist {
	void              *data;
	struct egfx_glist *next;
	struct egfx_glist *prev;
} egfx_glist_t;

typedef struct {
	egfx_wv_t *wv;
	void      *mgr;
	int64_t    req_id;
	uint32_t   mask;
	char       match_host[256];
	void      *all_items;
	void      *matched_list;
} lx_site_clear_req_t;

static void
lx_site_clear_finish (lx_site_clear_req_t *req, bool ok, const char *err)
{
	if (!req)
		return;
	if (req->matched_list && g_wk.g_list_free)
		g_wk.g_list_free(req->matched_list);
	if (req->all_items) {
		if (g_wk.g_list_free_full && g_wk.wk_data_unref)
			g_wk.g_list_free_full(req->all_items, g_wk.wk_data_unref);
		else if (g_wk.g_list_free)
			g_wk.g_list_free(req->all_items);
	}
	if (req->req_id > 0 && lx_wv_is_live(req->wv) && req->wv->cbs.on_site_data_cleared)
		req->wv->cbs.on_site_data_cleared(req->wv->cb_ctx, req->req_id, ok, err ? err : "");
	free(req);
}

static void
lx_on_site_data_removed (void *source_object, void *res, void *user_data)
{
	lx_site_clear_req_t *req = (lx_site_clear_req_t *) user_data;
	if (!req)
		return;
	egfx_gerror_t *gerr = NULL;
	bool ok = true;
	if (g_wk.wk_data_mgr_remove_finish)
		ok = g_wk.wk_data_mgr_remove_finish(source_object, res, &gerr) != 0;
	const char *emsg = (gerr && gerr->message) ? gerr->message : "";
	lx_site_clear_finish(req, ok, emsg);
	if (gerr)
		g_wk.g_error_free(gerr);
}

static void
lx_on_site_data_fetched (void *source_object, void *res, void *user_data)
{
	lx_site_clear_req_t *req = (lx_site_clear_req_t *) user_data;
	if (!req)
		return;
	egfx_gerror_t *gerr = NULL;
	void *items = g_wk.wk_data_mgr_fetch_finish(source_object, res, &gerr);
	if (gerr) {
		const char *emsg = gerr->message ? gerr->message : "fetch website data failed";
		lx_site_clear_finish(req, false, emsg);
		g_wk.g_error_free(gerr);
		return;
	}
	req->all_items = items;
	void *matched = NULL;
	for (egfx_glist_t *it = (egfx_glist_t *) items; it; it = it->next) {
		const char *name = (it->data && g_wk.wk_data_get_name)
			? g_wk.wk_data_get_name(it->data) : NULL;
		if (name && egfx_wv_domain_matches(name, req->match_host))
			matched = g_wk.g_list_prepend(matched, it->data);
	}
	if (!matched) {
		lx_site_clear_finish(req, true, "");
		return;
	}
	req->matched_list = matched;
	g_wk.wk_data_mgr_remove(req->mgr, req->mask, matched, NULL, lx_on_site_data_removed, req);
}

bool
egfx_wv_clear_site_data (egfx_wv_t *wv, int64_t req_id,
                         const char *origin, const char *domain,
                         const char *types_csv)
{
	if (!wv || wv->destroyed || !wv->webview
	    || !g_wk.wk_data_mgr_fetch || !g_wk.wk_data_mgr_fetch_finish
	    || !g_wk.wk_data_mgr_remove || !g_wk.wk_data_get_name
	    || !g_wk.g_list_prepend || !g_wk.g_list_free)
		return false;
	char match_host[256];
	if (!((domain && domain[0] && egfx_wv_extract_host(domain, match_host, sizeof match_host))
	      || (origin && origin[0] && egfx_wv_extract_host(origin, match_host, sizeof match_host))))
		return false;
	void *mgr = NULL;
	if (g_wk.wk_view_get_mgr)
		mgr = g_wk.wk_view_get_mgr(wv->webview);
	if (!mgr && wv->ctx && g_wk.wk_ctx_get_mgr)
		mgr = g_wk.wk_ctx_get_mgr(wv->ctx);
	if (!mgr)
		return false;
	uint32_t mask = 0;
	bool want_all = (!types_csv || !types_csv[0] || strstr(types_csv, "all") != NULL);
	if (want_all) {
		mask = EGFX_WK_DATA_ALL;
	} else {
		if (strstr(types_csv, "cookies") != NULL)
			mask |= EGFX_WK_DATA_COOKIES;
		if (strstr(types_csv, "cache") != NULL)
			mask |= EGFX_WK_DATA_MEM_CACHE | EGFX_WK_DATA_DISK_CACHE | EGFX_WK_DATA_OFFLINE_APP;
		if (strstr(types_csv, "storage") != NULL)
			mask |= EGFX_WK_DATA_SESS_STOR | EGFX_WK_DATA_LOCAL_STOR
				| EGFX_WK_DATA_WEBSQL | EGFX_WK_DATA_INDEXEDDB;
	}
	if (mask == 0) {
		if (req_id > 0 && wv->cbs.on_site_data_cleared)
			wv->cbs.on_site_data_cleared(wv->cb_ctx, req_id, true, "");
		return true;
	}
	lx_site_clear_req_t *req = calloc(1, sizeof *req);
	if (!req)
		return false;
	req->wv = wv;
	req->mgr = mgr;
	req->req_id = req_id;
	req->mask = mask;
	snprintf(req->match_host, sizeof req->match_host, "%s", match_host);
	g_wk.wk_data_mgr_fetch(mgr, mask, NULL, lx_on_site_data_fetched, req);
	return true;
}

typedef struct {
	egfx_wv_t *wv;
	int64_t    req_id;
	bool       has_filter;
	bool       include_values;
	bool       used_get_all;
	char       filter_host[256];
} lx_get_cookies_req_t;

static void
lx_on_cookies_got (void *source_object, void *res, void *user_data)
{
	lx_get_cookies_req_t *req = (lx_get_cookies_req_t *) user_data;
	if (!req)
		return;
	egfx_gerror_t *gerr = NULL;
	void *list = req->used_get_all
		? g_wk.wk_cookie_get_all_cookies_finish(source_object, res, &gerr)
		: g_wk.wk_cookie_get_cookies_finish(source_object, res, &gerr);
	if (gerr) {
		if (lx_wv_is_live(req->wv) && req->wv->cbs.on_cookies_list)
			req->wv->cbs.on_cookies_list(req->wv->cb_ctx, req->req_id, false, "[]",
			                             gerr->message ? gerr->message : "get_cookies failed");
		g_wk.g_error_free(gerr);
		free(req);
		return;
	}
	if (lx_wv_is_live(req->wv) && req->wv->cbs.on_cookies_list) {
		egfx_wv_strbuf_t sb;
		egfx_wv_sb_init(&sb);
		egfx_wv_sb_append(&sb, "[");
		bool first = true;
		for (egfx_glist_t *it = (egfx_glist_t *) list; it; it = it->next) {
			void *sc = it->data;
			if (!sc)
				continue;
			const char *cd = g_wk.soup_cookie_get_domain ? g_wk.soup_cookie_get_domain(sc) : "";
			if (req->has_filter && (!cd || !egfx_wv_domain_matches(cd, req->filter_host)))
				continue;
			const char *cn = g_wk.soup_cookie_get_name ? g_wk.soup_cookie_get_name(sc) : "";
			const char *cv = g_wk.soup_cookie_get_value ? g_wk.soup_cookie_get_value(sc) : "";
			const char *cp = g_wk.soup_cookie_get_path ? g_wk.soup_cookie_get_path(sc) : "/";
			bool ho = g_wk.soup_cookie_get_http_only ? (g_wk.soup_cookie_get_http_only(sc) != 0) : false;
			bool sec = g_wk.soup_cookie_get_secure ? (g_wk.soup_cookie_get_secure(sc) != 0) : false;
			void *exp_obj = g_wk.soup_cookie_get_expires ? g_wk.soup_cookie_get_expires(sc) : NULL;
			double exp = 0.0;
			if (exp_obj) {
				if (g_wk.is_soup3 && g_wk.g_date_time_to_unix)
					exp = (double) g_wk.g_date_time_to_unix(exp_obj);
				else if (!g_wk.is_soup3 && g_wk.soup_date_to_time_t)
					exp = (double) g_wk.soup_date_to_time_t(exp_obj);
			}
			if (req->include_values) {
				const char *ss_str = "";
				if (g_wk.soup_cookie_get_same_site) {
					int pol = g_wk.soup_cookie_get_same_site(sc);
					if (pol == 2)
						ss_str = "Strict";
					else if (pol == 1)
						ss_str = "Lax";
					else if (pol == 0)
						ss_str = "None";
				}
				egfx_wv_sb_append_cookie_export_json(&sb, &first,
				                                     cn ? cn : "",
				                                     cv ? cv : "",
				                                     cd ? cd : "",
				                                     cp ? cp : "/",
				                                     sec, ho, exp_obj == NULL, exp,
				                                     ss_str);
			} else {
				egfx_wv_sb_append_cookie_json(&sb, &first,
				                              cn ? cn : "",
				                              cd ? cd : "",
				                              cp ? cp : "/",
				                              sec, ho, exp_obj == NULL, exp,
				                              cv ? strlen(cv) : 0);
			}
		}
		egfx_wv_sb_append(&sb, "]");
		if (!sb.oom && sb.buf)
			req->wv->cbs.on_cookies_list(req->wv->cb_ctx, req->req_id, true, sb.buf, "");
		else
			req->wv->cbs.on_cookies_list(req->wv->cb_ctx, req->req_id, false, "[]", "out of memory");
		egfx_wv_sb_free(&sb);
	}
	if (list) {
		if (g_wk.g_list_free_full && g_wk.soup_cookie_free)
			g_wk.g_list_free_full(list, g_wk.soup_cookie_free);
		else if (g_wk.g_list_free)
			g_wk.g_list_free(list);
	}
	free(req);
}

static bool
lx_query_cookies (egfx_wv_t *wv, int64_t req_id,
                  const char *url_or_domain, bool include_values)
{
	bool can_get_all = (g_wk.wk_cookie_get_all_cookies && g_wk.wk_cookie_get_all_cookies_finish);
	bool can_get_uri = (g_wk.wk_cookie_get_cookies && g_wk.wk_cookie_get_cookies_finish);
	if (!wv || wv->destroyed || !wv->ctx
	    || !g_wk.wk_ctx_get_cookie_mgr || (!can_get_all && !can_get_uri)
	    || !g_wk.soup_cookie_get_name)
		return false;
	void *cm = g_wk.wk_ctx_get_cookie_mgr(wv->ctx);
	if (!cm)
		return false;
	char fhost[256];
	bool has_filter = (url_or_domain && url_or_domain[0]
	                   && egfx_wv_extract_host(url_or_domain, fhost, sizeof fhost));
	if (can_get_all) {
		lx_get_cookies_req_t *req = calloc(1, sizeof *req);
		if (!req)
			return false;
		req->wv = wv;
		req->req_id = req_id;
		req->has_filter = has_filter;
		req->include_values = include_values;
		req->used_get_all = true;
		if (has_filter)
			snprintf(req->filter_host, sizeof req->filter_host, "%s", fhost);
		g_wk.wk_cookie_get_all_cookies(cm, NULL, lx_on_cookies_got, req);
		return true;
	}
	const char *uri = (url_or_domain && (strncmp(url_or_domain, "http://", 7) == 0
	                                     || strncmp(url_or_domain, "https://", 8) == 0))
		? url_or_domain : NULL;
	char uri_buf[320];
	if (!uri) {
		if (wv->webview && g_wk.wk_get_uri)
			uri = g_wk.wk_get_uri(wv->webview);
		if ((!uri || (strncmp(uri, "http://", 7) != 0 && strncmp(uri, "https://", 8) != 0))
		    && has_filter) {
			snprintf(uri_buf, sizeof uri_buf, "https://%s/", fhost);
			uri = uri_buf;
		}
	}
	if (!uri || !uri[0])
		return false;
	lx_get_cookies_req_t *req = calloc(1, sizeof *req);
	if (!req)
		return false;
	req->wv = wv;
	req->req_id = req_id;
	req->has_filter = has_filter;
	req->include_values = include_values;
	req->used_get_all = false;
	if (has_filter)
		snprintf(req->filter_host, sizeof req->filter_host, "%s", fhost);
	g_wk.wk_cookie_get_cookies(cm, uri, NULL, lx_on_cookies_got, req);
	return true;
}

bool
egfx_wv_get_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return lx_query_cookies(wv, req_id, url_or_domain, false);
}

bool
egfx_wv_export_cookies (egfx_wv_t *wv, int64_t req_id, const char *url_or_domain)
{
	return lx_query_cookies(wv, req_id, url_or_domain, true);
}

bool
egfx_wv_delete_profile_store (const char *profile_dir)
{
	if (!profile_dir || !profile_dir[0])
		return false;
	size_t plen = strlen(profile_dir);
	while (plen > 1 && profile_dir[plen - 1] == '/')
		plen--;
	int dst = 0;
	for (int i = 0; i < g_ctx_cache_count; i++) {
		const char *nl = strchr(g_ctx_cache[i].key, '\n');
		size_t klen = nl ? (size_t) (nl - g_ctx_cache[i].key) : strlen(g_ctx_cache[i].key);
		while (klen > 1 && g_ctx_cache[i].key[klen - 1] == '/')
			klen--;
		if (klen == plen && memcmp(g_ctx_cache[i].key, profile_dir, plen) == 0) {
			if (g_ctx_cache[i].ctx && g_wk.g_object_unref)
				g_wk.g_object_unref(g_ctx_cache[i].ctx);
		} else {
			if (dst != i)
				g_ctx_cache[dst] = g_ctx_cache[i];
			dst++;
		}
	}
	g_ctx_cache_count = dst;
	return true;
}

typedef struct {
	egfx_wv_t *wv;
	int64_t    req_id;
	int        remaining;
	int        applied;
} lx_cookies_batch_t;

static void
lx_on_cookie_added (void *source_object, void *res, void *user_data)
{
	(void) source_object;
	(void) res;
	lx_cookies_batch_t *b = (lx_cookies_batch_t *) user_data;
	if (!b)
		return;
	b->remaining--;
	if (b->remaining <= 0) {
		if (b->req_id > 0 && lx_wv_is_live(b->wv) && b->wv->cbs.on_cookies_result)
			b->wv->cbs.on_cookies_result(b->wv->cb_ctx, b->req_id, true, b->applied, "");
		free(b);
	}
}

bool
egfx_wv_set_cookies (egfx_wv_t *wv, int64_t req_id,
                     const egfx_wv_cookie_t *cookies, size_t ncookies)
{
	if (!wv || wv->destroyed || !wv->ctx
	    || !g_wk.wk_ctx_get_cookie_mgr || !g_wk.wk_cookie_add
	    || !g_wk.soup_cookie_new || !g_wk.soup_cookie_free)
		return false;
	void *cm = g_wk.wk_ctx_get_cookie_mgr(wv->ctx);
	if (!cm)
		return false;
	double now = (double) time(NULL);
	int valid = 0;
	for (size_t i = 0; i < ncookies; i++) {
		if (cookies[i].name && cookies[i].name[0]
		    && cookies[i].domain && cookies[i].domain[0]
		    && !(cookies[i].expires > 0.0 && cookies[i].expires <= now))
			valid++;
	}
	if (valid == 0) {
		if (req_id > 0 && wv->cbs.on_cookies_result)
			wv->cbs.on_cookies_result(wv->cb_ctx, req_id, true, 0, "");
		return true;
	}
	lx_cookies_batch_t *batch = NULL;
	if (req_id > 0) {
		batch = calloc(1, sizeof *batch);
		if (batch) {
			batch->wv = wv;
			batch->req_id = req_id;
			batch->remaining = valid;
			batch->applied = valid;
		}
	}
	for (size_t i = 0; i < ncookies; i++) {
		const egfx_wv_cookie_t *c = &cookies[i];
		if (!c->name || !c->name[0] || !c->domain || !c->domain[0])
			continue;
		if (c->expires > 0.0 && c->expires <= now)
			continue;
		int max_age = -1;
		if (c->expires > 0.0) {
			double diff = c->expires - now;
			max_age = diff > 2000000000.0 ? 2000000000 : (int) diff;
			if (max_age < 1)
				max_age = 1;
		}
		void *sc = g_wk.soup_cookie_new(
			c->name, c->value ? c->value : "",
			c->domain, (c->path && c->path[0]) ? c->path : "/",
			max_age);
		if (!sc) {
			if (batch) {
				batch->applied--;
				lx_on_cookie_added(NULL, NULL, batch);
			}
			continue;
		}
		bool want_none = (c->same_site && c->same_site[0]
		                  && strcasecmp(c->same_site, "None") == 0);
		if (g_wk.soup_cookie_set_http_only)
			g_wk.soup_cookie_set_http_only(sc, c->http_only ? 1 : 0);
		if (g_wk.soup_cookie_set_secure)
			g_wk.soup_cookie_set_secure(sc, (c->secure || want_none) ? 1 : 0);
		if (g_wk.soup_cookie_set_same_site && c->same_site && c->same_site[0]) {
			int pol = -1;
			if (strcasecmp(c->same_site, "Lax") == 0) pol = 1;
			else if (strcasecmp(c->same_site, "Strict") == 0) pol = 2;
			else if (want_none) pol = 0;
			if (pol >= 0)
				g_wk.soup_cookie_set_same_site(sc, pol);
		}
		g_wk.wk_cookie_add(cm, sc, NULL,
		                   batch ? lx_on_cookie_added : NULL,
		                   batch);
		g_wk.soup_cookie_free(sc);
	}
	return true;
}

bool
egfx_wv_set_user_scripts (egfx_wv_t *wv, const char *start_js, const char *end_js)
{
	if (!wv || wv->destroyed || !wv->ucm
	    || !g_wk.wk_ucm_remove_all_scripts || !g_wk.wk_user_script_new
	    || !g_wk.wk_ucm_add_script)
		return false;
	g_wk.wk_ucm_remove_all_scripts(wv->ucm);
	if (wv->bootstrap_script)
		g_wk.wk_ucm_add_script(wv->ucm, wv->bootstrap_script);
	if (start_js && start_js[0]) {
		void *us = g_wk.wk_user_script_new(
			start_js, EGFX_WK_INJECT_TOP_FRAME,
			EGFX_WK_INJECT_AT_START, NULL, NULL);
		if (us) {
			g_wk.wk_ucm_add_script(wv->ucm, us);
			if (g_wk.wk_user_script_unref)
				g_wk.wk_user_script_unref(us);
		}
	}
	if (end_js && end_js[0]) {
		void *us = g_wk.wk_user_script_new(
			end_js, EGFX_WK_INJECT_TOP_FRAME,
			EGFX_WK_INJECT_AT_END, NULL, NULL);
		if (us) {
			g_wk.wk_ucm_add_script(wv->ucm, us);
			if (g_wk.wk_user_script_unref)
				g_wk.wk_user_script_unref(us);
		}
	}
	return true;
}

static bool g_lx_gtk_dark_saved = false;
static int  g_lx_gtk_dark_orig  = 0;
static int  g_lx_gtk_dark_cur   = -1;

static void
lx_set_gtk_prefer_dark (const char *scheme)
{
	if (!g_wk.gtk_settings_get_default || !g_wk.g_object_set)
		return;
	void *settings = g_wk.gtk_settings_get_default();
	if (!settings)
		return;
	if (!g_lx_gtk_dark_saved && g_wk.g_object_get) {
		int cur = 0;
		g_wk.g_object_get(settings, "gtk-application-prefer-dark-theme",
		                  &cur, (void *) NULL);
		g_lx_gtk_dark_orig = cur;
		g_lx_gtk_dark_cur = cur;
		g_lx_gtk_dark_saved = true;
	}
	int want = g_lx_gtk_dark_orig;
	if (scheme && strcmp(scheme, "dark") == 0)
		want = 1;
	else if (scheme && strcmp(scheme, "light") == 0)
		want = 0;
	if (want != g_lx_gtk_dark_cur) {
		g_wk.g_object_set(settings, "gtk-application-prefer-dark-theme",
		                  want, (void *) NULL);
		g_lx_gtk_dark_cur = want;
	}
}

static void
lx_set_box_bg (egfx_wv_t *wv, const char *scheme)
{
	if (!wv || !wv->gtk_box || !g_wk.gtk_css_provider_new
	    || !g_wk.gtk_css_provider_load_from_data
	    || !g_wk.gtk_widget_get_style_context
	    || !g_wk.gtk_style_context_add_provider)
		return;
	const char *css = NULL;
	if (scheme && strcmp(scheme, "dark") == 0)
		css = "box { background-color: #181a1b; }";
	else if (scheme && strcmp(scheme, "light") == 0)
		css = "box { background-color: #ffffff; }";
	else
		css = "";
	if (!wv->box_css_provider) {
		wv->box_css_provider = g_wk.gtk_css_provider_new();
		if (!wv->box_css_provider)
			return;
		void *sctx = g_wk.gtk_widget_get_style_context(wv->gtk_box);
		if (sctx)
			g_wk.gtk_style_context_add_provider(sctx, wv->box_css_provider, 600u);
		void *par = g_wk.gtk_widget_get_parent(wv->gtk_box);
		if (par && g_wk.g_type_name) {
			egfx_gtype_instance_t *inst = (egfx_gtype_instance_t *) par;
			const char *tn = (inst->g_class && inst->g_class->g_type)
				? g_wk.g_type_name(inst->g_class->g_type) : NULL;
			if (tn && strcmp(tn, "GtkEventBox") == 0) {
				void *pctx = g_wk.gtk_widget_get_style_context(par);
				if (pctx)
					g_wk.gtk_style_context_add_provider(pctx, wv->box_css_provider, 600u);
			}
		}
	}
	egfx_gerror_t *err = NULL;
	g_wk.gtk_css_provider_load_from_data(wv->box_css_provider, css, -1, &err);
	if (err)
		g_wk.g_error_free(err);
}

static void
sig_webview_map (void *obj, void *data)
{
	(void) obj;
	egfx_wv_t *wv = (egfx_wv_t *) data;
	if (!wv || wv->destroyed)
		return;
	lx_im_sync_client_window(wv, true);
	if (wv->color_scheme[0])
		lx_set_gtk_prefer_dark(wv->color_scheme);
}

bool
egfx_wv_set_color_scheme (egfx_wv_t *wv, const char *scheme)
{
	if (!wv || wv->destroyed || !wv->webview)
		return false;
	if (scheme && scheme[0])
		snprintf(wv->color_scheme, sizeof wv->color_scheme, "%s", scheme);
	else
		wv->color_scheme[0] = '\0';
	lx_set_box_bg(wv, scheme);
	if (g_wk.wk_view_set_bg_color) {
		typedef struct { double red, green, blue, alpha; } egfx_gdk_rgba_t;
		if (scheme && strcmp(scheme, "dark") == 0) {
			egfx_gdk_rgba_t dark = { 0.094, 0.102, 0.106, 1.0 };
			g_wk.wk_view_set_bg_color(wv->webview, &dark);
		} else if (scheme && strcmp(scheme, "light") == 0) {
			egfx_gdk_rgba_t light = { 1.0, 1.0, 1.0, 1.0 };
			g_wk.wk_view_set_bg_color(wv->webview, &light);
		}
	}
	/* Only update process-global GTK dark preference for visible/mapped tabs
	   so syncing a hidden light tab never clobbers an active dark tab. */
	if (!g_wk.gtk_widget_get_mapped || g_wk.gtk_widget_get_mapped(wv->webview))
		lx_set_gtk_prefer_dark(scheme);
	return true;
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
	if (g_wk.wk_print_op_new && g_wk.wk_print_op_run_dialog) {
		void *op = g_wk.wk_print_op_new(wv->webview);
		if (op) {
			void *top = (g_wk.gtk_widget_get_toplevel && wv->gtk_box)
				? g_wk.gtk_widget_get_toplevel(wv->gtk_box) : NULL;
			g_wk.wk_print_op_run_dialog(op, top);
			g_wk.g_object_unref(op);
			return true;
		}
	}
	return egfx_wv_eval_js(wv, 0, "window.print();");
}

typedef struct {
	egfx_wv_t *wv;
	int64_t    req_id;
	char      *path;
	void      *op;
	bool       failed;
} lx_export_req_t;

static bool
lx_wv_is_live (egfx_wv_t *wv)
{
	for (egfx_wv_t *it = g_live_wvs; it; it = it->next_live) {
		if (it == wv && !it->destroyed)
			return true;
	}
	return false;
}

static void
sig_lx_pdf_failed (void *op, egfx_gerror_t *err, void *data)
{
	(void) op;
	lx_export_req_t *req = (lx_export_req_t *) data;
	if (!req)
		return;
	req->failed = true;
	if (lx_wv_is_live(req->wv) && req->wv->cbs.on_export_result) {
		const char *msg = (err && err->message) ? err->message : "PDF export failed";
		req->wv->cbs.on_export_result(req->wv->cb_ctx, req->req_id, false,
		                              "pdf", req->path ? req->path : "", msg);
	}
}

static void
sig_lx_pdf_finished (void *op, void *data)
{
	(void) op;
	lx_export_req_t *req = (lx_export_req_t *) data;
	if (!req)
		return;
	if (!req->failed && lx_wv_is_live(req->wv) && req->wv->cbs.on_export_result) {
		req->wv->cbs.on_export_result(req->wv->cb_ctx, req->req_id, true,
		                              "pdf", req->path ? req->path : "", "");
	}
	if (req->op)
		g_wk.g_object_unref(req->op);
	free(req->path);
	free(req);
}

typedef struct {
	char *exact;
	char *fallback;
} lx_printer_search_t;

static int
lx_find_file_printer_cb (void *printer, void *data)
{
	lx_printer_search_t *s = (lx_printer_search_t *) data;
	if (!printer || !s || !g_wk.gtk_printer_get_name)
		return 0;
	const char *name = g_wk.gtk_printer_get_name(printer);
	if (!name || !name[0])
		return 0;
	if (g_wk.gtk_printer_get_backend && g_wk.g_type_name) {
		void *be = g_wk.gtk_printer_get_backend(printer);
		if (be) {
			egfx_gtype_instance_t *inst = (egfx_gtype_instance_t *) be;
			const char *tn = (inst->g_class && inst->g_class->g_type)
				? g_wk.g_type_name(inst->g_class->g_type) : NULL;
			if (tn && strstr(tn, "File") != NULL) {
				free(s->exact);
				s->exact = egfx_strdup_safe(name);
				return 1;
			}
		}
	}
	if (!s->fallback && g_wk.gtk_printer_is_virtual && g_wk.gtk_printer_accepts_pdf
	    && g_wk.gtk_printer_is_virtual(printer) && g_wk.gtk_printer_accepts_pdf(printer)) {
		s->fallback = egfx_strdup_safe(name);
	}
	return 0;
}

static char *
lx_resolve_pdf_file_printer (void)
{
	if (g_wk.gtk_enumerate_printers && g_wk.gtk_printer_get_name) {
		lx_printer_search_t s = { NULL, NULL };
		g_wk.gtk_enumerate_printers(lx_find_file_printer_cb, &s, NULL, 1);
		if (s.exact) {
			free(s.fallback);
			return s.exact;
		}
		if (s.fallback)
			return s.fallback;
	}
	if (g_wk.dgettext_fn) {
		const char *loc = g_wk.dgettext_fn("gtk30", "Print to File");
		if (loc && loc[0])
			return egfx_strdup_safe(loc);
	}
	return egfx_strdup_safe("Print to File");
}

bool
egfx_wv_export_pdf (egfx_wv_t *wv, int64_t req_id, const char *path)
{
	if (!wv || wv->destroyed || !wv->webview || !path || !path[0])
		return false;
	if (!g_wk.wk_print_op_new || !g_wk.wk_print_op_set_settings
	    || !g_wk.wk_print_op_print || !g_wk.gtk_print_settings_new
	    || !g_wk.gtk_print_settings_set)
		return false;
	const char *slash = strrchr(path, '/');
	if (slash && slash > path && g_wk.g_mkdir_with_parents) {
		size_t dlen = (size_t) (slash - path);
		char *dir = malloc(dlen + 1);
		if (dir) {
			memcpy(dir, path, dlen);
			dir[dlen] = '\0';
			g_wk.g_mkdir_with_parents(dir, 0755);
			free(dir);
		}
	}
	void *op = g_wk.wk_print_op_new(wv->webview);
	if (!op)
		return false;
	void *ps = g_wk.gtk_print_settings_new();
	if (!ps) {
		g_wk.g_object_unref(op);
		return false;
	}
	char *uri = g_wk.g_filename_to_uri ? g_wk.g_filename_to_uri(path, NULL, NULL) : NULL;
	char *printer = lx_resolve_pdf_file_printer();
	g_wk.gtk_print_settings_set(ps, "printer", (printer && printer[0]) ? printer : "Print to File");
	free(printer);
	g_wk.gtk_print_settings_set(ps, "output-file-format", "pdf");
	g_wk.gtk_print_settings_set(ps, "output-uri", uri ? uri : path);
	if (uri)
		g_wk.g_free(uri);
	g_wk.wk_print_op_set_settings(op, ps);
	g_wk.g_object_unref(ps);

	lx_export_req_t *req = calloc(1, sizeof *req);
	if (!req) {
		g_wk.g_object_unref(op);
		return false;
	}
	req->wv = wv;
	req->req_id = req_id;
	req->path = egfx_strdup_safe(path);
	req->op = op;
	g_wk.g_signal_connect_data(op, "failed", (void *) sig_lx_pdf_failed, req, NULL, 0);
	g_wk.g_signal_connect_data(op, "finished", (void *) sig_lx_pdf_finished, req, NULL, 0);
	g_wk.wk_print_op_print(op);
	return true;
}

static void
on_lx_snapshot_done (void *source, void *res, void *user_data)
{
	lx_export_req_t *req = (lx_export_req_t *) user_data;
	if (!req)
		return;
	egfx_gerror_t *err = NULL;
	void *surf = g_wk.wk_view_get_snapshot_finish
		? g_wk.wk_view_get_snapshot_finish(source, res, &err) : NULL;
	bool ok = false;
	const char *errmsg = "";
	if (err) {
		errmsg = err->message ? err->message : "Screenshot failed";
	} else if (surf && g_wk.cairo_surface_write_to_png) {
		int st = g_wk.cairo_surface_write_to_png(surf, req->path ? req->path : "");
		if (st == 0)
			ok = true;
		else
			errmsg = "Failed to write PNG file";
	} else {
		errmsg = "Cairo PNG support unavailable";
	}
	if (lx_wv_is_live(req->wv) && req->wv->cbs.on_export_result) {
		req->wv->cbs.on_export_result(req->wv->cb_ctx, req->req_id, ok,
		                              "screenshot", req->path ? req->path : "", errmsg);
	}
	if (surf && g_wk.cairo_surface_destroy)
		g_wk.cairo_surface_destroy(surf);
	if (err)
		g_wk.g_error_free(err);
	free(req->path);
	free(req);
}

bool
egfx_wv_screenshot (egfx_wv_t *wv, int64_t req_id, const char *path, bool full_page)
{
	if (!wv || wv->destroyed || !wv->webview || !path || !path[0])
		return false;
	if (!g_wk.wk_view_get_snapshot || !g_wk.wk_view_get_snapshot_finish
	    || !g_wk.cairo_surface_write_to_png)
		return false;
	const char *slash = strrchr(path, '/');
	if (slash && slash > path && g_wk.g_mkdir_with_parents) {
		size_t dlen = (size_t) (slash - path);
		char *dir = malloc(dlen + 1);
		if (dir) {
			memcpy(dir, path, dlen);
			dir[dlen] = '\0';
			g_wk.g_mkdir_with_parents(dir, 0755);
			free(dir);
		}
	}
	lx_export_req_t *req = calloc(1, sizeof *req);
	if (!req)
		return false;
	req->wv = wv;
	req->req_id = req_id;
	req->path = egfx_strdup_safe(path);
	g_wk.wk_view_get_snapshot(wv->webview,
	                          full_page ? EGFX_WK_SNAPSHOT_FULL : EGFX_WK_SNAPSHOT_VISIBLE,
	                          0, NULL, on_lx_snapshot_done, req);
	return true;
}

int
egfx_wv_open_devtools (egfx_wv_t *wv, bool detach)
{
	if (!wv || wv->destroyed || !wv->webview)
		return EGFX_WV_DEVTOOLS_UNAVAILABLE;
	if (g_wk.wk_view_get_settings && g_wk.wk_settings_set_dev_extras) {
		void *st = g_wk.wk_view_get_settings(wv->webview);
		if (st)
			g_wk.wk_settings_set_dev_extras(st, 1);
	}
	void *insp = lx_ensure_inspector(wv);
	if (!insp || !g_wk.wk_inspector_show)
		return EGFX_WV_DEVTOOLS_UNAVAILABLE;

	bool is_open = wv->inspector_open
		|| (g_wk.wk_inspector_get_web_view
		    && g_wk.wk_inspector_get_web_view(insp) != NULL);
	bool is_attached = g_wk.wk_inspector_is_attached
		? (g_wk.wk_inspector_is_attached(insp) != 0)
		: wv->inspector_attached;

	if (detach) {
		if (!is_open) {
			wv->inspector_pending_detach = true;
			g_wk.wk_inspector_show(insp);
			return EGFX_WV_DEVTOOLS_DETACHED;
		}
		wv->inspector_pending_detach = false;
		if (is_attached && g_wk.wk_inspector_detach) {
			if (wv->inspector_view && g_wk.gtk_widget_has_focus(wv->inspector_view))
				lx_restore_emacs_focus(wv);
			g_wk.wk_inspector_detach(insp);
			return EGFX_WV_DEVTOOLS_DETACHED;
		}
		if (!is_attached && g_wk.wk_inspector_attach) {
			g_wk.wk_inspector_attach(insp);
			return EGFX_WV_DEVTOOLS_ATTACHED;
		}
		g_wk.wk_inspector_show(insp);
		return EGFX_WV_DEVTOOLS_OPENED;
	}

	if (is_open && g_wk.wk_inspector_close) {
		wv->inspector_pending_detach = false;
		if (is_attached && wv->inspector_view
		    && g_wk.gtk_widget_has_focus(wv->inspector_view))
			lx_restore_emacs_focus(wv);
		lx_inspector_unbind_view(wv);
		g_wk.wk_inspector_close(insp);
		wv->inspector_open = false;
		wv->inspector_attached = false;
		return EGFX_WV_DEVTOOLS_CLOSED;
	}

	wv->inspector_pending_detach = false;
	g_wk.wk_inspector_show(insp);
	return EGFX_WV_DEVTOOLS_OPENED;
}

bool
egfx_wv_capture_frame (egfx_wv_t *wv, int64_t req_id,
                       const char *format, int quality,
                       int max_width, uint64_t prev_hash,
                       const char *shm_name)
{
	(void) wv;
	(void) req_id;
	(void) format;
	(void) quality;
	(void) max_width;
	(void) prev_hash;
	(void) shm_name;
	return false;
}
