/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libcli.c - EPDF's side of the Library (libcli.h; docs/LIBRARY.md), in
 * epdflib.ovl. One session with the Library a run, opened in turns the
 * first time the family dialog asks whether the Library is there
 * (lib_ready: never waiting), kept while it answers, opened again after a
 * failure no sooner than 30 s on.
 *
 * Every exchange runs on a small stack of its own (coro.S): conn.c's waits
 * call pf_idle, which hands the machine back when the slice is up. The
 * dialog's own calls (a folder, a search) are slices in a loop under the
 * busy bee, as a folder on a floppy is read; opening and storing are the
 * main loop's turns (lib_slice), with the status bar's words.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tos.h"
#include "gem.h"
#include "plat.h"
#include "conn.h"
#include "repo.h"
#include "coro.h"
#include "charset.h"
#include "ctime.h"
#include "pigate.h"
#include "scrsize.h"
#include "scrpens.h"
#include "gemui.h"
#include "alert.h"
#include "docview.h"
#include "epdf.h"
#include "gatedlg.h"
#include "libcli.h"
#include "libname.h"
#include "busy.h"
#include "trview.h"

void log_event(const char *what, const char *a, const char *b);	/* (epdf.c's) */

#define LIB_STACK (12L * 1024)
#define PREFIX "LIB:"

static CORO main_co, job_co;
static char *stack;
static int started;
static REPO *rp;
static int state;			/* 0 not asked, 1 connecting, 2 there, 3 failed */
static unsigned long failed_at, slice_end, last_ok;
static char host[64], pass[64], cache[160];
static unsigned short port = 2121;

/* the request on the job's stack */
enum { Q_NONE, Q_CONNECT, Q_LIST, Q_FIND, Q_FETCH, Q_STORE, Q_EDIT, Q_COPY, Q_WIN };
static LIBW *q_w;			/* the Library window's request (Q_WIN) */
static int q, q_done, q_rc, q_kind;
static char q_path[400], q_words[3 * FP_NAMEW + 1], q_local[256], q_kept[24], q_err[200];
static int q_from;
static long q_total, q_id, q_ver, q_base;
static DLIST *q_dl;
static char q_pw[384];
static char q_to[400], q_list[2048];
static const char *q_files[4];
static char q_file[4][200];
static int q_nfiles;
static int q_pw_on;
static int q_orig, want_orig;		/* the master as stored fetched (the Library window's Open the original) */
static long w_done, w_of;
static int w_phase;			/* 1 the Gateway makes it, 2 it comes, 3 it goes */

/* how the Gateway makes the documents for this Atari (Settings' Optimisation) */
static int c_pages, c_photos, c_optimise = 1, c_previews, c_keep, c_thumbs;
static int save_optimised;
static char save_title[FP_LONG];

static void pw_wipe(void)
{
	volatile char *v = q_pw;
	int k;
	for (k = 0; k < (int)sizeof q_pw; k++)
		v[k] = 0;
	q_pw_on = 0;
}

static void idle(void)
{
	if (tos_ms() >= slice_end)
		coro_switch(&job_co, &main_co);
}

/* ---- the variant: pigate's options as the Library's lines ---- */

static int sz_page = 640, sz_pic = 640, sz_pen_n, sz_col;
static unsigned char (*sz_rgb)[3];

static void measure(void)
{
	short w, h;
	DOCVIEW *v = doc_view();

	scr_work_size(NAME | CLOSER | FULLER | MOVER | SIZER | UPARROW | DNARROW | VSLIDE, 8, &w, &h);
	sz_page = w;
	scr_work_size(NAME | CLOSER | FULLER | MOVER | SIZER | UPARROW | DNARROW | VSLIDE, 0, &w, &h);
	sz_pic = w;
	sz_col = v && v->pic_w > 0 ? v->pic_w : sz_pic;
	if (planes <= 8 && !sz_rgb)
		sz_rgb = malloc(256 * sizeof *sz_rgb);
	sz_pen_n = sz_rgb && c_optimise ? scr_pens(vdi_h, planes, sz_rgb) : 0;
}

