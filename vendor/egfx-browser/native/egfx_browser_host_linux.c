/* egfx_browser_host_linux.c --- GTK3 dlopen host for egfx-browser-host  -*- c-file-style: "linux" -*-

   Zero compile-time GTK3 `-dev' headers: resolves `libgtk-3.so.0' and
   `libglib-2.0.so.0' via `dlopen' at runtime, matching `egfx_webview_linux.c'.

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#define _POSIX_C_SOURCE 200809L

#include "egfx_browser_host.h"

#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int (*host_gsource_fn)(void *data);

static struct {
	void *lib_gtk;
	int   (*gtk_init_check)(int *argc, char ***argv);
	void  (*gtk_main)(void);
	void  (*gtk_main_quit)(void);
	void *(*gtk_window_new)(int type);
	void  (*gtk_window_set_title)(void *win, const char *title);
	void  (*gtk_window_set_default_size)(void *win, int w, int h);
	void  (*gtk_window_resize)(void *win, int w, int h);
	void  (*gtk_window_present)(void *win);
	void *(*gtk_box_new)(int orientation, int spacing);
	void  (*gtk_container_add)(void *container, void *widget);
	void  (*gtk_widget_show)(void *widget);
	void  (*gtk_widget_show_all)(void *widget);
	void  (*gtk_widget_destroy)(void *widget);
	unsigned long (*g_signal_connect_data)(void *inst, const char *sig,
	                                       void *cb, void *data,
	                                       void *destroy_data, int flags);
	unsigned int  (*g_idle_add)(host_gsource_fn fn, void *data);
} g_gtk;

struct egfx_host_win {
	void *window;
	void *box;
	char *tab_id;
	bool  headless;
	bool  closing;
};

static pthread_t g_reader_thread;
static volatile int g_quitting = 0;

static int
on_idle_line (void *data)
{
	char *line = data;
	if (line) {
		if (!g_quitting)
			egfx_host_handle_stdin_line(line);
		free(line);
	}
	return 0; /* G_SOURCE_REMOVE */
}

static int
on_idle_eof (void *data)
{
	(void) data;
	if (!g_quitting)
		egfx_host_handle_stdin_eof();
	return 0;
}

static void *
stdin_reader_main (void *arg)
{
	(void) arg;
	char *line = NULL;
	size_t cap = 0;
	ssize_t n;
	while ((n = getline(&line, &cap, stdin)) >= 0) {
		if (g_quitting)
			break;
		char *copy = malloc((size_t) n + 1);
		if (copy) {
			memcpy(copy, line, (size_t) n);
			copy[n] = '\0';
			g_gtk.g_idle_add(on_idle_line, copy);
		}
	}
	free(line);
	if (!g_quitting)
		g_gtk.g_idle_add(on_idle_eof, NULL);
	return NULL;
}

static int
sig_window_delete (void *widget, void *event, void *user_data)
{
	(void) widget;
	(void) event;
	egfx_host_win_t *hw = user_data;
	if (hw && !hw->closing && hw->tab_id)
		egfx_host_on_user_close_window(hw->tab_id);
	return 1; /* Stop default destroy; destroy_tab_entry handles teardown. */
}

#define LOAD_SYM(h, field, sym) \
	do { \
		*(void **) (&g_gtk.field) = dlsym((h), (sym)); \
		if (!g_gtk.field) return false; \
	} while (0)

