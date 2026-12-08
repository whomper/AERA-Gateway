/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * gwopen.c - Options > Open on the Gateway (decided 7 Nov 2026): a PDF that
 * isn't converted is shown as it is (the text view) while the Gateway
 * converts it; the converted copy comes into a file of EPDF's own beside
 * the program (gate1.pdf or gate2.pdf, the one not open) and EPDF takes it
 * up when it has come. Nothing is kept beside the PDF (decided 8 Nov 2026): File > Save Optimised... keeps the copy where the user
 * says.
 *
 * The exchange is src/pigate.c on a small stack of its own: conn.c's
 * waits call pf_idle, which hands the machine back when the slice is up
 * (nothing on it calls the AES). Esc (conn_stop) stops it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tos.h"
#include "gem.h"
#include "plat.h"
#include "conn.h"
#include "pigate.h"
#include "coro.h"
#include "scrsize.h"
#include "gatedlg.h"
#include "gwopen.h"
#include "gemui.h"
#include "epdf.h"
#include "docview.h"
#include "scrpens.h"

void log_event(const char *what, const char *a, const char *b);	/* (epdf.c's, the rigs' console) */

#define GW_STACK (12L * 1024)

static CORO main_co, job_co;
static char *stack;
static int started, busy, finished, rc, waiting, net_ready, phase, told;	/* (told: the exchange has called progress) */
static long done, total, part, whole;	/* (part, whole: the phase's bytes) */
static unsigned long slice_end;
static char in_path[256], out_path[256], host[64], err[120];
static char translate_to[8];

void gw_set_translate(const char *to)
{
	snprintf(translate_to, sizeof translate_to, "%s", to ? to : "");
}

static int gw_thumbs;

/* Settings' Gateway page (decided 20 Nov 2026): GWP_*, photos (1 JPEG),
   optimise (0 Smaller files), GWV_* */
static int gw_pages, gw_photos, gw_optimise = 1, gw_previews, gw_keep;

void gw_set_keep(int on)
{
	gw_keep = on;
}

/* a protected PDF's password for the next conversion (UTF-8; NULL none),
   given by EPDF from the one it opened it with; this copy wiped when the
   conversion ends (docs/PI-GATEWAY.md) */
static char gw_pw[384];
static int gw_pw_on;

static void gw_pw_wipe(void)
{
	volatile char *v = gw_pw;
	int k;

	for (k = 0; k < (int)sizeof gw_pw; k++)
		v[k] = 0;
	gw_pw_on = 0;
}

void gw_set_password(const char *pw)
{
	gw_pw_wipe();
	if (pw && pw[0]) {
		snprintf(gw_pw, sizeof gw_pw, "%s", pw);
		gw_pw_on = 1;
	}
}

void gw_set_conv(int pages, int photos, int optimise, int previews)
{
	gw_pages = pages;
	gw_photos = photos;
	gw_optimise = optimise;
	gw_previews = previews;
}

void gw_set_thumbs(int on)
{
	gw_thumbs = on;
}
static unsigned short port;

static void idle(void)
{
	if (tos_ms() >= slice_end)
		coro_switch(&job_co, &main_co);
}

static int progress(void *u, int ph, long d, long t)
{
	(void)u;
	if (t <= 0)
		t = 1;
	waiting = ph == PG_WORK && d == 0;
	phase = ph;
	told = 1;
	if (ph != PG_WORK) {
		part = d;
		whole = t;
	}
	total = 1000;
	done = pg_share();	/* (by time: the Gateway's work is quick, the sending and receiving slow) */
	idle();
	return 0;
}

/* the sizes EConvert would send on this machine (its screen_sizes: EPDF's
   window's kind, the text column's margins) */
static int sz_page = 640, sz_pic = 640;

/* Faster display (EPDF 2.41, docs/CONVERTED-PDF.md): this screen's pens
   by register and the text view's column as it is now, so each picture
   also comes in these pens at the size it is shown; none past 256
   colours or without a laid-out document (pigate.c asks a Gateway
   without them again without) */
static int sz_pen_n, sz_col;
static unsigned char (*sz_rgb)[3];	/* (768 bytes, taken at the first Gateway open) */