/* the options pdfgate's query would carry, each its own line, a long value
   (pens) given again in pieces under 480 characters (LIBRARY.md); the
   options the Library has; translate while View > Translate is on (the Gateway
   translates each page with the copy, as pdfgate's translate=: AERA-Gateway
   1.81; an older Library refuses it and EPDF translates the copy itself) */
static char vline[16][500];
static char v_tr[8];		/* the translate the session's variant carries ("": none) */
static int no_tr;		/* this Library refused translate */
static int tr_skip;		/* a fetch made again without it */
static int no_tc;		/* this Library refused truecolour (before AERA-Gateway 1.84) */
static int v_tc;		/* the session's variant carries truecolour=1 */

static const char *want_tr(void)
{
	return !no_tr && !tr_skip && tr_on() && tr_to()[0] ? tr_to() : "";
}

static int variant_lines(char *buf, int n, const char **line, int most)
{
	static const char *const pg[] = { NULL, "none", "mono", "colouronly", "colour" };
	static const char *const ok[] = { "pages", "photos", "pictures", "page_width", "picture_width", "double", "pens",
					  "column", "aspect", "thumbs", "keep", "translate", "truecolour" };
	PGOPT o;
	char *p, *e;
	int k = 0, i;

	memset(&o, 0, sizeof o);
	o.pages = c_pages > GWP_AUTO && c_pages <= GWP_BOTH ? pg[c_pages] : planes >= 4 ? "colouronly" : "mono";
	o.photos = c_photos ? "jpeg" : "indexed";	/* (the Library takes it since AERA-Gateway 1.70) */
	o.pictures = "screen";
	o.page_w = sz_page;
	o.pic_w = sz_pic;
	o.page_double = -1;
	o.thumbs = c_previews == GWV_ON || (c_previews == GWV_STRIP && c_thumbs);
	o.keep = c_keep;
	snprintf(v_tr, sizeof v_tr, "%s", want_tr());
	o.translate = v_tr[0] ? v_tr : NULL;
	/* a true-colour screen's pages, as a direct conversion's (decided 8 Dec
	   2026: the Library's copy the same as the Gateway's) */
	o.true_colour = v_tc = !no_tc && planes > 8 && c_optimise;
	if (sz_pen_n >= 2) {
		o.pen_n = sz_pen_n;
		o.pen_rgb = (const unsigned char (*)[3])sz_rgb;
		o.pen_col = sz_col;
		o.pen_aspect = pix_aspect;
	}
	if (pg_query(&o, "", buf, n) < 0)
		return 0;
	for (p = buf + 1; *p && k < most; p = e) {
		char *eq;
		e = strchr(p, '&');
		if (e)
			*e++ = 0;
		else
			e = p + strlen(p);
		eq = strchr(p, '=');
		if (!eq)
			continue;
		for (i = 0; i < (int)(sizeof ok / sizeof ok[0]); i++)
			if ((int)strlen(ok[i]) == eq - p && !strncmp(p, ok[i], (size_t)(eq - p)))
				break;
		if (i == (int)(sizeof ok / sizeof ok[0]))
			continue;
		/* a value of more than 470: "pens=PART" lines, joined by the Gateway */
		{
			int nl = (int)(eq - p), at = 0, vl = (int)strlen(eq + 1);
			do {
				int part = vl - at > 470 ? 470 : vl - at;
				if (k >= most || k >= 16)
					return k;
				snprintf(vline[k], sizeof vline[k], "%.*s=%.*s", nl, p, part, eq + 1 + at);
				line[k] = vline[k];
				k++;
				at += part;
			} while (at < vl);
		}
	}
	return k;
}

/* the variant set on the session; one with truecolour or translate refused
   is set again without it, and it isn't asked of this Library again */