bool
egfx_host_platform_init (int *argc, char ***argv)
{
	void *h = dlopen("libgtk-3.so.0", RTLD_LAZY | RTLD_GLOBAL);
	if (!h)
		return false;
	g_gtk.lib_gtk = h;
	LOAD_SYM(h, gtk_init_check, "gtk_init_check");
	LOAD_SYM(h, gtk_main, "gtk_main");
	LOAD_SYM(h, gtk_main_quit, "gtk_main_quit");
	LOAD_SYM(h, gtk_window_new, "gtk_window_new");
	LOAD_SYM(h, gtk_window_set_title, "gtk_window_set_title");
	LOAD_SYM(h, gtk_window_set_default_size, "gtk_window_set_default_size");
	*(void **) (&g_gtk.gtk_window_resize) = dlsym(h, "gtk_window_resize");
	LOAD_SYM(h, gtk_window_present, "gtk_window_present");
	LOAD_SYM(h, gtk_box_new, "gtk_box_new");
	LOAD_SYM(h, gtk_container_add, "gtk_container_add");
	LOAD_SYM(h, gtk_widget_show, "gtk_widget_show");
	LOAD_SYM(h, gtk_widget_show_all, "gtk_widget_show_all");
	LOAD_SYM(h, gtk_widget_destroy, "gtk_widget_destroy");
	LOAD_SYM(h, g_signal_connect_data, "g_signal_connect_data");
	LOAD_SYM(h, g_idle_add, "g_idle_add");

	if (!g_gtk.gtk_init_check(argc, argv))
		return false;

	if (pthread_create(&g_reader_thread, NULL, stdin_reader_main, NULL) == 0)
		pthread_detach(g_reader_thread);
	return true;
}

egfx_host_win_t *
egfx_host_win_create (const char *tab_id,
                      bool headless,
                      const char *title,
                      int width,
                      int height,
                      egfx_raw_window_handle_t *out_raw)
{
	void *win = g_gtk.gtk_window_new(0 /* GTK_WINDOW_TOPLEVEL */);
	if (!win)
		return NULL;
	g_gtk.gtk_window_set_default_size(win, width > 64 ? width : 1280,
	                                  height > 64 ? height : 800);
	g_gtk.gtk_window_set_title(win, (title && title[0]) ? title : "egfx-browser");

	void *box = g_gtk.gtk_box_new(1 /* GTK_ORIENTATION_VERTICAL */, 0);
	g_gtk.gtk_container_add(win, box);
	g_gtk.gtk_widget_show(box);

	egfx_host_win_t *hw = calloc(1, sizeof *hw);
	if (!hw) {
		g_gtk.gtk_widget_destroy(win);
		return NULL;
	}
	hw->window   = win;
	hw->box      = box;
	hw->headless = headless;
	if (tab_id) {
		size_t n = strlen(tab_id);
		hw->tab_id = malloc(n + 1);
		if (hw->tab_id)
			memcpy(hw->tab_id, tab_id, n + 1);
	}
	g_gtk.g_signal_connect_data(win, "delete-event",
	                            (void *) sig_window_delete, hw, NULL, 0);
	if (!headless)
		g_gtk.gtk_widget_show_all(win);

	if (out_raw) {
		memset(out_raw, 0, sizeof *out_raw);
		out_raw->platform              = EGFX_PLATFORM_GTK;
		out_raw->handle.gtk.gtk_widget = box;
		out_raw->handle.gtk.gtk_window = win;
	}
	return hw;
}

void
egfx_host_win_set_title (egfx_host_win_t *win, const char *title)
{
	if (win && win->window && !win->headless && title)
		g_gtk.gtk_window_set_title(win->window, title);
}

void
egfx_host_win_set_nav_state (egfx_host_win_t *win,
                             const char *url,
                             bool loading,
                             bool can_back,
                             bool can_fwd)
{
	(void) win;
	(void) url;
	(void) loading;
	(void) can_back;
	(void) can_fwd;
}

void
egfx_host_win_resize (egfx_host_win_t *win, int width, int height)
{
	if (win && win->window && width >= 64 && height >= 64 && g_gtk.gtk_window_resize)
		g_gtk.gtk_window_resize(win->window, width, height);
}

void
egfx_host_win_focus (egfx_host_win_t *win)
{
	if (win && win->window && !win->headless)
		g_gtk.gtk_window_present(win->window);
}

void
egfx_host_win_destroy (egfx_host_win_t *win)
{
	if (!win)
		return;
	win->closing = true;
	if (win->window)
		g_gtk.gtk_widget_destroy(win->window);
	free(win->tab_id);
	free(win);
}

int
egfx_host_platform_run (void)
{
	g_gtk.gtk_main();
	return 0;
}

void
egfx_host_platform_quit (void)
{
	if (g_quitting)
		return;
	g_quitting = 1;
	if (g_gtk.gtk_main_quit)
		g_gtk.gtk_main_quit();
}
