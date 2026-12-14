/* egfx_browser_host_win32.c --- Win32 host for egfx-browser-host  -*- c-file-style: "linux" -*-

   Pure C11 STA Win32 host windowing + background stdin reader posting
   lines to a message-only HWND (`HWND_MESSAGE').

   Copyright (C) 2026  Emacs GFX contributors
   SPDX-License-Identifier: GPL-3.0-or-later  */

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <objbase.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "egfx_browser_host.h"
#include "egfx_webview_common.h"

#define WM_EGFX_STDIN_LINE (WM_APP + 1)
#define WM_EGFX_STDIN_EOF  (WM_APP + 2)

struct egfx_host_win {
	HWND  hwnd;
	char *tab_id;
	bool  headless;
	bool  closing;
};

static HWND          g_msg_hwnd = NULL;
static HINSTANCE     g_hinst    = NULL;
static volatile LONG g_quitting = 0;

static wchar_t *
utf8_to_wide (const char *s)
{
	if (!s)
		s = "";
	int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
	if (n <= 0)
		return NULL;
	wchar_t *w = malloc((size_t) n * sizeof *w);
	if (w)
		MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
	return w;
}

static LRESULT CALLBACK
msg_wnd_proc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	if (msg == WM_EGFX_STDIN_LINE) {
		char *line = (char *) lp;
		if (line) {
			if (!g_quitting)
				egfx_host_handle_stdin_line(line);
			free(line);
		}
		return 0;
	}
	if (msg == WM_EGFX_STDIN_EOF) {
		if (!g_quitting)
			egfx_host_handle_stdin_eof();
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK
host_wnd_proc (HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	egfx_host_win_t *hw = (egfx_host_win_t *) GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	if (msg == WM_SIZE) {
		if (hw && !hw->closing && hw->tab_id) {
			int w = (int) LOWORD(lp);
			int h = (int) HIWORD(lp);
			if (w > 0 && h > 0)
				egfx_host_on_window_resize(hw->tab_id, w, h);
		}
		return 0;
	}
	if (msg == WM_CLOSE) {
		if (hw && !hw->closing && hw->tab_id) {
			egfx_host_on_user_close_window(hw->tab_id);
			return 0;
		}
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI
stdin_reader_thread (LPVOID param)
{
	(void) param;
	egfx_wv_strbuf_t sb;
	egfx_wv_sb_init(&sb);
	int ch;
	while ((ch = fgetc(stdin)) != EOF) {
		if (g_quitting)
			break;
		if (ch == '\n') {
			char *line = sb.buf ? sb.buf : _strdup("");
			sb.buf = NULL;
			sb.len = 0;
			sb.cap = 0;
			sb.oom = false;
			if (line && g_msg_hwnd)
				PostMessageW(g_msg_hwnd, WM_EGFX_STDIN_LINE, 0, (LPARAM) line);
			else
				free(line);
		} else if (ch != '\r') {
			char c = (char) ch;
			egfx_wv_sb_append_n(&sb, &c, 1);
		}
	}
	egfx_wv_sb_free(&sb);
	if (!g_quitting && g_msg_hwnd)
		PostMessageW(g_msg_hwnd, WM_EGFX_STDIN_EOF, 0, 0);
	return 0;
}

bool
egfx_host_platform_init (int *argc, char ***argv)
{
	(void) argc;
	(void) argv;
	CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
	g_hinst = GetModuleHandleW(NULL);

	WNDCLASSEXW mc;
	memset(&mc, 0, sizeof mc);
	mc.cbSize        = sizeof mc;
	mc.lpfnWndProc   = msg_wnd_proc;
	mc.hInstance     = g_hinst;
	mc.lpszClassName = L"EgfxBrowserHostMsg";
	RegisterClassExW(&mc);

	WNDCLASSEXW wc;
	memset(&wc, 0, sizeof wc);
	wc.cbSize        = sizeof wc;
	wc.lpfnWndProc   = host_wnd_proc;
	wc.hInstance     = g_hinst;
	wc.hCursor       = LoadCursorW(NULL, (LPCWSTR) IDC_ARROW);
	wc.lpszClassName = L"EgfxBrowserHostWin";
	RegisterClassExW(&wc);

	g_msg_hwnd = CreateWindowExW(0, L"EgfxBrowserHostMsg", L"", 0,
	                             0, 0, 0, 0, HWND_MESSAGE, NULL, g_hinst, NULL);
	if (!g_msg_hwnd)
		return false;

	HANDLE th = CreateThread(NULL, 0, stdin_reader_thread, NULL, 0, NULL);
	if (th)
		CloseHandle(th);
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
	wchar_t *wtitle = utf8_to_wide((title && title[0]) ? title : "egfx-browser");
	DWORD style = headless ? WS_POPUP : WS_OVERLAPPEDWINDOW;
	int x = headless ? -16000 : CW_USEDEFAULT;
	int y = headless ? -16000 : CW_USEDEFAULT;
	HWND hwnd = CreateWindowExW(0, L"EgfxBrowserHostWin",
	                            wtitle ? wtitle : L"egfx-browser",
	                            style, x, y,
	                            width > 64 ? width : 1280,
	                            height > 64 ? height : 800,
	                            NULL, NULL, g_hinst, NULL);
	free(wtitle);
	if (!hwnd)
		return NULL;

	egfx_host_win_t *hw = calloc(1, sizeof *hw);
	if (!hw) {
		DestroyWindow(hwnd);
		return NULL;
	}
	hw->hwnd     = hwnd;
	hw->headless = headless;
	if (tab_id)
		hw->tab_id = _strdup(tab_id);
	SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR) hw);

	if (!headless)
		ShowWindow(hwnd, SW_SHOWNOACTIVATE);

	if (out_raw) {
		memset(out_raw, 0, sizeof *out_raw);
		out_raw->platform               = EGFX_PLATFORM_WIN32;
		out_raw->handle.win32.hwnd      = (void *) hwnd;
		out_raw->handle.win32.hinstance = (void *) g_hinst;
	}
	return hw;
}

void
egfx_host_win_set_title (egfx_host_win_t *win, const char *title)
{
	if (!win || !win->hwnd || win->headless || !title)
		return;
	wchar_t *w = utf8_to_wide(title);
	if (w) {
		SetWindowTextW(win->hwnd, w);
		free(w);
	}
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
	if (!win || !win->hwnd || width < 64 || height < 64)
		return;
	SetWindowPos(win->hwnd, NULL, 0, 0, width, height,
	             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void
egfx_host_win_focus (egfx_host_win_t *win)
{
	if (win && win->hwnd && !win->headless) {
		ShowWindow(win->hwnd, SW_SHOWNORMAL);
		SetForegroundWindow(win->hwnd);
	}
}

void
egfx_host_win_destroy (egfx_host_win_t *win)
{
	if (!win)
		return;
	win->closing = true;
	if (win->hwnd) {
		SetWindowLongPtrW(win->hwnd, GWLP_USERDATA, 0);
		DestroyWindow(win->hwnd);
	}
	free(win->tab_id);
	free(win);
}

int
egfx_host_platform_run (void)
{
	MSG msg;
	while (GetMessageW(&msg, NULL, 0, 0) > 0) {
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}

void
egfx_host_platform_quit (void)
{
	if (InterlockedCompareExchange(&g_quitting, 1, 0) == 0)
		PostQuitMessage(0);
}
