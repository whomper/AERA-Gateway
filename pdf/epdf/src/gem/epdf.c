/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * EPDF - the PDF viewer's GEM program. Stage 1: the text view. One
 * window shows the document's text, every page one after another, read
 * a page at a time between event calls (doc.c) and drawn by textwin.c.
 *
 * EPDF is a program only, so EPDF.INF is kept beside it (the
 * guidelines, 6.1), read once at the start and written when a setting
 * changes and at the end (the window's place).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "epdoc.h"
#include "winset.h"
#include "askpass.h"
#include "charset.h"
#include "tos.h"
#include "gemui.h"
#include "dialog.h"
#include "mbar.h"
#include "text.h"
#include "alert.h"
#include "av.h"
#include "dd.h"
#include "help.h"
#include "aboutbox.h"
#include "bgwork.h"
#include "twin.h"
#include "crash.h"
#include "plat.h"
#include "util.h"
#include "inf.h"
#include "search.h"
#include "clip.h"
#include "popup.h"
#include "menu.h"
#include "strip.h"
#include "pics.h"
#include "pic.h"
#include "dspjpeg.h"
#include "rdraw.h"
#include "click.h"
#include "epdf.h"
#include "progbar.h"
#include "badge.h"
#include "gwopen.h"
#include "trview.h"
#include "aboutline.h"
#include "charset.h"
#include "bidi.h"
#include "translate.h"
#include "langs.h"
#include "popup.h"
#include "gatedlg.h"
#include "filepick.h"
#include "edjob.h"
#include "conn.h"
#include "prjob.h"
#include "epovl.h"
#include "repo.h"

short ap_id;
short pix_aspect = 16;
short vdi_h, cw, ch, planes, gl_wchar, gl_hchar;
short desk_x, desk_y, desk_w, desk_h;
extern short scr_w, scr_h;

static MBAR menu;
static int has_menu, quit_now;
static char start_dir[160];		/* EPDF.PRG's folder: EPDF.INF, CRASH.LOG, EPDF.TXC */
static char inf_path[180], cache_path[180];
static INF inf;
static int lines_mode;
/* Options > Open on the Gateway (decided 7 Nov 2026): a PDF that isn't
   converted is converted by the Gateway while it is shown (gwopen.c) */
static int gw_on;
static unsigned short tr_port = TR_PORT;	/* translategate's */
static char gate_host[64];
static unsigned short lib_port = 2121;	/* the Library's (eftpgate's: LIBPORT= in the INF) */
static unsigned short gate_port = GATE_PORT;
/* Settings' Gateway page (decided 20 Nov 2026: by default as before it) */
static GWCONV gwc = { GWP_AUTO, 0, 1, GWV_STRIP, 0 };
static char open_dir[160] = "";		/* where Open looks first (FOLDER=) */
static int find_dir EPDOC;			/* a search runs: 1 forwards, -1 back; 0 none */
static EPDOC_T *gw_owner;		/* the document the Gateway's conversion is of (several documents) */
static int gw_word;			/* that conversion is a Word document's, opened from File > Open */
static EPDOC_T *job_owner;		/* the one a print or a page edit is of */
static void menu_states(void);
/* a menu item's tick, its tree's own CHECKED bit: seen when its menu drops,
   no AES call (each menu_icheck was 1.6 ms of a Falcon-4's start under TOS
   4.04, and the start made six; as menu_states' DISABLED, 2.50) */
static void menu_tick(short o, int on)
{
	if (o >= 0) {
		unsigned short *st = &menu.tree[o].ob_state;

		*st = (unsigned short)(on ? *st | CHECKED : *st & ~CHECKED);
	}
}

static void menu_tick_cmd(int cmd, int on)
{
	menu_tick(mbar_object(&menu, cmd), on);
}
static int menus_due;			/* menu_states() in the next idle turn */
static void command(int c);
static int job_running(void);	/* a copy, a search or the Gateway's conversion (D19) */

#ifndef BEG_MCTRL
#define BEG_MCTRL 3			/* wind_update: the mouse is ours while a selection is dragged */
#define END_MCTRL 2
#endif

/* the log (the guidelines' 6.5, D8: Options > Write a log only since 3 Dec
   2026, LOG= off at first; decided 22 Nov 2026): epdf.log beside EPDF.PRG,
   through common's conn.c (each line written at once, the file closed a
   second after, 256 KB rolling to epdf.old) */
static int log_on;

void log_event(const char *what, const char *a, const char *b)
{
	char line[200];
	int n = snprintf(line, sizeof line, "EPDF %s %s %s\n", what, a ? a : "", b ? b : "");

	nf_debug(line);
	if (log_on && n > 0) {
		/* "what -- a b": the time and the name are conn.c's; the tag,
		   the trailing blanks and the newline off */
		char *s = line + 5 + strlen(what) + 1, *e = line + (n < (int)sizeof line ? n : (int)sizeof line - 1);

		while (e > s && (e[-1] == '\n' || e[-1] == ' '))
			e--;
		conn_log(what, " -- ", s, (long)(e - s));
	}
}

/* the log's first line: "start -- EPDF 2.44, 2026-11-22 14:05:31" */
static void log_begin(void)
{
	char v[32];

	snprintf(v, sizeof v, "EPDF %s", app_version);
	conn_log_start(v);
}

static void log_set(int on, const char *dir)
{
	log_on = on;
	if (on && !conn_logfile[0])
		path_join(conn_logfile, sizeof conn_logfile, dir, "epdf.log");
	else if (!on) {
		conn_log_flush();
		conn_logfile[0] = '\0';
	}
}

int settings_lines(void)
{
	return lines_mode;
}

/* ---------------------------------------------------------------- EPDF.INF */

static const char inf_head[] =
	"; EPDF's settings. EPDF writes this file itself; a line it doesn't know is kept.\r\n\r\n";

extern long nf_on;		/* common's nf.S: NatFeats looked for only when set */

static void settings_read(void)
{
	long n;
	char *t = pf_load(inf_path, &n);
	const char *v;

	inf_init(&inf);
	if (t) {
		inf_parse(&inf, t, n);
		free(t);
	} else {
		inf_parse(&inf, inf_head, (long)strlen(inf_head));
	}
	/* NatFeats (the emulator's console, the rigs' log) only where the INF
	   asks: NATFEATS=1, which only the test rigs write; not in Settings.
	   Read before the first log_event: a probe made with nf_on 0 is
	   never made again (decided 15 Nov 2026;
	   a Vampire V4SA hung on the probe's illegal instruction) */
	if ((v = inf_get(&inf, "NATFEATS")) != NULL && v[0] == '1')
		nf_on = 1;
	if ((v = inf_get(&inf, "LINES")) != NULL)
		lines_mode = v[0] == '1';
	if ((v = inf_get(&inf, "PAGESTRIP")) != NULL)
		strip_set(v[0] == '1');
	if ((v = inf_get(&inf, "FOLDER")) != NULL && strlen(v) < sizeof open_dir)
		strcpy(open_dir, v);
	if ((v = inf_get(&inf, "GATEWAY")) != NULL)
		gw_on = v[0] == '1';
	if ((v = inf_get(&inf, "LOG")) != NULL)
		log_on = v[0] == '1';
	if ((v = inf_get(&inf, "SYSFSEL")) != NULL)
		filepick_system = v[0] == '1';	/* (the file named at the start: log_set) */
	if ((v = inf_get(&inf, "GATE")) != NULL && strlen(v) < sizeof gate_host)
		strcpy(gate_host, v);
	if ((v = inf_get(&inf, "LIBPORT")) != NULL && atol(v) > 0 && atol(v) < 65536)
		lib_port = (unsigned short)atol(v);	/* (the Library's: eftpgate's port, 2121 by default) */
	if ((v = inf_get(&inf, "GATEPORT")) != NULL && atol(v) > 0 && atol(v) < 65536)
		gate_port = (unsigned short)atol(v);
	/* Settings' Gateway page (decided 20 Nov 2026) */
	if ((v = inf_get(&inf, "GWPAGES")) != NULL)
		gwc.pages = !strcmp(v, "none") ? GWP_NONE : !strcmp(v, "mono") ? GWP_MONO : !strcmp(v, "colour") ? GWP_COLOUR :
			    !strcmp(v, "both") ? GWP_BOTH : GWP_AUTO;
	if ((v = inf_get(&inf, "GWPHOTOS")) != NULL)
		gwc.photos = !strcmp(v, "jpeg");
	if ((v = inf_get(&inf, "GWOPTIMISE")) != NULL)
		gwc.optimise = strcmp(v, "size") != 0;
	if ((v = inf_get(&inf, "GWPREVIEWS")) != NULL)
		gwc.previews = !strcmp(v, "on") ? GWV_ON : !strcmp(v, "off") ? GWV_OFF : GWV_STRIP;
	if ((v = inf_get(&inf, "GWKEEPORIG")) != NULL)
		gwc.keep = v[0] == '1';	/* (Settings' Gateway: the original pages kept) */
	{
		/* View > Translate and the language (decided 8 Nov 2026) */
		int t = (v = inf_get(&inf, "TRANSLATE")) != NULL && v[0] == '1';
		const char *to = inf_get(&inf, "TRANSLATETO");

		/* the rigs' printer (NVDI's picture driver to a file) and range:
		   not in Settings */
		if ((v = inf_get(&inf, "PRINTTO")) != NULL && v[0]) {
			static char dev[96];

			snprintf(dev, sizeof dev, "%s", v);
			prjob_device = dev;
		}
		if ((v = inf_get(&inf, "PRINTRANGE")) != NULL && v[0]) {
			prjob_first = atol(v);
			prjob_last = strchr(v, ' ') ? atol(strchr(v, ' ') + 1) : prjob_first;
		}
		if ((v = inf_get(&inf, "TRPORT")) != NULL && atol(v) > 0 && atol(v) < 65536)
			tr_port = (unsigned short)atol(v);	/* (translategate's elsewhere: the rigs) */
		tr_setup(gate_host, tr_port);
		if (t && !epovl_need(EPOVL_NET_ID))
			t = 0;		/* (epdfnet.ovl can't be had: the alert said why) */
		tr_set(t, to && translate_code_ok(to) ? to : "");
	}
}

static void settings_write(void)
{
	long n;
	char *t = inf_text(&inf, &n);

	if (t) {
		if (pf_save(inf_path, t, n) != 0)
			log_event("inf-not-written", inf_path, NULL);
		free(t);
	}
}

/* NAME=value, saved at once (6.5: what the user does goes to disk then) */
static void setting(const char *name, const char *value, const char *note)
{
	const char *old = inf_get(&inf, name);

	if (old && !strcmp(old, value))
		return;
	inf_set(&inf, name, value, note);
	settings_write();
}

/* Options > Write a log: on or off, kept in LOG= */
static void log_tick(int on)
{
	if (on) {
		log_set(1, start_dir);
		log_begin();
	} else {
		log_event("log", "off", NULL);
		log_set(0, start_dir);
	}
	setting("LOG", on ? "1" : "0", "1: epdf.log written beside EPDF.PRG (Options > Write a log)");
	if (has_menu)
		menu_tick_cmd(CMD_LOG, on);
}

static void window_place_save(void)
{
	short x, y, w, h;
	char v[32];

	win_where(&x, &y, &w, &h);
	if (w <= 0)
		return;
	snprintf(v, sizeof v, "%d,%d,%d,%d", x, y, w, h);
	setting("WINDOW", v, "the window's place and size: x,y,width,height in pixels");
}

/* ---------------------------------------------------------------- the document */

static void copy_end(const char *say);

/* the document couldn't be read (or opened at all) */
static void open_failed(void)
{
	alert(1, "[3][EPDF can't read this file as a PDF.][ OK ]");
	win_title();
	win_info();
	win_layout();
	win_draw_all();
}

/* the open begun: it goes on in the reader's slices (doc_slice), the
   window saying so, and opened() follows when it is done */
static int ed_may_close(void);
static void ed_forget(int all);
static void ed_reset(void);
static int ed_quiet;

static void pw_for(const char *path);
static void photo_mark(const char *p);
static int photo_tmp(const char *path);
static void photo_gone(const char *path);
static void pw_forget_all(void);
static const char *pw_kept(const char *path);

static void open_here(const char *p)
{
	if (!ed_may_close())
		return;
	photo_mark(NULL);	/* (open_doc marks a photo again) */
	if (!ed_quiet) {
		ed_reset();
		ed_forget(0);
	}
	if (gw_owner == epdoc_current()) {
		gw_stop();		/* (this window's old document's conversion: given up) */
		gw_owner = NULL;
	}
	win_zoom_end();
	win_zoom_forget();
	copy_end(NULL);			/* a copy of the old document's text: given up */
	tr_stop();			/* (the old document's page under translation) */
	{
		/* each document its own text cache file (several documents):
		   epdf.txc the first's, epdf2.txc, epdf3.txc, ... the others' */
		char cp[sizeof cache_path];
		int k = epdoc_number(epdoc_current());

		snprintf(cp, sizeof cp, "%s", cache_path);
		if (k > 1) {
			char *dot = strrchr(cp, '.');

			if (dot && strlen(cp) + 2 < sizeof cp)
				snprintf(dot, sizeof cp - (size_t)(dot - cp), "%d.txc", k);
		}
		pw_for(p);		/* (a protected PDF's password, if one is kept for it) */
		if (doc_open(p, win_cols(), lines_mode, cp) != 0) {
			open_failed();
			return;
		}
	}
	gw_forget(p);			/* (the Gateway's copies but the one open: never kept) */
	find_dir = 0;
	menus_due = 1;
	win_status(NULL);
	win_title();
	menu_states();
	win_layout();
	win_draw_all();
}

/* ---------------------------------------------------------------- several documents

   Each document in a window of its own (decided 1 Dec 2026; the family's
   3.1 and 3.2 through common's winset.c): opening a file while one is shown
   opens another window; ^U closes the one in front (the last: EPDF ends),
   ^W brings the next forward, the Window menu lists them. The one in front
   is the current document (epdoc.h): its state in the variables, the keys,
   the menus and the commands its; a message for another window is done with
   that window's document current for the time it takes. */
static WINSET wins;
static char win_text[WIN_MENU][WINSET_TITLE];
static void *win_listed[WIN_MENU];
static short win_ticked = -1;		/* the Window menu's entry ticked */
static void menu_rebuild(void);

static const char *win_title_of(void *d)
{
	return epdoc_title(d);
}

/* the document in front made current (the menus its) */
static void use_front(void)
{
	EPDOC_T *d = winset_front(&wins);

	if (d && d != epdoc_current()) {
		tr_stop();		/* (the page being translated is the old front's: its own again when it comes back) */
		epdoc_use(d);
		menus_due = 1;
		log_event("front", epdoc_title(d), NULL);
	}
}

/* the Library window in front (its keys, ^U, ^W) */
static int lib_front(void)
{
	short h = libview_handle(), t = -1, d;

	if (h < 0)
		return 0;
	wind_get(0, WF_TOP, &t, &d, &d, &d);
	return t == h;
}

/* textwin.c's: a window made again (a zoom) has a new handle */
static void handle_moved(short was, short now)
{
	void *d = winset_find(&wins, was);

	winset_remove(&wins, was);
	if (d && now >= 0)
		winset_add(&wins, now, d);
}

/* the Window menu as the windows are: their titles, the front one ticked.
   Its entries are padded to a title's whole length when the bar is built,
   so a name that changes is written into the tree in place; the bar is
   built again only when the number of windows changes (a build and
   menu_bar on an ST: 190 ms of the start, at its first two calls) */
static char win_pad[WIN_MENU][WINSET_TITLE];
static int win_built_n = 1;		/* entries in the bar as built (menu.c's one, "No window") */

static void wins_menu(void)
{
	int front = -1, changed = 0, n, i;

	if (!has_menu)
		return;
	epdoc_set_title(epdoc_current(), doc_is_open() || doc_opening() ? doc_name() : "");
	n = winset_menu(&wins, menu_win_items + WIN_FIXED, win_text, win_listed, WIN_MENU, CMD_WIN, win_title_of, &front, &changed);
	for (i = 0; i < n; i++) {	/* (each its title padded: the menu as wide as a title can be) */
		snprintf(win_pad[i], WINSET_TITLE, "%-*s", WINSET_TITLE - 1, win_text[i]);
		menu_win_items[WIN_FIXED + i].text = win_pad[i];
	}
	if (n != win_built_n) {
		menu_rebuild();
		win_built_n = n;
		win_ticked = -1;
	} else if (changed)
		for (i = 0; i < n; i++) {
			short o = mbar_object(&menu, CMD_WIN + i);
			char *t = o >= 0 ? (char *)menu.tree[o].ob_spec : NULL;
			size_t w = t ? strlen(t) : 0, l = strlen(win_text[i]);

			if (w < 4)
				continue;
			memset(t + 2, ' ', w - 3);	/* ("  Title   ": its place between the margins) */
			memcpy(t + 2, win_text[i], l < w - 3 ? l : w - 3);
		}
	for (i = 0; i < n; i++) {
		short o = mbar_object(&menu, CMD_WIN + i);

		if (o < 0)
			continue;
		if (win_listed[i])	/* ("No window": greyed) */
			menu.tree[o].ob_state &= ~DISABLED;
		else
			menu.tree[o].ob_state |= DISABLED;
		if (i == front && win_ticked != i)
			menu_tick(o, 1);
		else if (i != front && i == win_ticked)
			menu_tick(o, 0);
	}
	win_ticked = (short)front;
}

/* a window for another document, opened in front of the one there and
   made current; 0 when there's no memory or the AES has no window (the
   one in front as it was, said so) */
static int new_window(void)
{
	EPDOC_T *was = epdoc_current(), *d;
	short x, y, w, h;

	win_where(&x, &y, &w, &h);	/* (the one in front's place, a step down and right) */
	if (!(d = epdoc_new())) {
		alert(1, "[1][Not enough memory to open another document.][ OK ]");
		return 0;
	}
	if (w > 0) {
		/* a step down and right, as much smaller where it would go past
		   the desktop (the windows cascade: each one's title bar seen) */
		x += gl_wchar * 2;
		y += gl_hchar + 3;
		if (x + w > desk_x + desk_w)
			w = (short)(desk_x + desk_w - x);
		if (y + h > desk_y + desk_h)
			h = (short)(desk_y + desk_h - y);
		if (w < gl_wchar * 30 || h < gl_hchar * 8) {
			x = desk_x;	/* (too small: the first place again) */
			y = desk_y;
			w = desk_w;
			h = desk_h;
		}
	}
	if (win_open(x, y, w, h) < 0) {
		epdoc_free(d);
		epdoc_use(was);
		winset_no_window("EPDF");
		return 0;
	}
	if (winset_add(&wins, win_handle(), d) < 0) {
		win_close();
		epdoc_free(d);
		epdoc_use(was);
		alert(1, "[1][Not enough memory to open another document.][ OK ]");
		return 0;
	}
	log_event("window-new", NULL, NULL);
	return 1;
}

/* a file the user opens (Open..., a drop, VA_START, the command line):
   in the window shown when it has no document, else in a new one */
static int photo_open(const char *p, char *tmp, int n);
static int jpeg_name(const char *p);

static int word_file(const char *p);
static void word_open(const char *p);

static void open_doc(const char *p)
{
	char tmp[200];
	int photo;

	if (word_file(p)) {	/* (a Word document: made a PDF by the Gateway) */
		word_open(p);
		return;
	}
	photo = photo_open(p, tmp, sizeof tmp);

	if (photo < 0)
		return;
	if ((doc_is_open() || doc_opening()) && !new_window()) {
		if (photo)
			pf_remove(tmp);
		return;
	}
	if (photo) {	/* (the photo's page, under the photo's name) */
		const char *b = strrchr(p, '\\');

		open_here(tmp);
		photo_mark(p);
		doc_set_name(b ? b + 1 : p);
		win_title();
	} else
		open_here(p);
	wins_menu();
}

/* each file a VA_START string names (a command line, a drop, another
   program's), in turn: the first in the window with no document, the rest
   each in a new one */
static void open_docs(const char *list)
{
	char f[256];

	while ((list = av_arg(list, f, sizeof f)) != NULL && !quit_now)
		open_doc(f);
}

static void copy_end(const char *say);
static void ed_close_file(void);
static void ed_stop_now(void);

/* document d's window closed (its closer, ^U, the Window menu's): asked
   first when it has changes; the last one's closing ends EPDF. 1 when it
   closed */
static int close_window(EPDOC_T *d)
{
	EPDOC_T *was = epdoc_current();

	epdoc_use(d);
	if (!ed_may_close()) {
		epdoc_use(was);
		return 0;
	}
	if (winset_count(&wins) <= 1) {
		quit_now = 1;		/* (the last window: EPDF ends, 3.2) */
		return 1;
	}
	if (gw_owner == d) {
		gw_stop();		/* (its conversion given up) */
		gw_owner = NULL;
	}
	if (job_owner == d) {
		/* its print or page edit stopped, as at a quit */
		if (prjob_on()) {
			prjob_stop();
			while (prjob_on())
				prjob_slice(50);
		}
		ed_stop_now();
		job_owner = NULL;
	}
	win_zoom_end();
	win_zoom_forget();
	copy_end(NULL);
	tr_stop();
	ed_close_file();
	ed_forget(0);
	{
		char was_path[200];

		snprintf(was_path, sizeof was_path, "%s", doc_is_open() ? doc_path() : "");
		doc_close();
		photo_gone(was_path);	/* (a photo's page: never kept) */
	}
	winset_remove(&wins, win_handle());
	win_close();
	epdoc_free(d);
	log_event("window-closed", NULL, NULL);
	use_front();
	if (!epdoc_current()) {	/* (another program's window in front: the last of EPDF's) */
		EPDOC_T *f = winset_count(&wins) ? winset_front(&wins) : NULL;

		if (f)
			epdoc_use(f);
	}
	menus_due = 1;
	wins_menu();
	return 1;
}

/* a setting every window shows (the font, the page's lines, the page
   strip, Translate): each window laid out and drawn again, its own
   document current for it; the one in front last */
static void relayout_all(void)
{
	EPDOC_T *front = epdoc_current();
	int i;

	for (i = winset_count(&wins) - 1; i >= 0; i--)
		if (wins.w[i].app != front) {
			epdoc_use(wins.w[i].app);
			win_layout();
			win_draw_all();
		}
	epdoc_use(front);
	win_layout();
	win_draw_all();
}

/* ^Q, AP_TERM: each document with changes asked first; 1 when all may close */
static int all_may_close(void)
{
	EPDOC_T *was = epdoc_current();
	int i, ok = 1;

	for (i = 0; ok && i < winset_count(&wins); i++) {
		epdoc_use(wins.w[i].app);
		ok = ed_may_close();
	}
	epdoc_use(was);
	return ok;
}

static int settings_dialog(void);

/* the exchange's times (gateway-time in the log) */
static struct {
	unsigned long start, work, recv, in;	/* its start, the phases' starts; ms in its turns */
	long turns;
} gwt;

/* the document open isn't converted: the Gateway converts it while it is
   shown (Options > Open on the Gateway ticked) */
static void gateway_begin(void)
{
	int r;

	if (!gw_on || !doc_is_open() || doc_prepared() || gw_busy() || gw_is_temp(doc_path()) || !epovl_need(EPOVL_NET_ID))
		return;
	gw_set_translate(tr_on() ? tr_to() : "");	/* (Translate on: the Gateway translates with the conversion) */
	gw_set_thumbs(strip_on());	/* (the page strip on: the pages' previews come with it) */
	gw_set_conv(gwc.pages, gwc.photos, gwc.optimise, gwc.previews);
	gw_set_keep(gwc.keep);
	if (doc_encrypted()) {
		/* a protected PDF (decided 1 Dec 2026): warned first, its copy
		   having no password; the one it was opened with sent to the
		   Gateway in a header of its own (none kept: the empty one) */
		const char *kept = pw_kept(doc_path());
		const char *base = strrchr(doc_path(), '\\');

		if (alert(2, "[2][The optimised copy of %.40s won't need a password: anyone with the file can read it.][ Convert |Cancel]",
			  base ? base + 1 : doc_path()) != 1) {
			log_event("gateway", "not-started", "protected");
			return;
		}
		gw_set_password(kept);
	} else
		gw_set_password(NULL);
	r = gw_start(doc_path(), doc_path(), gate_host, gate_port);
	if (r == GW_NO_ADDRESS && settings_dialog())
		r = gw_start(doc_path(), doc_path(), gate_host, gate_port);
	if (r == GW_STARTED)
		gw_owner = epdoc_current();	/* (its copy opens in this document's window) */
	if (r == GW_NO_NETWORK)
		alert(1, "[1][The Gateway is reached through STinG, MiNTnet or MagiC-Net, and none of them is running.][ OK ]");
	else if (r == GW_NO_MEMORY)
		alert(1, "[3][Not enough memory to send it to the Gateway.][ OK ]");
	menus_due = 1;			/* (D19: greyed while it runs) */
	if (r == GW_STARTED) {
		memset(&gwt, 0, sizeof gwt);
		gwt.start = tos_ms();
	}
	log_event("gateway", r == GW_STARTED ? "started" : "not-started", NULL);
}

static void gw_time_note(unsigned long t0)
{
	char w[64];
	long d, t;
	unsigned long now = tos_ms();

	gwt.turns++;
	gwt.in += now - t0;
	gw_words(w, (int)sizeof w, &d, &t);
	if (!gwt.work && w[0] != 'S')		/* past "Sending to the Gateway..." */
		gwt.work = now;
	if (!gwt.recv && w[0] == 'R')		/* "Receiving from the Gateway..." */
		gwt.recv = now;
}

/* the Gateway has done: its copy opened in place of the PDF, or why not */
static void gateway_end(void)
{
	char copy[256], why[120];
	int r = gw_result(copy, sizeof copy, why, sizeof why);
	char q[8];

	if (r != 0)
		gw_owner = NULL;

	menus_due = 1;			/* (D19: the commands back after the conversion) */
	if (r != 0)
		gw_word = 0;
	snprintf(q, sizeof q, "%d", r);
	log_event("gateway-done", q, NULL);
	{
		/* where the time went: each phase's, and EPDF's share of it in
		   the exchange's turns (a slow line or a slow EPDF, from a log) */
		char m[120];
		unsigned long now = tos_ms(), w = gwt.work ? gwt.work : now, v = gwt.recv ? gwt.recv : now;

		snprintf(m, sizeof m, "send %lu work %lu receive %lu ms, %ld turns %lu ms", w - gwt.start,
			 v - w, now - v, gwt.turns, gwt.in);
		log_event("gateway-time", m, NULL);
	}
	if (r == 0 && gw_owner) {
		char src[256];
		EPDOC_T *was = epdoc_current();

		snprintf(src, sizeof src, "%s", gw_source());
		epdoc_use(gw_owner);	/* (in the window of the document converted) */
		open_here(copy);
		if (gw_word) {		/* (under the Word document's name: no original to draw from) */
			const char *b = strrchr(src, '\\');

			if (doc_is_open() || doc_opening())
				doc_set_name(b ? b + 1 : src);
			log_event("word-opened", b ? b + 1 : src, NULL);
		} else if (doc_is_open() || doc_opening())
			doc_set_original(src);	/* (its name the PDF's: the copy is EPDF's own) */
		win_title();
		gw_owner = NULL;
		gw_word = 0;
		epdoc_use(was);
		wins_menu();
	}
	else if (r == -3)
		alert(1, "[1][The Gateway at %.24s doesn't answer. Check that it is on and that the PDF converter is installed on it.][ OK ]",
		      gw_host());
	else if (r == -1)
		alert(1, "[1][%.110s][ OK ]", why);
}

/* a Word document (.doc, .docx; decided 3 Dec 2026): EPDF doesn't read
   one, the Gateway makes it an optimised PDF (pdfgate's LibreOffice), as
   Open on the Gateway does a PDF, and the PDF opens under its name */
static int word_file(const char *p)
{
	const char *e = strrchr(p, '.');

	return e && !strchr(e, '\\') && (!strcasecmp(e, ".doc") || !strcasecmp(e, ".docx"));
}

static void word_open(const char *p)
{
	int r;

	if (gw_busy()) {
		alert(1, "[1][The Gateway is converting another document. Open this one when it is done.][ OK ]");
		return;
	}
	if (!gate_host[0] && (alert(1, "[1][A Word document is made a PDF by the Gateway. Give its address in Settings.][Settings|Cancel]") != 1 ||
			      !settings_dialog() || !gate_host[0]))
		return;
	if ((doc_is_open() || doc_opening()) && !new_window())
		return;
	if (!epovl_need(EPOVL_NET_ID))
		return;
	gw_set_translate(tr_on() ? tr_to() : "");
	gw_set_thumbs(strip_on());
	gw_set_conv(gwc.pages, gwc.photos, gwc.optimise, gwc.previews);
	gw_set_keep(gwc.keep);
	gw_set_password(NULL);
	r = gw_start(p, NULL, gate_host, gate_port);
	if (r == GW_STARTED) {
		gw_owner = epdoc_current();
		gw_word = 1;
	} else if (r == GW_NO_NETWORK)
		alert(1, "[1][The Gateway is reached through STinG, MiNTnet or MagiC-Net, and none of them is running.][ OK ]");
	else if (r == GW_NO_MEMORY)
		alert(1, "[3][Not enough memory to send it to the Gateway.][ OK ]");
	menus_due = 1;
	log_event("word", r == GW_STARTED ? "started" : "not-started", p);
	wins_menu();
}

static void opened(void)
{
	bg_opened();
	tr_new_document();
	win_title();
	menu_states();
	win_layout();
	/* the Gateway after the layout: its request names the screen's pens
	   and the column the pictures are shown in (before it the column was
	   0 and no pens were sent: a 256-colour screen had its pages in 16,
	   greys and colours dithered, 8 Dec 2026) */
	gateway_begin();
	win_draw_all();
}

/* a document's edit paths, on its heap (epdf_doc_init): the switched
   block (epdoc.h) kept small */
static struct edpaths {
	char ed_origin[200], ed_file[200], ed_target[200], ed_tmp[200];
	char lib_from[FP_PATH + FP_LONG];	/* opened from the Library: its path there ("LIB:\\..."), else "" */
	long lib_ver;				/* ... and the version opened (a store's base) */
	long lib_id;				/* ... and its id there (an edit under another name: "L id") */
	int lib_told;				/* "kept as it is" said once */
	/* a Library document's pages since it was opened (its edits, sent to the Gateway as a page
	   list: LIBRARY.md's SITE EDIT): each page's origin << 24 | its page there (0-based),
	   origin 0 the master, 1 to 4 the PDFs inserted (lib_ins); NULL while as opened */
	long *lib_map, lib_npages, *lib_next, lib_nnext;
	int lib_nins;
	char lib_ins[4][200];
	char photo[200];			/* opened from a JPEG on a disk: its path (the window's name, Save as...'s
						   folder); the document is photoN.pdf beside EPDF (photo_open) */
} *edp EPDOC;
static char ed_title[64] EPDOC;
static int ed_changed EPDOC;

/* ---------------------------------------------------------------- the Library
   (decided 1 Dec 2026; docs/LIBRARY.md): the family dialog's place beside
   the drives where the Gateway's address is set (epdflib.ovl, loaded for
   the dialog); a document opened from it is made for this Atari by the Gateway
   and fetched (lib_open), shown under its Library name; Save as... into it
   stores the document (its original, where an optimised copy has one) */
#define PW_TYPED 128			/* the most typed (askpass: 127) */
static char lib_job[FP_PATH + FP_LONG];	/* the job's path in the Library */
static char lib_src[200];		/* a store's file */
static long lib_base;
static int lib_tries;
static EPDOC_T *lib_owner;		/* the document a store is for */
static int lib_mode;			/* the store's kind: 0 the file, 1 an edit (a page list), 2 a copy */
static int lib_page_list(char *out, int n, long l_id);
static void lib_map_forget(void);
static int lib_send_edit(long base, long l_id);

static const FP_PLACE *lib_offer(void)
{
	if (!gate_host[0] || !epovl_need(EPOVL_LIB_ID))
		return NULL;
	lib_setup(gate_host, lib_port, "", start_dir);
	lib_set_conv(gwc.pages, gwc.photos, gwc.optimise, gwc.previews, gwc.keep, strip_on());
	return lib_place();
}

static int lib_is(const char *p)
{
	return !strncmp(p, "LIB:", 4);
}

static void lib_open_doc(const char *path, const char *pw)
{
	if (lib_busy()) {
		alert(1, "[1][EPDF is still opening|another document from|the Library.][ OK ]");
		return;
	}
	if (path != lib_job)
		snprintf(lib_job, sizeof lib_job, "%s", path);
	if (!lib_open(lib_job, pw))
		alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
	menus_due = 1;
}

static void page_step(long d);
static int lib_goto;			/* the page to show once it is open (a find's line in the Library window) */
static int lib_win_open, lib_win_store;	/* the opening, the store asked by the Library window */

/* (libview.h: the Library window's calls into EPDF.PRG) */
void epdf_lib_open(const char *path, int page)
{
	lib_tries = 0;
	lib_goto = page;
	lib_win_open = 1;
	lib_open_doc(path, NULL);
	if (!lib_busy())
		lib_win_open = 0;
}

int epdf_lib_store(const char *local, const char *path)
{
	if (lib_busy())
		return 0;
	snprintf(lib_job, sizeof lib_job, "%s", path);
	snprintf(lib_src, sizeof lib_src, "%s", local);
	lib_owner = NULL;
	lib_mode = 0;
	lib_win_store = 1;
	if (!lib_store(lib_src, lib_job, 0)) {
		lib_src[0] = 0;
		lib_win_store = 0;
		alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
		return 0;
	}
	menus_due = 1;
	return 1;
}

void epdf_lib_title_of(const char *local, char *out, int n)
{
	if (doc_is_open() && !strcasecmp(doc_path(), local)) {
		char t[FP_LONG];

		doc_title(t, sizeof t);
		if (t[0])
			snprintf(out, (size_t)n, "%s", t);
	}
}

int epdf_file_open(const char *path)
{
	return doc_open_anywhere(path);
}

/* the Library window told how an opening or a store it asked for ended */
static void lib_win_told(int storing, int ok)
{
	if (storing && lib_win_store) {
		lib_win_store = 0;
		libview_stored(ok);
	} else if (!storing && lib_win_open) {
		lib_win_open = 0;
		libview_opened(ok);
	}
}

/* the job's end: the copy opened under its Library name, or the password
   asked, or what went wrong said */
static void lib_ended(void)
{
	char local[256], kept[24], why[200], title[64];
	long id = 0, ver = 0;
	int r = lib_result(local, sizeof local, &id, &ver, kept, sizeof kept, why, sizeof why);
	int storing = lib_src[0] != 0;

	menus_due = 1;
	if (r == REPO_STOPPED) {
		log_event(storing ? "library-store" : "library-open", "stopped", NULL);
		lib_src[0] = 0;
		lib_win_told(storing, 0);
		return;
	}
	if (r == REPO_OLD) {
		alert(1, "[1][The Gateway needs updating to|open a protected PDF from the|Library.][ OK ]");
		return;
	}
	if (r == REPO_PASSWORD) {
		char typed[PW_TYPED], *u;
		long n = 0;
		int a;

		lib_title(lib_job, title, sizeof title);
		log_event("password-asked", lib_tries ? "again" : "first", "library");
		a = askpass("EPDF", title, typed, sizeof typed, lib_tries > 0);
		lib_tries++;
		if (a != 1) {
			lib_win_told(0, 0);
			return;
		}
		u = atari_to_utf8(typed, (long)strlen(typed), &n);
		askpass_wipe(typed, sizeof typed);
		if (u) {
			lib_open_doc(lib_job, u);
			askpass_wipe(u, n);
			free(u);
		}
		return;
	}
	if (r == REPO_CHANGED && storing) {
		/* the Library's copy is newer than the one opened (decided 2 Dec 2026's words) */
		char a2[200];
		int k;

		lib_title(lib_job, title, sizeof title);
		snprintf(a2, sizeof a2, "[2][%.30s was changed|in the Library since you opened|it (on another Atari, or here|in another window).][Save a copy|Replace|Cancel]", title);
		k = alert(2, a2);
		log_event("library-changed", k == 1 ? "copy" : k == 2 ? "replace" : "cancel", NULL);
		if (k == 1) {
			char *dot = strrchr(lib_job, '.');
			char np[sizeof lib_job];

			snprintf(np, sizeof np, "%.*s 2%s", dot ? (int)(dot - lib_job) : (int)strlen(lib_job), lib_job, dot ? dot : "");
			snprintf(lib_job, sizeof lib_job, "%s", np);
			if (lib_mode == 1) {	/* (an edit's copy: the document as it is here) */
				lib_mode = 0;
				snprintf(lib_src, sizeof lib_src, "%s", doc_path());
			}
			lib_store(lib_src, lib_job, 0);
		} else if (k == 2) {
			if (lib_mode == 1)
				lib_send_edit(-1, 0);
			else
				lib_store(lib_src, lib_job, -1);
		} else
			lib_src[0] = 0;
		return;
	}
	if (r == REPO_THERE && storing && lib_win_store) {
		/* (Store document...: the name is taken, asked here) */
		lib_title(lib_job, title, sizeof title);
		{
			char a2[160];

			snprintf(a2, sizeof a2, "[2][%.30s is in the Library|already. Replace it? The one|there goes to its Trash.][Cancel|Replace]", title);
			if (alert(1, a2) != 2) {
				lib_src[0] = 0;
				lib_win_told(1, 0);
				return;
			}
		}
		lib_store(lib_src, lib_job, -1);
		return;
	}
	if (r == REPO_THERE && storing) {	/* (the dialog asked already: replaced) */
		if (lib_mode == 2)
			lib_copy(edp->lib_from, lib_job, -1);
		else
			lib_store(lib_src, lib_job, -1);
		return;
	}
	if (r != 1) {
		log_event(storing ? "library-store" : "library-open", "failed", why);
		if (!why[0] || strstr(why, "connect") || strstr(why, "reach") || strstr(why, "not connected") ||
		    strstr(why, "timed out"))
			alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
		else
			alert(1, "[1][%.100s][ OK ]", why);
		lib_src[0] = 0;
		lib_win_told(storing, 0);
		return;
	}
	lib_tries = 0;
	if (storing) {
		EPDOC_T *was = epdoc_current();

		log_event("library-stored", kept, lib_job);
		lib_src[0] = 0;
		if (lib_owner) {
			epdoc_use(lib_owner);
			snprintf(edp->lib_from, sizeof edp->lib_from, "%s", lib_job);
			edp->lib_ver = ver;
			edp->lib_id = id;
			if (lib_mode == 1 || (lib_mode == 0 && ed_changed)) {	/* (saved: as the Library has it now) */
				ed_changed = 0;
				lib_map_forget();
				win_title();
			}
			if (!strcmp(kept, "optimised") && !edp->lib_told) {
				edp->lib_told = 1;
				alert(1, "[1][This optimised PDF has no|original, so the Library keeps|it as it is: every Atari is|sent this copy.][ OK ]");
			}
			epdoc_use(was);
		}
		win_status(NULL);
		lib_win_told(1, 1);
		return;
	}
	/* opened: the copy in a window of its own, under its Library name */
	lib_title(lib_job, title, sizeof title);
	log_event("library-opened", title, local);
	open_doc(local);
	doc_set_name(title);
	snprintf(edp->lib_from, sizeof edp->lib_from, "%s", lib_job);
	edp->lib_ver = ver;
	edp->lib_id = id;
	win_title();
	if (lib_goto > 0 && doc_view()) {	/* (a find's line: its page) */
		page_step(lib_goto - 1 - dv_page_at_top(doc_view()));
		log_event("library-goto", NULL, NULL);
	}
	lib_goto = 0;
	lib_win_told(0, 1);
}

/* Save as... into the Library: what is stored is the document's original
   where it is an optimised copy that has one (LIBRARY.md), else the file */
static void lib_save(const char *path)
{
	if (lib_busy()) {
		alert(1, "[1][EPDF is still busy with|the Library.][ OK ]");
		return;
	}
	snprintf(lib_job, sizeof lib_job, "%s", path);
	lib_owner = epdoc_current();
	if (edp->lib_from[0]) {
		int same = !strcasecmp(edp->lib_from, path);

		if (same && !ed_changed)
			return;		/* (as the Library has it) */
		if (same && edp->lib_map) {	/* its edits as a page list: the Gateway builds the master (LIBRARY.md) */
			if (lib_send_edit(edp->lib_ver, 0))
				return;
		} else if (!same && edp->lib_map && edp->lib_id > 0) {
			/* edited, under another name: a new document built on the Gateway from the original's master
			   ("L id" lines), never from this copy (decided 2 Dec 2026) */
			if (lib_send_edit(0, edp->lib_id))
				return;
		} else if (!same && !ed_changed) {	/* another name: its master stored again there */
			lib_mode = 2;
			snprintf(lib_src, sizeof lib_src, "copy");
			if (lib_copy(edp->lib_from, path, 0))
				return;
			lib_src[0] = 0;
			alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
			return;
		}
	}
	lib_mode = 0;
	snprintf(lib_src, sizeof lib_src, "%s", ed_changed ? doc_path() : doc_original());
	lib_base = edp->lib_from[0] && !strcasecmp(edp->lib_from, path) ? edp->lib_ver : 0;
	if (!lib_store(lib_src, lib_job, lib_base)) {
		lib_src[0] = 0;
		alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
	}
	menus_due = 1;
}

static const DL_TYPE open_types[] = { { "PDF/JPG/Word files", "PDF JPG JPEG DOC DOCX" }, { "PDF files", "PDF" },
				       { "JPEG files", "JPG JPEG" }, { "Word files", "DOC DOCX" }, { "All files", "" } };
static const FP_SPEC open_spec = { "Open a PDF or a photo", "Open", "No folder opened from yet", "EPDF", open_types, 5 };
#define OPEN_MOST 8
static char (*picked)[FP_PATH + FP_LONG];
static int npicked;

static void took(const char *p)
{
	if (npicked < OPEN_MOST)
		snprintf(picked[npicked++], sizeof picked[0], "%s", p);
}

static void open_dialog(void)
{
	char dir[FP_PATH], (*recent)[FP_PATH];
	int i;

	/* the family dialog (decided 1 Dec 2026: the Library beside the drives;
	   Settings' "Use the system file selector" gives the AES's) */
	if (!(recent = calloc(FP_RECENT, FP_PATH)) || !(picked = calloc(OPEN_MOST, sizeof picked[0]))) {
		free(recent);
		alert(1, "[1][Not enough memory for the dialog.][ OK ]");
		return;
	}
	snprintf(dir, sizeof dir, "%s%s", open_dir, open_dir[0] && open_dir[strlen(open_dir) - 1] != '\\' ? "\\" : "");
	if (open_dir[0])
		snprintf(recent[0], FP_PATH, "%s", dir);
	filepick_system = settings_fsel;
	filepick_place = lib_offer();
	npicked = 0;
	font_for_dialog();
	filepick_run(&open_spec, dir, recent, took, NULL);
	font_back();
	filepick_place = NULL;
	free(recent);
	log_event("open-dialog", npicked ? "ok" : "cancel", NULL);
	for (i = 0; i < npicked; i++) {
		if (lib_is(picked[i]) && i) {
			alert(1, "[1][EPDF opens one document from|the Library at a time.][ OK ]");
			break;
		}
		{
			char *s = strrchr(picked[i], '\\');

			if (s && s - picked[i] < (long)sizeof open_dir) {
				char d[sizeof open_dir];

				snprintf(d, sizeof d, "%.*s", (int)(s - picked[i]), picked[i]);
				if (strcmp(d, open_dir)) {
					snprintf(open_dir, sizeof open_dir, "%s", d);
					setting("FOLDER", open_dir, "the folder File > Open shows first");
				}
			}
		}
		if (lib_is(picked[i])) {	/* (the dialog opens there next time, as on a drive) */
			lib_tries = 0;
			lib_open_doc(picked[i], NULL);
			continue;
		}
		open_doc(picked[i]);
	}
	free(picked);
	picked = NULL;
}

/* Library > Store document... (^T): a PDF or a Word file on this Atari
   chosen in the family dialog (the drives only), then the Library
   window's Store dialog (its name, folder and ticks) */
static const DL_TYPE store_types[] = { { "PDF/Word files", "PDF DOC DOCX" }, { "PDF files", "PDF" }, { "All files", "" } };
static const FP_SPEC store_spec = { "Store in the Library", "Choose", "No folder opened from yet", "EPDF", store_types, 3 };

static void store_dialog(void)
{
	char dir[FP_PATH], (*recent)[FP_PATH];

	if (!(recent = calloc(FP_RECENT, FP_PATH)) || !(picked = calloc(OPEN_MOST, sizeof picked[0]))) {
		free(recent);
		alert(1, "[1][Not enough memory for the dialog.][ OK ]");
		return;
	}
	snprintf(dir, sizeof dir, "%s%s", open_dir, open_dir[0] && open_dir[strlen(open_dir) - 1] != '\\' ? "\\" : "");
	if (open_dir[0])
		snprintf(recent[0], FP_PATH, "%s", dir);
	filepick_system = settings_fsel;
	filepick_place = NULL;
	npicked = 0;
	font_for_dialog();
	filepick_run(&store_spec, dir, recent, took, NULL);
	font_back();
	free(recent);
	log_event("store-dialog", npicked ? "ok" : "cancel", NULL);
	if (npicked && !lib_is(picked[0]))
		libview_store(picked[0]);
	free(picked);
	picked = NULL;
}

/* File > Save Optimised... (decided 8 Nov 2026): the converted PDF open (an
   "Optimised" one: the Gateway's copy, or EConvert's file) written where
   the user says, as it is: nothing converted again. Under the PDF's own
   name by default, in its folder; written to a temporary name and renamed
   (6.4's safe save) */
int pf_wopen(const char *path);
long pf_wwrite(int h, const void *data, long len);
int pf_wclose(int h, const char *path, int keep);

/* the family's save dialog (guidelines 5.12, decided 25 Nov 2026), or the
   AES's selector with Settings' "Use the system file selector" */
static const DL_TYPE save_types[] = { { "PDF files", "PDF" }, { "All files", "" } };
static const FP_SPEC save_spec = { "Save the optimised PDF", "Save", "No folder saved to yet", "EPDF", save_types, 2 };

static void save_optimised(void)
{
	static char name[FP_NAMEW];
	char dir[FP_PATH], full[256], *s, (*recent)[FP_PATH];
	const char *o = doc_original();
	int in, out, ok = 1, r;
	char *buf;
	long n;

	if (!doc_is_open() || !doc_prepared())
		return;
	snprintf(name, sizeof name, "%s", doc_name());
	s = strrchr(o, '\\');
	if (s && s - o < FP_PATH - 1)
		snprintf(dir, sizeof dir, "%.*s", (int)(s - o + 1), o);
	else
		dir[0] = 0;
	/* (the dialog's last folders, 1.3 KB, only while it is open) */
	if (!(recent = calloc(FP_RECENT, FP_PATH))) {
		alert(1, "[1][Not enough memory for the dialog.][ OK ]");
		return;
	}
	font_for_dialog();
	r = filepick_save(&save_spec, dir, recent, name, (int)sizeof name, full, (int)sizeof full, NULL);
	font_back();
	free(recent);
	log_event("save-dialog", r ? "ok" : "cancel", filepick_system ? "system" : "family");
	if (!r)
		return;
	if (!strcasecmp(full, doc_path()))
		return;			/* (itself) */
	if ((in = pf_open(doc_path(), PF_READ)) < 0) {
		alert(1, "[1][EPDF can't read the optimised PDF.][ OK ]");
		return;
	}
	if (!(buf = malloc(32768L)) || (out = pf_wopen(full)) < 0) {
		free(buf);
		pf_close(in);
		alert(1, "[1][%.30s can't be written there.][ OK ]", name);
		return;
	}
	graf_mouse(BUSYBEE, NULL);
	while ((n = pf_read(in, buf, 32768L)) > 0)
		if (pf_wwrite(out, buf, n) != n) {
			ok = 0;
			break;
		}
	if (n < 0)
		ok = 0;
	pf_close(in);
	free(buf);
	if (pf_wclose(out, full, ok) != 0)
		ok = 0;
	graf_mouse(ARROW, NULL);
	log_event("save-optimised", ok ? "ok" : "failed", full);
	if (!ok)
		alert(1, "[1][%.30s couldn't be written: the disk may be full.][ OK ]", name);
}

/* ---------------------------------------------------------------- page editing */
/* (decided 29 Nov 2026) Insert PDF... puts another PDF's pages after the
   page in view; Delete page takes the page in view, or the pages selected
   in the strip; each edit writes the document so far to an edit file
   beside EPDF.PRG (edit1.pdf, edit2.pdf by turns: edjob.c) and opens that,
   under the document's own name. Save writes it over the document, Save
   as... where the user says (a copy to NAME.PD$ there, renamed over it once
   nothing has it open); closing or quitting with changes asks first */
#define ed_origin (edp->ed_origin)
#define ed_file (edp->ed_file)
#define ed_target (edp->ed_target)
#define ed_tmp (edp->ed_tmp)		/* the document's own path while an edit file is open */
static int ed_next EPDOC;		/* (each document's own pair: ed_path) */
static int ed_after EPDOC;			/* what the job's end does (ED_THEN_*) */
static long ed_page EPDOC;			/* the page shown after an edit */
enum { ED_THEN_OPEN = 1, ED_THEN_SAVED };

static void open_here(const char *p);

static int ed_busy(void)
{
	return edjob_on();
}

static void ed_reset(void)
{
	ed_changed = 0;
	ed_origin[0] = 0;
	ed_title[0] = 0;
}

/* the next edit file's path: beside the program, the one not open; each
   document its own pair (several documents, epdoc.h): edit1.pdf and
   edit2.pdf the first's, edit3.pdf and edit4.pdf the second's, ... */
static int ed_base(void)
{
	return (epdoc_number(epdoc_current()) - 1) * 2;
}

static void ed_path(char *p, size_t n)
{
	ed_next = ed_next == 1 ? 2 : 1;
	snprintf(p, n, "%s%sedit%d.pdf", start_dir, start_dir[0] ? "\\" : "", ed_base() + ed_next);
}

/* an edit made since the start: edit1.pdf or edit2.pdf may be there (a
   run without one asks GEMDOS nothing of them: files.py's budget, 6.5) */
static int ed_made;
#define ED_MOST 16			/* (the edit files of eight documents) */

static void ed_forget(int all)
{
	char p[200];
	int k;

	if (!ed_made)
		return;
	/* this document's pair; at the end (all) every document's */
	for (k = all ? 1 : ed_base() + 1; k <= (all ? ED_MOST : ed_base() + 2); k++) {
		snprintf(p, sizeof p, "%s%sedit%d.pdf", start_dir, start_dir[0] ? "\\" : "", k);
		if (all || strcasecmp(p, doc_is_open() ? doc_path() : ""))
			pf_remove(p);
	}
}

/* ---------------------------------------------------------------- a photo
   (decided 3 Dec 2026: a JPEG opens from a disk as from the Library): made a
   one-page PDF beside the program by EConvert's picpdf.c (in epdfedit.ovl),
   photo1.pdf to photo8.pdf, the first not open; removed when its window
   closes, and every one at the end */
#define PHOTO_MOST 8
static int photo_made;
static unsigned char photo_taken;	/* (bit k-1: photoK.pdf a window's, from its making to its window's close) */

static void photo_path(char *p, size_t n, int k)
{
	snprintf(p, n, "%s%sphoto%d.pdf", start_dir, start_dir[0] ? "\\" : "", k);
}

/* a name that ends in .jpg or .jpeg */
static int jpeg_name(const char *p)
{
	const char *dot = strrchr(p, '.');

	return dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg"));
}

/* the document opened from a photo at p (NULL: not from one) */
static void photo_mark(const char *p)
{
	if (edp)
		snprintf(edp->photo, sizeof edp->photo, "%s", p ? p : "");
}

/* path one of the photos' PDFs */
static int photo_tmp(const char *path)
{
	char t[200];
	int k;

	for (k = 1; photo_made && k <= PHOTO_MOST; k++) {
		photo_path(t, sizeof t, k);
		if (!strcasecmp(t, path))
			return k;
	}
	return 0;
}

/* path, if it is a photo's page, removed and its name free again */
static void photo_gone(const char *path)
{
	int k = photo_tmp(path);

	if (k) {
		pf_remove(path);
		photo_taken &= (unsigned char)~(1 << (k - 1));
	}
}

/* p a JPEG (by its first bytes)? Then its page made in tmp: 1; 0 not a JPEG (opened as a PDF); -1 it
   couldn't be made (said) */
static int photo_open(const char *p, char *tmp, int n)
{
	unsigned char b[3];
	long size = 0;
	char why[80];
	const char *e = strrchr(p, '.');
	void *h;
	int k;

	/* a name in .pdf is read as a PDF without a look (one Fopen a document: files.py) */
	if (e && (e[1] | 0x20) == 'p' && (e[2] | 0x20) == 'd' && (e[3] | 0x20) == 'f' && !e[4])
		return 0;
	h = pdf_os_open(p, &size);
	if (!h)
		return 0;	/* (open_here says what is wrong) */
	k = pdf_os_read(h, 0, b, 3) == 3 && b[0] == 0xff && b[1] == 0xd8 && b[2] == 0xff;
	pdf_os_close(h);
	if (!k)
		return 0;
	for (k = 1; k <= PHOTO_MOST; k++) {
		photo_path(tmp, (size_t)n, k);
		if (!(photo_taken & (1 << (k - 1))) && !doc_open_anywhere(tmp))
			break;
	}
	if (k > PHOTO_MOST) {
		alert(1, "[1][EPDF shows eight photos at|most: close one first.][ OK ]");
		return -1;
	}
	if (!epovl_need(EPOVL_EDIT_ID))
		return -1;
	photo_made = 1;
	if (cv_picture_pdf(PIC_JPEG, p, tmp, why, sizeof why)) {
		const char *s = strrchr(p, '\\');

		log_event("photo", "failed", why);
		alert(1, "[1][%.30s can't be shown:|%.40s.][ OK ]", s ? s + 1 : p, why);
		return -1;
	}
	photo_taken |= (unsigned char)(1 << (k - 1));
	log_event("photo", p, tmp);
	return 1;
}

/* an edit file open (the document's changes): closed before it is removed */
static void ed_close_file(void)
{
	if (ed_origin[0])
		doc_close();
}

/* the document's own path and name (the edit file's are EPDF's) */
static const char *ed_own_path(void)
{
	return ed_origin[0] ? ed_origin : doc_path();
}

/* a Library document's page map after this edit (taken when the edit has
   been made: ed_ended); an origin no slot is left for: -1, and Save then
   can't say it to the Gateway */
static void lib_map_next(const char *const *srcs, const PSPAGE *pg, long np)
{
	long i, *m;

	free(edp->lib_next);
	edp->lib_next = NULL;
	if (!edp->lib_from[0] || !(m = malloc((size_t)np * sizeof *m)))
		return;
	for (i = 0; i < np; i++) {
		if (pg[i].doc == 0)
			m[i] = !edp->lib_map ? pg[i].page : pg[i].page < edp->lib_npages ? edp->lib_map[pg[i].page] : -1;
		else {
			int k;

			for (k = 0; k < edp->lib_nins && strcasecmp(edp->lib_ins[k], srcs[pg[i].doc]); k++)
				;
			if (k == edp->lib_nins && k < 4)
				snprintf(edp->lib_ins[edp->lib_nins++], sizeof edp->lib_ins[0], "%s", srcs[pg[i].doc]);
			m[i] = k < 4 ? (long)(k + 1) << 24 | pg[i].page : -1;
		}
	}
	edp->lib_next = m;
	edp->lib_nnext = np;
}

static void lib_map_forget(void)
{
	free(edp->lib_map);
	free(edp->lib_next);
	edp->lib_map = edp->lib_next = NULL;
	edp->lib_nins = 0;
}

/* the page list LIBRARY.md's SITE EDIT takes: a line a run ("M 1-2",
   "A1 1-3"), 1-based; 0 when a page's origin isn't known */
static int lib_page_list(char *out, int n, long l_id)
{
	long i, k = 0;

	out[0] = 0;
	if (!edp->lib_map)
		return 0;
	for (i = 0; i < edp->lib_npages;) {
		long o = edp->lib_map[i], j = i + 1;

		if (o < 0)
			return 0;
		while (j < edp->lib_npages && edp->lib_map[j] == o + (j - i))
			j++;
		if (o >> 24)
			k += snprintf(out + k, (size_t)(n - k), "A%ld %ld-%ld\n", o >> 24, (o & 0xFFFFFFL) + 1, (o & 0xFFFFFFL) + (j - i));
		else if (l_id > 0)	/* (a new document: the original by its id) */
			k += snprintf(out + k, (size_t)(n - k), "L %ld %ld-%ld\n", l_id, o + 1, o + (j - i));
		else
			k += snprintf(out + k, (size_t)(n - k), "M %ld-%ld\n", o + 1, o + (j - i));
		if (k >= n - 1)
			return 0;
		i = j;
	}
	return 1;
}

/* the edit sent: 1 begun */
static int lib_send_edit(long base, long l_id)
{
	char *list = malloc(2048);
	const char *files[4];
	int i, ok = 0;

	if (list && lib_page_list(list, 2048, l_id)) {
		for (i = 0; i < edp->lib_nins; i++)
			files[i] = edp->lib_ins[i];
		lib_mode = 1;
		snprintf(lib_src, sizeof lib_src, "edit");
		ok = lib_edit(lib_job, base, files, edp->lib_nins, list);
		if (!ok)
			lib_src[0] = 0;
	}
	free(list);
	return ok;
}

static void ed_begin_edit(const char *const *srcs, int n, const PSPAGE *pg, long np, long show, const char *what)
{
	if (!epovl_need(EPOVL_EDIT_ID))
		return;
	ed_path(ed_file, sizeof ed_file);
	lib_map_next(srcs, pg, np);
	if (!edjob_edit(srcs, n, pg, np, ed_file)) {
		alert(1, "[1][Not enough memory to change the pages.][ OK ]");
		return;
	}
	ed_made = 1;
	if (!ed_origin[0]) {
		snprintf(ed_origin, sizeof ed_origin, "%s", doc_path());
		snprintf(ed_title, sizeof ed_title, "%s", doc_name());
	}
	ed_after = ED_THEN_OPEN;
	ed_page = show;
	log_event("edit", what, ed_file);
	menus_due = 1;
	win_status(NULL);
}

static void delete_pages(void)
{
	long n = doc_pages(), i, k = 0, top, *sel;
	PSPAGE *pg;
	const char *src[1];
	int nsel;

	if (!doc_is_open() || n < 2 || job_running() || ed_busy())
		return;
	sel = calloc((size_t)n, sizeof *sel);
	pg = malloc((size_t)n * sizeof *pg);
	if (!sel || !pg) {
		free(sel);
		free(pg);
		return;
	}
	nsel = strip_selected(sel, n);
	top = doc_view() ? dv_page_at_top(doc_view()) : 0;
	if (nsel <= 0) {
		sel[0] = top;
		nsel = 1;
	}
	{
		char *gone = calloc((size_t)n, 1);

		if (!gone) {
			free(sel);
			free(pg);
			return;
		}
		for (i = 0; i < nsel; i++)
			if (sel[i] >= 0 && sel[i] < n)
				gone[sel[i]] = 1;
		for (i = 0; i < n; i++)
			if (!gone[i]) {
				pg[k].doc = 0;
				pg[k++].page = i;
			}
		/* the page shown after: the first kept at or after the first gone */
		for (i = 0; i < n && !gone[i]; i++)
			;
		top = i;
		for (i = 0; i < top; i++)
			if (gone[i])
				top--;
		free(gone);
	}
	if (k == 0) {			/* (every page: greyed, but a key) */
		free(sel);
		free(pg);
		return;
	}
	src[0] = doc_path();
	ed_begin_edit(src, 1, pg, k, top < k ? top : k - 1, nsel > 1 ? "delete pages" : "delete page");
	free(sel);
	free(pg);
}

static void insert_pdf(void)
{
	static char name[16];
	char dir[200], full[256], *sl;
	short button;
	PSPAGE *pg;
	PDOC *d;
	long n = doc_pages(), m, i, k = 0, at;
	const char *src[2];
	int r;

	if (!doc_is_open() || job_running() || ed_busy())
		return;
	/* the AES's selector, as File > Open... */
	if (open_dir[0])
		snprintf(dir, sizeof dir, "%s\\*.PDF", open_dir);
	else
		snprintf(dir, sizeof dir, "%c:\\*.PDF", (char)('A' + Dgetdrv()));
	if (!fsel_exinput(dir, name, &button, "Insert a PDF") || !button || !name[0])
		return;
	strcpy(full, dir);
	sl = strrchr(full, '\\');
	if (!sl)
		return;
	strcpy(sl + 1, name);
	log_event("insert-dialog", "ok", NULL);
	/* its pages counted (an open of its own: a broken or encrypted one said so now) */
	if (!(d = calloc(1, sizeof *d)))
		return;
	graf_mouse(BUSYBEE, NULL);
	r = pdf_open(d, full);
	m = r == 0 ? pdf_pages(d) : -1;
	if (r == 0 && d->encrypted)
		m = -2;
	pdf_close(d);
	free(d);
	graf_mouse(ARROW, NULL);
	if (m == -2) {
		alert(1, "[1][An encrypted PDF can't be inserted.][ OK ]");
		return;
	}
	if (m <= 0) {
		alert(1, "[1][That PDF can't be read.][ OK ]");
		return;
	}
	if (!(pg = malloc((size_t)(n + m) * sizeof *pg)))
		return;
	at = doc_view() ? dv_page_at_top(doc_view()) : n - 1;
	for (i = 0; i <= at && i < n; i++) {
		pg[k].doc = 0;
		pg[k++].page = i;
	}
	for (i = 0; i < m; i++) {
		pg[k].doc = 1;
		pg[k++].page = i;
	}
	for (i = at + 1; i < n; i++) {
		pg[k].doc = 0;
		pg[k++].page = i;
	}
	src[0] = doc_path();
	src[1] = full;
	ed_begin_edit(src, 2, pg, k, at + 1, "insert");
	free(pg);
}

/* Save (as... with ask): the edited document written over its own file,
   or where the user says */
static const DL_TYPE sv_types[] = { { "PDF files", "PDF" }, { "All files", "" } };
static const FP_SPEC sv_spec = { "Save the PDF as", "Save", "No folder saved to yet", "EPDF", sv_types, 2 };

/* a Library document's name as a name to save under: the last part of its
   path (UTF-8) in the Atari's set, in the order it is typed, not as it is
   shown (doc_name(): Hebrew right to left), without ".pdf"; "" for none */
static void lib_plain_name(char *out, size_t n)
{
	const char *b = strrchr(edp->lib_from, '\\');
	char *a;
	long al = 0;

	out[0] = 0;
	if (!edp->lib_from[0] || !b)
		return;
	if ((a = cs_to_atari(b + 1, (long)strlen(b + 1), CS_UTF8, &al)) != NULL) {
		snprintf(out, n, "%.*s", (int)al, a);
		free(a);
		if (strlen(out) > 4 && !strcasecmp(out + strlen(out) - 4, ".pdf"))
			out[strlen(out) - 4] = 0;
	}
}

static int save_doc(int ask)
{
	static char name[FP_LONG];
	char dir[FP_PATH], full[FP_PATH + FP_LONG + 8], *s, (*recent)[FP_PATH];
	const char *own = ed_own_path();
	size_t k;

	if (!doc_is_open() || job_running() || ed_busy())
		return 0;
	if (!ask && !ed_changed)
		return 1;
	if (!ask && (edp->photo[0] || jpeg_name(edp->lib_from)))
		ask = 1;	/* (a photo's page: kept as a PDF of its own, the photo as it is) */
	if (!ask && edp->lib_from[0]) {	/* (a Library document: saved there) */
		lib_save(edp->lib_from);
		return 1;
	}
	if (ask) {
		snprintf(name, sizeof name, "%s", ed_title[0] ? ed_title : doc_name());
		if (edp->lib_from[0]) {	/* (its Library name as typed, ".pdf" back) */
			lib_plain_name(name, sizeof name - 4);
			if (!jpeg_name(name))
				strcat(name, ".pdf");
		}
		if (jpeg_name(name)) {	/* (a photo: "photo.pdf", the PDF beside it) */
			char *dot = strrchr(name, '.');

			if ((size_t)(dot - name) + 5 <= sizeof name)
				strcpy(dot, ".pdf");
		}
		if (edp->photo[0])
			own = edp->photo;
		s = strrchr(own, '\\');
		if (s && s - own < FP_PATH - 1)
			snprintf(dir, sizeof dir, "%.*s", (int)(s - own + 1), own);
		else
			dir[0] = 0;
		if (!(recent = calloc(FP_RECENT, FP_PATH))) {
			alert(1, "[1][Not enough memory for the dialog.][ OK ]");
			return 0;
		}
		filepick_place = lib_offer();
		if (filepick_place)	/* (the line under the list, and the name proposed: the PDF's title) */
		{
			char t[FP_LONG];

			doc_title(t, sizeof t);
			if (!t[0]) {	/* (no title: the file's name without its extension) */
				char *dot;

				snprintf(t, sizeof t, "%s", ed_title[0] ? ed_title : doc_name());
				if (edp->lib_from[0])
					lib_plain_name(t, sizeof t);
				if ((dot = strrchr(t, '.')) != NULL && (!strcasecmp(dot, ".pdf") || jpeg_name(t)))
					*dot = 0;
			}
			lib_set_save(doc_prepared() && !strcasecmp(doc_original(), doc_path()), t);
		}
		font_for_dialog();
		k = (size_t)filepick_save(&sv_spec, dir, recent, name, (int)sizeof name, full, (int)sizeof full, NULL);
		font_back();
		filepick_place = NULL;
		free(recent);
		log_event("saveas-dialog", k ? "ok" : "cancel", NULL);
		if (!k)
			return 0;
		if (lib_is(full)) {
			lib_save(full);
			return 1;
		}
	} else
		snprintf(full, sizeof full, "%s", own);
	snprintf(ed_target, sizeof ed_target, "%s", full);
	snprintf(ed_tmp, sizeof ed_tmp, "%s", full);
	k = strlen(ed_tmp);
	if (k < 2)
		return 0;
	ed_tmp[k - 1] = '$';
	if (!epovl_need(EPOVL_EDIT_ID))
		return 0;
	if (!edjob_copy(doc_path(), ed_tmp)) {
		alert(1, "[1][Not enough memory to save.][ OK ]");
		return 0;
	}
	ed_after = ED_THEN_SAVED;
	ed_page = doc_view() ? dv_page_at_top(doc_view()) : 0;
	log_event("save", ask ? "as" : "over", full);
	menus_due = 1;
	return 1;
}

/* the job's end: the edit file opened under the document's name, or the
   copy renamed over its target and that opened */
static void ed_ended(int r, const char *why)
{
	char a[300];

	if (r == ED_FAILED || r == ED_STOPPED) {
		log_event(r == ED_FAILED ? "edit-failed" : "edit-stopped", why, NULL);
		if (ed_after == ED_THEN_OPEN) {
			pf_remove(ed_file);
			free(edp->lib_next);
			edp->lib_next = NULL;
			if (!ed_changed)
				ed_origin[0] = 0;
		} else
			pf_remove(ed_tmp);
		if (r == ED_FAILED) {
			snprintf(a, sizeof a, "[1][%s couldn't be %s:|%.60s][ OK ]", ed_title[0] ? ed_title : doc_name(),
				 ed_after == ED_THEN_OPEN ? "changed" : "saved", why);
			alert(1, a);
		}
		ed_after = 0;
		menus_due = 1;
		return;
	}
	if (ed_after == ED_THEN_OPEN) {
		char was[200];

		snprintf(was, sizeof was, "%s", doc_path());
		ed_quiet = 1;
		open_here(ed_file);
		ed_quiet = 0;
		doc_set_name(ed_title);
		ed_changed = 1;
		if (edp->lib_next) {	/* (a Library document: its pages' origins as they are now) */
			free(edp->lib_map);
			edp->lib_map = edp->lib_next;
			edp->lib_npages = edp->lib_nnext;
			edp->lib_next = NULL;
		}
		if (strcasecmp(was, ed_origin))
			pf_remove(was);	/* (the edit file before) */
		doc_want(ed_page);
		win_goto_page(ed_page);
		win_title();
		win_status(NULL);
	} else if (ed_after == ED_THEN_SAVED) {
		/* every handle on the target closed first: the view's document */
		char cur[200];

		snprintf(cur, sizeof cur, "%s", doc_path());
		doc_close();
		if (pf_size(ed_target) >= 0 && pf_remove(ed_target) != 0) {
			pf_remove(ed_tmp);
			snprintf(a, sizeof a, "[1][%.40s can't be replaced.][ OK ]", ed_target);
			alert(1, a);
			ed_quiet = 1;
			open_here(cur);
			ed_quiet = 0;
			if (ed_title[0])
				doc_set_name(ed_title);
			ed_after = 0;
			return;
		}
		pf_rename(ed_tmp, ed_target);
		if (strcasecmp(cur, ed_target) && strcasecmp(cur, ed_origin))
			pf_remove(cur);	/* (the edit file) */
		ed_origin[0] = 0;
		ed_title[0] = 0;
		ed_changed = 0;
		ed_quiet = 1;
		open_here(ed_target);
		ed_quiet = 0;
		doc_want(ed_page);
		win_goto_page(ed_page);
		win_status("Saved.");
		log_event("saved", ed_target, NULL);
	}
	ed_after = 0;
	menus_due = 1;
}

/* closing the document (a quit, another opened) with changes: asked
   first. 1 go on (saved, or not wanted), 0 stay */
/* a page edit or save under way stopped (a window closed, the end): only
   its file removed */
static void ed_stop_now(void)
{
	char why[96];
	int r = 0;

	if (!edjob_on())
		return;
	edjob_stop();
	while (edjob_on() && !(r = edjob_slice(50, why, (int)sizeof why)))
		;
	ed_after = ED_THEN_OPEN;
	ed_ended(r ? r : ED_STOPPED, why);
}

static int ed_may_close(void)
{
	char a[160];
	int b;

	if (ed_quiet || !doc_is_open() || !ed_changed)
		return 1;
	snprintf(a, sizeof a, "[2][Save the changes to %.40s?][Save|Don't save|Cancel]", ed_title[0] ? ed_title : doc_name());
	b = alert(1, a);
	log_event("save-ask", b == 1 ? "save" : b == 2 ? "don't" : "cancel", NULL);
	if (b == 3)
		return 0;
	if (b == 1) {
		char why[96];
		int r = 0;

		if (!save_doc(0))
			return 0;
		graf_mouse(BUSYBEE, NULL);
		while (edjob_on() && !(r = edjob_slice(100, why, (int)sizeof why)))
			;
		graf_mouse(ARROW, NULL);
		ed_ended(r, why);
		if (r != ED_DONE)
			return 0;
	}
	ed_changed = 0;
	ed_origin[0] = 0;
	ed_title[0] = 0;
	return 1;
}

/* ---------------------------------------------------------------- the selection, Find, Copy */

static char find_text[65];
static EPDOC long find_page, find_from;	/* where it goes on */
static long find_left EPDOC;			/* pages it may still look at */

/* Copy and Find next greyed where they can't be used (the guidelines, 4.4);
   an item's menu_ienable only when its state changes (an AES call each, on
   every step of a selection dragged) */
/* what the menu tree shows (menu_states: set only when it changes); -1 not
   known (a tree just built: menu_rebuild) */
static signed char ms_was[18] = { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 };
static signed char ms_tick = -1, ms_ztick = -1, ms_plural = -1;

static void menu_states(void)
{
	static const short cmd[18] = { CMD_COPY, CMD_SELALL, CMD_FIND, CMD_FINDNEXT, CMD_FINDPREV, CMD_PAGES,
				       CMD_SAVEOPT, CMD_ZOOMTOGGLE, CMD_OPEN, CMD_PRINT,
				       CMD_INSERT, CMD_SAVE, CMD_SAVEAS, CMD_DELPAGE, CMD_GOTO,
				       CMD_LIBOPEN, CMD_LIBSTORE, CMD_LIBFIND };
	signed char *was = ms_was;
	DOCVIEW *v = doc_view();
	signed char now[18], z;
	/* a job the user started (a copy, a search, the Gateway's conversion):
	   the commands that would start another are greyed till it ends (D19,
	   decided 9 Nov 2026) */
	int job = job_running();
	int i;

	menus_due = 0;
	if (!has_menu)
		return;
	/* (the author's restrictions: Copy and Print greyed for a document that
	   forbids them, decided 1 Dec 2026) */
	now[0] = v && v->sel_p0 >= 0 && !job && doc_may_copy();
	now[1] = v != NULL;
	now[2] = v != NULL && !job;
	now[3] = now[4] = v && find_text[0] && !job;
	now[5] = doc_has_pages() != 0;		/* (greyed for a file without its pages whole) */
	now[6] = v && doc_prepared() && !job;	/* Save Optimised...: a converted PDF's */
	z = (signed char)(v && doc_pages_mode() && win_zoom_can(-1));	/* (a page zoomed) */
	now[7] = z || (v && doc_pages_mode() && win_zoom_can(1));
	now[8] = !job;
	now[9] = v && !job && doc_may_print();	/* Print...: a document open, no job (D19), printing allowed */
	/* page editing: not on a protected PDF (its copy would have no
	   password: refused for now, decided 1 Dec 2026) */
	now[10] = v && !job && !doc_encrypted();	/* Insert PDF... */
	now[11] = v && !job && ed_changed;	/* Save: with changes */
	now[12] = v && !job && !doc_encrypted();	/* Save as... */
	now[14] = v && doc_pages() > 1;		/* Go to page...: a document of more than one page */
	now[15] = now[17] = gate_host[0] != 0;	/* the Library: where the Gateway's address is given */
	now[16] = gate_host[0] && !job && !lib_busy();	/* Store document...: not while a store or an opening runs */
	{
		/* Delete page: not the only page, nor every page selected */
		long np = doc_pages(), sel = strip_selected(NULL, np);

		now[13] = v && !job && np > 1 && sel < np && !doc_encrypted();
		{
			/* "Delete pages" with several selected: the item's own
			   text, the s in the padding after "page" (the key stays) */
			signed char want = sel >= 2;

			if (want != ms_plural) {
				char *t = (char *)menu.tree[mbar_object(&menu, CMD_DELPAGE)].ob_spec, *q = t ? strstr(t, "Delete page") : NULL;

				if (q && (q[11] == ' ' || q[11] == 's') && q[12] == ' ')
					q[11] = want ? 's' : ' ';
				ms_plural = want;
			}
		}
	}
	for (i = 0; i < 18; i++)
		if (now[i] != was[i]) {
			/* an item's state is its own tree's bit, seen when its menu
			   drops: set here, no AES call (a copy greys and ungreys ten
			   items, menu_ienable's traps 10 ms of an 8 MHz ST's Copy) */
			unsigned short *st = &menu.tree[mbar_object(&menu, cmd[i])].ob_state;

			*st = (unsigned short)(now[i] ? *st & ~DISABLED : *st | DISABLED);
			was[i] = now[i];
		}
	if (doc_pages_mode() != ms_tick) {
		ms_tick = (signed char)doc_pages_mode();
		menu_tick_cmd(CMD_PAGES, ms_tick);
		log_event("pages-tick", ms_tick ? "1" : "0", NULL);	/* (the rigs: prepared.py) */
	}
	if (z != ms_ztick) {
		ms_ztick = z;
		menu_tick_cmd(CMD_ZOOMTOGGLE, ms_ztick);
	}
}

/* the settings' ticks, on a tree just built (unticked as built: an AES
   call less each, 15 ms of an ST's start) */
static void menu_ticks(void)
{
	menu_tick_cmd(CMD_LINES, lines_mode);
	if (strip_on())
		menu_tick_cmd(CMD_STRIP, 1);
	menu_tick_cmd(CMD_GATEWAY, gw_on);
	menu_tick_cmd(CMD_TRANSLATE, tr_on());
	if (log_on)
		menu_tick_cmd(CMD_LOG, 1);
}

/* the menu bar made again (the Window menu's entries changed: a window
   opened or closed, a document's name), its ticks and states as they were;
   the old one kept when there's no room for the new */
static void menu_rebuild(void)
{
	MBAR old = menu;

	if (!has_menu || menu_build(&menu, gl_wchar, gl_hchar, scr_w, scr_h) != 0) {
		menu = old;
		return;
	}
	menu_bar(old.tree, 0);
	if (!menu_bar(menu.tree, 1)) {
		mbar_free(&menu);
		menu = old;
		menu_bar(menu.tree, 1);
		return;
	}
	mbar_free(&old);
	memset(ms_was, -1, sizeof ms_was);
	ms_tick = ms_ztick = ms_plural = -1;
	menu_ticks();
	menu_states();
}

static void select_span(long p0, long o0, long p1, long o1)
{
	DOCVIEW *v = doc_view();
	long q0, r0, q1, r1;

	if (!v)
		return;
	q0 = v->sel_p0, r0 = v->sel_o0, q1 = v->sel_p1, r1 = v->sel_o1;
	if (p0 >= 0 && (p1 < p0 || (p1 == p0 && o1 < o0))) {
		long t;		/* in order, as dv_select keeps it */

		t = p0, p0 = p1, p1 = t;
		t = o0, o0 = o1, o1 = t;
	}
	if (q0 == p0 && r0 == o0 && q1 == p1 && r1 == o1)
		return;			/* the same again (^A twice): nothing to turn over */
	dv_select(v, p0, o0, p1, o1);
	/* the rows whose look changed: the old shape off, the new one on */
	win_sel_change(q0, r0, q1, r1, p0, o0, p1, o1);
	menus_due = 1;		/* Copy's state in the next turn: an AES call off the key's */
}

/* the search starts after the selection (before it, going back), or at the
   top of the window */
static void find_start(int dir)
{
	DOCVIEW *v = doc_view();

	if (!v || !find_text[0])
		return;
	if (v->sel_p0 >= 0) {
		find_page = dir > 0 ? v->sel_p1 : v->sel_p0;
		find_from = dir > 0 ? v->sel_o1 : v->sel_o0;
	} else {
		find_page = dv_page_at_top(v);
		find_from = dir > 0 ? 0 : 0x7fffffffL;
	}
	find_dir = dir;
	find_left = doc_pages() + 1;
	menus_due = 1;			/* (D19: greyed while it runs) */
	win_status("finding...");
	log_event("find", find_text, dir > 0 ? "next" : "previous");
}

/* the search on through the pages read, a page a step; a page not read yet
   is read first. 1 while it goes on */
static int find_step(void)
{
	long len, at, n;
	const char *t;
	char msg[96];

	if (!find_dir)
		return 0;
	if (find_left-- <= 0) {
		find_dir = 0;
		menus_due = 1;
		snprintf(msg, sizeof msg, "\"%.30s\" isn't in the document", find_text);
		win_status(msg);
		log_event("find-none", find_text, NULL);
		return 0;
	}
	t = doc_page_text(find_page, &len);
	if (!t) {
		find_left++;			/* that page doesn't count yet */
		doc_want(find_page);
		return 1;
	}
	while (find_dir > 0 ? search_text(t, len, find_text, find_from, &at, &n)
			    : search_text_back(t, len, find_text, find_from, &at, &n)) {
		char p[16];
		long ls = at;

		while (ls > 0 && t[ls - 1] != '\n')
			ls--;
		if (t[ls] == 0x7F) {
			/* inside a picture's line ("\x7F<object> <w>x<h>"): not text */
			find_from = find_dir > 0 ? at + 1 : at;
			if (find_dir < 0 && at == 0)
				break;
			continue;
		}

		find_dir = 0;
		menus_due = 1;
		select_span(find_page, at, find_page, at + n);
		win_show(find_page, at);
		snprintf(p, sizeof p, "%ld", find_page + 1);
		snprintf(msg, sizeof msg, "found on page %s", p);
		win_status(msg);
		log_event("found", p, NULL);
		return 0;
	}
	/* the next page round, from its start (its end, going back) */
	if (find_dir > 0) {
		find_page = find_page + 1 < doc_pages() ? find_page + 1 : 0;
		find_from = 0;
	} else {
		find_page = find_page > 0 ? find_page - 1 : doc_pages() - 1;
		find_from = 0x7fffffffL;
	}
	return 1;
}

/*
 * Copy: the selection's text to the clipboard, lines ending CR LF; the
 * soft breaks as spaces (or line ends, showing the page's lines). A job
 * of its own between event calls (the guidelines' Speed: a whole book is
 * a normal thing to copy, 8.5 s on an ST in one go): 1 KB of the text a
 * step, handed to common's sliced clipboard writer (clip_put_step, which
 * writes it 16 KB at a time), its progress on the info line, Esc or Undo
 * to stop it (the clipboard as it was, or no half-written one).
 */
#define COPY_STEP 1024
static struct {
	int on;
	long p, at;			/* the page and offset it goes on from */
	long p0, o0, p1, o1;		/* the selection, as it was when Copy began */
	long len, missing;
	int skip;			/* inside a picture's line (pdftext.c's "\x7F..."): not copied */
	unsigned long said;		/* tos_ms() when the progress was last shown */
	char *piece;			/* a step's text, line ends made CR LF: COPY_STEP * 2 + 2 bytes,
					   taken while a copy goes on (not resident: 1 Nov 2026) */
} cp EPDOC;

/* a job the user started runs: a copy, a search, the Gateway's conversion */
static int job_running(void)
{
	return cp.on || find_dir || gw_busy() || prjob_on() || edjob_on() || lib_busy();
}

static void copy_end(const char *say)
{
	menus_due = 1;			/* (D19: the commands back after the copy) */
	if (cp.on)
		clip_put_end(0);	/* given up: the old clipboard kept, or this one removed */
	free(cp.piece);
	memset(&cp, 0, sizeof cp);
	if (say)
		win_status(say);
}

static void copy(void)
{
	DOCVIEW *v = doc_view();

	if (!v || v->sel_p0 < 0 || cp.on)
		return;
	if (!clip_put_begin()) {
		win_status("Couldn't write the clipboard.");
		return;
	}
	memset(&cp, 0, sizeof cp);
	if (!(cp.piece = malloc(COPY_STEP * 2 + 2))) {
		clip_put_end(0);
		win_status("too little memory to copy");
		return;
	}
	cp.on = 1;
	menus_due = 1;			/* (D19: greyed while it runs) */
	cp.p0 = v->sel_p0;
	cp.o0 = v->sel_o0;
	cp.p1 = v->sel_p1;
	cp.o1 = v->sel_o1;
	cp.p = cp.p0;
	cp.at = cp.o0;
	win_status("copying...");
}

/* the copy on by up to 1 KB of text; 1 while it goes on */
static int copy_step(void)
{
	long len, e, end;
	const char *t;
	char *q;

	if (!cp.on)
		return 0;
	if (cp.p > cp.p1) {
		char n[16];
		int ok = cp.len > 0;

		cp.on = 0;		/* clip_put_end is called here, not by copy_end */
		if (clip_put_end(ok) && ok) {
			snprintf(n, sizeof n, "%ld", cp.len);
			copy_end(cp.missing ? "Copied to the clipboard. Pages not read yet were left out." : "Copied to the clipboard.");
			log_event("copied", n, NULL);	/* the copy done, its status shown */
		} else {
			copy_end("nothing copied");
		}
		return 0;
	}
	t = doc_page_text(cp.p, &len);
	if (!t) {
		cp.missing++;
		cp.p++;
		cp.at = 0;
		return 1;
	}
	end = cp.p == cp.p1 && cp.o1 < len ? cp.o1 : len;
	e = end - cp.at > COPY_STEP ? cp.at + COPY_STEP : end;
	q = cp.piece;
	if (cp.at == 0 && cp.p > cp.p0 && cp.len) {
		*q++ = '\r';
		*q++ = '\n';
	}
	{
		/* the step's text, its state in locals: the loop in registers,
		   not in cp's fields (40 ms for 2 KB on an ST with them) */
		const char *sp = t + cp.at, *stop = t + e;
		int skip = cp.skip, lm = lines_mode;
		char prev = cp.at > 0 ? t[cp.at - 1] : '\n';

		while (sp < stop) {
			char c = *sp++;

			if (skip)			/* a picture's line, and its line end */
				skip = c != '\n';
			else if (c == 0x7F && prev == '\n')
				skip = 1;
			else if (c == '\n' || (c == '\r' && lm)) {
				*q++ = '\r';
				*q++ = '\n';
			} else
				*q++ = c == '\r' ? ' ' : c;
			prev = c;
		}
		cp.skip = skip;
	}
	if (q > cp.piece && !clip_put_step(cp.piece, (long)(q - cp.piece))) {
		cp.on = 0;
		clip_put_end(0);
		copy_end("Couldn't write the clipboard.");
		return 0;
	}
	cp.len += (long)(q - cp.piece);
	if (e >= end) {
		cp.p++;
		cp.at = 0;
		/* the progress every quarter of a second (the guidelines' Speed);
		   the AES draws the info line again at each one */
		if (cp.p1 > cp.p0 && tos_ms() - cp.said >= 250 && !win_progress_shown()) {
			char msg[48];

			snprintf(msg, sizeof msg, "copying... %ld of %ld pages", cp.p - cp.p0, cp.p1 - cp.p0 + 1);
			win_status(msg);
			cp.said = tos_ms();
		}
	} else {
		cp.at = e;
	}
	return 1;
}

/* a click in the text: the selection made by dragging; with Shift, the
   selection there is taken on to where the button is let go */
/* messages that come while a press is held (press_track): as the loop's */
static void message(const short *msg);
static void select_word(short mx, short my);

static void held_msg(short *m)
{
	message(m);
}

/* a press in the Library window: told at once (the row chosen on the press,
   the right button's menu), then the release waited for, as the text's,
   which arms the next press as a double click (without it the loop saw the
   held button as a new press each turn) */
static void lib_click(short mx, short my, short mb, short kstate)
{
	static const GRECT anywhere = { 0, 0, 32767, 32767 };
	int right = (mb & 2) != 0;

	libview_click(mx, my, press_double(1, mx, my) ? 2 : 1, kstate, right);
	if (!right) {
		press_track(&anywhere, mx, my, 0, held_msg, 0, 0);
	} else {
		short x, y, b, k;

		for (;;) {
			graf_mkstate(&x, &y, &b, &k);
			if (!(b & 3))
				break;
			evnt_timer_(10);
		}
	}
}

/* a left press in the text (the guidelines, 5.8): the selection's first
   cell at once; let go where it was, nothing (or, the second press of a
   double click, the word); moved while held, the selection follows the
   mouse until it is let go */
static int shift(short kstate);

static void click(short mx, short my, short kstate, int dbl)
{
	DOCVIEW *v = doc_view();
	long ap, ao, p, o, lp, lo;
	short mb, ks;
	static const GRECT anywhere = { 0, 0, 32767, 32767 };
	int how;

	{
		/* the page strip: its page at the view's top (a zoom ended first) */
		long sp;

		if (strip_in(mx, my))
			strip_focus(1);	/* (the keys the strip's: Del, ^A, Tab back) */
		else
			strip_focus(0);
		if (strip_in(mx, my) && (sp = strip_press(mx, my, held_msg)) >= 0) {
			/* the family's lists (5.8, WINDOWS.md 2.2; decided 29 Nov
			   2026): Shift+click adds or takes a page, Control+click
			   the pages from the last clicked */
			int sh = shift(kstate), ct = (kstate & 4) != 0;

			if (win_zoomed()) {
				win_zoom_end();
				menu_states();
			}
			{
				char a[16];

				snprintf(a, sizeof a, "%ld", sp + 1);
				log_event(sh ? "strip-shift-click" : ct ? "strip-ctrl-click" : "strip-click", a, NULL);
			}
			{
				int grid = strip_grid_on();

				strip_select_click(sp, sh, ct);
				menus_due = 1;
				win_status(NULL);
				if (!sh && !ct)
					win_goto_page(sp);
				if (grid || strip_grid_on())
					win_draw_all();	/* (the grid of the pages selected, or the text again) */
				if (strip_selected(NULL, 0) >= 2) {
					char w[32];

					snprintf(w, sizeof w, "%d pages selected", strip_selected(NULL, 0));
					win_status(w);
				}
			}
			return;
		}
		if (strip_in(mx, my))
			return;		/* (its bar, or a press let go elsewhere) */
	}
	if (strip_grid_on()) {
		/* the grid: a page clicked opened, the grid left */
		long gp = win_grid_page(mx, my);

		if (gp >= 0) {
			log_event("grid-click", NULL, NULL);
			strip_select_none();
			win_goto_page(gp);
			menus_due = 1;
			win_draw_all();
			strip_refresh();
		}
		return;
	}
	if (win_zoomed()) {
		/* held and moved: the page dragged under the mouse (decided 8 Nov
		   2026); a click alone gives the text back */
		if (press_track(&anywhere, mx, my, 0, held_msg, 0, 0) != PRESS_DRAG) {
			win_zoom_end();
			menu_states();
			return;
		}
		wind_update(BEG_MCTRL);
		graf_mouse(FLAT_HAND, NULL);
		for (;;) {
			short nx, ny;

			graf_mkstate(&nx, &ny, &mb, &ks);
			if (!(mb & 1))
				break;
			if (nx != mx || ny != my) {
				win_zoom_pan(nx - mx, ny - my);
				mx = nx;
				my = ny;
			}
		}
		graf_mouse(ARROW, NULL);
		wind_update(END_MCTRL);
		return;
	}
	if (!dbl && !(kstate & (K_LSHIFT | K_RSHIFT)) && win_zoom_at(mx, my))
		return;			/* a picture with more pixels: shown whole */
	if (!v || !win_hit(mx, my, &p, &o)) {
		if (v && v->sel_p0 >= 0)
			select_span(-1, 0, 0, 0);
		return;
	}
	if ((kstate & (K_LSHIFT | K_RSHIFT)) && v->sel_p0 >= 0) {
		ap = v->sel_p0;
		ao = v->sel_o0;
	} else {
		ap = p;
		ao = o;
	}
	select_span(ap, ao, p, o);
	lp = p;
	lo = o;
	how = press_track(&anywhere, mx, my, 0, held_msg, 0, 0);
	if (how != PRESS_DRAG) {
		if (dbl)
			select_word(mx, my);	/* the double click's word, on its second release */
		else if (v->sel_p0 == v->sel_p1 && v->sel_o0 == v->sel_o1)
			select_span(-1, 0, 0, 0);	/* a click alone: nothing selected */
		menu_states();
		return;
	}
	wind_update(BEG_MCTRL);
	for (;;) {
		graf_mkstate(&mx, &my, &mb, &ks);
		if (!(mb & 1))
			break;
		if (win_hit(mx, my, &p, &o) && (p != lp || o != lo)) {
			/* the selection's end moved: the rows whose look changed */
			dv_select(v, ap, ao, p, o);
			win_sel_change(ap, ao, lp, lo, ap, ao, p, o);
			lp = p;
			lo = o;
		}
		evnt_timer_(20);
	}
	wind_update(END_MCTRL);
	if (v->sel_p0 == v->sel_p1 && v->sel_o0 == v->sel_o1)
		select_span(-1, 0, 0, 0);	/* a click alone: nothing selected */
	menu_states();
}

/* a double-click: the word there selected (letters, digits and the
   Atari's accented letters up to the next blank or mark) */
static void select_word(short mx, short my)
{
	long p, o, len, a, e;
	const char *t;

	if (!win_hit(mx, my, &p, &o) || !(t = doc_page_text(p, &len)))
		return;
	a = e = o;
#define WORDCH(c) (((c) >= 'a' && (c) <= 'z') || ((c) >= 'A' && (c) <= 'Z') || ((c) >= '0' && (c) <= '9') || \
		   (unsigned char)(c) >= 0x80 || (c) == '\'' || (c) == '-')
	while (a > 0 && WORDCH(t[a - 1]))
		a--;
	while (e < len && WORDCH(t[e]))
		e++;
#undef WORDCH
	if (e > a)
		select_span(p, a, p, e);
}

