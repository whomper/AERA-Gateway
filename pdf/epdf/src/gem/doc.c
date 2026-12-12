/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * doc.c - the open document: the reader (src/pdf*.c), its pages' text in
 * the store (src/view/tstore.c: memory, then EPDF.TXC beside the program)
 * and the view of them (src/view/docview.c).
 *
 * The text is read a page at a time, the pages from the one shown
 * onwards first, and never as one stretch (the guidelines' Speed): the
 * reading runs on a stack of its own (coro.h), and the reader's hook
 * (d->stop, every 256 operators) hands the machine back to the event
 * loop when the slice is up; the next slice goes on where it was.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tos.h"
#include "gemui.h"
#include "charset.h"
#include "pdf.h"
#include "plat.h"
#include "tstore.h"
#include "crash.h"
#include "docview.h"
#include "epdf.h"
#include "strip.h"
#include "coro.h"
#include "pdfimg.h"
#include "pics.h"
#include "inflate.h"

static void note_start(const PICE *e);
#include "rdraw.h"
#include "epovl.h"
#include "epdoc.h"
#include "marks.h"

static PDOC *doc EPDOC;
/* the pages' highlights (marks.h), in order of page and offset: the
   document's heap, a pointer in the block (epdoc.h) */
static DMARK *mks EPDOC;
static long mks_n EPDOC, mks_cap EPDOC;
static long *rmk EPDOC;			/* a converted page's /Marks as read (the reader's), malloc'd */
static int rmk_n EPDOC;
#define PAGE_MARKS 64			/* a page's runs at most (pdftext.c's HL_MAX boxes) */
static void marks_put(long n, const MKSPAN *sp, int k);
static int docs_open;			/* documents open in all the windows (render.ovl kept while any is) */
static TSTORE store EPDOC;
static DOCVIEW view EPDOC;
static char name[64] EPDOC;
static long npages EPDOC;
static long next EPDOC;			/* where the reading goes on */
static long done EPDOC;			/* pages read */
static long cache_kb EPDOC;			/* the store's memory */

/*
 * Two stacks of their own, each worked a slice at a time: the pages' text
 * is read on one, a picture the window shows is decoded on the other, so
 * the text goes on being read while a big JPEG takes minutes on an ST.
 * They share the document: a picture uses its objects only before its
 * first turn is handed back (then it works on its own buffers), and a page
 * holding objects keeps them across a picture's lookups (the page's memory
 * goes only when the next page starts).
 */
/* four times the most they were seen to use (an EPDF_STACKS build on the
   corpus: the reading 4 KB, a JPEG 2.3 KB; make build/stk/EPDF.PRG) */
#define READ_STACK 16384L
#define PIC_STACK  12288L
/* a 68020 or better: the pictures' stack draws pages too (render.ovl:
   FreeType and the reader, EConvert's job used 31 KB of its) */
#define DRAW_STACK 65536L
static CORO main_co;
static EPDOC CORO read_co, pic_co;
static CORO *running;			/* the stack working now */
static EPDOC char *read_stack, *pic_stack;
static long pic_stack_size EPDOC;
static EPDOC int read_started, pic_started;
static long rpage EPDOC;			/* the page being read, -1 none */
static int rdone EPDOC;			/* the reader has finished rpage */
static int abandon;			/* the document closes: stop the page and the picture */
/* a document being opened, on the reader's stack (pdf_open_hook with the
   slices' hook): doc stays NULL until it is done */
static PDOC *odoc EPDOC;
/* a document's paths, on its heap (doc_doc_init): the block switched
   between documents (epdoc.h) kept small */
static struct dpaths {
	char opath[256], ocache[256], orig[256], rdoc_from[200];
} *dp EPDOC;
#define opath (dp->opath)
#define ocache (dp->ocache)
#define orig (dp->orig)
#define rdoc_from (dp->rdoc_from)
/* the PDF a copy shown was made from (the Gateway's: its name the
   window's, File > Save Optimised...'s and the page drawn bigger's) */
static EPDOC int opening, open_ok, ocols, olines;
static int open_why;			/* the last open that failed: DOC_WHY_* (0 not a PDF, damaged) */
static long onpages EPDOC;
static unsigned long slice_end;		/* tos_ms() when the slice is up */
static PTEXT *rt EPDOC;			/* the page read (taken with the document) */
static PPREP rprep EPDOC;			/* a converted PDF's page read: its whole pictures */
static EPDOC long rthumb, rthumb_w, rthumb_h;	/* the page read: its /Thumb (page_thumb), -1 none, and its pixels */

/* page n's own preview, its /Thumb (ISO 32000 12.3.4: an image XObject; a
   converted PDF's from EConvert or the Gateway, 96 pixels wide): its
   object, -1 none (here, not in pdfdoc.c, so the reader's code keeps its
   places in a Falcon's instruction cache) */
static long page_thumb(long n)
{
	POBJ *res, *box, *pg, *t;
	long rot;

	if (!(pg = pdf_page(doc, n, &res, &box, &rot)) || !(t = pd_getraw(pg, "Thumb")))
		return -1;
	return t->t == PO_REF ? t->a : -1;
}
/* the page strip's (strip.c): each page's /Thumb + 1 (0 none or not read)
   and its first line, noted as the page comes in */
#define FIRST_LINE 48
static struct thumb {
	long obj;			/* + 1: 0 none */
	short w, h;
} *thumbs EPDOC;
static char (*firsts)[FIRST_LINE] EPDOC;
static SBUF ruse EPDOC;			/* a converted page's /Unicode, read for its translation (u_page) */
static SBUF rtrans EPDOC;			/* and its /Translation, when it has one (rprep.trans) */
static int rtrans_ok EPDOC;

/* View > Translate (decided 8 Nov 2026; AERA-Atari standards/TRANSLATION-
   SERVICE.md): each page's translation in a store of its own, in memory
   only (never on the Atari's disk), over the pages as read (trstore.under:
   a page not translated yet shows as it is). The view shows it while
   Translate is on; the original store is untouched, so Off shows the
   pages as they are at once */
static TSTORE trstore EPDOC;
static EPDOC int tr_open, tr_mode;
static signed char *trst EPDOC;		/* each page: TR_* */
static char (*trfrom)[8] EPDOC;		/* the language it was in ("" not known) */
static char tr_target[8] EPDOC;		/* the language asked for */
static long tr_reread EPDOC;			/* a converted PDF's pages read again for their /Translation: left to do */
/* a page's own words for its translation where the Atari's set lost letters
   (Greek, Cyrillic...: '?' in the store): one page's UTF-8 as read, kept
   while Translate is on (the page being read, or one read again for it) */
static char *usrc EPDOC;
static long usrc_len EPDOC, usrc_page EPDOC, u_page EPDOC;	/* (u_page: to read again, -1 none) */
static int usrc_taken EPDOC;
static char *u_tried EPDOC;			/* each page: read again for it once */

static void usrc_drop(void)
{
	free(usrc);
	usrc = NULL;
	usrc_len = 0;
	usrc_page = -1;
	usrc_taken = 0;
}

/* the page just read (UTF-8, soft breaks CR) and its text in the store */
static void usrc_note(long n, const char *u, long ul, const char *a, long al)
{
	long qa = 0, qu = 0, i;
	char *c;

	if (!tr_open || !u_tried || (n != u_page && usrc && !usrc_taken))
		return;
	if (n == u_page)
		u_page = -1;
	for (i = 0; i < al; i++)
		qa += a[i] == '?';
	for (i = 0; i < ul; i++)
		qu += u[i] == '?';
	if (qa <= qu || !(c = malloc((size_t)ul)))
		return;			/* (nothing lost) */
	memcpy(c, u, (size_t)ul);
	usrc_drop();
	usrc = c;
	usrc_len = ul;
	usrc_page = n;
}

/* page n's words as read, for its translation: the UTF-8 (copy it), or NULL
   (the store's text says it all, or it couldn't be had); *wait 1: the
   reader is reading it again, ask later */
const char *doc_page_source(long n, long *len, int *wait)
{
	const char *t;
	long tl;

	*wait = 0;
	if (!doc || !tr_open || !u_tried || n < 0 || n >= npages)
		return NULL;
	if (usrc_page == n) {
		usrc_taken = 1;
		*len = usrc_len;
		return usrc;
	}
	if (u_page == n) {
		*wait = 1;
		return NULL;
	}
	if (u_tried[n] || !(t = ts_get(&store, n, &tl)) || !memchr(t, '?', (size_t)tl))
		return NULL;
	u_tried[n] = 1;
	u_page = n;
	*wait = 1;
	return NULL;
}

/* a converted PDF the Gateway translated into the language asked for:
   its pages' /Translation shown, nothing asked of translategate */
static int tr_from_file(void)
{
	return tr_open && doc && doc->prepared && doc->tr_to[0] && !strcmp(doc->tr_to, tr_target);
}


/* a converted PDF's pages whole (View > Pages): each page a picture's line,
   its own picture (16 colours where the screen has them, else mono) */
static TSTORE pstore EPDOC;
static EPDOC int pstore_open, pages_mode, pages_have;
/* any other PDF on a Falcon or TT (stage 2): its pages drawn as printed by
   render.ovl, each page a picture of its own (PICS_PAGE + the page) */
static int drawn EPDOC;
static EPDOC long rbox_w, rbox_h;		/* the page read: its size in points, turned as shown */
static void *rdoc EPDOC;			/* render.ovl's document, opened at the first page drawn */
/* (rdoc_from, in dp: a page's own original's path while it is that, "" the document's) */
static long draw_page EPDOC;		/* the page render.ovl draws now, -1 none */
static int draw_rows EPDOC;			/* its rows are being shown */
static EPDOC long draw_y0, draw_br;		/* the band being drawn: its first row and rows (the progress's) */
char doc_font_dir[200] = "fonts";	/* the standard fonts' (epdf.c: beside the program) */

/* each page's picture View > Pages shows and its double (EConvert's for
   a machine with the room: shown whole when the page is clicked), its
   size: kept by page, read on the main stack (doc_double_of) */
static struct {
	long obj, dbl, w, h;
	long stand;			/* the stored page shown till the sharp one is drawn (0: none) */
} *pdbl EPDOC;

/* page n's own original (its /AERA /Source, a page EPDF saved from another
   converted file): the file, found by its /Path or its /Name in the copy's
   folder's parent, each only at its /Bytes, and *on its page there; NULL
   none (or not found) */
static int original_is(const char *p);

static const char *page_own_original(long n, long *on)
{
	static char found[200];
	POBJ *res, *box, *pg, *a, *so, *x;
	long rot, bytes, page;
	char nm[64] = "", pt[160] = "";

	if (!doc || !doc->prepared)
		return NULL;
	pg = pdf_page(doc, n, &res, &box, &rot);
	a = pg ? pd_get(doc, pg, "AERA") : NULL;
	so = a && a->t == PO_DICT ? pd_get(doc, a, "Source") : NULL;
	if (!so || so->t != PO_DICT)
		return NULL;
	bytes = pd_int(doc, so, "Bytes", -1);
	page = pd_int(doc, so, "Page", 0);
	if ((x = pd_get(doc, so, "Name")) != NULL && x->t == PO_STR && x->a < (int32_t)sizeof nm)
		memcpy(nm, x->u.p, (size_t)x->a + 1);
	if ((x = pd_get(doc, so, "Path")) != NULL && x->t == PO_STR && x->a < (int32_t)sizeof pt)
		memcpy(pt, x->u.p, (size_t)x->a + 1);
	if (bytes <= 0 || page <= 0)
		return NULL;
	if (pt[0] && pf_size(pt) == bytes) {
		snprintf(found, sizeof found, "%s", pt);
		*on = page - 1;
		return found;
	}
	if (nm[0] && !strchr(nm, '\\') && !strchr(nm, ':')) {
		char d[200], *b;

		snprintf(d, sizeof d, "%s", opath);
		if ((b = strrchr(d, '\\')) != NULL) {
			*b = '\0';
			if ((b = strrchr(d, '\\')) != NULL) {
				b[1] = '\0';
				snprintf(found, sizeof found, "%s%s", d, nm);
				if (pf_size(found) == bytes) {
					*on = page - 1;
					return found;
				}
			}
		}
	}
	return NULL;
}

/* a converted file EPDF saved from pages (its catalog's /AERA /Creator
   EPDF's, pdfsave.c): its pages may each have an original of their own */
static int saved_by_epdf(void)
{
	POBJ *a = doc && doc->root ? pd_get(doc, doc->root, "AERA") : NULL;
	POBJ *c = a && a->t == PO_DICT ? pd_get(doc, a, "Creator") : NULL;

	return c && c->t == PO_STR && !strncmp(c->u.p, "EPDF", 4);
}


/* page n's first line of text into the strip's notes (a picture's line
   and blank ones passed over; a soft break or a tab a space) */
static void first_of(long n, const char *a, long len)
{
	long i = 0, k = 0;

	if (!firsts)
		firsts = calloc((size_t)onpages, sizeof *firsts);
	if (!firsts || !a)
		return;
	while (i < len) {
		long e = i;

		while (e < len && a[e] != '\n')
			e++;
		if (a[i] != 0x7F) {
			for (k = 0; i < e && k < FIRST_LINE - 1; i++) {
				unsigned char c = (unsigned char)a[i];

				if (c == '\r' || c == '\t')
					c = ' ';
				if (c == ' ' && (k == 0 || firsts[n][k - 1] == ' '))
					continue;
				if (c >= ' ')
					firsts[n][k++] = (char)c;
			}
			while (k > 0 && firsts[n][k - 1] == ' ')
				k--;
			if (k > 0)
				break;
		}
		i = e + 1;
	}
	firsts[n][k] = '\0';
}

/* the page strip's notes for page n, as it comes in: its /Thumb (read on
   the reader's stack), and with the strip on its first line (the memory
   for them only then: 48 bytes a page, a big book on a 1 MB ST) */
static void note_strip(long n, const char *a, long len)
{
	if (n < 0 || n >= onpages)
		return;
	if (!thumbs)
		thumbs = calloc((size_t)onpages, sizeof *thumbs);
	if (thumbs) {
		thumbs[n].obj = rthumb >= 0 && rthumb_w > 0 && rthumb_h > 0 ? rthumb + 1 : 0;
		thumbs[n].w = (short)rthumb_w;
		thumbs[n].h = (short)rthumb_h;
	}
	rthumb = -1;
	if (strip_on())
		first_of(n, a, len);
}

long doc_page_thumb(long n)
{
	return thumbs && n >= 0 && n < onpages ? thumbs[n].obj - 1 : -1;
}

int doc_thumb_size(long n, long *w, long *h)
{
	if (doc_page_thumb(n) < 0)
		return 0;
	*w = thumbs[n].w;
	*h = thumbs[n].h;
	return 1;
}

const char *doc_page_first(long n)
{
	long len;
	const char *t;

	if (n < 0 || n >= onpages)
		return "";
	if (firsts && firsts[n][0])
		return firsts[n];
	/* (a page read before the strip was turned on: from the store, once) */
	if (!doc || !ts_have(&store, n) || !(t = ts_get(&store, n, &len)))
		return "";
	first_of(n, t, len);
	return firsts ? firsts[n] : "";
}

static void pages_note(long n, const PPREP *pp)
{
	char b[48];
	/* (colour only: a mono screen shows the colour page, dithered) */
	int col = pp->colour >= 0 && (planes >= 4 || pp->mono < 0);
	long obj = col ? pp->colour : pp->mono, w = col ? pp->colour_w : pp->mono_w, h = col ? pp->colour_h : pp->mono_h;
	int k = 0;
	long stand;

	if (!pstore_open)
		return;
	if (w <= 0 || h <= 0) {
		w = 640;		/* (a file of 1.1's) */
		h = pp->w > 0 ? 640L * pp->h / pp->w : 828L;
	}
	/* the stored page in View > Pages, the original's only when zooming
	   (decided 30 Nov 2026: a copy keeping its original pages drew every
	   page again from them, as slowly as the original; from 2.11 a found
	   original did the same) */
	stand = 0;
	if (obj >= 0) {
		/* (its size the picture's own: shown as it is made where the
		   window has room, not a point a pixel) */
		k = snprintf(b, sizeof b, "\x7F%ld %ldx%ld\n", obj, w, h);
		pages_have = 1;
	}
	if (!pdbl && onpages > 0)
		pdbl = calloc((size_t)onpages, sizeof *pdbl);
	if (pdbl && n >= 0 && n < onpages) {
		pdbl[n].obj = obj;
		pdbl[n].dbl = pp->dbl >= 0 && pp->dbl_w > w ? pp->dbl : -1;
		pdbl[n].w = pp->dbl_w;
		pdbl[n].h = pp->dbl_h;
		pdbl[n].stand = stand;
	}
	ts_put(&pstore, n, b, k);		/* (none: the page's head alone) */
}

/* a page to be drawn as printed: its line, 640 wide at its shape */
static void pages_drawn_note(long n)
{
	char b[48];
	long h;
	int k;

	if (!pstore_open)
		return;
	if (rbox_w <= 0 || rbox_h <= 0) {
		rbox_w = 612;		/* (no box: a Letter page) */
		rbox_h = 792;
	}
	h = 640L * rbox_h / rbox_w;
	if (h < 8)
		h = 8;
	if (h > 4096)
		h = 4096;
	k = snprintf(b, sizeof b, "\x7F%ld 640x%ld\n", PICS_PAGE + n, h);
	pages_have = 1;
	ts_put(&pstore, n, b, k);
	if (drawn == 1) {
		/* the first page read: every page not read yet at its size too,
		   so a page reached by the reader keeps its height (most do) and
		   what is below it stays where it was. Before, an unread page was
		   its head alone and grew when read: a held key scrolling the
		   pages saw them jump (a Calamus SL PDF, 14 Nov 2026) */
		long m;

		drawn = 2;
		for (m = 0; m < onpages; m++)
			if (m != n && !ts_have(&store, m)) {
				k = snprintf(b, sizeof b, "\x7F%ld 640x%ld\n", PICS_PAGE + m, h);
				ts_put(&pstore, m, b, k);
				if (pages_mode)
					dv_page_ready(&view, m);
			}
	}
}

/* the page read's size, on the reader's stack */
static void page_box(long n)
{
	POBJ *res, *box;
	long rot = 0, v[4] = { 0, 0, 612, 792 };
	int k;

	if (!pdf_page(doc, n, &res, &box, &rot))
		return;
	if (box && box->t == PO_ARR && box->a >= 4)
		for (k = 0; k < 4; k++) {
			POBJ *o = pa_at(box, k);

			v[k] = !o ? 0 : o->t == PO_INT ? o->a : o->t == PO_REAL ? (long)(o->a >> 16) : 0;
		}
	rbox_w = v[2] > v[0] ? v[2] - v[0] : v[0] - v[2];
	rbox_h = v[3] > v[1] ? v[3] - v[1] : v[1] - v[3];
	rot = ((rot % 360) + 360) % 360;
	if (rot == 90 || rot == 270) {
		long t = rbox_w;

		rbox_w = rbox_h;
		rbox_h = t;
	}
}

int doc_double_of(long obj, long *dbl, long *w, long *h)
{
	long n;

	for (n = 0; pdbl && n < onpages; n++)
		if (pdbl[n].obj == obj && pdbl[n].dbl >= 0) {
			*dbl = pdbl[n].dbl;
			*w = pdbl[n].w;
			*h = pdbl[n].h;
			return 1;
		}
	return 0;
}

/* the stored page shown for page picture obj (PICS_PAGE + n) till it is
   drawn sharp: its object, or -1 */
long doc_stand_in(long obj)
{
	long n = obj - PICS_PAGE;

	return obj >= PICS_PAGE && pdbl && n >= 0 && n < onpages && pdbl[n].stand > 0 ? pdbl[n].stand : -1;
}

int doc_has_pages(void)
{
	return doc && (doc->prepared || drawn) && pages_have;
}

int doc_page_drawable(void)
{
	return doc && (drawn || (doc->prepared && rdraw_machine() && pf_size(rdraw_path) > 0));
}

int doc_drawn(void)
{
	return doc && drawn;
}

int doc_pages_mode(void)
{
	return doc && pages_mode;
}

int doc_prepared(void)
{
	return doc && doc->prepared;
}

static void page_pic_stop(void);
static int pics_held EPDOC;		/* Esc: no picture begun till the view moves (doc_pic_hold) */
static int pics_paused;		/* printing: render.ovl is the print job's (doc_pics_pause) */

/* the view on the pages' text or on their pictures: laid out again from
   the page at the top (the caller lays the window out and draws it) */
static TSTORE *text_store(void);

void doc_set_pages(int on)
{
	long top;
	int cols, lm, pw, pc, pa;

	if (!doc || !pstore_open || !on == !pages_mode)
		return;
	if (!on)
		page_pic_stop();
	top = dv_page_at_top(&view);
	cols = view.cols;
	lm = view.lines_mode;
	pw = view.pic_w;
	pc = view.pic_ch;
	pa = view.pic_aspect;
	dv_free(&view);
	pages_mode = on;
	if (dv_init_pics(&view, on ? &pstore : text_store(), npages, cols, lm, pw, pc, pa) != 0) {
		pages_mode = 0;
		dv_init(&view, &store, npages, cols, lm);
	}
	dv_goto_page(&view, top);
}

/* ---------------------------------------------------------------- View > Translate */

/* the store the text view shows */
static TSTORE *text_store(void)
{
	return tr_mode && tr_open ? &trstore : &store;
}

int doc_tr_begin(const char *to)
{
	long budget;

	if (!doc)
		return -1;
	if (tr_open && strcmp(tr_target, to))
		doc_tr_forget();	/* (another language: those translations are no use) */
	if (tr_open)
		return 0;
	snprintf(tr_target, sizeof tr_target, "%s", to);
	/* in memory alone: an eighth of what is free, 32 to 512 KB */
	budget = (long)Malloc(-1L) / 8;
	budget = budget < 32768L ? 32768L : budget > 524288L ? 524288L : budget;
	if (ts_open(&trstore, npages, budget, "") != 0)
		return -1;
	trst = calloc((size_t)npages, 1);
	trfrom = calloc((size_t)npages, sizeof *trfrom);
	u_tried = calloc((size_t)npages, 1);
	if (!trst || !trfrom || !u_tried) {
		free(trst);
		free(trfrom);
		free(u_tried);
		trst = NULL;
		trfrom = NULL;
		u_tried = NULL;
		ts_close(&trstore);
		return -1;
	}
	trstore.under = &store;
	tr_open = 1;
	usrc_drop();
	u_page = -1;
	/* a converted PDF translated into it: its pages read again for their
	   /Translation, the page in view first (doc_slice) */
	tr_reread = tr_from_file() ? npages : 0;
	return 0;
}

int doc_tr_from_file(void)
{
	return tr_from_file();
}

/* the translations dropped (another language, the document closed) */
void doc_tr_forget(void)
{
	if (!tr_open)
		return;
	if (tr_mode && !pages_mode)
		doc_set_translate(0);
	tr_mode = 0;
	ts_close(&trstore);
	free(trst);
	free(trfrom);
	free(u_tried);
	trst = NULL;
	trfrom = NULL;
	u_tried = NULL;
	usrc_drop();
	u_page = -1;
	tr_open = 0;
}

void doc_set_translate(int on)
{
	long top;
	int cols, lm, pw, pc, pa;

	if (!doc || (on && !tr_open) || !on == !tr_mode)
		return;
	tr_mode = on;
	if (pages_mode)
		return;			/* (the pages' pictures stay; the text when Pages goes off) */
	top = dv_page_at_top(&view);
	cols = view.cols;
	lm = view.lines_mode;
	pw = view.pic_w;
	pc = view.pic_ch;
	pa = view.pic_aspect;
	dv_free(&view);
	if (dv_init_pics(&view, text_store(), npages, cols, lm, pw, pc, pa) != 0) {
		tr_mode = 0;
		dv_init(&view, &store, npages, cols, lm);
	}
	dv_goto_page(&view, top);
}

int doc_tr_state(long n)
{
	return tr_open && n >= 0 && n < npages ? trst[n] : TR_NONE;
}

const char *doc_tr_from(long n)
{
	return tr_open && n >= 0 && n < npages ? trfrom[n] : "";
}

int doc_tr_put(long n, int state, const char *text, long len, const char *from)
{
	if (!tr_open || n < 0 || n >= npages)
		return -1;
	if (text && ts_put(&trstore, n, text, len) != 0)
		return -1;
	trst[n] = (signed char)state;
	snprintf(trfrom[n], sizeof trfrom[n], "%s", from ? from : "");
	if (tr_mode && !pages_mode)
		dv_page_ready(&view, n);	/* (its rows counted again: the window draws them) */
	return 0;
}

/* the page's text as read (the original), for its translation */
const char *doc_page_original(long n, long *len)
{
	return doc ? ts_get(view.ts ? view.ts : &store, n, len) : NULL;
}

/* the document's own translation's language (a converted PDF the Gateway translated) */
const char *doc_tr_file_to(void)
{
	return doc && doc->prepared ? doc->tr_to : "";
}
static long rpage_oom EPDOC;			/* the reader's refused allocations before it */
static long rpage_missed EPDOC;		/* its pictures given their line after a refusal, before it */
static PICE *rpic EPDOC;			/* the picture being decoded, NULL none */
static void pz_in(void);		/* its heap zone (a 68000's): its slices with it */
static void pz_out(void);
static void pz_end(void);
static int pdone EPDOC;			/* the decoder has finished rpic */
static int rpic_planes EPDOC;
static int pages4 EPDOC;			/* pages drawn in 16 colours on a 256-colour screen (doc_open) */
static PIC_PAL *rpic_pal;
static unsigned char *rpic_std EPDOC;
static long rpic_bytes EPDOC;
static int rpic_why EPDOC;
static int rpic_rows EPDOC;			/* made a row at a time into rpic->bm (pics_rows): rpic_ok */
static int rpic_ok EPDOC;
static long rpic_shown EPDOC;			/* its rows the window has been told of */
static long rpic_vshown EPDOC;		/* and of those made out of order (the window's first) */
static EPDOC long rpic_v0, rpic_v1;		/* a page's rows in the window as it started (none: equal) */
/* the window's rows of picture obj (w x h): 1 and y0 .. y1 when it shows
   some (textwin.c's win_pic_view, set by epdf.c) */
int (*doc_view_rows)(long obj, int w, int h, long *y0, long *y1);
/* memory refused (0.3): the store gives its pool back and the page or the
   picture is tried again, once */
static long retried_page EPDOC;
static long retried_obj EPDOC;
#define STORE_KEEP (16L * 1024)

/* the picture's last turn and its longest stretch between two (the
   rigs' picture-what line) */
static EPDOC unsigned long pic_last, pic_gap;

/* the reader's hook: the machine back to the event loop when the slice
   is up; 1 (stop) when the document is closing */
static int slice_up(void *ctx)
{
	(void)ctx;
	if (abandon)
		return 1;
	if (!running)
		return 0;	/* on the main stack (a document's object read there): nothing to hand back */
	if (running == &pic_co && rpic) {
		unsigned long now = tos_ms();

		if (now - pic_last > pic_gap)
			pic_gap = now - pic_last;
		/* the slice ends now if the step since the last turn wouldn't
		   fit again in what's left: a picture's rows take up to 45 ms
		   each on Falcon-4 (the dither's nearest pens found as a
		   picture's colours first come), and a slice that ran a row
		   past its end was 55-85 ms */
		if (now + (now - pic_last) >= slice_end) {
			pic_last = now;
			coro_switch(running, &main_co);
			return abandon;
		}
		pic_last = now;
	}
	if (tos_ms() >= slice_end) {
		coro_switch(running, &main_co);
		if (abandon)
			return 1;
	}
	return 0;
}

/* pic.h's poll, while a picture is decoded: the same hand-over */
static int pic_turn(void)
{
	return !slice_up(NULL);
}

/* is obj a page render.ovl draws, or the stored page shown for one till
   it is drawn sharp (doc_stand_in's other way round)? */
static int stands_in(long obj)
{
	long n;

	if (obj >= PICS_PAGE)
		return 1;
	for (n = 0; pdbl && obj > 0 && n < onpages; n++)
		if (pdbl[n].stand == obj)
			return 1;
	return 0;
}

/* the text store's memory given back for a page or a picture refused it:
   1 when there is enough to try again, 2 when that was render.ovl's room
   (the store's still to give, if it's refused again). A page render.ovl
   draws, or the stored page standing in for it, never takes render.ovl's
   room: with it neither would be drawn (2.46 on a 4 MB Falcon under NVDI, drawn.py) */
static int give_back(const char *what, long obj)
{
	long b, r = stands_in(obj) ? 0 : rdraw_reserved();
	char a[24];

	if (r)
		rdraw_unreserve();	/* render.ovl's room first, when it isn't in it (rdraw.c) */
	if (r && !rdraw_reserved()) {
		snprintf(a, sizeof a, "%ld", r);
		log_event("ovl-unreserve", what, a);
		return 2;
	}
	epovl_spare();		/* (epdfpic.ovl's 40 KB and epdfui.ovl's 12 too: loaded again when wanted) */
	b = pdf_inflate_drop(doc);	/* (held again once the page is read) */
	b += ts_shrink(&store, STORE_KEEP);
	if (b < 4096 && obj < 0 && !strcmp(what, "page")) {
		/* the fonts kept from page to page, read again as pages want them:
		   only here, between pages (a picture's comes mid-page, its fonts
		   in use); a book on a 1 MB ST came to the heap's end with them,
		   12 Dec 2026 */
		b += pdf_fonts_drop(doc);
	}
	snprintf(a, sizeof a, "%ld", b);
	log_event("memory-back", what, a);
	if (b > 0)
		cache_kb = store.budget / 1024;
	return b >= 4096;
}

/* the pages' stack: a page at a time, for good */
static void reader(void)
{
	for (;;) {
		if (opening) {
			open_ok = pdf_open_hook(odoc, opath, slice_up, NULL) == 0 && (onpages = pdf_pages(odoc)) > 0;
			if (open_ok && !rdraw_machine())
				pdf_inflate_hold(odoc, 1);	/* (a 68000's heap: pdf.h) */
			rdone = 1;
			coro_switch(&read_co, &main_co);
			continue;
		}
		pdf_page_reset(doc);
		doc->st.mem_peak = doc->st.mem;	/* this page's own peak, for the log */
		rpage_oom = doc->st.oom;
		rpage_missed = doc->st.img_missed;
		ptext_init(rt);
		rt->soft = 1;
		rt->pics = 1;
		rt->marks = 1;		/* (its highlights: marks.h) */
		if (doc->prepared) {
			/* a converted PDF: the page's text as the store keeps it */
			if (pdf_prepared_page(doc, rpage, &rt->text, &rprep) != 0)
				rt->failed = 1;
			rmk_n = 0;
			if (!rt->failed && (rmk || (rmk = malloc(3 * PAGE_MARKS * sizeof *rmk)) != NULL))
				rmk_n = pdf_prepared_marks(doc, rpage, rmk, PAGE_MARKS);
			else if (rprep.trans >= 0 && tr_from_file()) {
				/* (read only with Translate on: Off reads nothing new) */
				rtrans.len = 0;
				rtrans_ok = pdf_prepared_translation(doc, &rprep, &rtrans) == 0;
			}
			ruse.len = 0;
			if (rpage == u_page && rprep.utext >= 0 && pdf_prepared_unicode(doc, &rprep, &ruse) != 0)
				ruse.len = 0;
		} else
			pdf_page_text(doc, rpage, rt);
		rthumb = page_thumb(rpage);	/* (the page strip's, before the stack hands back) */
		if (rthumb >= 0) {
			POBJ *o = pdf_get(doc, rthumb);

			rthumb_w = o && o->t == PO_DICT ? pd_int(doc, o, "Width", 0) : 0;
			rthumb_h = o && o->t == PO_DICT ? pd_int(doc, o, "Height", 0) : 0;
		}
		rdone = 1;
		coro_switch(&read_co, &main_co);
	}
}

/* the picture just made, for the rigs: its filter, and a JPEG 2000 one's
   reduction and size as decoded (the hub, 17 Nov 2026) */
static unsigned long pic_in_ms EPDOC;	/* the picture being made: the time in its own slices */
static long pic_slices EPDOC;

static void picture_what(void)
{
	char a[96];

	/* its decoder, its reduction and size decoded (JPX), its own time,
	   its slices and its longest stretch between two turns */
	if (pdfimg_reduce >= 0)
		snprintf(a, sizeof a, "%s page %ld r%d %ldx%ld in %lu ms %ld slices, most %lu", pdfimg_kind, rpic->page,
			 pdfimg_reduce, pdfimg_dw, pdfimg_dh, pic_in_ms, pic_slices, pic_gap);
	else
		snprintf(a, sizeof a, "%s page %ld in %lu ms %ld slices, most %lu", *pdfimg_kind ? pdfimg_kind : "-",
			 rpic->page, pic_in_ms, pic_slices, pic_gap);
	log_event("picture-what", a, NULL);
	pic_in_ms = 0;
	pic_slices = 0;
	pic_gap = 0;
}

/* a band of the picture's colour rows waits for pics_band, on the main
   stack: the machine handed back meanwhile */
static void band_wait(void)
{
	coro_switch(&pic_co, &main_co);
}

/* the pictures' stack: one at a time, decoded, dithered and laid out as
   the standard bitmap */
static void decoder(void)
{
	for (;;) {
		unsigned long t0 = tos_ms(), t1;
		PIC *p;

		rpic_std = NULL;
		rpic_bytes = 0;
		{
			/* a scan, samples, a JPEG TJpgDec or the DSP takes: a row at a
			   time into the window's bitmap, shown from the top down as the
			   rows come (never the whole picture in memory); the rest
			   whole, then dithered */
			int how;

			{
				/* its own size, for its click to enlarge (textwin.c):
				   read here, before the stack's first hand-back */
				POBJ *o = rpic->obj < PICS_PAGE ? pdf_get(doc, rpic->obj) : NULL;

				rpic->sw = o && o->t == PO_DICT ? pd_int(doc, o, "Width", 0) : 0;
				rpic->sh = o && o->t == PO_DICT ? pd_int(doc, o, "Height", 0) : 0;
			}
			how = pics_rows(doc, rpic, rpic_planes, rpic_pal, &rpic_why);

			rpic_rows = how >= 0;
			if (how >= 0) {
				static char a[48];

				rpic_ok = how > 0;
				if (!rpic_ok && abandon)
					rpic_why = PIC_STOPPED;
				snprintf(a, sizeof a, "rows %lu", tos_ms() - t0);
				log_event("picture-ms", a, NULL);
				picture_what();
				pdone = 1;
				coro_switch(&pic_co, &main_co);
				continue;
			}
		}
		pz_end();		/* (made whole: on the main heap, as before) */
		p = pdf_image(doc, rpic->obj, rpic->w, rpic->h, 2L << 20, &rpic_why);
		t1 = tos_ms();
		if (p) {
			static char a[48];

			rpic_std = pics_standard(p, rpic_planes, rpic_pal, rpic->flip, &rpic_bytes);
			if (!rpic_std)
				rpic_why = abandon ? PIC_STOPPED : PIC_MEMORY;
			pic_free(p);
			snprintf(a, sizeof a, "decode %lu dither %lu", t1 - t0, tos_ms() - t1);
			log_event("picture-ms", a, NULL);	/* wall clock: the turns between included */
			picture_what();
		}
		pdone = 1;
		coro_switch(&pic_co, &main_co);
	}
}

/* render.ovl's turns: the decoder's (1 stops the page: the document closes) */
static int draw_turn(void)
{
	return slice_up(NULL);
}

/* pg's rows from y on to row() / planes_row() (y < h), the pens dithered
   by render.ovl eight rows at a time where pal says; the next y, or -1
   stopped. On the decoder's stack */
static long put_page_rows(const ROVL *o, const ROVL_PAGE *pg, long y, int w, int h,
			  void (*row)(void *u, long y, const unsigned short *px),
			  void (*planes_row)(void *u, long y, const unsigned char *planes), const PIC_PAL *pal, int planes,
			  void *u, unsigned char **pnp, unsigned long *pens_ms)
{
	int i;

	EPAD(EPAD_PR);		/* (the code after it at 2.46's places in a 68030's cache) */
	if (pal && pal->n >= 2 && pal->n <= 256 && planes >= 1 && planes <= 8 && o->size >= (short)sizeof(ROVL) && !*pnp)
		*pnp = malloc((size_t)((w + 15) / 16 * 2) * planes * 8);
	for (i = 0; i < pg->rows && y < h; i++, y++) {
		/* 2 to 256 colours: eight rows at a time dithered by
		   render.ovl into the screen's planes (common's dither as
		   68000 code took 35 s of a page's 39 on Falcon-4, and dotted
		   the white: 248; the pens put into planes a pixel at a
		   time were seconds more) */
		if (*pnp) {
			int k = i % 8;
			unsigned long q = tos_ms();

			if (k == 0 && o->pens(rdoc, (const unsigned char (*)[3])pal->rgb, pal->n, planes, i,
					      pg->rows - i < 8 ? pg->rows - i : 8, *pnp)) {
				free(*pnp);
				*pnp = NULL;
			}
			*pens_ms += tos_ms() - q;
			if (*pnp)
				planes_row(u, y, *pnp + (long)k * ((w + 15) / 16 * 2) * planes);
			else
				row(u, y, pg->px + (long)i * pg->w);
		} else
			row(u, y, pg->px + (long)i * pg->w);
		if ((y & 7) == 7 && slice_up(NULL))
			return -1;
	}
	return y;
}

/* pics_page_rows: page n drawn by render.ovl w wide, its rows to row(),
   on the decoder's stack */
static int page_rows(long n, int w, int h, void (*row)(void *u, long y, const unsigned short *px),
		     void (*planes_row)(void *u, long y, const unsigned char *planes), const PIC_PAL *pal, int planes,
		     void *u, int *why)
{
	unsigned char *pn = NULL;
	unsigned long pens_ms = 0, rows_t0;
	const ROVL *o;
	ROVL_PAGE pg;
	char err[160];
	long y = 0, rn;
	int rc, y0 = 0;

	*why = PIC_DAMAGED;
	EPAD(EPAD_PG);		/* (as EPAD_PR) */
	rdraw_crisp(planes <= 4);
	if (!rdraw_load(draw_turn, err, sizeof err)) {
		log_event("render-ovl", err, NULL);
		*why = PIC_UNSUPPORTED;
		return 0;
	}
	o = rdraw_ovl();
	{
		/* a page with an original of its own (a page EPDF saved from
		   another converted file: its /AERA /Source; decided 29 Nov 2026):
		   drawn from that file's page, render.ovl's document opened anew
		   when it is another file */
		long on = n;
		const char *own = page_own_original(n, &on);

		if (own) {
			if (rdoc && strcmp(rdoc_from, own)) {
				rdraw_turn(NULL);
				o->close(rdoc);
				rdoc = NULL;
			}
			if (!rdoc) {
				long fr = (long)Malloc(-1L);

				rdoc = o->open(own, doc_font_dir, fr / 8, fr * 2 / 3, err, sizeof err);
				if (!rdoc) {
					log_event("render-open", err, NULL);
					*why = abandon ? PIC_STOPPED : PIC_MEMORY;
					return 0;
				}
				snprintf(rdoc_from, sizeof rdoc_from, "%s", own);
				log_event("original-page", own, NULL);
			}
			rn = on;
		} else {
			rn = n;
			if (rdoc && rdoc_from[0]) {
				/* (another page's original open: the document's own again) */
				rdraw_turn(NULL);
				o->close(rdoc);
				rdoc = NULL;
				rdoc_from[0] = '\0';
			}
		}
	}
	if (!rdoc) {
		long fr = (long)Malloc(-1L);

		/* its canvas a page whole where it can (bands read the page again
		   for each: 4 to 15 times slower) */
		/* a converted copy's pages drawn bigger from its original
		   (decided 8 Nov 2026: zoomed in colour), where it is still there;
		   else from the copy itself */
		/* (else from the original pages it keeps: "*PATH", rovl's
		   head.c; decided 29 Nov 2026) */
		static char kept[200];
		const char *from = orig[0] && pf_size(orig) > 0 ? orig : opath;

		if (from == opath && doc->prepared && doc->has_original) {
			snprintf(kept, sizeof kept, "*%s", opath);
			from = kept;
		}

		rdoc = o->open(from, doc_font_dir, fr / 8, fr * 2 / 3, err, sizeof err);
		if (!rdoc) {
			log_event("render-open", err, NULL);
			*why = abandon ? PIC_STOPPED : PIC_MEMORY;
			return 0;
		}
	}
	draw_page = n;
	draw_rows = 0;
	if (rpic_v0 >= 8 && rpic_v1 > rpic_v0 && rpic_v1 - rpic_v0 < h && o->size >= (short)sizeof(ROVL) && o->band) {
		/* the window's part first (decided 27 Nov 2026: what is looked at
		   sharp at once, the page read again for the rest): its rows
		   shown as they come, then the page from the top. Where the
		   window starts at the page's top the page itself comes so (its
		   rows shown from the top down as they are made): no band */
		unsigned long t0 = tos_ms();
		long vy;

		draw_y0 = 0;		/* (counted as the page's first part: the bar goes on from it) */
		draw_br = rpic_v1 - rpic_v0;
		rc = o->band(rdoc, rn, w, (int)rpic_v0, (int)(rpic_v1 - rpic_v0), &pg);
		if (rc == -2) {
			draw_page = -1;
			*why = PIC_STOPPED;
			return 0;
		}
		if (rc == 0 && pg.rows > 0) {
			pics_rows_jump(u, pg.y0, 1);
			vy = put_page_rows(o, &pg, pg.y0, w, h, row, planes_row, pal, planes, u, &pn, &pens_ms);
			pics_rows_jump(u, 0, 0);
			if (vy < 0) {
				free(pn);
				draw_page = -1;
				*why = PIC_STOPPED;
				return 0;
			}
			{
				char a[64];

				snprintf(a, sizeof a, "%d-%d in %lu ms", pg.y0, pg.y0 + pg.rows, tos_ms() - t0);
				log_event("page-view-first", a, NULL);
			}
		}
	}
	do {
		unsigned long t0 = tos_ms();

		if (o->size >= (short)sizeof(ROVL) && o->band) {
			/* each band as tall as the memory free now allows: the
			   canvas comes from EPDF's heap, whose room counts too (on a
			   4 MB Falcon in 256 colours TOS's largest block was 4.8 KB
			   as the heap had 241 KB: a canvas of 8 rows fixed when the
			   document opened, each band reading the page again, the
			   first page 24-28 s after the click, 27 Nov 2026); a
			   quarter of the heap's room, the rest the page's pictures' */
			long hr = heap_room() / 4, gr = (long)Malloc(-1L) * 2 / 3, br = (hr > gr ? hr : gr) / ((long)w * 2);

			br &= ~7L;
			if (br < 8)
				br = 8;
			if (br > h)
				br = h;
			draw_y0 = y0;
			draw_br = br;
			draw_rows = 0;
			rc = o->band(rdoc, rn, w, y0, (int)br, &pg);
		} else {
			draw_y0 = y0;
			draw_br = h - y0;
			draw_rows = 0;
			rc = o->page(rdoc, rn, w, y0, &pg);
		}
		if (rc) {
			free(pn);
			draw_page = -1;
			*why = rc == -2 ? PIC_STOPPED : PIC_MEMORY;
			return 0;
		}
		{
			char a[64];

			snprintf(a, sizeof a, "%ld ms %d rows from %d glyphs %ld images %ld", tos_ms() - t0, pg.rows, y0,
				 pg.glyphs, pg.images);
			log_event("page-drawn", a, NULL);
		}
		if (pg.images_missed > 0 && pg.images_missed == pg.images && pg.glyphs == 0) {
			/* nothing on it drawn: a page that is one picture (a
			   converted copy's) without the memory for it, white */
			free(pn);
			draw_page = -1;
			*why = PIC_MEMORY;
			return 0;
		}
		draw_rows = 1;
		rows_t0 = tos_ms();
		y = put_page_rows(o, &pg, y, w, h, row, planes_row, pal, planes, u, &pn, &pens_ms);
		if (y < 0) {
			free(pn);
			draw_page = -1;
			*why = PIC_STOPPED;
			return 0;
		}
		{
			char a[64];

			snprintf(a, sizeof a, "%lu ms, pens %lu", tos_ms() - rows_t0, pens_ms);
			log_event("page-shown", a, NULL);
		}
		y0 += pg.rows;
	} while (pg.rows > 0 && y0 < pg.h && y < h);
	if (y < h) {
		/* (the page a row shorter than its line said: white) */
		unsigned short *wr = malloc((size_t)w * 2);

		if (wr) {
			memset(wr, 0xFF, (size_t)w * 2);
			while (y < h)
				row(u, y++, wr);
			free(wr);
		}
	}
	free(pn);
	draw_page = -1;
	return 1;
}

/* a page being drawn, not shown any more (View > Pages off): stopped, its
   slot let go */
static void page_pic_stop(void)
{
	if (!rpic || rpic->obj < PICS_PAGE)
		return;
	abandon = 1;
	while (!pdone) {
		running = &pic_co;
		pz_in();
		coro_switch(&main_co, &pic_co);
		pz_out();
		running = NULL;
		pics_band();
	}
	free(rpic_std);
	rpic_std = NULL;
	pics_release(rpic);
	pz_end();
	rpic = NULL;
	abandon = 0;
	log_event("picture", "page-stopped", NULL);
}

/* a page being drawn that isn't obj at w x h stopped at once, its slot let
   go: a zoom wants its own page now (decided 9 Nov 2026); it is drawn again when it is
   wanted again */
void doc_pic_stop_page_unless(long obj, int w, int h)
{
	if (rpic && rpic->obj >= PICS_PAGE && !(rpic->obj == obj && rpic->w == w && rpic->h == h))
		page_pic_stop();
}

int doc_pic_drawing(void)
{
	return rpic && rpic->obj >= PICS_PAGE;
}

/* the page and the picture under way given up (their memory freed as
   they unwind) */
static void stop_reading(void)
{
	abandon = 1;
	if (rpage >= 0) {
		while (!rdone) {
			running = &read_co;
			coro_switch(&main_co, &read_co);
			running = NULL;
		}
		ptext_free(rt);
		rpage = -1;
	}
	if (rpic) {
		while (!pdone) {
			running = &pic_co;
			pz_in();
			coro_switch(&main_co, &pic_co);
			pz_out();
			running = NULL;
			pics_band();		/* (a band waiting is let go on) */
		}
		free(rpic_std);
		if (rpic_rows)
			pics_made(rpic, 0, PIC_STOPPED);
		else {
			rpic->state = PICS_FAILED;
			rpic->why = PIC_STOPPED;
		}
		pz_end();
	rpic = NULL;
	}
	abandon = 0;
}

/* A picture's memory on a 68000 (no render.ovl, no DSP): a heap zone of
   its own (common's heap_zone, the hub's for EPDF, 18 Nov 2026), sized at
   its start from pdf_image_rows_need with a margin, or refused then: a
   picture too big for what is left fails at once, where it was worked on
   for 11 s and then refused (big.py, ST-1, novel-boymechanic's scan), and
   the text reading, on the main heap, isn't refused meanwhile. The
   picture's slices run with it (pz_in, pz_out); what outlives the
   picture, the reader's blocks (pdf_main_heap) and the bitmap shown
   (pics.c's bm_alloc), comes from the main heap all the same. Its peak is
   logged at its end ("picture-zone OBJ SIZE peak PEAK"), for the estimate */
static HEAP_ZONE *pzone EPDOC;
static EPDOC long pzone_size, pzone_obj;
static EPDOC int pzone_on, pzone_main;

/* the main heap for a block that outlives the picture, (1) before, (0) after */
void doc_heap_main(int on)
{
	if (!pzone_on)
		return;
	if (on) {
		if (pzone_main++ == 0)
			heap_zone_use(NULL);
	} else if (pzone_main > 0 && --pzone_main == 0)
		heap_zone_use(pzone);
}

static void pz_in(void)
{
	if (pzone && !pzone_on) {
		heap_zone_use(pzone);
		pzone_on = 1;
		pzone_main = 0;
	}
}

static void pz_out(void)
{
	if (pzone_on) {
		if (!pzone_main)
			heap_zone_use(NULL);
		pzone_on = 0;
		pzone_main = 0;
	}
}

/* the zone given back (everything in it freed by then: the picture's
   work is over), its peak logged */
static void pz_end(void)
{
	long peak;
	char a[64];

	if (!pzone)
		return;
	pz_out();
	heap_zone_use(pzone);
	peak = heap_peak;
	heap_zone_use(NULL);
	heap_zone_end(pzone);
	pzone = NULL;
	snprintf(a, sizeof a, "%ld %ld peak %ld", pzone_obj, pzone_size, peak);
	log_event("picture-zone", a, NULL);
}

/* need bytes in at most four of the heap's blocks, the largest first:
   taken and given back at once (a picture's start) */
static int fits_in_pieces(long need)
{
	void *p[4];
	int n = 0, ok;

	while (need > 0 && n < 4) {
		long k = heap_room();

		if (k > need)
			k = need;
		if (k < 4096 || !(p[n] = malloc((size_t)k)))
			break;
		n++;
		need -= k;
	}
	ok = need <= 0;
	while (n > 0)
		free(p[--n]);
	return ok;
}

/* e's memory at its start: 1 to go on (in a zone, or on the main heap),
   0 refused (it fails now) */
static int pz_begin(PICE *e)
{
	static int warm;
	long need, room;
	char a[64];

	if (rdraw_machine() || e->obj >= PICS_PAGE)
		return 1;
	need = pdf_image_rows_need(doc, e->obj, e->w, e->h);
	if (need <= 0)
		return 1;		/* (JBIG2, JPX: no estimate, the main heap as before) */
	if (!warm) {
		/* inflate's fixed tables, kept for good once made: made now, on
		   the main heap, not in the first picture's zone (a fixed block,
		   empty, the last) */
		static const unsigned char fixed[2] = { 0x03, 0x00 };
		SBUF b;

		sb_init(&b);
		inflate_raw(fixed, 2, &b, 16);
		sb_free(&b);
		warm = 1;
	}
	if (planes > 1)
		/* (a colour screen's: the dither's three rows of errors, the band
		   of planes, 3 or 4 pens' own table: pic.c, pics.c) */
		need += (long)(e->w + 2) * 12 + (long)e->w * 2 * planes + (planes == 2 ? 12288L : 0);
	need += need / 16 + 2048;	/* (a margin: the peaks logged say how much) */
	pzone_size = need;
	pzone_obj = e->obj;
	/* the hub's bands (18 Nov 2026): under the estimate, refused now (after
	   what the store can give back); up to twice it, a zone of its own, so
	   the reading isn't refused while it decodes; more room than that, the
	   main heap as in 2.38 (a zone there would only cut the reading's room:
	   scan-gfabasic on ST-1 read 19 pages with zones against 55) */
	room = heap_room();
	if (room < need && give_back("picture", e->obj))
		room = heap_room();
	snprintf(a, sizeof a, "%ld %ld room %ld", e->obj, need, room);
	if (room >= 2 * need) {
		log_event("picture-zone-main", a, NULL);
		return 1;
	}
	if (room >= need && (pzone = heap_zone(need)) != NULL) {
		log_event("picture-zone-begin", a, NULL);
		return 1;
	}
	if (fits_in_pieces(need)) {
		/* heap_room() is the largest block, and a picture's memory is
		   several (a Flate picture's biggest is inflate's 64 KB): it fits
		   in the free ones as they are, on the main heap as in 2.38
		   (novel-boymechanic's page 10 on ST-1, its largest block 65,804
		   for 84,611) */
		log_event("picture-zone-main", a, "pieces");
		return 1;
	}
	log_event("picture-zone-refused", a, NULL);
	return 0;
}

/* a picture the window wants: its decoding begun */
int doc_pic_start(void)
{
	PICE *e;

	if (!doc || rpic || pics_held || pics_paused || !doc_view_resting() || !(e = pics_next()))
		return 0;
	{
		/* its stack: 12 KB, 64 KB once pages are drawn (render.ovl's);
		   between pictures the decoder waits at its loop's top, so it
		   starts again on a bigger one */
		/* (any document whose pages render.ovl draws: a converted
		   copy's zoomed page too, since 1.10. That one ran on the
		   pictures' 12 KB and overran it: a big converted copy, a page
		   clicked in View > Pages, 4 bombs past the stack's top, 8 Nov) */
		long need = drawn || (e->obj >= PICS_PAGE) || doc_page_drawable() ? DRAW_STACK : PIC_STACK;

		if (pic_stack && pic_stack_size < need) {
			free(pic_stack);
			pic_stack = NULL;
			pic_started = 0;
		}
		if (!pic_stack) {
			if (!(pic_stack = malloc(need))) {
				e->state = PICS_FAILED;
				e->why = PIC_MEMORY;
				return 0;
			}
			pic_stack_size = need;
		}
	}
	if (!pic_started) {
		coro_start(&pic_co, pic_stack, pic_stack_size, decoder);
		pic_started = 1;
	}
	rpic_pal = pages4 && e->obj >= PICS_PAGE ? pics_palette16() : pics_palette();
	if (!rpic_pal && planes <= 8) {
		e->state = PICS_FAILED;		/* no memory for the palette's table */
		e->why = PIC_MEMORY;
		return 0;
	}
	if (!pz_begin(e)) {
		pics_made(e, 0, PIC_MEMORY);	/* (at once: logged as refused, or let go if ahead) */
		return 0;
	}
	rpic = e;
	note_start(e);
	EPAD(EPAD_DS);
	rpic_planes = pages4 && e->obj >= PICS_PAGE ? 4 : planes;
	rpic_shown = 0;
	rpic_vshown = 0;
	rpic_v0 = rpic_v1 = 0;
	if (e->obj >= PICS_PAGE && doc_view_rows && !doc_view_rows(e->obj, e->w, e->h, &rpic_v0, &rpic_v1))
		rpic_v0 = rpic_v1 = 0;
	rpic_rows = 0;
	pdone = 0;
	pic_poll = pic_turn;
	pics_wait = band_wait;
	pics_page_rows = page_rows;
	return 1;
}

/* the picture on for ms milliseconds: 1 when it is done (the window's
   bitmap made, or failed), its object in *obj */
/* the background stacks' deepest use so far, in crash.log's "last status"
   (the hub, 8 Nov 2026: a crash near a stack's end shows itself there);
   asked after a picture on a 68020 or better (a scan of the stack's unused
   part, a few ms there), only when it is deeper than before */
static void stacks_note(void)
{
	static long rmax, pmax;
	long r = read_started ? coro_used(read_stack, READ_STACK) : 0;
	long p = pic_started ? coro_used(pic_stack, pic_stack_size) : 0;
	char a[80];

	if (r <= rmax && p <= pmax)
		return;
	if (r > rmax)
		rmax = r;
	if (p > pmax)
		pmax = p;
	snprintf(a, sizeof a, "stacks: reading %ld of %ld, pictures %ld of %ld", rmax, READ_STACK, pmax,
		 pic_stack_size);
	crash_note(a);
	log_event("stacks", a, NULL);
}

int doc_pic_slice(unsigned long ms, long *obj)
{
	int g;

	if (!rpic)
		return 0;
	slice_end = tos_ms() + ms;
	{
		unsigned long t0 = tos_ms();

		pic_last = t0;
		running = &pic_co;
		pz_in();
		coro_switch(&main_co, &pic_co);
		pz_out();
		running = NULL;		/* back on the main stack: slice_up hands nothing back */
		pic_in_ms += tos_ms() - t0;	/* (the rigs' picture-what: its own turns' time) */
		pic_slices++;
	}
	pics_band();			/* a band of colour rows to the screen's format */
	if (!pdone)
		return 0;
	if ((rpic_rows ? !rpic_ok : !rpic_std) && rpic_why == PIC_MEMORY && retried_obj != rpic->obj && (g = give_back("picture", rpic->obj))) {
		if (g == 1)
			retried_obj = rpic->obj;
		if (rpic_rows)
			pics_made(rpic, 0, PIC_STOPPED);	/* its rows so far let go */
		rpic->state = PICS_DECODING;
		rpic_shown = 0;
		rpic_vshown = 0;
		pdone = 0;		/* the decoder starts it again in the next slice */
		if (pzone) {
			/* its zone was too small: a new one, half as big again, or
			   it fails now (the estimate's miss is in the log) */
			long size = pzone_size;

			pz_end();
			pzone_size = size + size / 2;
			if ((pzone = heap_zone(pzone_size)) == NULL) {
				rpic->state = PICS_FAILED;
				pdone = 1;
				rpic_ok = 0;
				rpic_std = NULL;
				rpic_why = PIC_MEMORY;
				goto done;
			}
		}
		return 0;
	}
done:
	*obj = rpic->obj;
	if (rdraw_machine())
		stacks_note();
	if (rpic_rows)
		pics_made(rpic, rpic_ok, rpic_why);
	else
		pics_done(rpic, rpic_std, rpic_bytes, rpic_why);
	pz_end();
	rpic = NULL;
	return 1;
}

/* the picture being made: rows made since the window was last told, from
   *from to *to (its object *obj); 0 none */
int doc_pic_rows(long *obj, long *from, long *to)
{
	EPAD(EPAD_RW);		/* (as EPAD_PR) */
	if (rpic && rpic->vb1 > rpic->vb0 && rpic->vb1 > rpic_vshown) {
		/* (the window's part, made first) */
		*obj = rpic->obj;
		*from = rpic_vshown > rpic->vb0 ? rpic_vshown : rpic->vb0;
		*to = rpic->vb1;
		rpic_vshown = rpic->vb1;
		return 1;
	}
	if (!rpic || rpic->ready <= rpic_shown)
		return 0;
	*obj = rpic->obj;
	*from = rpic_shown;
	*to = rpic->ready;
	rpic_shown = rpic->ready;
	return 1;
}

int doc_pic_busy(void)
{
	return rpic != NULL;
}

/* 1 when the picture being made, or else every one waiting, is one ahead
   of the view (none the window shows): it waits for the pages still to be
   read (the hub, 17 Nov 2026: the text first, pictures in view next, the
   rest after; a picture ahead took half the turns of a book's reading) */
int doc_pic_ahead_only(void)
{
	return rpic ? rpic->ahead : !pics_shown_waiting();
}

/* the picture being made stopped within a turn, its slot let go: made
   again when it is wanted again */
static void pic_give_way(const char *ev)
{
	abandon = 1;
	while (!pdone) {
		running = &pic_co;
		pz_in();
		coro_switch(&main_co, &pic_co);
		pz_out();
		running = NULL;
		pics_band();		/* (a band waiting is let go on) */
	}
	free(rpic_std);
	rpic_std = NULL;
	pics_release(rpic);
	pz_end();
	rpic = NULL;
	abandon = 0;
	log_event("picture", ev, NULL);
}

/* Esc (the hub, 16 Nov 2026: a JPX picture is 12-61 s on Falcon-4): the
   picture or page being made stopped within a turn, and none begun till
   the view moves; 1 when there was one */

int doc_pic_hold(void)
{
	if (!rpic)
		return 0;
	if (rpic->obj >= PICS_PAGE)
		page_pic_stop();
	else
		pic_give_way("held");
	pics_held = 1;
	return 1;
}

/* File > Print... (prjob.c): the picture or page being made stopped
   (render.ovl may not be in the middle of a page of this document while
   the job draws its own), none begun till it ends */
void doc_pics_pause(int on)
{
	if (on && rpic) {
		if (rpic->obj >= PICS_PAGE)
			page_pic_stop();
		else
			pic_give_way("print");
	}
	pics_paused = on;
}

/* File > Print... on a short machine (a 4 MB Falcon under NVDI keeps about
   10 KB once the printer's driver holds its page): the decoded pictures
   (made again when shown) and the store's spare blocks back to the heap
   render.ovl draws the printed page from */
void doc_print_room(void)
{
	long b;
	char a[24];

	pics_forget();
	b = doc ? ts_shrink(&store, STORE_KEEP) : 0;
	if (b > 0)
		cache_kb = store.budget / 1024;
	snprintf(a, sizeof a, "%ld", b);
	log_event("memory-back", "print", a);
}

/* the picture being made is one ahead of the view and one shown waits:
   the one ahead stopped, its slot let go (made again later, if room) */
void doc_pic_drop_ahead(void)
{
	/* one ahead of the view gives way to one it shows; one the window
	   shows but not on the page in focus gives way to that page's (decided
	   8 Nov 2026: the page in focus first) */
	if (!rpic || !((rpic->ahead && pics_shown_waiting()) ||
		       (!rpic->ahead && pics_focus >= 0 && rpic->page != pics_focus && pics_focus_busy())))
		return;
	pic_give_way("ahead-stopped");
}

/* the progress row's (decided 2 Nov 2026) */
long doc_reading(int *prog)
{
	if (!doc || done >= npages)
		return -1;
	*prog = rpage >= 0 && !rdone ? doc->page_prog : 0;
	if (*prog > 990)
		*prog = 990;			/* its content read, the page still being put together */
	return rpage >= 0 ? rpage : next;
}

/* page picture obj (PICS_PAGE + n) being drawn: how far, in thousandths,
   or -1 when it isn't the one being drawn */
int doc_pic_permille(long obj)
{
	long page, made, of;

	if (!rpic || rpic->obj != obj || !doc_pic_progress(&page, &made, &of) || of <= 0)
		return -1;
	return (int)(made * 1000 / of);
}

int doc_pic_progress(long *page, long *made, long *of)
{
	if (!rpic || rpic->ahead)
		return 0;		/* (one ahead of the view is made quietly) */
	*page = rpic->page;
	*made = rpic->made;
	*of = rpic->h;			/* (made whole, by the DSP or as a standard bitmap: 0 until done) */
	if (rpic->obj < PICS_PAGE && pdfimg_work_of > 0) {
		/* (JPX, JBIG2: their decoders' work first, a JPX picture's whole
		   before a row comes, the hub 16 Nov 2026; the rows the last tenth) */
		*of = 1000;
		*made = pdfimg_work_done * 900 / pdfimg_work_of + (rpic->h > 0 ? rpic->made * 100 / rpic->h : 0);
	}
	if (rpic->obj >= PICS_PAGE) {
		/* a page drawn: its content read, four fifths; its rows shown, the rest */
		const ROVL *o = rdraw_ovl();

		*page = rpic->obj - PICS_PAGE;
		*of = 1000;
		/* the whole page's, band by band (decided 30 Nov 2026: a zoomed
		   page in bands went 75 % to 5 % and on, each band reading the
		   page again): the rows before the band, then the band's own,
		   its reading four fifths and its rows the rest; never back */
		long h = rpic->h > 0 ? rpic->h : 1, cur = draw_rows ? 1000 :
			o && rdoc && o->size >= (short)sizeof(ROVL) ? o->progress(rdoc) * 8 / 10 : 0;
		static long last_obj = -1, last;

		*made = (draw_y0 * 1000 + cur * draw_br) / h;
		if (*made > 1000)
			*made = 1000;
		if (rpic->obj == last_obj && *made < last)
			*made = last;
		last_obj = rpic->obj;
		last = *made;
	}
	return 1;
}

#ifdef EPDF_STACKS
/* a test build's report: how much of each stack has been used */
static void stacks_used(void)
{
	char a[64];

	snprintf(a, sizeof a, "read %ld of %ld, pictures %ld of %ld", read_started ? coro_used(read_stack, READ_STACK) : 0L,
		 READ_STACK, pic_started ? coro_used(pic_stack, PIC_STACK) : 0L, PIC_STACK);
	log_event("stacks", a, NULL);
}
#endif

int doc_is_open(void)
{
	return doc != NULL;
}

/* the open document's path (the one being opened, or open) */
const char *doc_path(void)
{
	return opath;
}

const char *doc_name(void)
{
	return name;
}

/* a converted copy's original (decided 20 Nov 2026: a copy EConvert made was
   zoomed from its own stored page, never sharp): where /Source's /Path says
   (EConvert on this Atari), else by its /Name in the copy's folder's parent
   (EConvert's "Write to" a folder inside the PDFs' own); taken only when
   its size is /Bytes.
   The name the window shows stays the copy's (doc_set_original's is for
   EPDF's own Gateway copies) */
static int original_is(const char *p)
{
	long n;

	if (!p[0] || !strcmp(p, opath))
		return 0;
	n = pf_size(p);
	return n > 0 && n == doc->src_bytes;
}

static void find_original(void)
{
	char d[256], p[256], *b;
	const char *how = NULL;

	if (doc->src_bytes <= 0)
		return;
	if (original_is(doc->src_path)) {
		snprintf(orig, sizeof orig, "%s", doc->src_path);
		how = "path";
	} else if (doc->src_name[0] && !strchr(doc->src_name, '\\') && !strchr(doc->src_name, ':')) {
		snprintf(d, sizeof d, "%s", opath);
		if ((b = strrchr(d, '\\')) != NULL) {
			*b = '\0';
			if ((b = strrchr(d, '\\')) != NULL) {
				b[1] = '\0';	/* (the parent, with its backslash) */
				snprintf(p, sizeof p, "%s%s", d, doc->src_name);
				if (original_is(p)) {
					snprintf(orig, sizeof orig, "%s", p);
					how = "parent";
				}
			}
		}
	}
	log_event("original", how ? how : doc->has_original ? "kept" : "none", how ? orig : doc->src_name);
}

void doc_set_original(const char *path)
{
	const char *base = strrchr(path, '\\');

	strncpy(orig, path, sizeof orig - 1);
	orig[sizeof orig - 1] = '\0';
	strncpy(name, base ? base + 1 : path, sizeof name - 1);
	name[sizeof name - 1] = '\0';
}

/* the document's /Info /Title in the Atari's set, for Save as... into the
   Library to propose (decided 2 Dec 2026): the characters the Library
   refuses and the controls left out, spaces made single; "" when it has
   none or the reader is busy with it */
void doc_title(char *out, int n)
{
	POBJ *info, *t;
	const unsigned char *p;
	long i, k = 0, len;

	out[0] = 0;
	if (!doc || !doc->trailer || doc_opening())
		return;
	info = pd_get(doc, doc->trailer, "Info");
	t = info && info->t == PO_DICT ? pd_get(doc, info, "Title") : NULL;
	if (!t || t->t != PO_STR)
		return;
	p = (const unsigned char *)t->u.p;
	len = t->a;
	for (i = len >= 2 && p[0] == 0xFE && p[1] == 0xFF ? 2 : 0; i < len && k < n - 1;) {
		unsigned long u;
		char a[4];

		if (len >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
			if (i + 1 >= len)
				break;
			u = (unsigned long)p[i] << 8 | p[i + 1];
			i += 2;
		} else
			u = p[i++];
		if (u < 0x20 || strchr("\\/:*?\"<>|", (int)(u < 0x80 ? u : 1)) || uni_to_atari(u, a) != 1)
			u = ' ';
		else
			u = (unsigned char)a[0];
		if (u == ' ' && (!k || out[k - 1] == ' '))
			continue;
		out[k++] = (char)u;
	}
	while (k && out[k - 1] == ' ')
		k--;
	out[k] = 0;
}

const char *doc_original(void)
{
	return orig[0] ? orig : opath;
}

long doc_pages(void)
{
	return npages;
}

long doc_read(void)
{
	return done;
}

DOCVIEW *doc_view(void)
{
	return doc ? &view : NULL;
}

/* an open under way given up: the reader stops at its next piece */
static void stop_opening(void)
{
	if (!opening)
		return;
	abandon = 1;
	while (!rdone) {
		running = &read_co;
		coro_switch(&main_co, &read_co);
		running = NULL;
	}
	abandon = 0;
	rdone = 0;
	opening = 0;
	pdf_close(odoc);
	free(odoc);
	odoc = NULL;
	name[0] = '\0';
}

int doc_opening(void)
{
	return opening;
}

void doc_close(void)
{
	epdoc_set_path(epdoc_current(), "");
	EPAD(EPAD_CL);		/* (as EPAD_PR) */
	stop_opening();
	strip_forget();			/* (the next document's strip from its first page) */
	if (!doc)
		return;
	stop_reading();
#ifdef EPDF_STACKS
	stacks_used();
#endif
	dv_free(&view);
	doc_tr_forget();
	ts_close(&store);
	if (pstore_open)
		ts_close(&pstore);
	pstore_open = pages_mode = pages_have = 0;
	if (rdoc) {
		rdraw_turn(NULL);	/* (no turns here: the last set may be a job's that has ended) */
		rdraw_ovl()->close(rdoc);
	}
	rdoc = NULL;
	rdoc_from[0] = '\0';
	if (doc && --docs_open < 0)
		docs_open = 0;
	if (!docs_open) {		/* (another document's pages still use it: epdoc.h) */
		rdraw_unload();		/* (its 676 KB back for the next document's text) */
		rdraw_unreserve();
	}
	pages4 = 0;
	pics_forget();			/* (its pictures are this document's: epdoc.h) */
	pics_copy_free();
	if (!docs_open)
		epovl_spare();		/* (after its pictures: a decoder of theirs holds epdfpic.ovl) */
	drawn = 0;
	free(pdbl);
	pdbl = NULL;
	free(thumbs);
	thumbs = NULL;
	free(firsts);
	firsts = NULL;
	free(mks);
	mks = NULL;
	mks_n = mks_cap = 0;
	free(rmk);
	rmk = NULL;
	rmk_n = 0;
	pdf_close(doc);
	free(doc);
	doc = NULL;
	npages = done = next = 0;
	name[0] = '\0';
	heap_trim();			/* the document's blocks back to TOS */
	heap_grain = 64L * 1024;	/* small again with no document (epdf.c) */
}

int doc_open(const char *path, int cols, int lines_mode, const char *cache)
{
	const char *base;

	doc_close();
	pdf_main_heap = doc_heap_main;	/* (the reader's blocks never in a picture's zone) */
	if (rdraw_reserve()) {		/* render.ovl's room before the heap's blocks (rdraw.c) */
		char a[24];

		snprintf(a, sizeof a, "%ld", rdraw_reserved());
		log_event("ovl-reserve", a, "");
		/* and its pages drawn in 16 colours on a 256-colour screen
		   (decided 30 Nov 2026): where render.ovl's room had to be set
		   aside, a page's bitmap at 8 planes (453 KB at 592 wide) didn't
		   fit beside the reading's heap and render.ovl's work (2.50 on a
		   4 MB Falcon under NVDI: drawn.py); at 4 planes it is half */
		pages4 = planes == 8;
		if (pages4)
			log_event("pages-planes", "4", NULL);
	}
	{
		/* a document's heap as the libc's has always been: a first block
		   of a quarter of what is free (taken and given back to the heap
		   here), then doubling. 64 KB steps, and the libc's later blocks
		   alone, left a document's memory in pieces: memory refused on
		   ST-1 in up to six of the corpus's documents, none before */
		long q = ((long)Malloc(-1L) / 4) & ~1L;
		void *p;

		heap_grain = q;
		p = q > 1024 ? malloc((size_t)(q - 1024)) : NULL;
		free(p);
		heap_grain = 0;
	}
	if ((!read_stack && !(read_stack = malloc(READ_STACK))) || (!rt && !(rt = calloc(1, sizeof *rt))) ||
	    !(odoc = malloc(sizeof *odoc)))
		return -1;
	if (!read_started) {
		coro_start(&read_co, read_stack, READ_STACK, reader);
		read_started = 1;
	}
	strncpy(opath, path, sizeof opath - 1);
	opath[sizeof opath - 1] = '\0';
	/* its path known from the open's start, not its end: a window behind
	   opening the Gateway's copy gate2.pdf while the front's next copy
	   came lost it to gw_forget, which keeps only the copies open in a
	   window ("cannot open the file" with several files opened at once,
	   9 Dec 2026; tests/hatari/gateway.py's GW_MULTI) */
	epdoc_set_path(epdoc_current(), opath);
	orig[0] = '\0';
	strncpy(ocache, cache ? cache : "", sizeof ocache - 1);
	ocache[sizeof ocache - 1] = '\0';
	ocols = cols;
	olines = lines_mode;
	base = strrchr(path, '\\');
	strncpy(name, base ? base + 1 : path, sizeof name - 1);
	name[sizeof name - 1] = '\0';
	opening = 1;
	rdone = 0;
	log_event("opening", name, NULL);
	return 0;
}

/* the reader has opened odoc (or not): the store and the view made, and
   it is the document */
static long open_done(void)
{
	long free_mem, budget;

	opening = 0;
	rdone = 0;
	if (!open_ok) {
		log_event("open-failed", opath, odoc->err);
		epdoc_set_path(epdoc_current(), "");	/* (none open: a copy of the Gateway's may go) */
		open_why = odoc->encrypted == 2 ? DOC_WHY_PASSWORD : odoc->encrypted == 3 ? DOC_WHY_CRYPT : 0;
		pdf_close(odoc);
		free(odoc);
		odoc = NULL;
		name[0] = '\0';
		return DOC_FAILED;
	}
	/* a quarter of the memory free keeps text, at most 256 KB; the rest
	   goes to the cache file */
	free_mem = (long)Malloc(-1L);
	budget = free_mem / 4;
	if (budget > 256L * 1024)
		budget = 256L * 1024;
	if (budget < 16L * 1024)
		budget = 16L * 1024;
	if (ts_open(&store, onpages, budget, ocache) != 0 || dv_init(&view, &store, onpages, ocols, olines) != 0) {
		ts_close(&store);
		pdf_close(odoc);
		free(odoc);
		odoc = NULL;
		name[0] = '\0';
		return DOC_FAILED;
	}
	doc = odoc;
	docs_open++;
	epdoc_set_path(epdoc_current(), opath);	/* (any document's, for the copies: epdoc.h) */
	odoc = NULL;
	npages = onpages;
	if (doc->prepared && !orig[0] && rdraw_machine())
		find_original();
	/* any other PDF drawn as printed where render.ovl can be (stage 2) */
	drawn = !doc->prepared && rdraw_machine() && pf_size(rdraw_path) > 0;
	if (!doc->prepared && rdraw_machine())
		log_event("pages-drawn", drawn ? "1" : "0", rdraw_path);
	pstore_open = (doc->prepared || drawn) && ts_open(&pstore, onpages, 32L * 1024, "") == 0;
	cache_kb = budget / 1024;
	retried_page = retried_obj = -1;
	next = done = 0;
	{
		char n[16];

		snprintf(n, sizeof n, "%ld", npages);
		log_event("opened", name, n);
	}
	return DOC_OPENED;
}

int doc_pending(void)
{
	return opening || (doc && (done < npages || tr_reread > 0 || (tr_open && u_page >= 0)));
}

void doc_want(long page)
{
	if (page >= 0 && page < npages)
		next = page;
}

/* the reading on for ms milliseconds: the page it finished then, or -1
   (it goes on in the next slice) */
long doc_slice(unsigned long ms)
{
	long i, n = -1, len = 0;
	char *a;
	int rt_failed, was_read, g;

	if (!doc_pending())
		return -1;
	if (opening) {
		slice_end = tos_ms() + ms;
		running = &read_co;
		coro_switch(&main_co, &read_co);
		running = NULL;
		return rdone ? open_done() : -1;
	}
	if (rpage < 0 && tr_open && u_page >= 0 && u_page < npages) {
		rpage = u_page;		/* (read again for its own words: doc_page_source) */
		rdone = 0;
	}
	if (rpage < 0) {
		/* the next page not yet read, from `next` on and round */
		for (i = 0; i < npages; i++) {
			n = (next + i) % npages;
			if (!ts_have(&store, n) || (tr_reread > 0 && trst[n] == TR_NONE))
				break;
		}
		if (i == npages) {
			tr_reread = 0;
			return -1;
		}
		rpage = n;
		rdone = 0;
	}
	slice_end = tos_ms() + ms;
	running = &read_co;
	coro_switch(&main_co, &read_co);
	running = NULL;
	if (!rdone)
		return -1;
	n = rpage;
	if (rt->failed && doc->st.oom != rpage_oom && retried_page != n && (g = give_back("page", -1))) {
		if (g == 1)
			retried_page = n;
		ptext_free(rt);
		rdone = 0;		/* the reader reads it again in the next slice */
		return -1;
	}
	rpage = -1;
	rt_failed = rt->failed;
	if (doc->prepared) {
		/* (in the Atari's set already, soft breaks as CR) */
		len = rt->text.len;
		a = len > 0 ? malloc((size_t)len) : NULL;
		if (a)
			memcpy(a, rt->text.s, (size_t)len);
		else
			len = 0;
		pages_note(n, &rprep);
		{
			MKSPAN sp[PAGE_MARKS];
			int k, j = 0;

			for (k = 0; k < rmk_n && a; k++)
				if (rmk[3 * k] + rmk[3 * k + 1] <= len) {
					sp[j].off = rmk[3 * k];
					sp[j].len = rmk[3 * k + 1];
					sp[j++].rgb = (unsigned short)rmk[3 * k + 2];
				}
			if (j)
				marks_put(n, sp, j);
			else if (mks_n)
				marks_put(n, NULL, 0);	/* (none now) */
			rmk_n = 0;
		}
		if (a && ruse.len > 0)
			usrc_note(n, ruse.s, ruse.len, a, len);
		else if (n == u_page)
			u_page = -1;
		sb_free(&ruse);
	} else {
		if (drawn)
			pages_drawn_note(n);
		/* the soft break as CR in the store: the conversion keeps CR, LF and Tab only */
		for (i = 0; i < rt->text.len; i++)
			if (rt->text.s[i] == '\v')
				rt->text.s[i] = '\r';
		{
			MKSPAN sp[PAGE_MARKS];
			int k = 0;

			a = rt->text.s && rt->text.len > 0 ?
				mk_to_atari(rt->text.s, rt->text.len, &len, sp, PAGE_MARKS, &k) : NULL;
			if (k)
				marks_put(n, sp, k);
			else if (mks_n)
				marks_put(n, NULL, 0);	/* (none now) */
			if (a && mk_any(rt->text.s, rt->text.len))
				rt->text.len = mk_strip(rt->text.s, rt->text.len);
		}
		if (a)
			usrc_note(n, rt->text.s, rt->text.len, a, len);
		else if (n == u_page)
			u_page = -1;
	}
	was_read = ts_have(&store, n);	/* (read again for its /Translation: counted once) */
	if (ts_put(&store, n, a ? a : "", a ? len : 0) != 0) {
		/* no room for it: shown as empty, not read again */
		ts_put(&store, n, "", 0);
		log_event("page-lost", NULL, NULL);
	} else
		ts_set_pics(&store, n, doc->prepared ? a && tv_find(a, len, 0x7F) >= 0 : rt->piclines > 0);
	note_strip(n, a, len);
	free(a);
	if (tr_from_file()) {
		/* a page the Gateway translated with the conversion: kept as it came */
		if (rprep.same)
			doc_tr_put(n, TR_SAME, NULL, 0, "");
		else if (rtrans_ok && rtrans.len > 0)
			doc_tr_put(n, TR_DONE, rtrans.s, rtrans.len, rprep.from);
		else
			doc_tr_put(n, TR_NOTHING, NULL, 0, "");
		if (tr_reread > 0)
			tr_reread--;
		rtrans_ok = 0;
		sb_free(&rtrans);
	}
	ptext_free(rt);
	pdf_inflate_again(doc);	/* (the page stored: between pages only, pdf.h) */
	if (!was_read)
		done++;
#ifdef EPDF_STACKS
	if (done % 25 == 0)
		stacks_used();
#endif
	next = n + 1 < npages ? n + 1 : 0;
	dv_page_ready(&view, n);
	{
		/* "page N LEN": the rigs count them; the reader's peak for the
		   page, the heap's size and the allocations refused (oom) with it */
		char p[16], l[96];

		snprintf(p, sizeof p, "%ld", n + 1);
		snprintf(l, sizeof l, "%ld peak %ld heap %ld oom %ld%s missed %ld", len, doc->st.mem_peak / 1024,
			 (heap_st + heap_tt) / 1024, doc->st.oom - rpage_oom, rt_failed ? " failed" : "",
			 doc->st.img_missed - rpage_missed);
		log_event("page", p, l);
	}
	return n;
}

/* page n's runs in place of those it had */
static void marks_put(long n, const MKSPAN *sp, int k)
{
	long i = 0, j, e;

	while (i < mks_n && mks[i].page < n)
		i++;
	for (e = i; e < mks_n && mks[e].page == n; e++)
		;
	if (e - i != k) {
		if (mks_n - (e - i) + k > mks_cap) {
			long cap = mks_cap ? mks_cap * 2 : 64;
			DMARK *m;

			while (cap < mks_n - (e - i) + k)
				cap *= 2;
			if (!(m = realloc(mks, (size_t)cap * sizeof *m)))
				return;		/* (shown without them: nothing lost) */
			mks = m;
			mks_cap = cap;
		}
		memmove(mks + i + k, mks + e, (size_t)(mks_n - e) * sizeof *mks);
		mks_n += k - (e - i);
	}
	for (j = 0; j < k; j++) {
		mks[i + j].page = n;
		mks[i + j].off = sp[j].off;
		mks[i + j].len = sp[j].len;
		mks[i + j].rgb = sp[j].rgb;
	}
}

/* page n's highlights (in order), *k of them; NULL none */
const DMARK *doc_page_marks(long n, int *k)
{
	long lo = 0, hi = mks_n, e;

	*k = 0;
	if (!mks_n || (tr_mode && tr_open))
		return NULL;		/* (a translation's text isn't the page's) */
	while (lo < hi) {
		long m = (lo + hi) / 2;

		if (mks[m].page < n)
			lo = m + 1;
		else
			hi = m;
	}
	for (e = lo; e < mks_n && mks[e].page == n; e++)
		;
	*k = (int)(e - lo);
	return *k ? mks + lo : NULL;
}

/* page n's text as it is stored (soft breaks as CR), or NULL when it
   isn't read yet; valid until the store is next used */
const char *doc_page_text(long n, long *len)
{
	return doc ? ts_get(&store, n, len) : NULL;
}

/* page n's text's length as stored, without reading it; -1 when not read */
long doc_page_len(long n)
{
	TSTORE *t = view.ts ? view.ts : &store;
	long len;

	if (!doc || !ts_have(t, n))
		return -1;
	if (t != &store && t->pg && t->pg[n].len >= 0)
		return t->pg[n].len;
	(void)len;
	return store.pg[n].len;
}

const char *doc_status(void)
{
	static char s[96];

	if (!doc)
		return "No document";
	if (done < npages)
		snprintf(s, sizeof s, "%s  \xFA  %ld of %ld pages read", name, done, npages);
	else
		snprintf(s, sizeof s, "%s  \xFA  %ld page%s", name, npages, npages == 1 ? "" : "s");
	return s;
}

/* the window scrolled (decided 14 Nov 2026: a page
   only passed over is no work for the machine). A move that follows another
   within 400 ms (a held key, the arrows held, a page key pressed again and
   again) holds the pictures till the view has been still 400 ms; one on its
   own (a jump: the page strip, Find, a key pressed once) draws at once. A
   page being drawn that left the view stops (drawn again when it is wanted
   again) */
static EPDOC unsigned long view_rest_at, view_moved_at;
/* (the bss after them where 2.32 had it, mod 256: 8 bytes and 248) */
static char view_pad[248] __attribute__((used));

void doc_view_moved(void)
{
	unsigned long now = tos_ms();
	long p0, p1;

	EPAD(EPAD_DV);
	(void)*(volatile char *)view_pad;	/* (kept by the link: the pad above) */
	if (view_moved_at && now - view_moved_at < 400)
		view_rest_at = now + 400;
	view_moved_at = now;
	pics_held = 0;			/* (Esc's hold lasts till the view moves) */
	/* (the pages in view only when a shown picture waits or a page is
	   being drawn: the rows' walk cost the last page on Falcon-4 a tick,
	   and the text with no pictures needs none of it) */
	if (!pics_shown_waiting() && !(rpic && !rpic->ahead))
		return;
	win_pages_shown(&p0, &p1);
	pics_unwant_outside(p0, p1);
	if (rpic && !rpic->ahead && (rpic->page < p0 || rpic->page > p1)) {
		/* the page being drawn, or a picture being made, on a page left:
		   stopped within a turn (the hub, 16 Nov 2026: a JPX picture is
		   12-61 s on Falcon-4), made again when it is wanted again */
		if (rpic->obj >= PICS_PAGE)
			page_pic_stop();
		else
			pic_give_way("left");
	}
}

/* the view has rested its 400 ms (or a picture is under way): the
   pictures' turns again; till then the reading has them all */
int doc_view_resting(void)
{
	return rpic || (long)(tos_ms() - view_rest_at) >= 0;
}

/* a page's drawing begun: said for the rigs (passing.py, #96), those drawn
   ahead of the view marked */
static void note_start(const PICE *e)
{
	if (e->obj >= PICS_PAGE) {
		char a[24];

		snprintf(a, sizeof a, "%ld%s", e->page, e->ahead ? " ahead" : "");
		log_event("page-start", a, NULL);
	}
}

/* the name shown for the document (page editing: the edit file open under
   the document's own name; decided 29 Nov 2026) */
void doc_set_name(const char *n)
{
	if (n && n[0]) {
		strncpy(name, n, sizeof name - 1);
		name[sizeof name - 1] = '\0';
	}
}

/* a new document's first values (epdoc.h: the block is zero before); -1
   no memory for its paths */
int doc_doc_init(void)
{
	if (!(dp = calloc(1, sizeof *dp)))
		return -1;
	rpage = -1;
	rthumb = -1;
	draw_page = -1;
	retried_page = -1;
	retried_obj = -1;
	return 0;
}

/* its paths given back (epdoc_free, the document closed) */
void doc_doc_free(void)
{
	free(dp);
	dp = NULL;
}

/* why the last open failed (DOC_WHY_PASSWORD: it needs a password, or
   another than the one given) */
int doc_open_why(void)
{
	return open_why;
}

/* the document open: printing and copying its text allowed (the author's
   restrictions, decided 1 Dec 2026: honoured unless opened with the
   owner's password) */
int doc_may_print(void)
{
	return !doc || pdf_may_print(doc);
}

int doc_may_copy(void)
{
	return !doc || pdf_may_copy(doc);
}

/* the open document is encrypted (a protected PDF): no page editing yet
   (decided 1 Dec 2026: a saved copy would have no password) */
int doc_encrypted(void)
{
	return doc && doc->encrypted;
}