static void pens_measure(void)
{
	DOCVIEW *v = doc_view();

	/* the column the text view shows pictures in; the window's width
	   where it isn't laid out yet (the pens are sent only with a column) */
	sz_col = v && v->pic_w > 0 ? v->pic_w : sz_pic > 0 ? sz_pic : 0;
	if (sz_col && planes <= 8 && !sz_rgb)
		sz_rgb = malloc(256 * sizeof *sz_rgb);
	sz_pen_n = sz_col && sz_rgb ? scr_pens(vdi_h, planes, sz_rgb) : 0;
}

/* asked of the AES on the main stack (gw_start): the job's stack never
   calls it */
static void sizes_measure(void)
{
	short w, h;

	scr_work_size(NAME | CLOSER | FULLER | MOVER | SIZER | UPARROW | DNARROW | VSLIDE, 8, &w, &h);
	sz_page = w;
	scr_work_size(NAME | CLOSER | FULLER | MOVER | SIZER | UPARROW | DNARROW | VSLIDE, 0, &w, &h);
	sz_pic = w;
	pens_measure();
}

static void sizes(int *page_w, int *pic_w)
{
	*page_w = sz_page;
	*pic_w = sz_pic;
}

static void job(void)
{
	for (;;) {
		PGOPT o;
		int pw, iw;

		memset(&o, 0, sizeof o);
		/* on a screen of 16 colours or more only the pages in colour
		   ("colouronly": a page with colour gets its /Colour, one without
		   its /Mono; nothing made twice, AERA-Gateway 1.42 on; decided 13
		   Nov 2026); a mono screen asks for the mono pages (7 Nov 2026) */
		{
			static const char *const pg[] = { NULL, "none", "mono", "colouronly", "colour" };

			o.pages = gw_pages > GWP_AUTO && gw_pages <= GWP_BOTH ? pg[gw_pages] :
				  planes >= 4 ? "colouronly" : "mono";
		}
		o.photos = gw_photos ? "jpeg" : "indexed";
		o.pictures = "screen";
		sizes(&pw, &iw);
		o.page_w = pw;
		o.pic_w = iw;
		o.page_double = -1;
		o.translate = translate_to[0] ? translate_to : NULL;	/* (View > Translate on) */
		o.thumbs = gw_previews == GWV_ON || (gw_previews == GWV_STRIP && gw_thumbs);	/* (by default
										   View > Page strip on) */
		o.keep = gw_keep;		/* (keep=1: decided 29 Nov 2026) */
		o.password = gw_pw_on ? gw_pw : NULL;	/* (X-PDF-Password: a protected PDF's) */
		o.true_colour = planes > 8 && gw_optimise;	/* (the page as drawn on a true-colour screen) */
		if (sz_pen_n >= 2 && gw_optimise) {
			o.pen_n = sz_pen_n;
			o.pen_rgb = (const unsigned char (*)[3])sz_rgb;
			o.pen_col = sz_col;
			o.pen_aspect = pix_aspect;
		}
		{
			char q[24];

			snprintf(q, sizeof q, "%d %d", pw, iw);	/* (the rigs' direct conversion takes the same) */
			log_event("gateway-sizes", q, NULL);
		}
		pf_idle = idle;
		rc = pg_convert(host, port, &o, in_path, out_path, progress, NULL, err, sizeof err);
		gw_pw_wipe();
		pf_idle = NULL;
		finished = 1;
		coro_switch(&job_co, &main_co);
	}
}

/* the copies beside the program, gate1.pdf to gate8.pdf (several documents,
   decided 1 Dec 2026: one open in any window is never written over or
   deleted; EPDF's doc_open_anywhere says) */
#define GW_TEMPS 8
int doc_open_anywhere(const char *path);
static char temp_dir[160];
static int temp_k = GW_TEMPS - 1;	/* (the first copy gate1.pdf) */
static char temp_made[GW_TEMPS];	/* a copy written there this session: only those are deleted (files.py, 6.5) */

void gw_set_temp_dir(const char *dir)
{
	snprintf(temp_dir, sizeof temp_dir, "%s", dir);
}

/* EPDF's own: the one written now and the others (open, perhaps) */
static void temp_name(int k, char *p, int n)
{
	snprintf(p, (size_t)n, "%s%sgate%d.pdf", temp_dir, temp_dir[0] ? "\\" : "", k + 1);
}

int gw_is_temp(const char *path)
{
	char p[200];
	int k;

	for (k = 0; k < GW_TEMPS; k++) {
		temp_name(k, p, sizeof p);
		if (!strcasecmp(p, path))
			return 1;
	}
	return 0;
}