static int set_variant(char *vb, int nvb, const char **lines, const char *pw)
{
	int n = variant_lines(vb, nvb, lines, 16), rc = repo_variant(rp, lines, n, pw);
	if (rc != 1 && v_tc && ftp_alive(rp->f)) {
		log_event("library", "no-truecolour", rp->err);
		no_tc = 1;
		n = variant_lines(vb, nvb, lines, 16);
		rc = repo_variant(rp, lines, n, pw);
	}
	if (rc != 1 && v_tr[0] && ftp_alive(rp->f)) {
		log_event("library", "no-translate", rp->err);
		no_tr = 1;
		n = variant_lines(vb, nvb, lines, 16);
		rc = repo_variant(rp, lines, n, pw);
	}
	return rc;
}

/* ---- the job ---- */

static void ent(const REPO_ENT *e, void *u)
{
	DT t;
	unsigned short date = 0, time = 0;
	(void)u;
	if (!e->dir && e->id <= 0)	/* (listed by the Gateway but not in its index: a file copied in moments ago, or
					   one it doesn't take; opening it would only say "no such document") */
		return;
	if (e->mtime != CT_NONE) {
		ct_split(e->mtime, &t);
		date = (unsigned short)((t.year - 1980) << 9 | t.mon << 5 | t.day);
		time = (unsigned short)(t.hour << 11 | t.min << 5);
	}
	dl_add_doc(q_dl, e->name, e->pages, 0, date, time, e->dir);
}

static void hit(const REPO_HIT *h, void *u)
{
	char p[400], *s;
	(void)u;
	snprintf(p, sizeof p, "%s", h->path);
	for (s = p; *s; s++)
		if (*s == '/')
			*s = '\\';
	dl_add_doc(q_dl, p, h->pages, h->hit, 0, 0, 0);
}

static void work(long done, long of)
{
	w_phase = ftp_progress ? 2 : 1;	/* (the bytes while RETR runs, else the Gateway's pages) */
	w_done = done;
	w_of = of;
}

/* the dialog's path ("LIB:\Manuals\x.pdf", "\Manuals\") as the Library's ("/Manuals/x.pdf"); the last
   part in the Atari's set when atari_last (a name typed to save as) */
static void lib_path(const char *in, char *out, int n, int atari_last)
{
	const char *p = !strncmp(in, PREFIX, 4) ? in + 4 : in, *last = strrchr(p, '\\');
	int k = 0;
	for (; *p && k < n - 1; p++) {
		if (atari_last && last && p == last + 1) {
			long len;
			char *u = atari_to_utf8(p, (long)strlen(p), &len);
			if (u) {
				snprintf(out + k, (size_t)(n - k), "%s", u);
				free(u);
				return;
			}
		}
		out[k++] = *p == '\\' ? '/' : *p;
	}
	out[k] = 0;
	if (k > 1 && out[k - 1] == '/')
		out[k - 1] = 0;		/* (a folder: "/Manuals") */
	if (!out[0])
		snprintf(out, (size_t)n, "/");
}

/* the session opened (again), its variant set: on the job's stack */
/* the session's opening waits at most this for each of the Gateway's
   replies (its TCP connect: net_tos's 20 s); a reply that never came held
   the Library away for a minute (4 Dec 2026). The session's own commands
   keep ftp_timeout's 60 s: a page made on the Gateway takes its time */
#define LIB_REPLY_S 10

static int connect(char *vb, int nvb, const char **lines)
{
	int rc;
	short was = ftp_timeout;
	if (rp)
		repo_close(rp);
	ftp_timeout = LIB_REPLY_S;
	rp = repo_open(host, port, pass, q_err, sizeof q_err);
	if (rp) {
		snprintf(rp->cache, sizeof rp->cache, "%s", cache);
		rc = set_variant(vb, nvb, lines, 0);
		if (rc != 1)
			snprintf(q_err, sizeof q_err, "%s", rp->err);
	} else
		rc = 0;
	ftp_timeout = was;
	if (rp && rp->f && rp->f->c)
		rp->f->c->timeout_ms = (long)was * 1000L;
	return rc;
}