/*
 * The context menu (the guidelines, 3.3): the right button, or Insert for
 * the selection. Only the menu bar's commands, with their keys; Copy
 * first, as a double-click is a selection's.
 */
/* the right-click menu's Translate... (decided 8 Nov 2026): the words
   selected (their first 2 KB) sent to translategate as one short request,
   the answer shown in a box over the window, which nothing else changes */
static void translate_selection(void)
{
	DOCVIEW *v = doc_view();
	SBUF b;
	long p, o0, o1, len, outlen = 0;
	char from[TR_LANG], err[120], *out;

	if (!v || v->sel_p0 < 0 || !tr_to()[0] || !gate_host[0])
		return;
	sb_init(&b);
	for (p = v->sel_p0; p <= v->sel_p1 && b.len < TR_PIECE_DEFAULT; p++) {
		const char *t = doc_page_text(p, &len);

		if (!t)
			break;
		o0 = p == v->sel_p0 ? v->sel_o0 : 0;
		o1 = p == v->sel_p1 ? v->sel_o1 : len;
		if (o1 > len)
			o1 = len;
		if (o1 > o0)
			sb_add(&b, t + o0, o1 - o0 > TR_PIECE_DEFAULT - b.len ? TR_PIECE_DEFAULT - b.len : o1 - o0);
		if (p < v->sel_p1)
			sb_add(&b, "\n", 1);
	}
	{
		long i;

		for (i = 0; i < b.len; i++)
			if (b.s[i] == '\r' || b.s[i] == '\n' || b.s[i] == '\t' || (unsigned char)b.s[i] == 0x7F)
				b.s[i] = ' ';	/* (one piece of words: the soft breaks and line ends as spaces) */
	}
	if (b.len == 0) {
		sb_free(&b);
		return;
	}
	if (!epovl_need(EPOVL_NET_ID)) {
		sb_free(&b);
		return;
	}
	graf_mouse(BUSYBEE, NULL);
	out = translate_atari(gate_host, tr_port, tr_to(), NULL, b.s, b.len, NULL, from, &outlen, err, sizeof err);
	graf_mouse(ARROW, NULL);
	sb_free(&b);
	log_event("translate-selection", out ? "ok" : "failed", NULL);
	if (!out) {
		alert(1, "[1][The words can't be translated:|%.40s][ OK ]", err);
		return;
	}
	{
		/* the answer as it came: common's alert wraps it into lines of 30
		   at the spaces and puts Hebrew into the order it is seen (bidi);
		   its own marks and the line ends made harmless, cut to what five
		   lines hold */
		char msg[150];
		long i, n = outlen < (long)sizeof msg - 4 ? outlen : (long)sizeof msg - 4;

		for (i = 0; i < n; i++) {
			char c = out[i];

			msg[i] = c == '[' ? '(' : c == ']' ? ')' : (c == '|' || c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
		}
		if (n < outlen)
			memcpy(msg + n, "...", 3), n += 3;
		msg[n] = '\0';
		free(out);
		alert(1, "[0][%s][ OK ]", msg);
	}
}

static void context_menu(short mx, short my)
{
	static const struct { const char *label; int cmd; } all[] = {
		{ "Copy                  ^C", CMD_COPY },
		{ "Translate...            ", CMD_TRSEL },
		{ "Select all            ^A", CMD_SELALL },
		{ "-", CMD_NONE },
		{ "Find...               ^F", CMD_FIND },
		{ "Find next             ^G", CMD_FINDNEXT },
		{ "-", CMD_NONE },
		{ "Previous page      ^Left", CMD_PREV },
		{ "Next page         ^Right", CMD_NEXT },
		{ "-", CMD_NONE },
		{ "The page's lines        ", CMD_LINES }
	};
	enum { N = sizeof all / sizeof all[0] };
	static char alt[N][40];
	const char *lab[N];
	DOCVIEW *v = doc_view();
	short i, r;

	for (i = 0; i < N; i++) {
		int c = all[i].cmd, grey = !v && c != CMD_LINES;

		if ((c == CMD_COPY || c == CMD_TRSEL) && (!v || v->sel_p0 < 0))
			grey = 1;
		if (c == CMD_COPY && !doc_may_copy())
			grey = 1;	/* (its author's restriction) */
		if (c == CMD_TRSEL && (!tr_to()[0] || !gate_host[0]))
			grey = 1;		/* (no language or no Gateway yet: Settings) */
		if (c == CMD_FINDNEXT && !find_text[0])
			grey = 1;
		lab[i] = all[i].label;
		if (grey || (c == CMD_LINES && lines_mode)) {
			/* greyed, or ticked: the mark before the words (popup.h's
			   popup_m: the box adds the margin, D15) */
			alt[i][0] = grey ? '~' : '\x08';
			strncpy(alt[i] + 1, all[i].label, sizeof alt[i] - 2);
			alt[i][sizeof alt[i] - 1] = '\0';
			lab[i] = alt[i];
		}
	}
	log_event("menu", "popup", NULL);
	r = popup_m(mx, my, lab, N);
	if (r >= 0 && all[r].cmd != CMD_NONE)
		command(all[r].cmd);
}

/* ---------------------------------------------------------------- commands and keys */

static void page_step(long d)
{
	DOCVIEW *v = doc_view();
	long p;

	if (!v)
		return;
	p = dv_page_at_top(v) + d;
	if (p < 0)
		p = 0;
	if (p >= doc_pages())
		p = doc_pages() - 1;
	doc_want(p);
	win_goto_page(p);
	{
		char n[16];

		snprintf(n, sizeof n, "%ld", p + 1);
		log_event("top", n, NULL);
	}
}

static void command(int c)
{
	char n[8];

	/* a job running: its keys do what the greyed menu says, nothing (D19) */
	if (job_running() &&
	    (c == CMD_COPY || c == CMD_FIND || c == CMD_FINDNEXT || c == CMD_FINDPREV || c == CMD_OPEN ||
	     c == CMD_SAVEOPT || c == CMD_PRINT || c == CMD_INSERT || c == CMD_SAVE || c == CMD_SAVEAS ||
	     c == CMD_DELPAGE))
		return;
	if (c != CMD_ABOUT && c != CMD_ZOOMIN && c != CMD_ZOOMOUT && c != CMD_ZOOMACTUAL && c != CMD_ZOOMTOGGLE)
		win_zoom_end();		/* (a picture shown whole: the text back first) */
	switch (c) {
	case CMD_ABOUT:
		about_box();
		font_touch();
		break;
	case CMD_OPEN:
		open_dialog();
		break;
	case CMD_SAVEOPT:
		save_optimised();
		break;
	case CMD_INSERT:			/* page editing (decided 29 Nov 2026) */
		if (!doc_encrypted())	/* (not on a protected PDF: greyed, the keys too) */
			insert_pdf();
		break;
	case CMD_SAVE:
		if (!doc_encrypted())
			save_doc(0);
		break;
	case CMD_SAVEAS:
		if (!doc_encrypted())
			save_doc(1);
		break;
	case CMD_DELPAGE:
		if (!doc_encrypted())
			delete_pages();
		break;
	case CMD_PRINT:				/* File > Print... (decided 21 Nov 2026) */
		if (!doc_may_print())
			break;			/* (its author's restriction: greyed, ^P too) */
		if (epovl_need(EPOVL_EDIT_ID) && prjob_begin())
			menus_due = 1;
		break;
	case CMD_ZOOMTOGGLE:			/* View > Zoom In: zoomed, or back */
		if (win_zoom_can(-1))
			win_zoom_actual();
		else
			win_zoom_in();
		menu_states();
		break;
	case CMD_ZOOMIN:
		win_zoom_in();
		menu_states();
		break;
	case CMD_ZOOMOUT:
	case CMD_ZOOMACTUAL:
		win_zoom_actual();
		menu_states();
		break;
	case CMD_TRSEL:
		translate_selection();
		break;
	case CMD_TRANSLATE:
		if (!tr_to()[0] && !settings_dialog())
			break;		/* (no language yet: Settings first) */
		if (!tr_to()[0])
			break;
		if (!tr_on() && !epovl_need(EPOVL_NET_ID))
			break;
		tr_set(!tr_on(), NULL);
		setting("TRANSLATE", tr_on() ? "1" : "0", "1: View > Translate ticked (the text view translated)");
		if (has_menu)
			menu_tick_cmd(CMD_TRANSLATE, tr_on());
		log_event("translate", tr_on() ? "on" : "off", tr_to());
		relayout_all();
		break;
	case CMD_GATEWAY:
		gw_on = !gw_on;
		setting("GATEWAY", gw_on ? "1" : "0", "1: a PDF opened that isn't converted is converted by the Gateway (Open on the Gateway)");
		if (has_menu)
			menu_tick_cmd(CMD_GATEWAY, gw_on);
		if (gw_on)
			gateway_begin();
		else
			gw_stop();
		break;
	case CMD_LOG:
		log_tick(!log_on);
		break;
	case CMD_SETTINGS:
		settings_dialog();
		font_touch();
		break;
	case CMD_CLOSE:		/* ^U: the window in front (the last: EPDF ends, 3.2) */
		if (lib_front()) {
			libview_close();
			use_front();
			break;
		}
		close_window(epdoc_current());
		break;
	case CMD_LIBOPEN:		/* the Library window (option B, decided 3 Dec 2026) */
	case CMD_LIBFIND:
		if (lib_offer())
			libview_open();
		break;
	case CMD_LIBSTORE:		/* ^T: a PDF or a Word file on this Atari stored in the Library */
		if (lib_offer())
			store_dialog();
		break;
	case CMD_QUIT:
		if (all_may_close())	/* (changes: asked first, each document's) */
			quit_now = 1;
		break;
	case CMD_NEXTWIN:		/* ^W: the next window (one window: nothing, 3.2) */
		if (lib_front()) {		/* (the Library's: the documents' front one next) */
			wind_set(wins.w[0].h, WF_TOP, 0, 0, 0, 0);
			use_front();
			break;
		}
		if (libview_handle() >= 0 && winset_count(&wins) == 1) {
			wind_set(libview_handle(), WF_TOP, 0, 0, 0, 0);
			break;
		}
		if (winset_next(&wins)) {
			use_front();
			wins_menu();
		}
		break;
	case CMD_KEYS:
		keys_dialog();
		font_touch();
		break;
	case CMD_GUIDE:
		if (help_key(start_dir, "epdf.hyp", NULL, "About"))
			about_box();
		font_touch();
		break;
	case CMD_PREV:
		page_step(-1);
		break;
	case CMD_NEXT:
		page_step(1);
		break;
	case CMD_FIRST:
		page_step(-doc_pages());
		break;
	case CMD_LAST:
		page_step(doc_pages());
		break;
	case CMD_GOTO: {		/* a page by its number: 1 to the document's last */
		DOCVIEW *v = doc_view();
		long p;

		if (v && doc_pages() > 1 && goto_dialog(dv_page_at_top(v) + 1, doc_pages(), &p))
			page_step(p - 1 - dv_page_at_top(v));
		font_touch();
		break;
	}
	case CMD_COPY:
		if (doc_may_copy())	/* (its author's restriction: greyed, ^C too) */
			copy();
		break;
	case CMD_SELALL:
		if (doc_view())
			select_span(0, 0, doc_pages() - 1, 0x7fffffffL);
		break;
	case CMD_FIND:
		if (doc_view() && find_dialog(find_text))
			find_start(1);
		font_touch();
		menu_states();
		break;
	case CMD_FINDNEXT:
	case CMD_FINDPREV:
		if (find_text[0])
			find_start(c == CMD_FINDNEXT ? 1 : -1);
		else if (doc_view() && find_dialog(find_text))
			find_start(1);
		break;
	case CMD_FONT:
		log_event("dialog", "font", NULL);	/* the rigs type into it once it is open */
		if (font_dialog()) {
			setting("FONT", font_setting(), "the text's font and its size: \"System font,16\", or a fixed-width GDOS font's name and points");
			relayout_all();
		}
		break;
	case CMD_PAGES:
		/* a converted PDF's pages whole, or their text (a tick: the pages) */
		if (!doc_has_pages())
			break;
		doc_set_pages(!doc_pages_mode());
		/* (the tick by menu_states alone, which knows what it shows: set
		   here as well, it was left ticked when the next document opened
		   in its text, 2.45 and before) */
		menu_states();
		log_event("pages", doc_pages_mode() ? "1" : "0", NULL);
		win_layout();
		win_draw_all();
		strip_refresh();	/* (the cells' pages drawn, or their first lines again) */
		break;
	case CMD_STRIP:
		/* the pages' column at the window's left (decided 15 Nov 2026) */
		strip_set(!strip_on());
		if (has_menu)
			menu_tick_cmd(CMD_STRIP, strip_on());
		setting("PAGESTRIP", strip_on() ? "1" : "0", "1: the page strip, the pages' column at the window's left; 0: none");
		log_event("pagestrip", strip_on() ? "1" : "0", NULL);
		relayout_all();
		break;
	case CMD_LINES:
		lines_mode = !lines_mode;
		if (has_menu)
			menu_tick_cmd(CMD_LINES, lines_mode);
		snprintf(n, sizeof n, "%d", lines_mode);
		setting("LINES", n, "1: each line as it is on the page; 0: the paragraphs joined and wrapped to the window");
		relayout_all();
		break;
	default:
		break;
	}
}

/* a language's name for the page heads and Settings, by its code (the
   Gateway's own names where it gave them: lang_names) */
static SBUF lang_names;			/* "CODE<TAB>NAME" lines, the last GET /languages */

const char *lang_name(const char *code)
{
	static const char *const known[] = {
		"en", "English", "he", "Hebrew", "de", "German", "fr", "French", "es", "Spanish",
		"it", "Italian", "nl", "Dutch", "pt", "Portuguese", "ru", "Russian", "ar", "Arabic",
		"pl", "Polish", "sv", "Swedish", "da", "Danish", "fi", "Finnish", "no", "Norwegian",
		"nb", "Norwegian", "cs", "Czech", "hu", "Hungarian", "el", "Greek", "tr", "Turkish",
		"ja", "Japanese", "zh", "Chinese", "ko", "Korean", "uk", "Ukrainian", "ro", "Romanian",
		NULL
	};
	static char nm[TR_LANGNAME];
	int i;
	long k, cl;

	if (!code || !code[0])
		return "";
	cl = (long)strlen(code);
	for (k = 0; lang_names.s && k < lang_names.len;) {
		const char *l = lang_names.s + k, *e = memchr(l, '\n', (size_t)(lang_names.len - k));
		long ll = e ? e - l : lang_names.len - k;

		if (ll > cl + 1 && !memcmp(l, code, (size_t)cl) && l[cl] == '\t') {
			long nl = ll - cl - 1, al;
			char *a = cs_to_atari(l + cl + 1, nl, CS_UTF8, &al);

			if (a) {
				snprintf(nm, sizeof nm, "%.*s", (int)al, a);
				free(a);
				return nm;
			}
		}
		k += ll + 1;
	}
	for (i = 0; known[i]; i += 2)
		if (!strcmp(known[i], code))
			return known[i + 1];
	return code;
}

/* Settings > Translate into: the languages the Gateway has installed, in a
   menu at the button (GET /languages) */
/* the About box's first line (1.3): how EPDF reaches the Gateway, left
   out while nothing of EPDF's uses it */
void epdf_net_line(char *out, int n)
{
	static int probed;
	long page;

	out[0] = '\0';
	if (!gate_host[0] && !gw_on && !tr_on())
		return;
	if (!probed)
		probed = 1, net_init();	/* (what is there: nothing is opened) */
	about_net_line(out, n, net_stack(), gate_host[0] ? ABOUT_GATEWAY : ABOUT_NO_GATEWAY,
		       gw_busy() || tr_page(&page) ? ABOUT_ONLINE : ABOUT_READY);
}

/* the network for the Gateway's languages (Settings), started here as
   tr_slice and gw_start start it; said when there is none */
static int net_up(void)
{
	static int ready;

	if (!ready && !(ready = net_init()))
		alert(1, "[1][The Gateway is reached through|STinG, MiNTnet or MagiC-Net,|and none is running.][ OK ]");
	return ready;
}

static int pick_language(char *to, int tocap, char *name, int namecap, short bx, short by)
{
	char err[120];
	const char *lab[TR_LANGS_MAX];
	char codes[TR_LANGS_MAX][TR_LANG];
	char names[TR_LANGS_MAX][TR_LANGNAME];
	short n = 0, r, sel = 0;
	long k;

	const char *gh = gate_dialog_host();

	if (!gh[0]) {
		alert(1, "[1][Type the Gateway's address first:|the Gateway page.][ OK ]");
		return 0;
	}
	if (gw_busy()) {
		/* (the Gateway copy's connection is open, parked: one at a time) */
		alert(1, "[1][EPDF is waiting for the Gateway|to convert a PDF. Ask again|when it has come.][ OK ]");
		return 0;
	}
	if (!net_up() || !epovl_need(EPOVL_NET_ID))
		return 0;
	graf_mouse(BUSYBEE, NULL);
	sb_reset(&lang_names);
	k = translate_languages(gh, tr_port, &lang_names, err, sizeof err);
	graf_mouse(ARROW, NULL);
	log_event("languages", k ? "ok" : "failed", NULL);
	if (!k) {
		alert(1, "[1][The Gateway's languages can't be had:|%.40s][ OK ]", err);
		return 0;
	}
	for (k = 0; lang_names.s && k < lang_names.len && n < TR_LANGS_MAX;) {
		const char *l = lang_names.s + k, *e = memchr(l, '\n', (size_t)(lang_names.len - k)), *t;
		long ll = e ? e - l : lang_names.len - k;

		t = memchr(l, '\t', (size_t)ll);
		if (t && t - l < TR_LANG && t > l) {
			snprintf(codes[n], sizeof codes[n], "%.*s", (int)(t - l), l);
			if (translate_code_ok(codes[n])) {
				snprintf(names[n], sizeof names[n], "%s%s", strcmp(codes[n], to) ? "" : "\x08",
					 lang_name(codes[n]));	/* (the one chosen: ticked) */
				if (!strcmp(codes[n], to))
					sel = n;
				lab[n] = names[n];
				n++;
			}
		}
		k += ll + 1;
	}
	if (!n) {
		alert(1, "[1][The Gateway has no languages installed:|see Languages....][ OK ]");
		return 0;
	}
	/* over its button, the row chosen on it, as the AES's own pop-ups
	   (5.7; EHypView's over_button: rows of ch + 2, from 2 pixels down) */
	r = popup_m(bx, (short)(by - 3 - sel * (ch + 2)), lab, n);
	if (r < 0)
		return 0;
	snprintf(to, (size_t)tocap, "%s", codes[r]);
	snprintf(name, (size_t)namecap, "%s", lang_name(codes[r]));
	return 1;
}

/* Settings > Languages...: the family's dialog (common's langs.c); the
   install the Gateway then runs is followed in the status bar */
static langs_job ljob;
static int ljob_on;
static int lib_win_wants;		/* the Library window has work for its turns */

static void languages_dialog(void)
{
	/* (4 KB: taken while the dialog is up, not kept in the program's
	   memory, which a 1 MB ST needs for its pages; 2.39) */
	langs *l;
	int r;

	const char *gh = gate_dialog_host();

	if (!gh[0]) {
		alert(1, "[1][Type the Gateway's address first:|the Gateway page.][ OK ]");
		return;
	}
	if (gw_busy()) {
		/* (the Gateway copy's connection is open, parked: one at a time) */
		alert(1, "[1][EPDF is waiting for the Gateway|to convert a PDF. Ask again|when it has come.][ OK ]");
		return;
	}
	if (!net_up() || !epovl_need(EPOVL_NET_ID))
		return;
	if (!(l = calloc(1, sizeof *l))) {
		alert(1, "[1][Not enough memory for|the settings.][ OK ]");
		return;
	}
	l->host = gh;
	l->port = tr_port;
	r = langs_run(l);
	log_event("languages-dialog", r == 1 ? "ok" : r == 0 ? "cancel" : "failed", NULL);
	if (r == 1 && l->job) {
		langs_job_begin(&ljob, gh, tr_port, l->job, l->add_mb, tos_ms());
		ljob_on = 1;
	}
	free(l);
}

static int settings_dialog(void)
{
	char port[8], to[TR_LANG];
	int was_on = tr_on();

	/* the page being translated given up (it is asked again after): its
	   job is parked inside a connection, and the dialog's questions to the
	   Gateway (Translate into, Languages...) open one of their own on this
	   stack, which conn.c can't have two of (the hub's review, 9 Nov 2026:
	   an Address Error, 3 of 3) */
	tr_stop();

	snprintf(to, sizeof to, "%s", tr_to());
	settings_fsel = filepick_system;
	if (!gate_dialog_tr(gate_host, (int)sizeof gate_host, &gate_port, to, (int)sizeof to, lang_name(to),
			    pick_language, languages_dialog, &gwc))
		return 0;
	{
		static const char *const pg[] = { "auto", "none", "mono", "colour", "both" };
		static const char *const pv[] = { "strip", "on", "off" };

		/* (a key only once it is changed from the default: the INF as it was
		   when OK changes nothing, 6.1) */
#define GW_SET(k, v, d, note) do { if (inf_get(&inf, k) || strcmp(v, d)) setting(k, v, note); } while (0)
		GW_SET("GWPAGES", pg[gwc.pages], "auto", "Open on the Gateway's whole pages: auto (colour on 16 colours or more, "
			"else mono), none, mono, colour, both");
		GW_SET("GWPHOTOS", gwc.photos ? "jpeg" : "indexed", "indexed", "Open on the Gateway's photos: indexed (256 colours) or jpeg");
		GW_SET("GWOPTIMISE", gwc.optimise ? "display" : "size", "display", "Open on the Gateway: display (pictures made for this "
			"screen) or size");
		GW_SET("GWPREVIEWS", pv[gwc.previews], "strip", "Open on the Gateway's page previews: strip (with the page strip), on, off");
		GW_SET("GWKEEPORIG", gwc.keep ? "1" : "0", "0", "1: Open on the Gateway's copies keep each original page (sharp zoom without the original)");
#undef GW_SET
	}
	if (settings_fsel != filepick_system) {	/* (a key once it is changed, 6.1) */
		filepick_system = settings_fsel;
		setting("SYSFSEL", filepick_system ? "1" : "0", "1: File > Save Optimised... through the system's file selector");
	}
	setting("GATE", gate_host, "the Gateway's address (Through the Gateway)");
	snprintf(port, sizeof port, "%u", (unsigned)gate_port);
	setting("GATEPORT", port, "the Gateway's port for PDFs (8380)");
	tr_setup(gate_host, tr_port);
	if (strcmp(to, tr_to())) {
		setting("TRANSLATETO", to, "the language View > Translate translates into");
		tr_set(was_on, to);
		win_draw_all();
	}
	return 1;
}

static int shift(short kstate)
{
	return (kstate & (K_LSHIFT | K_RSHIFT)) != 0;
}

static void key(short kstate, short k)
{
	short scan = KEY_SCAN(k), rows = (short)win_rows();

	if (lib_front()) {
		/* the Library window's keys; the menus' (Control) and ^Q, ^U, ^W as ever */
		if (libview_key(kstate, k))
			return;
		if (!(kstate & 4) || (scan != 0x18 && scan != 0x33 && scan != 0x16 && scan != 0x11 && scan != 0x10 &&
				      scan != 0x14))
			return;		/* (a document's keys: not while the Library's window is in front) */
	} else if (win_iconified())
		return;			/* an iconified window takes no keys (5.1) */
	if (win_zoom_key(scan))
		return;			/* a picture shown whole takes them */
	if ((scan == 0x4e || scan == 0x4a) && doc_pages_mode()) {
		command(scan == 0x4e ? CMD_ZOOMIN : CMD_ZOOMOUT);	/* the keypad's + and - */
		return;
	}
	if (doc_opening() && (scan == 0x01 || scan == 0x61)) {
		/* Esc or Undo: the document being opened given up (an AES-256
		   file's password check is minutes on an 8 MHz ST, in the
		   reader's slices); the window left empty */
		doc_close();
		pdf_password(NULL);
		log_event("open-stopped", NULL, NULL);
		menus_due = 1;
		win_title();
		win_info();
		win_layout();
		win_draw_all();
		wins_menu();
		return;
	}
	if (tr_busy() && scan == 0x01 && !cp.on && !find_dir && !gw_busy()) {
		tr_halt();		/* Esc: the document's translation given up */
		log_event("translate-stopped", NULL, NULL);
		return;
	}
	if (lib_busy() && (scan == 0x01 || scan == 0x61) && !cp.on && !find_dir) {
		lib_stop();		/* Esc or Undo: the Library's opening or storing given up (the Gateway keeps nothing half made) */
		log_event("library-stopped", NULL, NULL);
		return;
	}
	if (gw_busy() && scan == 0x01 && !cp.on && !find_dir) {
		gw_stop();		/* Esc: the Gateway's conversion given up */
		log_event("gateway-stopped", NULL, NULL);
		return;
	}
	if (edjob_on() && (scan == 0x01 || scan == 0x61)) {
		edjob_stop();		/* Esc or Undo: the change or the save given up */
		log_event("edit-stop", NULL, NULL);
		return;
	}
	if (prjob_on() && (scan == 0x01 || scan == 0x61)) {
		prjob_stop();		/* Esc or Undo: the printing stopped at the next band */
		log_event("print-stop", NULL, NULL);
		return;
	}
	if (cp.on && (scan == 0x01 || scan == 0x61)) {
		copy_end("copy stopped");	/* Esc or Undo: the copy given up */
		log_event("copy-stopped", NULL, NULL);
		return;
	}
	if (scan == 0x01 && !find_dir && doc_pic_hold()) {
		/* Esc: the picture or page being made stopped within a turn (a
		   JPX picture is 12-61 s on Falcon-4: the hub, 16 Nov 2026),
		   none begun till the view moves */
		log_event("picture-stopped", NULL, NULL);
		return;
	}
	/* the AES makes these itself from Control with the arrows and
	   Clr/Home, and gives them without Control in kstate; Shift may be gone
	   too when EPDF was busy, so Shift+^Home and ^End both mean the last */
	/* TOS 4.04 gives Shift+^Clr/Home with a character ('7': 0x7737,
	   measured in Hatari, 13 Nov 2026), so it is taken by its scan code
	   alone; it went nowhere before */
	if (scan == 0x77) {
		command(shift(kstate) ? CMD_LAST : CMD_FIRST);
		return;
	}
	if (KEY_ASCII(k) == 0) {
		switch (scan) {
		case 0x73: command(CMD_PREV); return;		/* ^Left */
		case 0x74: command(CMD_NEXT); return;		/* ^Right */
		case 0x75: command(CMD_LAST); return;		/* ^End, where a keyboard has it */
		}
	}
	if (key_ctrl(kstate, k)) {
		switch (scan) {
		case 0x18: command(CMD_OPEN); return;		/* ^O */
		case 0x19: command(CMD_PRINT); return;		/* ^P */
		case 0x33: command(CMD_SETTINGS); return;	/* ^, */
		case 0x16: command(CMD_CLOSE); return;		/* ^U: the window in front (3.2) */
		case 0x11: command(CMD_NEXTWIN); return;	/* ^W: the next window (3.2) */
		case 0x10: command(CMD_QUIT); return;		/* ^Q */
		case 0x14: command(CMD_LIBSTORE); return;	/* ^T: Store document... (the Library) */
		case 0x1f: command(shift(kstate) ? CMD_SAVEAS : CMD_SAVE); return;	/* ^S, Shift+^S */
		case 0x2e: command(CMD_COPY); return;		/* ^C */
		case 0x1e:					/* ^A: the strip's pages while it has the keys */
			if (strip_focused()) {
				strip_select_all();
				menus_due = 1;
				win_draw_all();	/* (the grid) */
			} else
				command(CMD_SELALL);
			return;
		case 0x21:			/* ^F (Font... has no key: decided 9 Nov 2026) */
			if (!shift(kstate))
				command(CMD_FIND);
			return;
		/* View > Pages' zoom, EWeb's keys: ^+ (^= and the keypad's), ^-,
		   ^0 (decided 9 Nov 2026) */
		case 0x0d: case 0x4e: if (doc_pages_mode()) command(CMD_ZOOMIN); return;
		case 0x0c: case 0x4a: if (doc_pages_mode()) command(CMD_ZOOMOUT); return;
		case 0x0b: case 0x70: if (doc_pages_mode()) command(CMD_ZOOMACTUAL); return;
		case 0x22: command(shift(kstate) ? CMD_FINDPREV : CMD_FINDNEXT); return;	/* ^G, Shift+^G */
		}
		return;
	}
	win_status(NULL);		/* a key: the last message has been read */
	switch (scan) {
	case 0x53:			/* Del: the strip's pages while it has the keys (decided 29 Nov 2026) */
		if (strip_focused())
			command(CMD_DELPAGE);
		return;
	case 0x0f:			/* Tab: the keys between the strip and the page */
		if (strip_on()) {
			strip_focus(!strip_focused());
			return;
		}
		break;
	case 0x62:			/* Help: EPDF.HYP in the viewer that runs (4.3) */
		command(CMD_GUIDE);
		return;
	case 0x52: {			/* Insert: the context menu, for the selection (3.3) */
		short x, y, w, h;

		wind_get(win_handle(), WF_WORKXYWH, &x, &y, &w, &h);
		context_menu((short)(x + w / 3), (short)(y + h / 3));
		return;
	}
	case 0x48:			/* Up; Shift: a window up */
		win_scroll(shift(kstate) ? -(rows - 1) : -1);
		return;
	case 0x50:			/* Down; Shift: a window down */
		win_scroll(shift(kstate) ? rows - 1 : 1);
		return;
	case 0x47:			/* Clr/Home: the start; Shift: the end */
		win_scroll_to_abs(shift(kstate) ? 0x7fffffffL : 0);
		return;
	case 0x39:			/* Space: a window down; Shift: up */
		win_scroll(shift(kstate) ? -(rows - 1) : rows - 1);
		return;
	}
}

/* ---------------------------------------------------------------- messages */

static void message(const short *msg)
{
	const char *s;
	char f[256];

	switch (av_message(msg, &s)) {
	case AV_START:			/* a file, or nothing: the window to the front */
		if (av_arg(s, f, sizeof f))
			open_docs(s);	/* (each file named, in a window of its own) */
		else if (win_handle() >= 0)
			wind_set(win_handle(), WF_TOP, win_handle(), 0, 0, 0);	/* (the one in front: EPDF's front) */
		return;
	case AV_NONE:
		break;
	default:
		return;
	}
	{
		DROP d;
		int r = dd_message(msg, DD_WANT_FILES, &d);

		if (r != DD_NONE) {
			if (r == DD_FILES && av_arg(d.data, f, sizeof f))
				open_docs(d.data);
			dd_done(&d);
			return;
		}
	}
	/* a window's message: done with that window's document current
	   (several documents, epdoc.h); then the one in front current again */
	if (msg[0] >= WM_REDRAW && msg[0] <= WM_ALLICONIFY && msg[3] == libview_handle() && msg[3] >= 0) {
		libview_message(msg);	/* (the Library window's) */
		menus_due = 1;
		return;
	}
	if (msg[0] >= WM_REDRAW && msg[0] <= WM_ALLICONIFY) {
		EPDOC_T *d = winset_find(&wins, msg[3]);

		if (d) {
			EPDOC_T *was = epdoc_current();

			epdoc_use(d);
			if (msg[0] == WM_CLOSED) {
				if (!close_window(d))
					epdoc_use(was);
				return;
			}
			win_message(msg);
			if (msg[0] == WM_TOPPED)
				winset_topped(&wins, msg[3]);
			else
				epdoc_use(was);
			use_front();
			if (msg[0] == WM_TOPPED || msg[0] == WM_NEWTOP || msg[0] == WM_ONTOP)
				wins_menu();
			return;
		}
	}
	switch (msg[0]) {
	case MN_SELECTED:
		{
			int c = mbar_command(&menu, msg[4]);

			menu_tnormal(menu.tree, msg[3], 1);
			if (c >= CMD_WIN && c < CMD_WIN + WIN_MENU) {
				/* the Window menu: that document's window in front */
				EPDOC_T *d = win_listed[c - CMD_WIN];
				int i;

				for (i = 0; d && i < winset_count(&wins); i++)
					if (wins.w[i].app == d) {
						wind_set(wins.w[i].h, WF_TOP, 0, 0, 0, 0);
						winset_topped(&wins, wins.w[i].h);
						break;
					}
				use_front();
				wins_menu();
			} else
				command(c);
		}
		break;
	case AP_TERM:
		/* a shutdown (MiNT, MagiC) with changes: asked as at a quit; on
		   Cancel the shutdown stopped (AP_TFAIL: the AES waits for it) */
		if (all_may_close())
			quit_now = 1;
		else {
			short m[8] = { 51, 0, 0, 0, 0, 0, 0, 0 };	/* AP_TFAIL, no error */

			shel_write(10, 0, 0, m, NULL);
			log_event("shutdown-refused", NULL, NULL);
		}
		break;
	}
}

/* the progress row's job (decided 2 Nov 2026: the one the user waits on):
   a copy, a search, the document being opened, a page in the window being
   read (within a slow page too), a picture being made, the rest of the
   pages being read */
static void progress(void)
{
	char w[64];
	long pg, made, of, n = doc_pages(), p0, p1, rp, tp;
	int pm = 0, pic;

	rp = doc_reading(&pm);
	win_pages_shown(&p0, &p1);
	pic = doc_pic_progress(&pg, &made, &of);
	if (prjob_on()) {
		long d, t;

		prjob_progress(w, (int)sizeof w, &d, &t);	/* "Printing page 3 of 12" (decided 21 Nov 2026) */
		win_progress(9, w, d, t);
	} else if (edjob_on()) {
		long d, t;
		int k = edjob_progress(&d, &t);

		snprintf(w, sizeof w, "%s %.30s", k == 2 ? "Saving" : "Changing", ed_title[0] ? ed_title : doc_name());
		win_progress(9, w, d, t);
	} else if (cp.on) {
		snprintf(w, sizeof w, "Copying page %ld of %ld", cp.p - cp.p0 + 1 > cp.p1 - cp.p0 + 1 ? cp.p1 - cp.p0 + 1 : cp.p - cp.p0 + 1,
			 cp.p1 - cp.p0 + 1);
		win_progress(4, w, cp.p - cp.p0, cp.p1 - cp.p0 + 1);
	} else if (find_dir) {
		snprintf(w, sizeof w, "Searching page %ld of %ld", find_page + 1, n);
		win_progress(3, w, n + 1 - find_left, n);
	} else if (doc_opening()) {
		win_progress(5, "Opening the document", 0, 0);
	} else if (lib_busy()) {
		long d, t;

		lib_words(w, sizeof w, &d, &t);	/* (the screens of 2 Dec 2026) */
		win_progress(10, w, d, t);
	} else if (gw_busy()) {
		long d, t;

		gw_words(w, sizeof w, &d, &t);	/* (the three phases: guideline 7.3) */
		win_progress(6, w, d, t);
	} else if (tr_page(&tp)) {
		snprintf(w, sizeof w, "Translating page %ld of %ld", tp + 1, n);
		win_progress(7, w, 0, 0);
	} else if (ljob_on) {
		win_progress(8, ljob.text, langs_job_permille(&ljob), PB_FULL);
	} else if (rp >= 0 && (!pic || (rp >= p0 && rp <= p1))) {
		snprintf(w, sizeof w, "Reading page %ld of %ld", rp + 1, n);
		win_progress(1, w, doc_read() * 1000L + pm, n * 1000L);
	} else if (pic) {
		win_band_tick();	/* (the sharper page's band, View > Pages and a zoom) */
		if (doc_pic_drawing())
			snprintf(w, sizeof w, "Drawing page %ld / %ld", pg + 1, n);
		else
			snprintf(w, sizeof w, "Picture on page %ld", pg + 1);	/* the one in view, before pages out of it */
		win_progress(2, w, made, of);
	} else
		win_progress(0, NULL, 0, 0);
}

/* after a crash (common/atari/crash.c): GEM closed down before it quits */
static void crash_quit(const char *what)
{
	(void)what;
	pw_forget_all();		/* (the passwords kept: never left in memory past EPDF) */
	win_close();
	if (has_menu)
		menu_bar(menu.tree, 0);
	v_clsvwk(vdi_h);
	appl_exit();
}

/* the reading on for a piece of the slice; a page it finished shown */
static long arrived EPDOC;		/* a page read, its rows still to draw */
static long arrived_pic EPDOC;		/* a picture made, its rows still to draw */
static EPDOC long rows_pic, rows_from, rows_to;	/* a picture being made: its new rows, to draw */
static int pic_turn;			/* pictures and pages take turns */
static int gw_turn;			/* the Gateway's exchange and the reading take turns */
static int lib_turn;			/* and the Library's */
static int lib_warming;			/* the Library's session opening from the start */
static int tr_turn;			/* and the translation */
static int net_turn;			/* the pictures and a transfer with the Gateway take turns */
#define NET_SLICE_BUSY 10		/* ms of a transfer's turn while the user works */
#define NET_PACE 10			/* ms between a transfer's turns (BG_PACE's 50 else) */

/* the reading on for a piece of the slice; 1 when a page came, whose rows
   are drawn in a turn of their own (a page's rows and the slice that read
   it, together, made one stretch of 400 ms on an ST with TOS 1.04) */
/* ---------------------------------------------------------------- passwords

   A protected PDF (decided 1 Dec 2026): asked for when it needs one (the
   family's askpass), tried by the reader as the user's and the owner's;
   a password that opened a file is kept, in memory only, until EPDF
   quits, so reopening that file asks nothing (never in the INF, the log,
   the cache file or a copy). Each kept one is wiped at the end and in
   crash_quit. */
#define PW_TYPED 128			/* the most typed (askpass: 127) */
#define PW_UTF8 384			/* and in UTF-8 (3 bytes a letter at most) */
typedef struct pwent {
	struct pwent *next;
	char path[200];
	char utf8[PW_UTF8];
} PWENT;
static PWENT *pwkept;
static char pw_path[200];		/* the file the reader's password is for, "" none */
static int pw_tries;			/* passwords asked for it so far (the next prompt says "wrong") */

static PWENT *pw_find(const char *path)
{
	PWENT *e;

	for (e = pwkept; e; e = e->next)
		if (!strcasecmp(e->path, path))
			return e;
	return NULL;
}

/* the password kept for path (UTF-8), NULL none */
static const char *pw_kept(const char *path)
{
	PWENT *e = pw_find(path);

	return e ? e->utf8 : NULL;
}

/* every kept password wiped and given back (the end, crash_quit) */
static void pw_forget_all(void)
{
	while (pwkept) {
		PWENT *e = pwkept;

		pwkept = e->next;
		askpass_wipe(e, sizeof *e);
		free(e);
	}
	pdf_password(NULL);
}

/* the reader's password for path, before its open: the one kept for it,
   else none */
static void pw_for(const char *path)
{
	PWENT *e = pw_find(path);

	pdf_password(e ? e->utf8 : NULL);
	if (strcasecmp(pw_path, path)) {
		snprintf(pw_path, sizeof pw_path, "%s", path);
		pw_tries = 0;
	}
}

/* the open just ended: opened, the password it used kept (none past the
   reader again); failed for a password, 1 when the user gave one to try */
static int pw_after(int opened_ok)
{
	char typed[PW_TYPED], *u;
	long n = 0;
	const char *path = doc_path();
	const char *base = strrchr(path, '\\');
	int r;

	if (opened_ok || doc_open_why() != DOC_WHY_PASSWORD) {
		pdf_password(NULL);
		pw_tries = 0;
		return 0;
	}
	log_event("password-asked", pw_tries ? "again" : "first", NULL);	/* (that it was asked, nothing of it: the rigs) */
	r = askpass("EPDF", base ? base + 1 : path, typed, sizeof typed, pw_tries > 0);
	pw_tries++;
	if (r != 1) {
		pdf_password(NULL);
		pw_tries = 0;
		return 0;
	}
	/* the Atari's characters to UTF-8 (the reader's) */
	u = atari_to_utf8(typed, (long)strlen(typed), &n);
	askpass_wipe(typed, sizeof typed);
	if (!u)
		return 0;
	{
		PWENT *e = pw_find(path);

		if (!e && (e = calloc(1, sizeof *e)) != NULL) {
			snprintf(e->path, sizeof e->path, "%s", path);
			e->next = pwkept;
			pwkept = e;
		}
		if (e) {
			askpass_wipe(e->utf8, sizeof e->utf8);
			snprintf(e->utf8, sizeof e->utf8, "%.*s", (int)(n < PW_UTF8 ? n : PW_UTF8 - 1), u);
		}
		askpass_wipe(u, n);
		free(u);
		if (!e)
			return 0;
	}
	return 1;
}

static void open_here(const char *p);

static int read_on(void)
{
	long n = doc_slice(40);

	if (n == DOC_OPENED || n == DOC_FAILED) {
		/* the window laid out and drawn: the turn ends there, the
		   reading goes on in the next (its first page, read in the same
		   turn, made it 880 ms on an ST) */
		if (n == DOC_OPENED) {
			pw_after(1);
			opened();
		} else if (pw_after(0)) {
			char p[200];

			snprintf(p, sizeof p, "%s", doc_path());
			open_here(p);	/* (again, with the password: the reader tries it) */
		} else
			open_failed();
		return 1;
	}
	if (n < 0)
		return 0;
	arrived = n;
	if (doc_prepared() || doc_drawn())
		menus_due = 1;		/* (View > Pages greyed until a page whole has come; no AES call unless it changes) */
	return 1;
}

/* a document behind the front window, its reading on for a turn of its
   own when the one in front has nothing to do (decided 1 Dec 2026: the
   front window's work first, the others when idle): the turn's whole, so a
   switch (epdoc.h: the block out and in, twice) comes once a turn at most,
   and none once each has read all it has */
#define BEHIND_SLICES 2
static EPDOC_T *last_behind;

static void behind_turn(EPDOC_T *d)
{
	EPDOC_T *front = epdoc_current();
	unsigned long t0;
	int more, said = 0, k;
	char m[24];

	t0 = tos_ms();
	epdoc_use(d);
	/* two slices a switch (the AERA Orchestrator, 1 Dec 2026: a longer
	   turn behind, not more switches); the user waiting holds it back as
	   any background work (bg_may_work) */
	for (k = 0; k < BEHIND_SLICES && doc_pending(); k++) {
		bg_begin();
		do {
			if (read_on()) {
				if (arrived >= 0) {
					win_page_ready(arrived);	/* (its window drawn as the page comes, behind or not) */
					win_info();
					arrived = -1;
				} else
					said = 1;	/* (opened, or not: its title) */
			}
		} while (doc_pending() && bg_more());
	}
	more = doc_pending() || arrived >= 0;
	epdoc_use(front);
	epdoc_set_behind_work(d, more);
	last_behind = d;
	menus_due = 1;			/* (the one in front's again) */
	if (said)
		wins_menu();
	snprintf(m, sizeof m, "%lu ms %d", tos_ms() - t0, more);
	log_event("behind", epdoc_title(d), m);
}

/* main to the compiler (its code as before), app_main to the linker: common's
   cpucheck.c (cpucheck_cf.S in the FireBee's edition) is the program's main
   and calls this after its check (fbalert.c's alerts) */
int main(void) __asm__("app_main");
int main(void)
{
	short work_out[57], msg[8], d, x = 0, y = 0, w = 0, h = 0;
	AEVENT ev;
	const char *cmd, *v;

	/* the heap takes from GEMDOS what is needed, in 64 KB steps, not a
	   quarter of the memory free at its first malloc (221 KB of a Falcon
	   with four accessories, 1 KB of it used with no document): an AES
	   with NVDI needs room to save the screen under a menu's drop-down,
	   and 0.5's first candidate left too little (the hub's acc_all) */
	heap_grain = 64L * 1024;
	/* the first document's state (epdoc.h): its window's first values,
	   before anything looks at them */
	if (!epdoc_new())
		return 1;
	ap_id = appl_init();
	if (ap_id < 0)
		return 1;
	key_state_init();	/* (keys typed while busy or starting keep their Shift and Control: common's gem.c) */
	if (dspjpeg_present())
		pic_dsp = &dspjpeg_port_jpeg;	/* a Falcon: its DSP decodes the JPEGs it takes (EPDF dithers on the CPU) */
	dlg_title = "EPDF";			/* dialogs in a window (MiNT, MagiC): 3.5 */
	vdi_h = graf_handle(&gl_wchar, &gl_hchar, &d, &d);
	cw = gl_wchar;
	ch = gl_hchar;
	vdi_h = v_opnvwk_(vdi_h, work_out);
	if (vdi_h <= 0) {
		form_alert(1, "[3][EPDF can't open a VDI|workstation.][ OK ]");
		appl_exit();
		return 1;
	}
	scr_w = work_out[0] + 1;
	scr_h = work_out[1] + 1;
	if (work_out[3] > 0 && work_out[4] > 0)	/* a pixel's width and height, microns */
		pix_aspect = (short)(work_out[4] * 16L / work_out[3]);
	vq_extnd(vdi_h, 1, work_out);
	planes = work_out[4];
	progbar_pens(vdi_h, 0);		/* the status bar's progress bar on white (5.9); EPDF sets no pens */
	badge_pens();			/* the Optimised badge's greens, the same way */
	vst_alignment(vdi_h, 0, 5);
	font_text(1, cw, ch);	/* until the INF's font is set */
	wind_get(0, WF_WORKXYWH, &desk_x, &desk_y, &desk_w, &desk_h);
	if (!screen_check("EPDF", scr_w)) {	/* not in ST low (5.2) */
		v_clsvwk(vdi_h);
		appl_exit();
		return 1;
	}
	/* EPDF's own folder from the command it was started with, not the
	   current one (6.1) */
	strncpy(start_dir, app_dir(), sizeof start_dir - 1);
	{
		size_t n = strlen(start_dir);

		if (n > 3 && start_dir[n - 1] == '\\')
			start_dir[n - 1] = '\0';
	}
	path_join(inf_path, sizeof inf_path, start_dir, "epdf.inf");
	path_join(cache_path, sizeof cache_path, start_dir, "epdf.txc");
	gw_set_temp_dir(start_dir);
	epovl_at(start_dir);
	has_menu_states = menu_states;
	/* stage 2: render.ovl and the standard fonts beside the program */
	path_join(rdraw_path, sizeof rdraw_path, start_dir, RDRAW_FILE);
	path_join(doc_font_dir, sizeof doc_font_dir, start_dir, "fonts");
	if (rdraw_machine()) {
		/* (else EConvert's, as the release's zip carries them:
		   econvert\fonts; looked for only where render.ovl can use them,
		   a 68020 or better: an ST touches no file it can't use, 6.5) */
		char t[220];

		path_join(t, sizeof t, doc_font_dir, "sans.ttf");
		if (pf_size(t) < 0) {
			path_join(t, sizeof t, start_dir, "econvert");
			path_join(doc_font_dir, sizeof doc_font_dir, t, "fonts");
		}
	}
	crash_install(start_dir, "EPDF", app_version);
	pics_room();
	crash_cleanup = crash_quit;
	help_init();
	twin_init("EPDF");		/* bgwork asks it; EPDF has no accessory */
	av_init("EPDF");
	bg_init(BG_NOW);
	settings_read();
	if (log_on) {			/* (LOG=1: the log begun with the run) */
		log_set(1, start_dir);
		log_begin();
	}
	doc_view_rows = win_pic_view;	/* (a page's part in the window drawn first) */
	font_init(inf_get(&inf, "FONT"), start_dir);
	if ((v = inf_get(&inf, "WINDOW")) != NULL) {
		short *f[4];
		char *end;
		int i;

		f[0] = &x;
		f[1] = &y;
		f[2] = &w;
		f[3] = &h;
		for (i = 0; i < 4; i++) {
			*f[i] = (short)strtol(v, &end, 10);
			if (end == v || (i < 3 && *end != ','))
				break;
			v = end + 1;
		}
		if (i < 4)
			x = y = w = h = 0;
	}

	/* the AES's cell, not the view's: font_init has set cw and ch to the
	   document's font (Courier 14 spread the titles and cut their tops,
	   and the bar took no clicks where its titles belong; the hub, 1 Nov
	   2026) */
	if (menu_build(&menu, gl_wchar, gl_hchar, scr_w, scr_h) == 0) {
		has_menu = menu_bar(menu.tree, 1) != 0;
		if (!has_menu) {
			/* (the AES had no room for it: NVDI with four accessories
			   on a 4 MB Falcon, the hub's acc_all; the keys still work) */
			char m[16];

			snprintf(m, sizeof m, "%ld", (long)Malloc(-1L) / 1024);
			log_event("menu-bar-failed", m, NULL);
		}
		if (has_menu)
			menu_ticks();
		menu_states();
	}
	/* the arrow: the desktop leaves the busy bee it showed while EPDF
	   loaded (TOS 4.04, 2 Nov 2026: the bee stayed the whole time) */
	graf_mouse(ARROW, 0);
	if (win_open(x, y, w, h) != 0) {
		alert(1, "[3][No window is free.|Close one and start EPDF again.][ OK ]");
		quit_now = 1;
	} else if (winset_add(&wins, win_handle(), epdoc_current()) < 0)
		quit_now = 1;	/* (no memory for a few bytes: as if no window) */
	win_handle_moved = handle_moved;
	wins_menu();
	cmd = av_command();
	if (!quit_now && cmd[0]) {
		char f[256];

		if (av_arg(cmd, f, sizeof f))
			open_docs(cmd);	/* (several files dropped on EPDF's icon: each its window) */
	}
	crash_offer("EPDF", "next to EPDF.PRG");
	log_event("started", app_version, NULL);
	{
		/* what is left once the window is open (the guidelines, 2.1: an
		   AES with NVDI needs room for a menu's drop-down; 0.5's first
		   candidate left too little for it on a Falcon with four
		   accessories): the largest free block, the heap taken, in use */
		char m[48];

		snprintf(m, sizeof m, "%ld %ld %ld", (long)Malloc(-1L) / 1024, (heap_st + heap_tt) / 1024, heap_use / 1024);
		log_event("free-kb", m, NULL);
	}
	/* the Library's session opened from the start, in the loop's turns, so
	   the file dialog's first look has the Library among the drives */
	if (gate_host[0] && lib_offer())
		lib_warming = 1;
	/* about_ready: once, at the first timer event, and only where it has
	   work (the 256-colour icon's pens): no turn of its own elsewhere */
	static int about_due = 1;

	if (planes < 8)
		about_due = 0;

	while (!quit_now) {
		short which, flags = MU_MESAG | MU_KEYBD | MU_BUTTON;
		unsigned long t;
		pics_focus = doc_view() ? dv_page_at_top(doc_view()) : -1;
		int strip_now;
		int pending = doc_pending() || find_dir || doc_pic_busy() || pics_waiting() || cp.on || gw_busy() ||
			      tr_busy() || ljob_on || prjob_on() || edjob_on() || lib_busy() || lib_warming || lib_win_wants;
		/* a document behind with reading left (several documents) */
		EPDOC_T *behind = winset_count(&wins) > 1 ? epdoc_next_with_work(last_behind, epdoc_current()) : NULL;
		int net_job = gw_busy() || lib_busy();	/* a transfer with the Gateway under way */

		if (!pending)
			epovl_idle();	/* (epdfedit.ovl given back once its job is over) */
		/* the Library window's lists, a slice a turn (never waiting on the Pi) */
		lib_win_wants = libview_handle() >= 0 && libview_turn();
		pending |= lib_win_wants;	/* (a click's list asked this turn: begun now, its slices in timed turns) */
		/* a print or an edit is the document's that began it (several
		   documents): its turns with that one current */
		if (!prjob_on() && !edjob_on())
			job_owner = NULL;
		else if (!job_owner)
			job_owner = epdoc_current();
		progress();

		/* the sliders after a scroll, once no key waits; the reading
		   on while nothing else does */
		strip_now = strip_turn_due() && !win_iconified();	/* the page strip's cells, a turn each */
		if (win_sliders_due() || menus_due || pending || arrived >= 0 || arrived_pic >= 0 || rows_pic >= 0 ||
		    win_progress_due() || win_ahead_due() || strip_now || about_due || behind)
			flags |= MU_TIMER;
		/* no pace while the picture on the page in view is made: the
		   user waits for it, as for its rows (a scan's row is 30 ms on
		   Falcon-4, a turn holds one, and the 50 ms pace between turns
		   left it a third of the machine: 35.5 -> 50.6 s) */
		t = win_sliders_due() || menus_due || arrived >= 0 || arrived_pic >= 0 || rows_pic >= 0 ||
		    win_progress_due() || strip_now || (doc_pic_busy() && pics_focus_busy() && bg_may_work())
			? 0 : bg_timer(pending || win_ahead_due() || behind, 1000);
		{
			long pw = win_progress_wait();	/* the row to go once nothing has run for a while */

			/* the Library's session opening: its turns wait on the network
			   (10 ms at most), so the mouse moving doesn't slow them to one
			   reply each 500 ms (a session took 2 s to its sixth command,
			   4 Dec 2026, and the file dialog came before it) */
			if (lib_warming && t > BG_PACE)
				t = BG_PACE;
			/* a transfer to or from the Gateway: the next turn soon, not after
			   the 50 ms pace (a 40 ms slice and a 50 ms rest had the line
			   still more than half the time: the network driver's buffers
			   full while EPDF rested, 8 Dec 2026) */
			if (net_job && t > NET_PACE)
				t = NET_PACE;

			if (pw >= 0) {
				if (!(flags & MU_TIMER) || (unsigned long)pw < t)
					t = (unsigned long)pw;
				flags |= MU_TIMER;
			}
		}
		/* either button going down (0x100: the AES's "any of them"), one
		   click (5.8: the press at once, not held back for the
		   double-click time); a double click timed by press_double */
		which = evnt_multi_(flags, 0x101, 3, 0, t, msg, &ev);
		bg_tick_at(ev.mx, ev.my, ev.mbutton, ev.kstate);	/* the event's mouse: no graf_mkstate (4.9 ms on TOS 1.04) */
		if (which & MU_KEYBD)
			key(ev.kstate, ev.kreturn);
		if ((which & MU_BUTTON) && libview_handle() >= 0 && wind_find(ev.mx, ev.my) == libview_handle()) {
			if (!lib_front())
				wind_set(libview_handle(), WF_TOP, 0, 0, 0, 0);
			lib_click(ev.mx, ev.my, ev.mbutton, ev.kstate);
		} else if ((which & MU_BUTTON) && !win_iconified() && wind_find(ev.mx, ev.my) == win_handle()) {
			if (ev.mbutton & 2)
				context_menu(ev.mx, ev.my);	/* (on press, as ever) */
			else
				click(ev.mx, ev.my, ev.kstate, press_double(1, ev.mx, ev.my));
		}
		if (which & MU_MESAG)
			message(msg);
		if (which == MU_TIMER) {
			if (arrived >= 0) {
				win_page_ready(arrived);	/* the page read last turn */
				win_info();
				arrived = -1;
			} else if (arrived_pic >= 0) {
				win_pic_ready(arrived_pic);	/* the picture made last turn */
				arrived_pic = -1;
				rows_pic = -1;
			} else if (rows_pic >= 0) {
				win_pic_rows(rows_pic, rows_from, rows_to);	/* its rows made last turn */
				rows_pic = -1;
			} else if (win_progress_due()) {
				win_progress_draw();	/* the progress row, a turn of its own */
			} else if (win_sliders_due()) {
				win_sliders();
			} else if (menus_due) {
				menu_states();
			} else if (strip_now) {
				strip_turn();
			} else if (about_due) {
				about_due = 0;
				about_ready();
			} else if (edjob_on()) {
				/* page editing's file work: the turn's whole, its end the
				   document's that began it (several documents) */
				char why[96];
				int r;
				EPDOC_T *f = epdoc_current();

				bg_begin();
				r = edjob_slice(bg_room(BG_SLICE_030 + 10) ? BG_SLICE_000 : BG_SLICE_030, why, (int)sizeof why);
				if (r) {
					epdoc_use(job_owner);
					ed_ended(r, why);
					epdoc_use(f);
					wins_menu();
				}
			} else if (prjob_on()) {
				/* File > Print...: a band (or some lines) a turn, the
				   turn's whole; its end closes the printer's job. The pages
				   the document's that began it, in front or not */
				int was = prjob_on();
				EPDOC_T *f = epdoc_current();

				bg_begin();
				epdoc_use(job_owner);
				prjob_slice(bg_room(BG_SLICE_030 + 10) ? BG_SLICE_000 : BG_SLICE_030);
				epdoc_use(f);
				if (was && !prjob_on())
					menus_due = 1;	/* (D19: the commands back) */
			} else if (cp.on) {
				/* a copy the user asked for: before the reading and the
				   pictures; a step starts only if one as long as the last
				   still fits in the slice (bg_room: the slice not overrun) */
				unsigned long t0 = tos_ms();

				bg_begin();
				while (copy_step()) {
					unsigned long t1 = tos_ms();

					if (!bg_room((int)(t1 - t0)))
						break;
					t0 = t1;
				}
			} else if ((doc_pic_busy() || pics_waiting()) && bg_may_work() &&
				   !(doc_pending() && doc_pic_ahead_only()) &&
				   /* (the Gateway's or the Library's exchange every other
				      turn: View > Pages drawing its page held a transfer
				      still till the page was whole, 8 Dec 2026) */
				   !(net_job && (net_turn ^= 1)) &&
				   ((pic_turn ^= 1) || !doc_pending() || pics_focus_busy())) {
				/* (the page in focus's picture: every turn, the reading
				   and the rest after it: decided 8 Nov 2026) */
				long obj = -1;

				doc_pic_drop_ahead();	/* (one shown waits: the one ahead gives way) */

				/* a picture the window shows, every other turn (it has a
				   stack of its own): the user sees its frame, and the text goes
				   on being read in the turns between (a big JPEG takes minutes
				   on an ST) */
				bg_begin();
				if (doc_pic_busy() || doc_pic_start())
					/* one slice, the turn's whole (80 ms on a 68000, 40
					   on the rest): it ends early when its next step
					   wouldn't fit, and a second one started after that
					   ran the turn past its end */
					doc_pic_slice(bg_room(BG_SLICE_030 + 10) ? BG_SLICE_000 : BG_SLICE_030, &obj);
				if (!doc_pic_busy() && obj >= 0)
					arrived_pic = obj;
				else {
					long o, f, t2;

					/* its rows so far, drawn in the next turn (from the top down) */
					if (doc_pic_rows(&o, &f, &t2)) {
						if (rows_pic == o)
							rows_to = t2;
						else {
							rows_pic = o;
							rows_from = f;
							rows_to = t2;
						}
					}
				}
			} else if (lib_warming && ((lib_turn ^= 1) || !doc_pending())) {
				bg_begin();
				lib_warming = lib_warm();
			} else if (lib_busy() && ((lib_turn ^= 1) || !doc_pending())) {
				/* the Library's exchange (opening or storing), every other
				   turn with the reading; while the user works (the mouse,
				   a key) a short slice, never none: the transfer waits on
				   the network, and stopping it with each move of the mouse
				   left the line still (8 Dec 2026) */
				bg_begin();
				if (lib_slice(bg_may_work() || !doc_is_open() ? 40 : NET_SLICE_BUSY))
					lib_ended();
			} else if (gw_busy() && ((gw_turn ^= 1) || !doc_pending())) {
				/* the Gateway's exchange, every other turn with the reading
				   (a short slice while the user works, as the Library's) */
				bg_begin();
				{
					unsigned long t0 = tos_ms();
					int end = gw_slice(bg_may_work() ? 40 : NET_SLICE_BUSY);

					gw_time_note(t0);
					if (end)
						gateway_end();
				}
			} else if (tr_busy() && bg_may_work() && ((tr_turn ^= 1) || !doc_pending())) {
				/* View > Translate: the page in view's translation, every
				   other turn with the reading (Translate off: never here) */
				long tn;
				const char *why;

				bg_begin();
				if ((tn = tr_slice(30)) >= 0)
					win_page_ready(tn);
				if ((why = tr_failed()) != NULL)
					alert(1, "[1][The pages can't be translated:|%.40s][ OK ]", why);	/* (one a document) */
			} else if (ljob_on && bg_may_work()) {
				/* the Gateway installing languages (Settings > Languages...) */
				int st;

				bg_begin();
				st = langs_job_step(&ljob, tos_ms());
				if (st == 2)
					ljob_on = 0;
			} else if (pending && bg_may_work()) {
				bg_begin();
				/* a search first: the user waits for it; the reading after */
				while (find_dir && arrived < 0 && find_step() && bg_more()) {
					long len;

					if (!doc_page_text(find_page, &len))
						read_on();	/* the page it waits for */
				}
				if (!find_dir)
					while (!read_on() && doc_pending() && bg_more())
						;
			} else if (win_ahead_due() && bg_may_work()) {
				win_ahead();	/* pictures ahead of the view, queued quietly */
			} else if (behind && bg_may_work()) {
				behind_turn(behind);	/* a document behind: its reading, the turn's whole */
			}
		}
	}
	/* each step of the way out into the log at once (the hub, 10 Nov 2026:
	   bombs as EFTP and EMail quit, no CRASH.LOG; the next ones show where) */
	log_event("quit", NULL, NULL);
	if (edjob_on()) {
		edjob_stop();	/* (a change or a save under way: given up, its file removed) */
		{
			char why[96];
			int r = 0;

			while (edjob_on() && !(r = edjob_slice(50, why, (int)sizeof why)))
				;
			ed_after = ED_THEN_OPEN;	/* (only its file removed) */
			ed_ended(r ? r : ED_STOPPED, why);
		}
	}
	{
		/* the documents behind (several documents): each closed, its
		   window and its files, before the edit files go */
		EPDOC_T *front = epdoc_current();
		int i;

		for (i = winset_count(&wins) - 1; i >= 0; i--) {
			EPDOC_T *d = wins.w[i].app;
			short h = wins.w[i].h;

			if (d == front)
				continue;
			epdoc_use(d);
			copy_end(NULL);
			ed_close_file();
			doc_close();
			win_close();
			winset_remove(&wins, h);
			epdoc_free(d);
		}
		epdoc_use(front);
		log_event("quit", "the windows behind closed", NULL);
		{
			char m[48];

			snprintf(m, sizeof m, "%lu in %lu ms, %ld bytes", epdoc_switches(), epdoc_switch_ms(), epdoc_bytes());
			log_event("switches", m, NULL);
		}
	}
	if (ed_origin[0])
		doc_close();	/* (the edit file open: closed before it is removed) */
	ed_forget(1);			/* the edit files: never kept */
	if (photo_made) {		/* (nor the photos' pages) */
		char t[200];
		int k;

		for (k = 1; k <= PHOTO_MOST; k++) {
			photo_path(t, sizeof t, k);
			pf_remove(t);
		}
	}
	if (prjob_on()) {
		/* a job still printing: stopped at its next band and the printer's
		   workstation closed (v_clswk), which sends what the driver holds;
		   left open, the driver kept EPDF's memory after it was given back
		   (2.43-2.46: bombs after a quit while printing, the pages lost) */
		prjob_stop();
		while (prjob_on())
			prjob_slice(50);
		log_event("quit", "printing stopped", NULL);
	}
	window_place_save();
	log_event("quit", "settings saved", NULL);
	win_close();
	log_event("quit", "the window closed", NULL);
	if (has_menu)
		menu_bar(menu.tree, 0);
	mbar_free(&menu);
	copy_end(NULL);
	doc_close();
	tr_stop();
	gw_stop();
	while (gw_busy())
		gw_slice(50);		/* (stopped at its next wait: its file closed) */
	gw_forget(NULL);		/* (the Gateway's copies: kept only by Save Optimised...) */
	lib_stop();
	while (lib_busy())
		lib_slice(50);
	libview_close();		/* (the Library window, its request let go) */
	lib_close();			/* (the Library's session, and its copies deleted) */
	pw_forget_all();		/* (the passwords kept: wiped) */
	pics_exit();
	font_exit();
	inf_free(&inf);
	av_exit();
	log_event("quit", "the document, pictures, fonts and the Gateway given back", NULL);
	crash_remove();
	log_event("quit", "crash catcher off; hooked over it:", crash_over());
	v_clsvwk(vdi_h);
	log_event("quit", "the VDI given back", NULL);
	appl_exit();
	log_event("quit", "out of the AES", NULL);
	conn_log_flush();
	return 0;
}

/* a new document's first values here (epdoc.h); -1 no memory */
int epdf_doc_init(void)
{
	arrived = -1;
	arrived_pic = -1;
	rows_pic = -1;
	return (edp = calloc(1, sizeof *edp)) ? 0 : -1;
}

void epdf_doc_free(void)
{
	if (edp)
		lib_map_forget();
	free(edp);
	edp = NULL;
}
