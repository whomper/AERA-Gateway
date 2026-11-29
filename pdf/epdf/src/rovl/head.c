/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * head.c - render.ovl's side of rovl.h: the ROVL table at the start of
 * its text (common/tlsovl/ovl.ld keeps its section first), and the
 * program's memory and turns through the ROVL_HOST it was given. The
 * rest is EConvert's renderer and the reader as EConvert has them.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pdf.h"
#include "pic.h"
#include "render.h"
#include "conv.h"
#include "cvjpeg.h"
#include "dspjpeg.h"
#include "rovl.h"
#include "pens.h"

#ifndef ROVL_VERSION
#define ROVL_VERSION "0.0"
#endif

extern int mem_unaligned_ok;		/* libc.c */

static const ROVL_HOST *H;
static int stopped;
static int dsp_on = 1;

typedef struct {
	PDOC d;
	RPAGE r;
} RDOC;

void *malloc(size_t n) { return H->malloc(n); }
void *calloc(size_t n, size_t m) { return H->calloc(n, m); }
void *realloc(void *p, size_t n) { return H->realloc(p, n); }
void free(void *p) { H->free(p); }

/* the renderer's turns (cv_turn) and the reader's (PDOC.stop): once the
   program says stop, the page runs out without asking again */
static int turn(void)
{
	if (!stopped && H->turn && H->turn())
		stopped = 1;
	return stopped;
}

static int reader_turn(void *u)
{
	(void)u;
	return turn();
}

static int init(const ROVL_HOST *h)
{
	if (!h || h->size < (long)sizeof(ROVL_HOST))
		return 0;
	H = h;
	mem_unaligned_ok = 1;		/* a 68020 or later: the program checked */
	cv_jpeg_pic = 1;		/* the JPEGs through pic.c: on the DSP */
	return 1;
}

static void *rv_open(const char *path, const char *fontdir, long font_budget, long canvas_max, char *err, int errlen)
{
	RDOC *x = calloc(1, sizeof *x);
	int kept = 0;

	if (!x) {
		snprintf(err, (size_t)errlen, "not enough memory");
		return NULL;
	}
	stopped = 0;
	cv_turn = turn;
	pic_poll = render_pic_poll;	/* (a picture's decoding turns too, counting its rows: it ran without a turn, 47 s on
					   a scanned page, the band at 40 %; 13 Nov 2026) */
	/* "*PATH": a converted copy drawn as its original, from the original
	   pages it keeps (/AERA /Original; decided 29 Nov 2026) */
	if (path[0] == '*') {
		kept = 1;
		path++;
	}
	if (pdf_open_hook(&x->d, path, reader_turn, NULL)) {
		snprintf(err, (size_t)errlen, "%s", x->d.err[0] ? x->d.err : "can't be read");
		free(x);
		return NULL;
	}
	x->d.use_original = kept && x->d.has_original;
	if (render_init(&x->r, &x->d, fontdir)) {
		snprintf(err, (size_t)errlen, "not enough memory");
		pdf_close(&x->d);
		free(x);
		return NULL;
	}
	render_font_budget = font_budget;
	x->r.canvas_max = canvas_max;
	x->r.whole_only = 1;		/* (a page cut short: EPDF keeps its stored page or says so) */
	return x;
}

static long rv_pages(void *doc)
{
	return pdf_pages(&((RDOC *)doc)->d);
}

static unsigned long ms(void)
{
	return (unsigned long)pdf_ms();
}

