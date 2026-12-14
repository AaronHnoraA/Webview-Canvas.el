/* egfx_browser_host_stub.c --- Stub fallback for egfx-browser-host  -*- c-file-style: "linux" -*-

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#include "egfx_browser_host.h"

bool
egfx_host_platform_init (int *argc, char ***argv)
{
	(void) argc;
	(void) argv;
	return false;
}

egfx_host_win_t *
egfx_host_win_create (const char *tab_id,
                      bool headless,
                      const char *title,
                      int width,
                      int height,
                      egfx_raw_window_handle_t *out_raw)
{
	(void) tab_id;
	(void) headless;
	(void) title;
	(void) width;
	(void) height;
	(void) out_raw;
	return NULL;
}

void
egfx_host_win_set_title (egfx_host_win_t *win, const char *title)
{
	(void) win;
	(void) title;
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
	(void) win;
	(void) width;
	(void) height;
}

void
egfx_host_win_focus (egfx_host_win_t *win)
{
	(void) win;
}

void
egfx_host_win_destroy (egfx_host_win_t *win)
{
	(void) win;
}

int
egfx_host_platform_run (void)
{
	return 1;
}

void
egfx_host_platform_quit (void)
{
}