/* the Library window's request, on the job's stack (LIBRARY.md's 1.90 calls) */
static int win_request(LIBW *w)
{
	char path[400];
	long n = 0;

	lib_path(w->path ? w->path : "", path, sizeof path, 0);
	w->total = w->ready = 0;
	w->where[0] = 0;
	switch (w->what) {
	case LW_FOLDERS:
		return repo_list(rp, path, REPO_BY_NAME, 0, w->ent, w->u);
	case LW_TITLES:
		return repo_find_title(rp, path, w->words ? w->words : "", w->by, w->desc, w->from, 50, w->ent, w->u,
				       &w->total, &w->ready);
	case LW_RECENT:
		return repo_recent(rp, w->from, 50, w->ent, w->u, &w->total);
	case LW_SEARCH:
		return repo_search(rp, path, w->words ? w->words : "", w->from, 50, w->hit, w->u, &w->total);
	case LW_TRASH:
		return repo_trash_list(rp, w->from, 50, w->trash, w->u, &w->total);
	case LW_RESTORE:
		return repo_trash_restore(rp, w->words, w->where, sizeof w->where, &w->total, &w->ready);
	case LW_EMPTY:
		n = 0;
		w->what = LW_EMPTY;
		{
			int rc = repo_trash_empty(rp, &n);

			w->total = n;
			return rc;
		}
	case LW_LATER:
		return repo_prepare_later(rp, path);
	case LW_DELETE:
		return repo_delete(rp, path, 0);
	}
	return 0;
}

/* the Gateway closes a session left idle (eftpgate: 15 minutes) and a line
   can drop: a session older than this is opened again before it is used */
#define LIB_FRESH_MS (10UL * 60 * 1000)