void gw_forget(const char *open_now)
{
	char p[200];
	int k;

	for (k = 0; k < GW_TEMPS; k++) {
		if (!temp_made[k])
			continue;	/* (none written: nothing to look for on the disk) */
		temp_name(k, p, sizeof p);
		/* (NULL: the end, every one; else none open in any window) */
		if (!open_now || (strcasecmp(p, open_now) && !doc_open_anywhere(p))) {
			Fdelete(p);
			temp_made[k] = 0;
		}
	}
}

const char *gw_source(void)
{
	return in_path;
}

int gw_start(const char *pdf, const char *open_now, const char *h, unsigned short p)
{
	if (busy)
		return GW_BUSY;
	if (!h || !h[0])
		return GW_NO_ADDRESS;
	if (!net_ready && !(net_ready = net_init()))
		return GW_NO_NETWORK;
	if (!stack && !(stack = malloc(GW_STACK)))
		return GW_NO_MEMORY;
	if (!started) {
		coro_start(&job_co, stack, GW_STACK, job);
		started = 1;
	}
	sizes_measure();
	strncpy(in_path, pdf, sizeof in_path - 1);
	/* the next that isn't open in any window, nor the document converted
	   (a copy shown till now) */
	{
		int tries;

		for (tries = 0; tries < GW_TEMPS; tries++) {
			temp_k = (temp_k + 1) % GW_TEMPS;
			temp_name(temp_k, out_path, sizeof out_path);
			if ((!open_now || strcasecmp(out_path, open_now)) && !doc_open_anywhere(out_path))
				break;
		}
	}
	temp_made[temp_k] = 1;		/* (written from now on: deleted when let go) */
	strncpy(host, h, sizeof host - 1);
	port = p;
	busy = 1;
	finished = waiting = told = 0;
	phase = PG_SEND;
	part = whole = 0;
	done = 0;
	total = 1000;
	conn_stop = 0;
	return GW_STARTED;
}

int gw_busy(void)
{
	return busy;
}

int gw_slice(int ms)
{
	if (!busy)
		return 0;
	slice_end = tos_ms() + (unsigned long)ms;
	coro_switch(&main_co, &job_co);
	if (finished)
		busy = 0;
	return finished;
}

void gw_stop(void)
{
	if (busy)
		conn_stop = 1;
}

int gw_progress(long *d, long *t)
{
	*d = busy && !finished && told ? pg_share() : done;	/* (moved on with the time between the exchange's calls) */
	*t = total;
	return waiting;
}

/* the status line's words for where it is (guideline 7.3, decided 7 Nov
   2026: the three phases): "Sending to the Gateway... 12 KB of 3.4 MB",
   "The Gateway is converting...", "Receiving from the Gateway... 40 KB of
   80 KB"; the
   bytes of the phase in *d of *t (0 of 0 while it converts) */
/* "820 KB", "3.4 MB" (the family's sizes in a job: decided 9 Nov 2026, D35) */
static void size_words(char *s, size_t n, long bytes)
{
	if (bytes >= 1024L * 1024L)
		snprintf(s, n, "%ld.%ld MB", bytes / (1024L * 1024L), bytes % (1024L * 1024L) * 10 / (1024L * 1024L));
	else
		snprintf(s, n, "%ld KB", (bytes + 1023) / 1024);
}

const char *gw_words(char *w, int n, long *d, long *t)
{
	if (phase == PG_SEND || phase == PG_RECV) {
		char a[16], b[16];

		size_words(a, sizeof a, part);
		size_words(b, sizeof b, whole);
		if (whole > 0)	/* "12 KB of 3.4 MB" */
			snprintf(w, (size_t)n, "%s the Gateway... %s of %s", phase == PG_SEND ? "Sending to" : "Receiving from",
				 a, b);
		else
			snprintf(w, (size_t)n, "%s the Gateway... %s", phase == PG_SEND ? "Sending to" : "Receiving from", a);
		*d = part;
		*t = whole;
	} else {
		snprintf(w, (size_t)n, waiting ? "Waiting for the Gateway" : translate_to[0] ? "The Gateway is converting and translating..." : "The Gateway is converting...");
		*d = *t = 0;
	}
	return w;
}

int gw_result(char *copy, int ncopy, char *why, int nwhy)
{
	snprintf(copy, (size_t)ncopy, "%s", out_path);
	snprintf(why, (size_t)nwhy, "%s", err);
	finished = 0;
	return rc;
}

const char *gw_host(void)
{
	return host;
}
