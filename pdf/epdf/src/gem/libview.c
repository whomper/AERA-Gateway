/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libview.c - the Library window (option B; its screens decided 3 Dec
 * 2026, every recommendation taken; docs/LIBRARY.md), in epdflib.ovl: Find
 * at the top (titles as typed; with "Titles and text" the pages' text on
 * Return), the folders at the left (All documents, Recent, the Library's
 * folders, Trash), the documents at the right in columns (Name, Pages,
 * Size, Added, State: listview.c), the status line at the foot. Its lists
 * come 50 rows at a time over the session's own stack in the main loop's
 * turns (libcli.c's lib_w_*): the window never waits on the Pi.
 *
 * A double click or Return opens the copy made for this Atari (EPDF's
 * lib_open_doc, as the file dialog's Library place); a find's line opens
 * the document at its page. The right button: Open, Open the original,
 * Make it for this Atari, Move to the Trash; in the Trash, Put back and
 * Empty the Trash. Store document... (^T, or a PDF dropped on the window)
 * asks for the name, the folder and the two ticks, and EPDF stores it.
 *
 * Everything here draws in the system font (font_sys_push), as the
 * family's dialogs and lists do, whatever font the documents are read in.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tos.h"
#include "gem.h"
#include "plat.h"
#include "ctime.h"
#include "gemui.h"
#include "panebar.h"
#include "popup.h"
#include "alert.h"
#include "field.h"
#include "dlgbuild.h"
#include "dialog.h"
#include "charset.h"
#include "libcli.h"
#include "libname.h"
#include "listview.h"
#include "winset.h"
#include "libview.h"

void log_event(const char *what, const char *a, const char *b);	/* (epdf.c's) */

#define KIND (NAME | CLOSER | FULLER | MOVER | INFO | SIZER)
#define FOLD_W 16		/* the folders' column, in cells */
#define FIND_N 64

/* a row of the list */
enum { R_DOC, R_SNIP, R_TRASH };
typedef struct {
	char *path;		/* the dialog's form ("LIB:\Manuals\x.pdf"); a trash item's own name */
	char disp[48];		/* its name as shown (the Atari's set, reading order) */
	char *snip;		/* a find's words round its page (R_SNIP), the Atari's set */
	long size, id;
	CTIME added;
	short pages, state, kind, page, word;
} LROW;

static short wh = -1;			/* the window, -1 none */
static GRECT work;
static LISTVIEW lv;
static LROW *rows;
static long nrows, caprows, total, ready;
static int more;			/* rows still to come (total > nrows) */

/* the folders: All documents, Recent, the Library's, Trash */
#define F_ALL 0
#define F_RECENT 1
static char (*folds)[48];		/* the Library's names (UTF-8) */
static char (*fdisp)[FOLD_W + 1];	/* as shown */
static int nfolds, fcur, ftop;

static char find[FIND_N + 1], asked[FIND_N + 1];
static LFIELD ff;
static int find_text;			/* 0 Titles, 1 Titles and text */
static int searched;			/* the list is a text find's */
static unsigned long find_at;		/* the find to ask, 300 ms after the last key; 0 none */
static int sort_col = 0, sort_rev;
static int focus_folds;			/* the keys' pane: 0 the list, 1 the folders */

/* the request under way and the next one */
static LIBW req;
static int req_on, want_list, want_from, want_folders = 1;
static char req_path[260], req_words[3 * FIND_N + 1];
static char status[96];
static unsigned long status_at;
static int busy_shown;			/* the status line shows a job's progress */
static char stored_path[260];		/* a store under way (Store document...) */
static int store_later, store_drop_local;
static char store_local[200];

static void redraw(const GRECT *r);

/* ---- the parts' places (work area) ---- */

static short find_h(void)
{
	return ch + 8;
}

static short status_h(void)
{
	return ch + 5;
}

static void part_find(GRECT *r)
{
	r->x = work.x;
	r->y = work.y;
	r->w = work.w;
	r->h = find_h();
}

static void part_folds(GRECT *r)
{
	r->x = work.x;
	r->y = work.y + find_h();
	r->w = FOLD_W * cw + cw;
	r->h = work.h - find_h() - status_h();
}

static void part_list(GRECT *r)
{
	GRECT f;

	part_folds(&f);
	r->x = f.x + f.w + 1;
	r->y = f.y;
	r->w = work.x + work.w - r->x;
	r->h = f.h;
}

static void part_status(GRECT *r)
{
	r->x = work.x;
	r->y = work.y + work.h - status_h();
	r->w = work.w;
	r->h = status_h();
}

/* the find field's box and the mode button's */
static void find_box(GRECT *b)
{
	b->x = work.x + 6 * cw;
	b->y = work.y + 3;
	b->w = 26 * cw + 4;
	b->h = ch + 2;
}

static void mode_box(GRECT *b)
{
	GRECT f;

	find_box(&f);
	b->x = f.x + f.w + 2 * cw;
	b->y = f.y;
	b->w = 18 * cw;
	b->h = f.h;
}

static int inside(const GRECT *r, short x, short y)
{
	return x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

static int isect(GRECT *a, const GRECT *b)
{
	short x2 = a->x + a->w, y2 = a->y + a->h;

	if (a->x < b->x)
		a->x = b->x;
	if (a->y < b->y)
		a->y = b->y;
	if (x2 > b->x + b->w)
		x2 = b->x + b->w;
	if (y2 > b->y + b->h)
		y2 = b->y + b->h;
	a->w = x2 - a->x;
	a->h = y2 - a->y;
	return a->w > 0 && a->h > 0;
}

/* ---- the list's cells ---- */

static const LVCOL cols[] = {
	{ "Name", 0, 0, 0 }, { "Pages", 5, 1, 30 }, { "Size", 7, 1, 38 }, { "Added", 6, 0, 46 }, { "State", 6, 0, 54 }
};
static const short col_by[] = { REPO_BY_NAME, REPO_BY_PAGES, REPO_BY_SIZE, REPO_BY_ADDED, REPO_BY_STATE };

static void size_str(long n, char *out, int size)
{
	if (n < 0)
		out[0] = 0;
	else if (n < 1024L * 1024)
		snprintf(out, (size_t)size, "%ld KB", (n + 1023) / 1024);
	else if (n < 100L * 1024 * 1024)
		snprintf(out, (size_t)size, "%ld.%ld MB", n / (1024L * 1024), (n % (1024L * 1024)) * 10 / (1024L * 1024));
	else
		snprintf(out, (size_t)size, "%ld MB", (n + 512L * 1024) / (1024L * 1024));
}

static void cell(void *u, long i, int k, char *out, int n, short *fl)
{
	static const char *const mon[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct",
					   "Nov", "Dec" };
	LROW *r = &rows[i];

	(void)u;
	if (r->kind == R_SNIP) {
		if (k == 0) {
			snprintf(out, (size_t)n, "p %d: \"%s\"", r->page, r->snip ? r->snip : "");
			*fl = LV_SPAN | LV_DIM;
		}
		return;
	}
	switch (k) {
	case 0:
		snprintf(out, (size_t)n, "%s", r->disp);
		break;
	case 1:
		if (r->pages > 0)
			snprintf(out, (size_t)n, "%d", r->pages);
		break;
	case 2:
		size_str(r->size, out, n);
		break;
	case 3:
		if (r->added != CT_NONE) {
			DT d;

			ct_split(r->added, &d);
			snprintf(out, (size_t)n, "%d %s", d.day, mon[(d.mon - 1) % 12]);
		}
		break;
	case 4:
		if (r->kind == R_TRASH)
			break;
		if (r->state == -1)
			snprintf(out, (size_t)n, "sending");
		else if (r->state == REPO_ST_READY)
			snprintf(out, (size_t)n, "ready");
		else if (r->state == REPO_ST_MAKING)
			snprintf(out, (size_t)n, "making");
		else if (r->state == REPO_ST_LOCKED)
			snprintf(out, (size_t)n, "locked");
		else if (r->word)
			snprintf(out, (size_t)n, "Word");
		break;
	}
	if (k && r->state != REPO_ST_READY)
		*fl |= LV_DIM;
}

static void lv_redraw(void *u, const GRECT *r)
{
	(void)u;
	redraw(r);
}

/* ---- the rows ---- */

static void rows_free(void)
{
	long i;

	for (i = 0; i < nrows; i++) {
		free(rows[i].path);
		free(rows[i].snip);
	}
	nrows = 0;
}

/* a list asked from its start replaces the rows shown: they stay until its
   first row comes (no empty list while the Pi answers), or its end if none */
static int fresh;

static LROW *row_new(void)
{
	LROW *r;

	if (fresh) {
		fresh = 0;
		rows_free();
	}

	if (nrows >= caprows) {
		long c = caprows ? caprows * 2 : 64;
		LROW *n = realloc(rows, (size_t)c * sizeof *rows);

		if (!n)
			return NULL;
		rows = n;
		caprows = c;
	}
	r = &rows[nrows];
	memset(r, 0, sizeof *r);
	r->added = CT_NONE;
	return r;
}

/* the shown name: the last part, without ".pdf", in reading order */
static void shown(const char *utf8_path, char *out, int n)
{
	const char *b = strrchr(utf8_path, '/');
	char t[160];
	size_t k;

	snprintf(t, sizeof t, "%s", b ? b + 1 : utf8_path);
	k = strlen(t);
	if (k > 4 && !strcasecmp(t + k - 4, ".pdf"))
		t[k - 4] = 0;
	lib_name_shown(t, out, n);
}

/* the dialog's form of a path under the folder asked ("LIB:\Manuals\x.pdf") */
static char *dialog_path(const char *dir, const char *rel)
{
	size_t n = strlen(dir) + strlen(rel) + 8;
	char *p = malloc(n), *s;

	if (!p)
		return NULL;
	snprintf(p, n, "LIB:%s%s%s", dir, dir[0] && dir[strlen(dir) - 1] == '\\' ? "" : "\\", rel[0] == '/' ? rel + 1 : rel);
	for (s = p + 4; *s; s++)
		if (*s == '/')
			*s = '\\';
	return p;
}

static void got_ent(const REPO_ENT *e, void *u)
{
	LROW *r;

	(void)u;
	if (e->dir || e->id <= 0)
		return;
	if (!(r = row_new()))
		return;
	r->path = dialog_path(req_path, e->name);
	shown(e->name, r->disp, sizeof r->disp);
	r->size = e->size;
	r->id = e->id;
	r->pages = e->pages;
	r->added = e->added;
	r->state = e->locked && e->state != REPO_ST_READY ? REPO_ST_LOCKED : e->state;
	r->word = e->word;
	r->kind = R_DOC;
	if (r->path)
		nrows++;
}

/* a find's words round its page: the Atari's set, the STX and ETX marks out */
static char *snip_of(const char *utf8)
{
	char u[160], *a = malloc(120), *d = u;
	const char *t;

	if (!a)
		return NULL;
	/* (in its UTF-8: the Atari's set has no ellipsis and no marks, and
	   lib_name_shown would make each a '_') */
	for (t = utf8; *t && d < u + sizeof u - 4; t++)
		if (t[0] == '\xE2' && t[1] == '\x80' && t[2] == '\xA6') {
			memcpy(d, "...", 3);
			d += 3;
			t += 2;
		} else if (*t != 2 && *t != 3)
			*d++ = *t == '\t' || *t == '\r' || *t == '\n' ? ' ' : *t;
	*d = 0;
	lib_name_shown(u, a, 120);
	return a;
}

static void got_hit(const REPO_HIT *h, void *u)
{
	LROW *r;

	(void)u;
	if (!(r = row_new()))
		return;
	r->path = dialog_path("\\", h->path);
	shown(h->path, r->disp, sizeof r->disp);
	r->id = h->id;
	r->pages = h->pages;
	r->size = -1;
	r->state = REPO_ST_READY;	/* (indexed: its text was read, so it isn't protected) */
	r->kind = R_DOC;
	r->page = h->hit;
	if (!r->path)
		return;
	nrows++;
	if (h->snip && h->snip[0] && (r = row_new())) {
		r->kind = R_SNIP;
		r->page = h->hit;
		r->path = strdup(rows[nrows - 1].path);
		r->snip = snip_of(h->snip);
		if (r->path)
			nrows++;
	}
}

static void got_trash(const REPO_TRASH *t, void *u)
{
	LROW *r;

	(void)u;
	if (!(r = row_new()))
		return;
	r->path = strdup(t->name);
	shown(t->path, r->disp, sizeof r->disp);
	r->size = t->size;
	r->pages = t->pages;
	r->added = t->when;
	r->kind = R_TRASH;
	if (r->path)
		nrows++;
}

/* ---- the requests ---- */

static int is_trash(void)
{
	return fcur == nfolds + 2;
}

static void folder_dir(char *out, int n)
{
	if (fcur >= 2 && fcur < nfolds + 2)
		snprintf(out, (size_t)n, "\\%s", folds[fcur - 2]);
	else
		snprintf(out, (size_t)n, "\\");
}

static void say(const char *s);
static void got_folder(const REPO_ENT *e, void *u);

static void begin_next(void)
{
	int r;

	if (req_on || wh < 0)
		return;
	memset(&req, 0, sizeof req);
	req.ent = got_ent;
	req.hit = got_hit;
	req.trash = got_trash;
	if (want_folders) {
		req.what = LW_FOLDERS;
		req.ent = got_folder;
		nfolds = 0;
		snprintf(req_path, sizeof req_path, "\\");
		req.path = req_path;
	} else if (want_list) {
		folder_dir(req_path, sizeof req_path);
		req.path = req_path;
		lib_typed(find, req_words, sizeof req_words);
		req.words = req_words;
		req.from = want_from;
		if (fcur == F_RECENT)
			req.what = LW_RECENT;
		else if (is_trash())
			req.what = LW_TRASH;
		else if (want_list == 2)
			req.what = LW_SEARCH;
		else {
			req.what = LW_TITLES;
			req.by = col_by[sort_col];
			req.desc = sort_rev;
		}
	} else
		return;
	r = lib_w_begin(&req);
	if (r > 0) {
		req_on = 1;
		fresh = !want_folders && !want_from;
		if (!want_from && !want_folders)
			snprintf(asked, sizeof asked, "%s", find);
	} else if (r < 0) {
		want_list = want_folders = 0;
		say("The Library isn't answering: check that the Gateway is on");
	}
}

static int asked_again;		/* a list asked while another was on its way: that one's end keeps it */

static void list_asked(int text)
{
	asked_again = req_on;
	want_list = text ? 2 : 1;
	want_from = 0;
	searched = text;
}

/* the info line: "214 documents · 51 made for this Atari" */
static char info[80];

static void set_info(void)
{
	if (fcur == F_ALL && !find[0] && !searched)
		snprintf(info, sizeof info, " %ld document%s \xFA %ld made for this Atari", total, total == 1 ? "" : "s", ready);
	else if (is_trash())
		snprintf(info, sizeof info, " %ld in the Trash", total);
	else if (fcur == F_RECENT)
		snprintf(info, sizeof info, " %ld opened lately", total);
	else
		snprintf(info, sizeof info, " %ld document%s", total, total == 1 ? "" : "s");
	wind_set_str(wh, WF_INFO, info);
}

static void ended(void)
{
	char why[120];
	int what = req.what, rc;

	rc = lib_w_end(why, sizeof why);
	req_on = 0;
	if (fresh) {
		fresh = 0;
		if (rc == 1 && what != LW_FOLDERS)
			rows_free();	/* (none came: the list is empty now) */
	}
	if (wh < 0)
		return;
	switch (what) {
	case LW_FOLDERS:
		want_folders = 0;
		redraw(&work);
		if (!want_list)
			list_asked(0);
		break;
	case LW_TITLES:
	case LW_RECENT:
	case LW_SEARCH:
	case LW_TRASH:
		if (asked_again)
			asked_again = 0;	/* (the next list asked: Return's text find while the typed one ran) */
		else
			want_list = 0;	/* (a refusal too: not asked again each turn) */
		if (rc != 1)
			break;
		total = req.total;
		ready = req.ready;
		more = what != LW_SEARCH ? nrows < total : nrows > 0 && req.total > want_from + 50;
		font_sys_push();
		lv_rows(&lv, nrows, want_from > 0);
		font_sys_pop();
		set_info();
		{
			char s[96], fw[40];

			snprintf(fw, sizeof fw, "%s", find);
			if (what == LW_SEARCH)
				snprintf(s, sizeof s, "%ld found for \"%s\" in titles and text \xFA on the Pi", total, fw);
			else if (find[0])
				snprintf(s, sizeof s, "%ld found for \"%s\"", total, fw);
			else if (is_trash())
				snprintf(s, sizeof s, "The Trash \xFA the right button puts one back");
			else
				snprintf(s, sizeof s, "Viewing %s \xFA Return opens it made for this Atari",
					 fcur == F_ALL ? "All documents" : fcur == F_RECENT ? "Recent" : fdisp[fcur - 2]);
			say(s);
		}
		{
			char n[48];

			snprintf(n, sizeof n, "%ld of %ld from %d", nrows, total, req.from);
			log_event("libwin-list", what == LW_SEARCH ? "search" : what == LW_TRASH ? "trash" :
				  what == LW_RECENT ? "recent" : "titles", n);
		}
		return;
	case LW_LATER:
		log_event("libwin-later", rc == 1 ? "queued" : "failed", why);
		if (rc == REPO_PASSWORD)
			say("Protected: it is made when it is opened with its password");
		list_asked(searched);
		want_from = 0;
		break;
	case LW_DELETE:
	case LW_RESTORE:
	case LW_EMPTY:
		log_event(what == LW_DELETE ? "libwin-delete" : what == LW_RESTORE ? "libwin-restore" : "libwin-empty",
			  rc == 1 ? "ok" : "failed", why);
		if (rc == 1 && what == LW_RESTORE && req.where[0]) {
			char s[96];

			snprintf(s, sizeof s, "Put back in %.60s", req.where);
			say(s);
		}
		list_asked(0);
		break;
	}
	if (rc != 1) {
		log_event("libwin", "failed", why);
		if (lib_w_state() < 0)
			say("The Library isn't answering: check that the Gateway is on");
		else
			say(why[0] ? why : "The Library refused it");
	}
}

/* ---- drawing ---- */

static void say(const char *s)
{
	GRECT r;

	snprintf(status, sizeof status, "%s", s);
	status_at = tos_ms();
	if (wh >= 0) {
		part_status(&r);
		redraw(&r);
	}
}

static void draw_find(const GRECT *clip)
{
	GRECT r, b, m;
	static const char *const mode[] = { "Titles", "Titles and text" };
	char t[24];
	short n;

	part_find(&r);
	if (!isect(&r, clip))
		return;
	part_find(&r);
	text_at(r.x + cw, r.y + 4, "Find", 4, 4, 0);
	find_box(&b);
	frame(&b, 1);
	lf_view(&ff);
	text_at(b.x + 2, b.y + 1, ff.view, (long)strlen(ff.view), ff.show, 0);
	if (!focus_folds) {		/* the cursor */
		short x = b.x + 2 + (ff.cur - ff.off) * cw;

		line_col(x, b.y + 1, x, b.y + b.h - 2, 1);
	}
	mode_box(&m);
	frame(&m, 1);
	n = (short)snprintf(t, sizeof t, "%s", mode[find_text]);
	text_at(m.x + cw / 2, m.y + 1, t, n, 16, 0);
	text_at(m.x + m.w - cw - 2, m.y + 1, "\x02", 1, 1, 0);	/* (the pop-up's arrow) */
	hline(r.x, r.x + r.w - 1, r.y + r.h - 1);
}

static void draw_folds(const GRECT *clip)
{
	GRECT r, a, row;
	int i, n = nfolds + 3;

	part_folds(&r);
	a = r;
	if (!isect(&a, clip))
		return;
	line_col(r.x + r.w, r.y, r.x + r.w, r.y + r.h - 1, 1);
	for (i = ftop; i < n; i++) {
		const char *s = i == F_ALL ? "All documents" : i == F_RECENT ? "Recent" : i == n - 1 ? "Trash" : fdisp[i - 2];
		short y = r.y + 2 + (short)(i - ftop) * ch;

		if (y + ch > r.y + r.h)
			break;
		row.x = r.x;
		row.y = y;
		row.w = r.w;
		row.h = ch;
		if (i == fcur)
			fill(&row, 1);
		text_at(r.x + cw / 2, y, s, (long)strlen(s), FOLD_W, i == fcur ? TX_INVERSE : 0);
		if (i == fcur && focus_folds)
			frame(&row, 1);
	}
}

static void draw_status(const GRECT *clip)
{
	GRECT r, a;

	part_status(&r);
	a = r;
	if (!isect(&a, clip))
		return;
	hline(r.x, r.x + r.w - 1, r.y);
	text_at(r.x + cw / 2, r.y + 3, status, (long)strlen(status), (short)(r.w / cw - 1), 0);
}

static void paint(const GRECT *clip)
{
	GRECT a = work, l;

	if (!isect(&a, clip))
		return;
	clip_on(&a);
	part_list(&l);
	{
		/* the ground, but the list's (its own) */
		GRECT p;

		part_find(&p);
		if (isect(&p, &a))
			fill(&p, 0);
		part_folds(&p);
		p.w += 1;
		if (isect(&p, &a))
			fill(&p, 0);
		part_status(&p);
		if (isect(&p, &a))
			fill(&p, 0);
	}
	draw_find(&a);
	draw_folds(&a);
	draw_status(&a);
	clip_off();
	if (isect(&l, &a))
		lv_draw(&lv, &a);
}

/* r drawn again through the window's rectangles */
static void redraw(const GRECT *r)
{
	GRECT w, c;

	if (wh < 0)
		return;
	font_sys_push();
	wind_update(BEG_UPDATE);
	graf_mouse(M_OFF, NULL);
	wind_get(wh, WF_FIRSTXYWH, &w.x, &w.y, &w.w, &w.h);
	while (w.w > 0 && w.h > 0) {
		c = w;
		if (isect(&c, r) && isect(&c, &work))
			paint(&c);
		wind_get(wh, WF_NEXTXYWH, &w.x, &w.y, &w.w, &w.h);
	}
	graf_mouse(M_ON, NULL);
	wind_update(END_UPDATE);
	font_sys_pop();
}

static void layout(void)
{
	GRECT l;

	wind_get(wh, WF_WORKXYWH, &work.x, &work.y, &work.w, &work.h);
	font_sys_push();
	part_list(&l);
	lv_layout(&lv, &l);
	ff.show = 26;
	{
		/* (the rigs click by these: "libwin-geom list x,y,w,h folds ... mode ... row h head h") */
		GRECT f, m;
		char g[120];

		part_folds(&f);
		mode_box(&m);
		snprintf(g, sizeof g, "list=%d,%d,%d,%d folds=%d,%d,%d,%d mode=%d,%d,%d,%d row=%d head=%d", l.x, l.y, l.w, l.h,
			 f.x, f.y, f.w, f.h, m.x, m.y, m.w, m.h, ch, lv.head_h);
		log_event("libwin-geom", g, NULL);
	}
	font_sys_pop();
}

/* ---- EPDF's calls ---- */

int libview_open(void)
{
	short x, y, w, h;

	if (wh >= 0) {
		wind_set(wh, WF_TOP, 0, 0, 0, 0);
		return 1;
	}
	if (!folds) {
		folds = calloc(64, sizeof *folds);
		fdisp = calloc(64, sizeof *fdisp);
		if (!folds || !fdisp) {
			free(folds);
			free(fdisp);
			folds = NULL;
			fdisp = NULL;
			alert(1, "[1][Not enough memory for|the Library window.][ OK ]");
			return 0;
		}
	}
	w = desk_w * 9 / 10;
	h = desk_h * 9 / 10;
	if (w > 640)
		w = 640;
	x = desk_x + (desk_w - w) / 2;
	y = desk_y + (desk_h - h) / 2;
	wh = wind_create(KIND, desk_x, desk_y, desk_w, desk_h);
	if (wh < 0) {
		winset_no_window("EPDF");
		return 0;
	}
	wind_set_str(wh, WF_NAME, " Library \xFA on the Gateway ");
	wind_set_str(wh, WF_INFO, " ");
	memset(&ff, 0, sizeof ff);
	ff.text = find;
	ff.cap = FIND_N;
	ff.show = 26;
	lf_end(&ff);
	lv_init(&lv, cols, (int)(sizeof cols / sizeof cols[0]), cell, lv_redraw, NULL);
	lv.sort = sort_col;
	lv.rev = sort_rev;
	lv.focus = 1;
	nfolds = 0;
	fcur = F_ALL;
	ftop = 0;
	focus_folds = 0;
	rows_free();
	total = ready = 0;
	want_folders = 1;
	want_list = 0;
	snprintf(status, sizeof status, "Opening the Library...");
	wind_open(wh, x, y, w, h);
	layout();
	log_event("libwin", "open", NULL);
	begin_next();
	return 1;
}

short libview_handle(void)
{
	return wh;
}

const char *libview_title(void)
{
	return "Library";
}

void libview_close(void)
{
	if (wh < 0)
		return;
	if (req_on) {
		lib_stop();
		while (!lib_w_slice(50))
			;
		lib_w_end(NULL, 0);
		req_on = 0;
	}
	wind_close(wh);
	wind_delete(wh);
	wh = -1;
	rows_free();
	free(rows);
	rows = NULL;
	caprows = 0;
	log_event("libwin", "closed", NULL);
}

void libview_message(const short *m)
{
	if (wh < 0 || m[3] != wh)
		return;
	switch (m[0]) {
	case WM_REDRAW: {
		GRECT r;

		r.x = m[4];
		r.y = m[5];
		r.w = m[6];
		r.h = m[7];
		redraw(&r);
		break;
	}
	case WM_TOPPED:
		wind_set(wh, WF_TOP, 0, 0, 0, 0);
		break;
	case WM_CLOSED:
		libview_close();
		break;
	case WM_FULLED: {
		short x, y, w, h, fx, fy, fw, fh;

		wind_get(wh, WF_CURRXYWH, &x, &y, &w, &h);
		wind_get(wh, WF_FULLXYWH, &fx, &fy, &fw, &fh);
		if (x == fx && y == fy && w == fw && h == fh)
			wind_get(wh, WF_PREVXYWH, &fx, &fy, &fw, &fh);
		wind_set(wh, WF_CURRXYWH, fx, fy, fw, fh);
		layout();
		break;
	}
	case WM_SIZED:
	case WM_MOVED: {
		short w = m[6] < 40 * gl_wchar ? 40 * gl_wchar : m[6], h = m[7] < 14 * gl_hchar ? 14 * gl_hchar : m[7];

		wind_set(wh, WF_CURRXYWH, m[4], m[5], w, h);
		layout();
		if (m[0] == WM_SIZED)
			redraw(&work);
		break;
	}
	}
}

/* the cursor's row as the document it opens (a find's line: its row above) */
static LROW *doc_at(long i)
{
	if (i < 0 || i >= nrows)
		return NULL;
	return &rows[i];
}

static void open_row(long i, int original)
{
	LROW *r = doc_at(i);

	if (!r || r->kind == R_TRASH)
		return;
	log_event("libwin-open", r->disp, original ? "original" : r->kind == R_SNIP ? "at its page" : "");
	if (r->state == REPO_ST_READY || original)
		say("Opening it from the Library...");
	else {
		char s[96];

		snprintf(s, sizeof s, "Making \"%.40s\" for this Atari \xFA Esc stops", r->disp);
		say(s);
		r->state = REPO_ST_MAKING;
		font_sys_push();
		lv_row_changed(&lv, i);
		font_sys_pop();
	}
	lib_original(original);
	epdf_lib_open(r->path, r->kind == R_SNIP || searched ? r->page : 0);
}

static void ask(int what, const char *path, const char *words)
{
	if (req_on)
		return;		/* (one at a time: the click again once the list is in) */
	memset(&req, 0, sizeof req);
	req.ent = got_ent;
	req.hit = got_hit;
	req.trash = got_trash;
	req.what = what;
	snprintf(req_path, sizeof req_path, "%s", path ? path : "\\");
	req.path = req_path;
	snprintf(req_words, sizeof req_words, "%s", words ? words : "");
	req.words = req_words;
	if (lib_w_begin(&req) > 0)
		req_on = 1;
}

/* (the rigs: "libwin-menu N", the row chosen, -1 none) */
static void menu_said(short k)
{
	char n[8];

	snprintf(n, sizeof n, "%d", k);
	log_event("libwin-menu", n, NULL);
}

static void row_menu(short mx, short my, long i)
{
	LROW *r = doc_at(i);

	if (!r)
		return;
	if (r->kind == R_TRASH) {
		static const char *const lab[] = { "Put back", "-", "Empty the Trash" };
		short k = popup_m(mx, my, lab, 3);

		menu_said(k);

		if (k == 0)
			ask(LW_RESTORE, NULL, r->path);
		else if (k == 2 && alert(1, "[2][Empty the Trash? Its documents|are deleted from the Library.][Cancel|Empty]") == 2)
			ask(LW_EMPTY, NULL, NULL);
		return;
	} else {
		static const char *const lab[] = { "Open", "Open the original", "-", "Make it for this Atari", "-",
						   "Move to the Trash" };
		short k = popup_m(mx, my, lab, 6);

		menu_said(k);

		if (k == 0)
			open_row(i, 0);
		else if (k == 1)
			open_row(i, 1);
		else if (k == 3)
			ask(LW_LATER, r->path, NULL);
		else if (k == 5)
			ask(LW_DELETE, r->path, NULL);
	}
}

static void folder_pick(int i)
{
	GRECT r;

	if (i < 0 || i >= nfolds + 3 || i == fcur)
		return;
	fcur = i;
	rows_free();
	searched = 0;
	part_folds(&r);
	redraw(&r);
	list_asked(0);
}

int libview_click(short mx, short my, short clicks, short kstate, short right)
{
	GRECT r;
	int col = 0, a;

	(void)kstate;
	if (wh < 0)
		return 0;
	{
		char c[40];

		snprintf(c, sizeof c, "%d,%d %d%s", mx, my, clicks, right ? " right" : "");
		log_event("libwin-click", c, NULL);
	}
	font_sys_push();
	part_list(&r);
	if (inside(&r, mx, my)) {
		if (focus_folds) {
			focus_folds = 0;
			font_sys_pop();
			redraw(&work);
			font_sys_push();
		}
		a = lv_click(&lv, mx, my, clicks, right, &col);
		font_sys_pop();
		if (a == LV_OPEN)
			open_row(lv.cur, 0);
		else if (a == LV_MENU)
			row_menu(mx, my, lv.cur);
		else if (a == LV_SORT && !is_trash() && fcur != F_RECENT && !searched) {
			if (col == sort_col)
				sort_rev = !sort_rev;
			else {
				sort_col = col;
				sort_rev = col == 3;	/* (Added: the newest first) */
			}
			lv.sort = sort_col;
			lv.rev = sort_rev;
			rows_free();
			list_asked(0);
		}
		return 1;
	}
	part_folds(&r);
	if (inside(&r, mx, my)) {
		focus_folds = 1;
		font_sys_pop();
		folder_pick(ftop + (my - r.y - 2) / ch);
		redraw(&work);
		return 1;
	}
	mode_box(&r);
	if (inside(&r, mx, my)) {
		static const char *const lab[] = { "Titles", "Titles and text" };
		short k;

		font_sys_pop();
		k = popup_m(r.x, r.y + r.h, lab, 2);
		if (k >= 0 && k != find_text) {
			find_text = k;
			part_find(&r);
			redraw(&r);
		}
		return 1;
	}
	font_sys_pop();
	focus_folds = 0;
	part_find(&r);
	redraw(&r);
	return 1;
}

int libview_key(short kstate, short key)
{
	int sc = (key >> 8) & 0xff, c = key & 0xff, a;
	GRECT r;

	if (wh < 0)
		return 0;
	if (sc == 0x01 && lib_busy()) {		/* Esc: the opening or storing under way stopped */
		lib_stop();
		return 1;
	}
	if (sc == 0x0f) {			/* Tab: the folders or the list */
		focus_folds = !focus_folds;
		redraw(&work);
		return 1;
	}
	if (focus_folds && (sc == 0x48 || sc == 0x50)) {
		folder_pick(fcur + (sc == 0x48 ? -1 : 1));
		return 1;
	}
	if (sc == 0x1c || sc == 0x72) {		/* Return: a text find, or the row opened */
		if (find_text && find[0] && (!searched || strcmp(asked, find))) {
			rows_free();
			list_asked(1);
			find_at = 0;
			say("Finding it in the pages' text on the Pi...");
			return 1;
		}
		if (lv.cur >= 0)
			open_row(lv.cur, 0);
		return 1;
	}
	font_sys_push();
	a = lv_key(&lv, kstate, key);
	font_sys_pop();
	if (a != LV_NONE)
		return 1;
	if (kstate & 4)
		return 0;		/* (Control: the menus' keys) */
	if (sc == 0x01 && !find[0])
		return 0;
	/* the find field: the letters, Backspace, Delete, Left, Right, Esc */
	if (lf_edit(&ff, key, (short)c, kstate)) {
		find_at = tos_ms() + 300;	/* (a burst of typing: one request) */
		part_find(&r);
		redraw(&r);
		return 1;
	}
	return 0;
}

/* the main loop's turn: 1 while the window wants another soon */
int libview_turn(void)
{
	if (wh < 0)
		return 0;
	if (find_at && (long)(tos_ms() - find_at) >= 0 && !req_on) {
		find_at = 0;
		if (strcmp(asked, find) || searched) {
			rows_free();
			list_asked(0);
		}
	}
	if (req_on) {
		if (lib_w_slice(40))
			ended();
	} else {
		/* the next 50 when the list nears its end */
		if (!want_list && more && lv.top + lv_shown(&lv) + 10 >= nrows) {
			want_list = searched ? 2 : 1;
			want_from = (int)nrows;
			more = 0;
		}
		begin_next();
	}
	/* a job's progress in the status line (opening, storing) */
	if (lib_busy()) {
		static unsigned long last;
		char w[80], s[96];
		long d, t;

		if (tos_ms() - last > 500) {
			last = tos_ms();
			lib_words(w, sizeof w, &d, &t);
			if (t > 0)
				snprintf(s, sizeof s, "%s \xFA %ld%% \xFA Esc stops", w, d * 100 / t);
			else
				snprintf(s, sizeof s, "%s \xFA Esc stops", w);
			say(s);
			busy_shown = 1;
		}
	} else if (busy_shown) {
		busy_shown = 0;
		list_asked(searched);	/* (its state now: ready) */
	}
	return req_on || want_list || want_folders || find_at || lib_busy();
}

/* a document opened from the window ended: its row drawn as it is now */
void libview_opened(int ok)
{
	if (wh < 0)
		return;
	say(ok ? "Opened in a window of its own" : "Not opened");
	list_asked(searched);
	want_from = 0;
}

/* ---- Store document... ---- */

static char st_name[FP_LONG], st_file[200];
static short st_now = 1, st_keep;

int libview_store(const char *local)
{
	DLGB b;
	short ok, cancel, fold, name_f, r, x, y, w, h, k, fsel_i = 0;
	char sizes[64], fl[48];
	const char *base = strrchr(local, '\\');
	long n;
	int i;

	if (wh < 0 && !libview_open())
		return 0;
	if (lib_busy()) {
		alert(1, "[1][EPDF is still busy with|the Library.][ OK ]");
		return 0;
	}
	snprintf(st_file, sizeof st_file, "%s", local);
	snprintf(st_name, sizeof st_name, "%s", base ? base + 1 : local);
	n = (long)strlen(st_name);
	if (n > 4 && !strcasecmp(st_name + n - 4, ".pdf"))
		st_name[n - 4] = 0;
	epdf_lib_title_of(local, st_name, sizeof st_name);	/* (the PDF's own title, where it has one) */
	{
		long sz = pf_size(local);

		size_str(sz, sizes, sizeof sizes);
	}
	if (fcur >= 2 && fcur < nfolds + 2)
		fsel_i = fcur - 1;
	if (!db_alloc(&b, 24, 8, 4, 2, 0)) {
		alert(1, "[1][Not enough memory for the dialog.][ OK ]");
		return 0;
	}
	db_begin(&b, 50, 13);
	db_band(&b, 50, " Store in the Library");
	db_text(&b, 2, 2, "File");
	{
		static char ft[44];

		snprintf(ft, sizeof ft, "%.30s  %s", base ? base + 1 : local, sizes);
		db_text(&b, 10, 2, ft);
	}
	db_text(&b, 2, 4, "Name");
	name_f = db_framed(&b, db_long(&b, 10, 4, st_name, 36, FP_LONG - 1, 0));
	db_text(&b, 2, 6, "Folder");
	snprintf(fl, sizeof fl, " %-20.20s \x02", fsel_i ? fdisp[fsel_i - 1] : "The top");
	fold = db_button(&b, 10, 6, 24, fl, TOUCHEXIT);
	db_tick(&b, 2, 8, "Make it for this Atari now", &st_now);
	db_tick(&b, 2, 9, "Keep my copy on this Atari too", &st_keep);
	cancel = db_button(&b, 24, 11, 11, "Cancel", EXIT);
	ok = db_button(&b, 37, 11, 11, "Store", EXIT | DEFAULT);
	db_end(&b);
	dlg_name("Store in the Library");
	dlg_open(b.tree, &x, &y, &w, &h);
	for (;;) {
		r = dlg_do(b.tree, name_f, cancel) & 0x7fff;
		if ((k = db_tick_hit(&b, r)) >= 0) {
			db_tick_flip(&b, k);
			continue;
		}
		if (r == fold) {
			const char *lab[33];
			int nl = 0;
			short p;

			lab[nl++] = "The top";
			for (i = 0; i < nfolds && nl < 33; i++)
				lab[nl++] = fdisp[i];
			p = popup_m(x + 10 * b.wc, y + 7 * b.hc, lab, (short)nl);
			if (p >= 0) {
				fsel_i = p;
				snprintf(fl, sizeof fl, " %-20.20s \x02", lab[p]);
				b.tree[fold].ob_spec = (long)fl;
				dlg_draw(b.tree, fold);
			}
			continue;
		}
		break;
	}
	dlg_close();
	db_free(&b);
	if (r != ok || !st_name[0])
		return 0;
	{
		char path[260];

		snprintf(path, sizeof path, "LIB:\\%s%s%s.pdf", fsel_i ? folds[fsel_i - 1] : "", fsel_i ? "\\" : "", st_name);
		snprintf(stored_path, sizeof stored_path, "%s", path);
		store_later = st_now;
		store_drop_local = !st_keep;
		snprintf(store_local, sizeof store_local, "%s", local);
		log_event("libwin-store", path, st_now ? "make now" : "");
		if (!epdf_lib_store(local, path)) {
			stored_path[0] = 0;
			return 0;
		}
	}
	/* its row while it is sent: "sending" */
	{
		LROW *rw = row_new();

		if (rw) {
			memmove(rows + 1, rows, (size_t)nrows * sizeof *rows);
			rw = &rows[0];
			memset(rw, 0, sizeof *rw);
			rw->added = CT_NONE;
			rw->path = strdup(stored_path);
			lib_name_shown(st_name, rw->disp, sizeof rw->disp);
			rw->size = pf_size(local);
			rw->state = -1;
			if (rw->path) {
				nrows++;
				font_sys_push();
				lv_rows(&lv, nrows, 1);
				lv_set_cursor(&lv, 0);
				font_sys_pop();
				redraw(&work);
			}
		}
	}
	return 1;
}

/* EPDF's store ended (lib_ended): made for this Atari now, the local copy
   deleted where the user asked */
void libview_stored(int ok)
{
	if (!stored_path[0])
		return;
	if (ok) {
		if (store_drop_local && store_local[0] && !epdf_file_open(store_local)) {
			pf_remove(store_local);
			log_event("libwin-store", "local deleted", NULL);
		}
		if (store_later && wh >= 0)
			ask(LW_LATER, stored_path, NULL);
		else
			list_asked(0);
	} else
		list_asked(0);
	stored_path[0] = 0;
	store_local[0] = 0;
}

/* ---- the folders ---- */

static void got_folder(const REPO_ENT *e, void *u)
{
	(void)u;
	if (!e->dir || nfolds >= 64 || e->name[0] == '.')
		return;
	snprintf(folds[nfolds], sizeof folds[0], "%s", e->name);
	lib_name_shown(e->name, fdisp[nfolds], sizeof fdisp[0]);
	nfolds++;
}