static void job(void)
{
	for (;;) {
		char vb[2200];
		const char *lines[16];
		int again = 0;

		q_err[0] = 0;
		if (q != Q_CONNECT && (!rp || !ftp_alive(rp->f) || tos_ms() - last_ok > LIB_FRESH_MS)) {
			log_event("library", "again", rp ? "idle" : "closed");
			if (connect(vb, sizeof vb, lines) != 1) {
				q_rc = 0;
				goto done;
			}
		}
	retry:
		switch (q) {
		case Q_CONNECT:
			q_rc = connect(vb, sizeof vb, lines);
			break;
		case Q_LIST:
			q_rc = repo_list(rp, q_path, REPO_BY_NAME, 0, ent, 0);
			break;
		case Q_FIND:
			q_rc = repo_search(rp, q_path, q_words, q_from, 50, hit, 0, &q_total);
			break;
		case Q_FETCH:
			if (q_pw_on) {		/* (the variant again, its password last: this PREPARE's alone) */
				q_rc = set_variant(vb, sizeof vb, lines, q_pw);
				if (q_rc != 1)
					break;
			} else if (strcmp(v_tr, want_tr())) {	/* (View > Translate turned on or off since) */
				q_rc = set_variant(vb, sizeof vb, lines, 0);
				if (q_rc != 1)
					break;
			}
			w_phase = 1;
			if (q_orig) {
				/* the variant original: the master as it is (LIBRARY.md), then the session's again */
				q_rc = repo_variant(rp, lines, 0, 0);
				if (q_rc == 1) {
					w_phase = 2;
					q_rc = repo_fetch(rp, q_path, q_kind, work, q_local, sizeof q_local, &q_id, &q_ver);
				}
				if (set_variant(vb, sizeof vb, lines, 0) != 1 && q_rc == 1)
					q_rc = 0;
				break;
			}
			q_rc = repo_fetch(rp, q_path, q_kind, work, q_local, sizeof q_local, &q_id, &q_ver);
			if (q_rc == 0 && v_tr[0] && !q_pw_on && !conn_stop && ftp_alive(rp->f)) {
				/* not made translated (the Gateway's translator away, the pair not installed):
				   made as it is, EPDF translating it itself; the next fetch asks again */
				log_event("library", "untranslated", rp->err);
				tr_skip = 1;
				q_rc = set_variant(vb, sizeof vb, lines, 0);
				tr_skip = 0;
				if (q_rc == 1)
					q_rc = repo_fetch(rp, q_path, q_kind, work, q_local, sizeof q_local, &q_id, &q_ver);
			}
			break;
		case Q_STORE:
			w_phase = 3;
			q_rc = repo_store(rp, q_local, q_path, q_base, q_kept, sizeof q_kept, &q_id, &q_ver);
			break;
		case Q_EDIT:
			w_phase = 3;
			q_rc = repo_edit(rp, q_path, q_base, q_files, q_nfiles, q_list, work, q_kept, sizeof q_kept, &q_id, &q_ver);
			break;
		case Q_WIN:
			q_rc = win_request(q_w);
			break;
		case Q_COPY:
			/* a Library document stored again under another name: its master fetched (the
			   variant original: the master as it is, LIBRARY.md) and stored there, then the
			   variant set again */
			w_phase = 3;
			q_rc = repo_variant(rp, lines, 0, 0);
			if (q_rc == 1) {
				snprintf(q_local, sizeof q_local, "%slc.pdf", cache);
				ftp_progress = 0;
				q_rc = ftp_get(rp->f, q_path, q_local, 0, -1, 0, 0) == 1 ? 1 : 0;
				if (q_rc == 1)
					q_rc = repo_store(rp, q_local, q_to, q_base, q_kept, sizeof q_kept, &q_id, &q_ver);
				pf_remove(q_local);
				q_local[0] = 0;
			}
			if (set_variant(vb, sizeof vb, lines, 0) != 1 && q_rc == 1)
				q_rc = 0;
			break;
		}
		/* a read on a line that dropped under it: the session opened again and
		   the read made once more, before anyone is told */
		if (q_rc != 1 && !again && !conn_stop && (q == Q_LIST || q == Q_FIND || q == Q_FETCH || q == Q_WIN) && rp &&
		    !ftp_alive(rp->f)) {
			again = 1;
			log_event("library", "again", "dropped");
			if (connect(vb, sizeof vb, lines) == 1) {
				q_err[0] = 0;
				goto retry;
			}
			q_rc = 0;
		}
	done:
		if (q_rc == 1)
			last_ok = tos_ms();
		if (rp && q_rc != 1 && !q_err[0])
			snprintf(q_err, sizeof q_err, "%s", rp->err);
		pw_wipe();
		q_done = 1;
		coro_switch(&job_co, &main_co);
	}
}

static int slice(int ms)
{
	void (*was)(void) = pf_idle;
	if (!q || q_done)
		return 1;
	slice_end = tos_ms() + (unsigned long)ms;
	pf_idle = idle;		/* (the Gateway's job has its own: given back after) */
	coro_switch(&main_co, &job_co);
	pf_idle = was;
	return q_done;
}

static int begin(int what)
{
	if (q && !q_done)
		return 0;
	if (!stack && !(stack = malloc(LIB_STACK)))
		return 0;
	if (!started) {
		coro_start(&job_co, stack, LIB_STACK, job);
		started = 1;
	}
	q = what;
	q_done = 0;
	q_rc = 0;
	w_phase = 0;
	w_done = w_of = 0;
	conn_stop = 0;
	return 1;
}

/* a request run to its end, the dialog waiting under the busy bee; Esc or
   Undo stops it (common's busy.c, the guidelines' 7.1): a Gateway that stopped
   answering held the dialog for 60 s, then up to 80 more for the session
   opened again, with no way out but a reset (4 Dec 2026) */
static int run(int what)
{
	if (!begin(what))
		return 0;
	busy_bee(1);
	while (!slice(100))
		if (!conn_stop)
			busy_idle();
	busy_bee(0);
	q = Q_NONE;
	return q_rc;
}