static int rv_page(void *doc, long n, int width, int y0, ROVL_PAGE *out)
{
	RDOC *x = doc;
	int rc;
	long keep = x->r.canvas_max;

	stopped = 0;
	x->d.stopping = 0;
	cv_turn = turn;
	pic_poll = render_pic_poll;	/* (a picture's decoding turns too, counting its rows: it ran without a turn, 47 s on
					   a scanned page, the band at 40 %; 13 Nov 2026) */
	render_clock = ms;
	pic_dsp = dsp_on && dspjpeg_present() ? &dspjpeg_port_jpeg : NULL;
	x->r.mono_glyphs = H->size >= (long)sizeof(ROVL_HOST) && H->crisp ? 2 : 0;
	rc = render_page_from(&x->r, n, width, y0);
	/* no room for its canvas (a page drawn bigger: View > Zoom in, decided
	   8 Nov 2026): in smaller bands, each reading the page again, down to
	   16 rows; slower, but drawn */
	while (rc && !x->r.c.px && !stopped && !x->d.stopping && (long)width * 2 * 16 < (x->r.canvas_max > 0 ?
	       x->r.canvas_max : (long)width * 2 * 8192)) {
		long was = x->r.canvas_max > 0 ? x->r.canvas_max : (long)width * 2 * 8192;

		x->r.canvas_max = was / 2;
		rc = render_page_from(&x->r, n, width, y0);
	}
	/* a picture refused memory beside the whole page's canvas: the page
	   again in bands, the canvas given back for the picture
	   (a 4 MB Falcon without the DSP lost a photo the whole page had no
	   room left for, 27 Nov 2026; drawn so, as in 2.46) */
	if (!rc && y0 == 0 && x->r.images_memory > 0 && x->r.c.rows >= x->r.c.h && x->r.c.h > 64 && !stopped &&
	    !x->d.stopping) {
		/* bands as tall as leave the picture its pixels and as much
		   again for its decoder, 64 rows at least: each band reads the
		   page again */
		long whole = (long)width * 2 * x->r.c.h, room = whole - 2 * x->r.images_need - 65536L;

		x->r.canvas_max = room > (long)width * 2 * 64 ? room : (long)width * 2 * 64;
		rc_free(&x->r.c);	/* (the whole page's canvas given back first) */
		rc = render_page_from(&x->r, n, width, y0);
	}
	x->r.canvas_max = keep;		/* (the next page tries whole again; this one's bands go on in its canvas) */
	memset(out, 0, sizeof *out);
	if (stopped || x->d.stopping)
		return -2;
	if (rc)
		return -1;
	out->w = x->r.c.w;
	out->h = x->r.c.h;
	out->y0 = x->r.c.y0;
	/* (the last band's rows only as far as the page goes) */
	out->rows = x->r.c.rows < x->r.c.h - x->r.c.y0 ? x->r.c.rows : x->r.c.h - x->r.c.y0;
	out->px = x->r.c.px;
	out->glyphs = x->r.glyphs;
	out->images = x->r.images;
	out->glyphs_missed = x->r.glyphs_missed;
	out->images_missed = x->r.images_missed;
	out->image_ms = x->r.image_ms;
	return 0;
}

static int rv_band(void *doc, long n, int width, int y0, int rows, ROVL_PAGE *out)
{
	RDOC *x = doc;
	long keep = x->r.canvas_max;
	int rc;

	rows = (rows + 7) & ~7;
	if (rows < 8)
		rows = 8;
	x->r.canvas_max = (long)width * 2 * rows;
	rc_free(&x->r.c);		/* (a canvas of these rows: the page's whole one given back) */
	rc = rv_page(doc, n, width, y0 & ~7, out);
	x->r.canvas_max = keep;
	return rc;
}

static void rv_close(void *doc)
{
	RDOC *x = doc;

	if (!x)
		return;
	render_done(&x->r);
	pdf_close(&x->d);
	free(x);
	pens_free();
	pens_free_soft();
	cv_turn = NULL;
}

static int rv_progress(void *doc)
{
	return doc ? render_progress(&((RDOC *)doc)->r) : 0;
}

static int rv_pens(void *doc, const unsigned char (*pal)[3], int n, int planes, int y, int rows, unsigned char *out)
{
	RCANVAS *c = &((RDOC *)doc)->r.c;

	if (y < 0 || rows <= 0 || y + rows > c->rows || !c->px || planes < 1 || planes > 8)
		return -1;
	pens_soft = H->size >= (long)sizeof(ROVL_HOST) && H->soft ? (n <= 16 ? 12 : 8) : 16;
	return pens_planes_share(c->px + (long)y * c->w, c->w, rows, c->y0 + y, pal, n, planes, out);
}

static void use_dsp(int on)
{
	dsp_on = on;
}

__attribute__((section(".tlsovl"), used))
const ROVL rovl = {
	ROVL_MAGIC, ROVL_MAJOR, sizeof(ROVL), ROVL_VERSION,
	init, rv_open, rv_pages, rv_page, rv_close, use_dsp, pic_dsp_state, rv_progress, rv_pens, rv_band
};