static void lost(void)
{
	/* the session gone (a failure on the line): opened again on the next
	   ask; stopped with Esc, at once and without a word */
	int stopped = conn_stop;
	if (!rp || !ftp_alive(rp->f)) {
		if (rp)
			repo_close(rp);
		rp = 0;
		state = stopped ? 0 : 3;
		failed_at = tos_ms();
	}
	conn_stop = 0;
	if (!stopped)
		alert(1, "[1][The Library isn't answering.|Check that the Gateway is on.][ OK ]");
}

/* ---- the place ---- */

/* filepick's place: 1 the session answers, 0 it is opening (the drive
   pop-up shows "Library (connecting...)" greyed), -1 none (no Gateway
   given, no network, or the last try failed: tried again LIB_AGAIN_MS
   after it) */
#define LIB_AGAIN_MS 10000UL

static int p_ready(void)
{
	if (state == 2)
		return 1;
	if (!host[0])
		return -1;
	if (state == 0 || (state == 3 && tos_ms() - failed_at > LIB_AGAIN_MS)) {
		static int net_ready;

		if (q && !q_done)
			return state == 3 ? -1 : 0;
		if (!net_ready && !(net_ready = net_init())) {	/* (STinG or MiNTnet: none, no Library) */
			state = 3;
			failed_at = tos_ms();
			log_event("library", "failed", "no network");
			return -1;
		}
		measure();	/* (the AES's, here on the main stack) */
		if (!begin(Q_CONNECT))
			return state == 3 ? -1 : 0;
		state = 1;
		log_event("library", "connecting", host);
	}
	if (state == 1 && q == Q_CONNECT && slice(10)) {
		q = Q_NONE;
		state = q_rc == 1 ? 2 : 3;
		failed_at = tos_ms();
		log_event("library", state == 2 ? "there" : "failed", state == 2 ? "" : q_err);
	}
	return state == 2 ? 1 : state == 1 ? 0 : -1;
}

static int p_list(const char *dir, DLIST *d)
{
	char b[48];
	lib_path(dir, q_path, sizeof q_path, 0);
	q_dl = d;
	if (run(Q_LIST) != 1) {
		log_event("library-list", "failed", q_err);
		lost();
		return -1;
	}
	snprintf(b, sizeof b, "%d", d->n);
	log_event("library-list", q_path, b);
	return 0;
}

static int p_find(const char *dir, const char *words, int from, DLIST *d, long *total)
{
	char b[48];
	lib_path(dir, q_path, sizeof q_path, 0);
	lib_typed(words, q_words, sizeof q_words);
	q_from = from;
	q_dl = d;
	if (run(Q_FIND) != 1) {
		log_event("library-find", "failed", q_err);
		lost();
		return -1;
	}
	*total = q_total;
	snprintf(b, sizeof b, "%d of %ld from %d", d->n, q_total, from);
	log_event("library-find", q_path, b);
	return 0;
}

static const char *p_note(void)
{
	return save_optimised ? "Kept: this optimised copy, as it is" : "Kept: the original, made for each Atari";
}

static const char *p_propose(void)
{
	return save_title;
}

static const FP_PLACE place = {
	"Library", "Lib", PREFIX, "Find", "%ld found, best first. Esc: back to %s",
	"\\/:*?\"<>|", "[1][A name in the Library can't|have \\ / : * ? \" < or >.][ OK ]",
	p_ready, p_list, p_find, lib_name_shown, p_note, p_propose, "Library (connecting...)"
};

/* ---- EPDF's calls ---- */

void lib_setup(const char *h, unsigned short p, const char *pw, const char *dir)
{
	if (strcmp(h ? h : "", host) && rp) {	/* (another Gateway: a new session) */
		repo_close(rp);
		rp = 0;
	}
	snprintf(host, sizeof host, "%s", h ? h : "");
	snprintf(pass, sizeof pass, "%s", pw ? pw : "");
	snprintf(cache, sizeof cache, "%s%s", dir, dir[0] && dir[strlen(dir) - 1] != '\\' ? "\\" : "");
	if (p)
		port = p;
	if (!rp && state != 1)
		state = 0;	/* (never while it opens: 2.56 set 0 under a connect in flight, which then
				   had no more turns, and the Library never came; 4 Dec 2026) */
}

void lib_set_conv(int pages, int photos, int optimise, int previews, int keep, int thumbs)
{
	if (c_pages == pages && c_photos == photos && c_optimise == optimise && c_previews == previews && c_keep == keep &&
	    c_thumbs == thumbs)
		return;			/* (as it was: the session's variant stands) */
	c_pages = pages;
	c_photos = photos;
	c_optimise = optimise;
	c_previews = previews;
	c_keep = keep;
	c_thumbs = thumbs;
	if (state == 2)
		state = 0;	/* (the variant set again on the next ask) */
}

const FP_PLACE *lib_place(void)
{
	return host[0] ? &place : 0;
}

void lib_set_save(int optimised_only, const char *title)
{
	save_optimised = optimised_only;
	snprintf(save_title, sizeof save_title, "%s", title ? title : "");
}

int lib_open(const char *path, const char *password)
{
	if (state != 2 || !begin(Q_FETCH))
		return 0;
	lib_path(path, q_path, sizeof q_path, 0);
	q_kind = 0;
	q_orig = want_orig;
	want_orig = 0;
	pw_wipe();
	if (password && password[0]) {
		snprintf(q_pw, sizeof q_pw, "%s", password);
		q_pw_on = 1;
		q_kind = 1;		/* (protected: its copy never kept for another opening) */
	}
	log_event("library-open", q_path, q_kind ? "with its password" : "");
	return 1;
}

int lib_store(const char *local, const char *path, long base)
{
	if (state != 2 || !begin(Q_STORE))
		return 0;
	lib_path(path, q_path, sizeof q_path, 1);
	snprintf(q_local, sizeof q_local, "%s", local);
	q_base = base;
	log_event("library-store", q_path, base ? "replacing" : "new");
	return 1;
}

int lib_edit(const char *path, long base, const char *const *files, int nfiles, const char *list)
{
	int i;
	if (state != 2 || nfiles > 4 || !begin(Q_EDIT))
		return 0;
	lib_path(path, q_path, sizeof q_path, 0);
	q_base = base;
	q_nfiles = nfiles;
	for (i = 0; i < nfiles; i++) {
		snprintf(q_file[i], sizeof q_file[i], "%s", files[i]);
		q_files[i] = q_file[i];
	}
	snprintf(q_list, sizeof q_list, "%s", list);
	log_event("library-edit", q_path, NULL);
	return 1;
}

int lib_copy(const char *from, const char *to, long base)
{
	if (state != 2 || !begin(Q_COPY))
		return 0;
	lib_path(from, q_path, sizeof q_path, 0);
	lib_path(to, q_to, sizeof q_to, 1);
	q_base = base;
	log_event("library-copy", q_path, q_to);
	return 1;
}

/* ---- the Library window's requests (libview.c), in its own turns ---- */

int lib_w_begin(LIBW *w)
{
	if (state != 2) {
		p_ready();		/* (the session opened in the window's turns) */
		return state == 3 ? -1 : 0;
	}
	if (!begin(Q_WIN))
		return 0;
	q_w = w;
	return 1;
}

int lib_w_slice(int ms)
{
	if (q != Q_WIN)
		return 1;
	if (!slice(ms))
		return 0;
	return 1;
}

int lib_w_end(char *why, int n)
{
	int rc = q_rc;

	if (q != Q_WIN)
		return 0;
	if (why)
		snprintf(why, (size_t)n, "%s", q_err);
	if (rc != 1 && rp && !ftp_alive(rp->f)) {
		repo_close(rp);
		rp = 0;
		state = conn_stop ? 0 : 3;
		failed_at = tos_ms();
	}
	conn_stop = 0;
	q = Q_NONE;
	q_w = 0;
	return rc;
}

int lib_w_state(void)
{
	return state == 2 ? 1 : state == 3 ? -1 : 0;
}

void lib_original(int on)
{
	want_orig = on;
}

int lib_busy(void)
{
	return q && q != Q_CONNECT && q != Q_WIN && !q_done ? (q == Q_STORE || q == Q_EDIT || q == Q_COPY ? LIBJ_STORE : LIBJ_OPEN) : LIBJ_NONE;
}

int lib_slice(int ms)
{
	return slice(ms);
}

/* the session opened from EPDF's start, a turn at a time, so the file
   dialog's first look finds the Library there: 1 while it is opening */
int lib_warm(void)
{
	p_ready();
	return state == 1;
}

static void size_words(char *s, size_t n, long bytes)
{
	if (bytes >= 1024L * 1024L)
		snprintf(s, n, "%ld.%ld MB", bytes / (1024L * 1024L), bytes % (1024L * 1024L) * 10 / (1024L * 1024L));
	else
		snprintf(s, n, "%ld KB", (bytes + 1023) / 1024);
}

/* the status bar's words (the screens of 2 Dec 2026); the bar adds the
   share and the time left */
const char *lib_words(char *w, int n, long *done, long *total)
{
	char a[16], b[16];
	*done = w_done;
	*total = w_of > 0 ? w_of : 0;
	if (q == Q_STORE || q == Q_COPY || (q == Q_EDIT && !(w_of > 0))) {
		snprintf(w, (size_t)n, "Storing in the Library");
		*done = *total = 0;
	} else if (q == Q_EDIT)
		snprintf(w, (size_t)n, "Storing in the Library: step %ld of %ld", w_done, w_of);
	else if (w_phase == 1 && w_of > 0)
		snprintf(w, (size_t)n, "Making it for this Atari: page %ld of %ld", w_done, w_of);
	else if (w_phase == 2 && w_of > 0) {
		size_words(a, sizeof a, w_done);
		size_words(b, sizeof b, w_of);
		snprintf(w, (size_t)n, "Opening from the Library: %s of %s", a, b);
	} else {
		snprintf(w, (size_t)n, "Opening from the Library");
		*done = *total = 0;
	}
	return w;
}

int lib_result(char *local, int nlocal, long *id, long *ver, char *kept, int nkept, char *why, int nwhy)
{
	int rc = q_rc;
	if (!q_done)
		return 0;
	if (local)
		snprintf(local, (size_t)nlocal, "%s", q_local);
	if (id)
		*id = q_id;
	if (ver)
		*ver = q_ver;
	if (kept)
		snprintf(kept, (size_t)nkept, "%s", q_kept);
	if (why)
		snprintf(why, (size_t)nwhy, "%s", q_err);
	if (rc == 0 && rp && !ftp_alive(rp->f)) {
		repo_close(rp);
		rp = 0;
		state = 3;
		failed_at = tos_ms();
	}
	q = Q_NONE;
	return rc;
}

void lib_stop(void)
{
	if (q && !q_done)
		conn_stop = 1;
}

void lib_title(const char *path, char *out, int n)
{
	const char *b = strrchr(path, '\\');
	char t[FP_LONG];
	size_t k;
	snprintf(t, sizeof t, "%s", b ? b + 1 : path);
	k = strlen(t);
	if (k > 4 && !strcasecmp(t + k - 4, ".pdf"))
		t[k - 4] = 0;
	lib_name_shown(t, out, n);
}

void lib_close(void)
{
	if (rp)
		repo_close(rp);
	rp = 0;
	state = 0;
}

/* ftp.c's platform calls that EPDF.PRG doesn't have: a transfer's buffer
   from the heap (a Library copy is a few hundred KB), and no file dates */
void *pf_bigbuf(long want, long *got, int *tt)
{
	long n = want > 32768L ? 32768L : want < 4096 ? 4096 : want;
	void *p = malloc(n);
	*got = p ? n : 0;
	if (tt)
		*tt = 0;
	return p;
}

void pf_bigfree(void *p)
{
	free(p);
}

int pf_settime_h(int h, const PFTIME *t)
{
	(void)h;
	(void)t;
	return -1;
}
