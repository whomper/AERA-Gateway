/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pics.c - the pictures the text view shows. A picture is decoded on the
 * reading's own stack (doc.c, pdfimg.c), dithered to the screen's colours
 * and laid out as the VDI's standard bitmap there too, a slice at a time;
 * here it becomes the screen's own bitmap in ST RAM (vr_trnfm), and is
 * drawn by rows with vro_cpyfm. A few are kept, the least used let go.
 *
 * The bitmap's pixels are colour registers, not VDI pens: the dither is
 * given each register's colour (vq_color of the pen that uses it, TOS's
 * pen-to-register order). A 16-bit Falcon screen takes RGB 5-6-5 as it is;
 * a card's or an emulator's true colour (15, 16 another way, 24 or 32 bits:
 * NVDI's or fVDI's) has each 5-6-5 row made its form by common's tcpix.c.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "tos.h"
#include "gemui.h"
#include "pic.h"
#include "epdf.h"
#include "pics.h"
#include "pdfimg.h"
#include "docview.h"
#include "rdraw.h"
#include "scrpens.h"
#include "epdoc.h"
#include "tcpix.h"

/* pictures kept decoded: 8, or with room (a TT or Falcon with more than
   the stock memory, decided 10 Nov 2026) 24: the text view's and
   View > Pages' both stay (a refusal of memory still gives them back) */
#define MAXPICS 24
static int npics = 8;

/* each document's own (epdoc.h): its pictures and their bitmaps go with it
   when another document is in front, and are given back when it closes */
static PICE *cache EPDOC;		/* MAXPICS of them, on the heap (pics_doc_init) */
static PIC_PAL *pal;			/* taken at the first picture (not resident) */
static int pal_planes = -1;
static unsigned long tick EPDOC;

/* a true-colour screen's form (planes > 8: vq_scrninfo's, else its
   planes' usual one); NULL where it makes none. A 32-bit screen had
   taken the 16-bit one's way, its pictures dithered with no palette:
   a bus error (a tester's report, 8 Dec 2026) */
static TC_FORM *tcf;
static short tcf_planes;

static const TC_FORM *tc_screen(void)
{
	short info[272];
	int ok;

	if (planes <= 8)
		return NULL;
	if (tcf_planes == planes)
		return tcf;
	if (!tcf && !(tcf = malloc(sizeof *tcf)))
		return NULL;
	memset(info, 0, sizeof info);
	ok = tc_form(tcf, planes, vq_scrninfo(vdi_h, info) ? info : NULL);
	tcf_planes = planes;
	if (!ok) {
		free(tcf);
		tcf = NULL;
	} else
		log_event("screen-form", tc_name(tcf), NULL);
	return tcf;
}

/* a pixel's bits in the screen's own bitmaps (planes; a true-colour
   screen's bytes, 16 where its form is unknown) */
int pics_pixbits(void)
{
	const TC_FORM *f = tc_screen();

	return planes <= 8 ? planes : f ? f->bytes * 8 : 16;
}

/* a row of w true-colour pixels (5-6-5) made the screen's, at o */
static void tc_put(unsigned char *o, const unsigned short *px, long w)
{
	const TC_FORM *f = tc_screen();

	if (!f || f->same)
		memcpy(o, px, (size_t)w * 2);
	else
		tc_row(f, px, o, w);
}

/* softer picture colours (decided 22 Nov 2026, as EWeb's): the dither
   passes on part of each pixel's error (common's pic_pal_soft: 12
   sixteenths on 16 pens or fewer, 8 on more) on a FireBee or a 68040 or
   more; a 68000 and a 68030 (the ST, TT and Falcon) keep the whole, the
   soft rows costing a 68030 about twice the dither's time */
int pics_soft_machine(void)
{
#ifdef __mcoldfire__
	return 1;
#endif
	return get_cookie(0x5F43465FL) != 0	/* _CF_: a FireBee */
	       || get_cookie(0x5F435055L) >= 40;	/* _CPU: a 68040, 68060, 68080 */
}

/* the registers' colours, for the dither */
PIC_PAL *pics_palette(void)
{
	unsigned char rgb[256][3];
	int n;

	if (planes > 8)
		return NULL;
	if (pal_planes == planes)
		return pal;
	if (!pal && !(pal = calloc(1, sizeof *pal)))
		return NULL;
	n = scr_pens(vdi_h, planes, rgb);	/* (scrpens.c: by register, as the bitmaps hold them) */
	pic_pal_init(pal, n, (const unsigned char (*)[3])rgb);
	if (pics_soft_machine())
		pic_pal_soft(pal, n <= 16 ? 12 : 8);
	pal_planes = planes;
	return pal;
}

/* the first 16 registers' colours (pens 0-15), for a page drawn in 16
   colours on a 256-colour screen (pics_copy) */
static PIC_PAL *pal16;

PIC_PAL *pics_palette16(void)
{
	unsigned char rgb[256][3];

	if (planes != 8)
		return pics_palette();
	if (pal16)
		return pal16;
	if (!(pal16 = calloc(1, sizeof *pal16)))
		return NULL;
	scr_pens(vdi_h, planes, rgb);
	pic_pal_init(pal16, 16, (const unsigned char (*)[3])rgb);
	if (pics_soft_machine())
		pic_pal_soft(pal16, 12);
	return pal16;
}

/*
 * A page drawn in 16 colours on a 256-colour screen (decided 30 Nov 2026:
 * a 4 MB Falcon, where the page's bitmap at 8 planes can't be had: doc.c's
 * pages4): its bitmap 4 planes, the screen's interleaved words 4 to a
 * group, widened to 8 here a band at a time as it is copied (pens 0-15:
 * the high four planes 0). Any other bitmap goes to vro_cpyfm as it is
 */
#define WIDE_ROWS 16
static unsigned long *wide;		/* its band, kept between copies (pics_copy_free) */
static long wide_bytes;

void pics_copy_free(void)
{
	free(wide);
	wide = NULL;
	wide_bytes = 0;
}

void pics_copy(short *pxy, const MFDB *src)
{
	MFDB scr, b;
	long c0, ww, y, n, r, c, sw, need;
	short p[8];
	int rows = WIDE_ROWS;

	memset(&scr, 0, sizeof scr);
	if (planes != 8 || src->fd_nplanes != 4) {
		vro_cpyfm(vdi_h, 3, pxy, (MFDB *)src, &scr);
		return;
	}
	c0 = pxy[0] / 16;
	ww = pxy[2] / 16 - c0 + 1;
	sw = src->fd_wdwidth;
	for (;;) {
		need = ww * 16 * rows;
		if (wide_bytes >= need)
			break;
		pics_copy_free();
		if ((wide = calloc(1, (size_t)need)) != NULL) {
			wide_bytes = need;	/* (its high planes 0 from here on: never written) */
			break;
		}
		if (rows == 1)
			return;
		rows /= 4;
	}
	if (wide_bytes / (ww * 16) < rows)
		rows = (int)(wide_bytes / (ww * 16));
	memset(&b, 0, sizeof b);
	b.fd_addr = wide;
	b.fd_w = (short)(ww * 16);
	b.fd_wdwidth = (short)ww;
	b.fd_nplanes = 8;
	for (y = pxy[1]; y <= pxy[3]; y += n) {
		n = pxy[3] - y + 1 < rows ? pxy[3] - y + 1 : rows;
		for (r = 0; r < n; r++) {
			/* a group's four words as two longs; the high planes' two
			   stay 0 (calloc'd) */
			const unsigned long *s = (const unsigned long *)((const unsigned short *)src->fd_addr + ((y + r) * sw + c0) * 4);
			unsigned long *d = wide + r * ww * 4;

			for (c = ww; c > 0; c--, d += 4, s += 2) {
				d[0] = s[0];
				d[1] = s[1];
			}
		}
		b.fd_h = (short)n;
		p[0] = (short)(pxy[0] - c0 * 16);
		p[1] = 0;
		p[2] = (short)(p[0] + pxy[2] - pxy[0]);
		p[3] = (short)(n - 1);
		p[4] = pxy[4];
		p[5] = (short)(pxy[5] + (y - pxy[1]));
		p[6] = pxy[6];
		p[7] = (short)(p[5] + n - 1);
		vro_cpyfm(vdi_h, 3, p, &b, &scr);
	}
}

/* the picture as the VDI's standard bitmap (planes one after another, a
   row of words each), or the 16-bit screen's pixels: pure work, done on
   the reading's stack; NULL out of memory or stopped */
unsigned char *pics_standard(PIC *p, int nplanes, PIC_PAL *pl, int flip, long *bytes)
{
	long wd = (p->w + 15) / 16, plane = wd * 2 * p->h, y, x;
	unsigned char *pens, *std;
	int k;

	/* turned the way its page shows it (its pixels are the decoder's) */
	if (flip & DV_FLIPH)
		for (y = 0; y < p->h; y++) {
			unsigned short *a = p->px + y * p->w, *b = a + p->w - 1, t;

			for (; a < b; a++, b--)
				t = *a, *a = *b, *b = t;
		}
	if (flip & DV_FLIPV)
		for (y = 0; y < p->h / 2; y++) {
			unsigned short *a = p->px + y * p->w, *b = p->px + (p->h - 1 - y) * p->w, t;

			for (x = 0; x < p->w; x++, a++, b++)
				t = *a, *a = *b, *b = t;
		}

	if (nplanes > 8) {
		/* true colour: the Falcon's RGB 5-6-5 as it is, a word a pixel,
		   or each row made the screen's form; rows of whole words */
		long row = wd * 16 * (pics_pixbits() / 8);

		std = malloc((size_t)(row * p->h));
		if (!std)
			return NULL;
		for (y = 0; y < p->h; y++)
			tc_put(std + y * row, p->px + y * p->w, p->w);
		*bytes = row * p->h;
		return std;
	}
	pens = malloc((size_t)p->w * (size_t)p->h);
	std = calloc(1, (size_t)(plane * nplanes));
	if (!pens || !std) {
		free(pens);
		free(std);
		return NULL;
	}
	if (!pic_dither(p, pl, pens)) {
		free(pens);
		free(std);
		return NULL;
	}
	for (y = 0; y < p->h; y++) {
		const unsigned char *r = pens + y * p->w;

		if ((y & 15) == 15 && pic_poll && !pic_poll()) {
			free(pens);
			free(std);
			return NULL;
		}
		for (k = 0; k < nplanes; k++) {
			unsigned char *o = std + k * plane + y * wd * 2;
			int bit = 1 << k;

			for (x = 0; x < p->w; x++)
				if (r[x] & bit)
					o[x >> 3] |= (unsigned char)(0x80 >> (x & 7));
		}
	}
	free(pens);
	*bytes = plane * nplanes;
	return std;
}

/* ---- a picture a row at a time, shown from the top down as its rows
   come (0.3: a scan on a 1 MB ST; 0.4: rows from the top down) ---- */

#define BAND 16				/* colour rows turned to the screen's format together */

/* the picture being made: its rows dithered straight into the screen's
   bitmap (one plane, or 16 bits: the standard format is the screen's), or
   into a band in the standard format that the main stack turns (vr_trnfm
   isn't for the decoder's stack) */
typedef struct {
	PICE *e;
	int nplanes;
	long w, wd, row;		/* row: a bitmap row's bytes (the screen's format) */
	unsigned char *pens;
	PIC_DITHER *dt;
	unsigned char *band;		/* colour: BAND rows, each plane BAND rows apart */
	long b0, bn;			/* the band's first row, and rows in it */
	int full;			/* the band waits for pics_band */
	int nomem;
	unsigned short *mir;		/* a mirrored picture's row, right to left */
	/* a palette's colours each with a pen near it (pdf_image_palette):
	   each colour (5-6-5) and its pen, no dither */
	int direct, dn, bpc;
	long sw, sh, ny, *xs;		/* the raw rows': the source's size, the next shown row, its columns */
	/* 1 bit a pixel shown narrower: each source byte's mask of the bits
	   kept (mid: which of the few), and for each mask and byte the bits
	   kept (cv) and how many (cn) */
	unsigned char *mid, *cv, cn[16];
	/* its ink kept: a column or a row not shown goes into the next one
	   shown (the ink wins), or a 10-pixel page's letters lost strokes
	   (decided 4 Nov 2026); racc: the rows passed over, ink0: 0 is ink */
	unsigned char *racc;
	int ink0, dark0;		/* dark0: colour 0 the darker of the two */
	unsigned char *mrow;		/* colour: a 1-bit row, spread to the band's planes */
	unsigned short dc[256];
	unsigned char dp[256];		/* (256: a converted picture in the screen's own pens, Faster display) */
	/* a picture in pens shown smaller (2 to 8 bits a pixel): the darkest
	   colour of each shown pixel's columns, and of the rows passed over
	   since the last shown one (decided 30 Nov 2026: a converted page 600
	   wide shown at 592 lost its i's stems, a column taken a pixel); lum
	   each colour's lightness */
	unsigned char *dkx;
	int dk_have;
	unsigned short lum[256];
} SINK;

static SINK *sink EPDOC;			/* the one being made */
void (*pics_wait)(void);
int (*pics_page_rows)(long page, int w, int h, void (*row)(void *u, long y, const unsigned short *px),
		      void (*planes_row)(void *u, long y, const unsigned char *planes), const PIC_PAL *pal,
		      int planes, void *u, int *why);

static void *bm_alloc(long bytes, int *heap);

static void put_pens(SINK *k, long y);
static void spread(SINK *k, long y);
static void band_row(SINK *k, long y);
static int rows_oob EPDOC;			/* rows made out of order (pics_rows_jump) */

/* a row y made (rows made out of order: the window's, e->vb1) */
static void rows_made(PICE *e, long y)
{
	if (rows_oob) {
		if (y + 1 > e->vb1)
			e->vb1 = y + 1;
		return;
	}
	e->made = y + 1;
	if (!(e->flip & DV_FLIPV))
		e->ready = y + 1;
}

/* the bitmap at the first row (a JPEG made whole gives none); 0 none */
static int bm_first(SINK *k)
{
	PICE *e = k->e;

	if (!e->bm.fd_addr && !k->nomem) {
		/* the bitmap at the first row (a JPEG made whole gives none) */
		long bytes = k->row * e->h;
		void *bm = bm_alloc(bytes, &e->heap);

		if (!bm)
			k->nomem = 1;
		else {
			memset(bm, 0, (size_t)bytes);
			memset(&e->bm, 0, sizeof e->bm);
			e->bm.fd_addr = bm;
			e->bm.fd_w = (short)(k->wd * 16);
			e->bm.fd_h = (short)e->h;
			e->bm.fd_wdwidth = (short)k->wd;
			e->bm.fd_nplanes = (short)(k->nplanes == 16 ? planes : k->nplanes);
			e->bm.fd_stand = 0;
		}
	}
	return !k->nomem;
}

/* a row of the picture's own samples (pdf_image_raw_rows: shown at its
   size, each colour its pen): a mono page's rows are the bitmap's as
   they are (or inverted), the rest each pixel's pen */
/* source column c of a row in pens */
static int raw_px(const SINK *k, const unsigned char *r, long c)
{
	return k->bpc == 8 ? r[c] : k->bpc == 4 ? (r[c >> 1] >> (c & 1 ? 0 : 4)) & 15 :
	       k->bpc == 2 ? (r[c >> 2] >> (6 - 2 * (c & 3))) & 3 : (r[c >> 3] >> (7 - (c & 7))) & 1;
}

/* row r into dkx: each shown pixel the darkest of its columns, and of what
   dkx holds from the rows passed over (k->dk_have) */
static void dark_row(SINK *k, const unsigned char *r)
{
	long x, w = k->e->w;

	for (x = 0; x < w; x++) {
		long c0 = k->xs ? k->xs[x] : x, c1 = k->xs ? (x + 1 < w ? k->xs[x + 1] : k->sw) : c0 + 1, c;
		int best = raw_px(k, r, c0);

		for (c = c0 + 1; c < c1; c++) {
			int i = raw_px(k, r, c);

			if (k->lum[i] < k->lum[best])
				best = i;
		}
		if (!k->dk_have || k->lum[best] < k->lum[k->dkx[x]])
			k->dkx[x] = (unsigned char)best;
	}
	k->dk_have = 1;
}

static void sink_raw(void *u, long sy, const unsigned char *r)
{
	SINK *k = u;
	PICE *e = k->e;
	long x, y;

	if (!bm_first(k))
		return;
	/* the shown rows that are this source row's (fewer, or as many) */
	if (k->ny >= e->h || k->ny * k->sh / e->h != sy) {
		if (k->dkx && k->ny < e->h)
			dark_row(k, r);		/* (a row passed over: its ink kept for the next shown) */
		if (k->racc && k->ny < e->h) {
			long i, sb = (k->sw + 7) / 8;

			for (i = 0; i < sb; i++)
				k->racc[i] = (unsigned char)(k->ink0 ? k->racc[i] & r[i] : k->racc[i] | r[i]);
		}
		return;
	}
	y = k->ny++;
	if (k->w == k->sw && k->mrow) {
		memcpy(k->mrow, r, (size_t)((k->w + 7) / 8));
		spread(k, y);
		if (k->ny < e->h && k->ny * k->sh / e->h == sy)
			sink_raw(u, sy, r);
		return;
	}
	if (k->w == k->sw && k->nplanes == 1 && k->bpc == 1 && k->dn == 2 && k->dp[0] != k->dp[1]) {
		unsigned char *o = (unsigned char *)e->bm.fd_addr + y * k->row;
		long n = (k->w + 7) / 8;

		if (k->dp[0] == 1)
			for (x = 0; x < n; x++)
				o[x] = (unsigned char)~r[x];
		else
			memcpy(o, r, (size_t)n);
		if (k->w & 7)
			o[n - 1] &= (unsigned char)(0xFF00 >> (k->w & 7));
		e->made = y + 1;
		e->ready = y + 1;
		return;
	}
	if ((k->nplanes == 1 || k->mrow) && k->bpc == 1 && k->dn == 2 && k->dp[0] != k->dp[1] && k->cv) {
		/* a mono page shown narrower: each source byte's kept bits (a
		   table for each of the few masks), one after another (a pixel
		   at a time it was 17 s of an ST's 20 for a page) */
		unsigned char *o0 = k->mrow ? k->mrow : (unsigned char *)e->bm.fd_addr + y * k->row;
		unsigned char *o = o0, *oe = o + (k->w + 7) / 8;
		unsigned char inv = !k->mrow && k->dp[0] == 1 ? 0xFF : 0;
		const unsigned char *mid = k->mid, *cv = k->cv, *cn = k->cn;
		long i, sb = (k->sw + 7) / 8;
		unsigned acc = 0;
		int nb = 0;

		for (i = 0; i < sb && o < oe; i++) {
			int m = mid[i], c = cn[m], v = r[i];

			if (k->racc) {
				/* the rows passed over since the last shown one, in it */
				v = k->ink0 ? v & k->racc[i] : v | k->racc[i];
				k->racc[i] = (unsigned char)(k->ink0 ? 0xFF : 0);
			}
			acc = (acc << c) | cv[(m << 8) | v];
			nb += c;
			if (nb >= 8) {
				nb -= 8;
				*o++ = (unsigned char)((acc >> nb) ^ inv);
			}
		}
		if (nb > 0 && o < oe)
			*o++ = (unsigned char)((acc << (8 - nb)) ^ inv);
		if (k->mrow)
			spread(k, y);
		else {
			o = o0;
			if (k->w & 7)
				o[(k->w + 7) / 8 - 1] &= (unsigned char)(0xFF00 >> (k->w & 7));
			e->made = y + 1;
			e->ready = y + 1;
		}
		if (k->ny < e->h && k->ny * k->sh / e->h == sy)
			sink_raw(u, sy, r);
		return;
	}
	if (k->dkx) {
		dark_row(k, r);
		for (x = 0; x < k->w; x++) {
			int i = k->dkx[x];

			k->pens[x] = i < k->dn ? k->dp[i] : 0;
		}
		k->dk_have = 0;
	} else
		for (x = 0; x < k->w; x++) {
			long c = k->xs ? k->xs[x] : x;
			int i = raw_px(k, r, c);

			k->pens[x] = i < k->dn ? k->dp[i] : 0;
		}
	put_pens(k, y);
	if (k->ny < e->h && k->ny * k->sh / e->h == sy)
		sink_raw(u, sy, r);	/* (a row shown twice: a picture made bigger) */
}

static void sink_row(void *u, long y, const unsigned short *px)
{
	SINK *k = u;
	PICE *e = k->e;
	long x;

	if (!bm_first(k))
		return;
	if (y == 0) {
		if (pic_poll)
			pic_poll();	/* (a turn after the bitmap's taken and cleared; a stop is seen again by the decoder's next) */
	}
	if (k->mir) {
		for (x = 0; x < k->w; x++)
			k->mir[x] = px[k->w - 1 - x];
		px = k->mir;
	}
	if (k->nplanes == 16) {
		tc_put((unsigned char *)e->bm.fd_addr + y * k->row, px, k->w);
		rows_made(e, y);
		return;
	}
	if (k->direct) {
		/* a palette's colours each with a pen near it: the pen, no dither */
		unsigned short last = px[0] ^ 1;
		unsigned char q = 0;

		for (x = 0; x < k->w; x++) {
			if (px[x] != last) {
				int i;

				last = px[x];
				for (i = 0; i < k->dn && k->dc[i] != last; i++)
					;
				q = i < k->dn ? k->dp[i] : 0;
			}
			k->pens[x] = q;
		}
	} else
		pic_dither_row(k->dt, px, NULL, k->pens);
	put_pens(k, y);
	if (pic_poll)
		pic_poll();	/* (a turn a row: the dither's nearest pens are found as a picture's colours first come, 40 ms a row of 488 at first on Falcon-4) */
	/* (jumped over: sink_row 256 bytes longer than 2.36's, not the 22 its
	   change made it, so the functions after it are at 2.36's places for
	   the 68030's caches) */
	__asm__ __volatile__("bra.w 1f\n\t.fill 111,2,0x4e71\n1:");
}

/* a page drawn: its row's planes as render.ovl dithered them (the
   standard format's rows: one plane straight into the bitmap, more into
   the band vr_trnfm turns) */
static void sink_planes(void *u, long y, const unsigned char *pl)
{
	SINK *k = u;
	PICE *e = k->e;
	long rb = k->wd * 2;
	int p;

	if (!bm_first(k))
		return;
	if (k->nplanes == 1) {
		memcpy((unsigned char *)e->bm.fd_addr + y * k->row, pl, (size_t)rb);
		rows_made(e, y);
		return;
	}
	for (p = 0; p < k->nplanes; p++)
		memcpy(k->band + (p * BAND + y - k->b0) * rb, pl + p * rb, (size_t)rb);
	band_row(k, y);
}

/* the row's pens into the bitmap (one plane) or the band (the rest) */
static void put_pens(SINK *k, long y)
{
	PICE *e = k->e;
	long x;
	int p;

	if (k->nplanes == 1) {
		unsigned char *o = (unsigned char *)e->bm.fd_addr + y * k->row;

		if (e->vb1 > e->vb0)
			memset(o, 0, (size_t)k->row);	/* (a page's row made twice: the window's first) */
		for (x = 0; x < k->w; x++)
			if (k->pens[x] & 1)
				o[x >> 3] |= (unsigned char)(0x80 >> (x & 7));
		rows_made(e, y);
		return;
	}
	{
		/* 8 pixels at a time: each pen's bits spread one to a byte per plane
		   (planes 0-3 in lo, 4-7 in hi, the pixel's bit at 0x80), shifted
		   to the pixel's place and OR'd, then each plane's byte stored once
		   (a bit at a time for each plane it was 8 passes over the row: a
		   Faster display picture's copy on Falcon-4:256 spent most of its
		   time there) */
		static unsigned long *tlo, *thi;	/* (2 KB taken at the first picture in colour:
						   a mono ST never needs them, a 1 MB one's memory) */
		static int made;
		unsigned char *o[8];
		const unsigned char *pens = k->pens;
		long rb = k->wd * 2;
		int np = k->nplanes;

		if (!made && !tlo && (tlo = malloc(2 * 256 * sizeof *tlo)) != NULL)
			thi = tlo + 256;
		if (!tlo) {
			/* refused: a bit at a time for each plane, as it was */
			for (p = 0; p < np; p++) {
				unsigned char *q = k->band + (p * BAND + y - k->b0) * rb;

				memset(q, 0, (size_t)rb);
				for (x = 0; x < k->w; x++)
					if (pens[x] & (1 << p))
						q[x >> 3] |= (unsigned char)(0x80 >> (x & 7));
			}
			band_row(k, y);
			return;
		}
		if (!made) {
			int v;

			for (v = 0; v < 256; v++) {
				unsigned long lo = 0, hi = 0;

				for (p = 0; p < 4; p++) {
					if (v & (1 << p))
						lo |= 0x80UL << (24 - 8 * p);
					if (v & (16 << p))
						hi |= 0x80UL << (24 - 8 * p);
				}
				tlo[v] = lo;
				thi[v] = hi;
			}
			made = 1;
		}
		for (p = 0; p < np; p++)
			o[p] = k->band + (p * BAND + y - k->b0) * rb;
		for (x = 0; x < k->w; x += 8) {
			unsigned long lo = 0, hi = 0;
			int j, n = k->w - x < 8 ? (int)(k->w - x) : 8;

			for (j = 0; j < n; j++) {
				lo |= tlo[pens[x + j]] >> j;
				hi |= thi[pens[x + j]] >> j;
			}
			for (p = 0; p < np; p++)
				o[p][x >> 3] = (unsigned char)((p < 4 ? lo : hi) >> (24 - 8 * (p & 3)));
		}
	}
	band_row(k, y);
}

/* a 1-bit row (mrow: a bit set is colour 1) into the band: each plane
   the row, its inverse, all set or none, as the two pens' bits say (a
   pixel at a time, the double page took 22.7 s on a Falcon in 16
   colours) */
static void spread(SINK *k, long y)
{
	long n = (k->w + 7) / 8, i;
	unsigned char last = (unsigned char)(0xFF00 >> ((k->w & 7) ? (k->w & 7) : 8));
	int p;

	for (p = 0; p < k->nplanes; p++) {
		unsigned char *o = k->band + (p * BAND + y - k->b0) * k->wd * 2;
		int one = (k->dp[1] >> p) & 1, zero = (k->dp[0] >> p) & 1;

		if (one && zero)
			memset(o, 0xFF, (size_t)n);
		else if (one)
			memcpy(o, k->mrow, (size_t)n);
		else if (zero)
			for (i = 0; i < n; i++)
				o[i] = (unsigned char)~k->mrow[i];
		else
			continue;
		o[n - 1] &= last;
	}
	band_row(k, y);
}

/* the band's row y is in: a full band (or the last row) turned on the
   main stack */
static void band_row(SINK *k, long y)
{
	PICE *e = k->e;

	if (++k->bn == BAND || y == e->h - 1) {
		/* the band to the screen's format, on the main stack */
		k->full = 1;
		while (k->full && pics_wait)
			pics_wait();
		k->b0 += k->bn;
		k->bn = 0;
		memset(k->band, 0, (size_t)(k->wd * 2 * BAND * k->nplanes));
	}
}

int pics_band(void)
{
	SINK *k = sink;
	MFDB src, dst;
	int p;

	if (!k || !k->full)
		return 0;
	if (k->bn < BAND)
		/* a short last band: its planes moved together, as the standard
		   format of bn rows has them */
		for (p = 1; p < k->nplanes; p++)
			memmove(k->band + p * k->bn * k->wd * 2, k->band + p * BAND * k->wd * 2, (size_t)(k->bn * k->wd * 2));
	if (k->nplanes == 4 && planes == 8) {
		/* a page in 16 colours on a 256-colour screen: the screen's
		   interleaving at 4 planes by hand (the VDI's vr_trnfm is the
		   workstation's 8; pics_copy widens it) */
		const unsigned short *s = (const unsigned short *)k->band;
		unsigned short *d = (unsigned short *)((unsigned char *)k->e->bm.fd_addr + k->b0 * k->row);
		long r, c, wd = k->wd;

		for (r = 0; r < k->bn; r++)
			for (c = 0; c < wd; c++, d += 4) {
				d[0] = s[(0 * k->bn + r) * wd + c];
				d[1] = s[(1 * k->bn + r) * wd + c];
				d[2] = s[(2 * k->bn + r) * wd + c];
				d[3] = s[(3 * k->bn + r) * wd + c];
			}
		rows_made(k->e, k->b0 + k->bn - 1);
		k->full = 0;
		return 1;
	}
	memset(&src, 0, sizeof src);
	src.fd_addr = k->band;
	src.fd_w = (short)(k->wd * 16);
	src.fd_h = (short)k->bn;
	src.fd_wdwidth = (short)k->wd;
	src.fd_nplanes = (short)k->nplanes;
	src.fd_stand = 1;
	dst = src;
	dst.fd_addr = (unsigned char *)k->e->bm.fd_addr + k->b0 * k->row;
	dst.fd_stand = 0;
	vr_trnfm(vdi_h, &src, &dst);
	rows_made(k->e, k->b0 + k->bn - 1);	/* (upside down: shown when it is whole, turned) */
	k->full = 0;
	return 1;
}

void pics_rows_jump(void *u, long y, int oob)
{
	SINK *k = u;

	if (k && k->band && k->bn > 0) {
		/* the band so far to the screen's format (band_row's) */
		k->full = 1;
		while (k->full && pics_wait)
			pics_wait();
		memset(k->band, 0, (size_t)(k->wd * 2 * BAND * k->nplanes));
	}
	if (k) {
		k->b0 = y;
		k->bn = 0;
	}
	if (oob && k)
		k->e->vb0 = k->e->vb1 = y;
	rows_oob = oob;
}

/* the tables a mono page shown narrower is made with (sink_raw): the
   source columns kept (xs), by bytes; none (k->cv NULL) when there are
   more than 16 masks */
static void mono_masks(SINK *k)
{
	long sb = (k->sw + 7) / 8, x, i;
	unsigned char *keep = calloc((size_t)sb, 1), masks[16];
	int nm = 0, m, v;

	k->mid = malloc((size_t)sb);
	if (!keep || !k->mid) {
		free(keep);
		free(k->mid);
		k->mid = NULL;
		return;
	}
	for (x = 0; x < k->w; x++)
		keep[k->xs[x] >> 3] |= (unsigned char)(0x80 >> (k->xs[x] & 7));
	for (i = 0; i < sb; i++) {
		for (m = 0; m < nm && masks[m] != keep[i]; m++)
			;
		if (m == nm) {
			if (nm == 16) {
				free(keep);
				free(k->mid);
				k->mid = NULL;
				return;
			}
			masks[nm++] = keep[i];
		}
		k->mid[i] = (unsigned char)m;
	}
	free(keep);
	k->cv = malloc((size_t)nm * 256);
	if (!k->cv) {
		free(k->mid);
		k->mid = NULL;
		return;
	}
	for (m = 0; m < nm; m++) {
		int c = 0, b;

		for (b = 0; b < 8; b++)
			c += (masks[m] >> b) & 1;
		k->cn[m] = (unsigned char)c;
		for (v = 0; v < 256; v++) {
			/* each kept bit with the dropped ones before it (after the
			   byte's last kept bit: into that one), the ink winning */
			int o = 0, pend = k->ink0 ? 1 : 0, any = 0, bit;

			for (b = 7; b >= 0; b--) {
				bit = (v >> b) & 1;
				if (masks[m] & (1 << b)) {
					o = o << 1 | (k->ink0 ? bit & pend : bit | pend);
					pend = k->ink0 ? 1 : 0;
					any = 1;
				} else
					pend = k->ink0 ? pend & bit : pend | bit;
			}
			if (any)
				o = k->ink0 ? o & (~1 | pend) : o | pend;
			k->cv[(m << 8) | v] = (unsigned char)o;
		}
	}
}

int pics_rows(PDOC *d, PICE *e, int nplanes, PIC_PAL *pl, int *why)
{
	SINK k;
	int how, sharp = 0;
	long shown = -1;		/* (the picture's /AERAShown copy, used for it) */

	if (nplanes > 8) {
		/* true colour: made in 5-6-5 (16 here), each row the screen's
		   form as it is put (tc_put) */
		if (planes > 8 && !tc_screen()) {
			*why = PIC_UNSUPPORTED;
			return 0;
		}
		nplanes = 16;
	}
	memset(&k, 0, sizeof k);
	k.e = e;
	k.nplanes = nplanes;
	k.w = e->w;
	k.wd = (e->w + 15) / 16;
	k.row = nplanes == 16 ? k.wd * 16 * (pics_pixbits() / 8) : k.wd * 2 * nplanes;
	e->ready = 0;
	e->vb0 = e->vb1 = 0;
	e->made = 0;
	if (nplanes != 16) {
		k.pens = malloc((size_t)e->w);
		k.dt = pic_dither_open(e->w, pl);
	}
	if (nplanes != 1 && nplanes != 16)
		k.band = calloc(1, (size_t)(k.wd * 2 * BAND * nplanes));
	if (e->flip & DV_FLIPH)
		k.mir = malloc((size_t)e->w * 2);
	if ((nplanes != 16 && (!k.pens || !k.dt)) || (nplanes != 1 && nplanes != 16 && !k.band) ||
	    ((e->flip & DV_FLIPH) && !k.mir)) {
		free(k.mir);
		free(k.pens);
		free(k.band);
		pic_dither_close(k.dt);
		*why = PIC_MEMORY;
		return 0;
	}
	if (nplanes != 16 && e->obj < PICS_PAGE) {
		/* already dithered to colours the screen has (EConvert's whole
		   pages: TOS's 16, or black and white): each colour its pen
		   (a page of 640 x 828 in 16 colours, dithered again, took
		   23 s on a Falcon) */
		unsigned char ip[256 * 3];
		int n = 0, i, ok;

		/* EConvert's Faster display: the picture's copy in the screen's
		   pens at the size shown here (/AERAShown), when it is that size */
		{
			POBJ *io = pdf_get(d, e->obj), *so = io && io->t == PO_DICT && !e->flip ? pd_getraw(io, "AERAShown") : NULL;

			if (so && so->t == PO_REF) {
				POBJ *sd = pdf_get(d, so->a);

				if (sd && sd->t == PO_DICT && pd_int(d, sd, "Width", 0) == e->w && pd_int(d, sd, "Height", 0) == e->h)
					shown = so->a;
			}
		}
	again:
		ok = pdf_image_palette(d, shown >= 0 ? shown : e->obj, ip, &n);
		/* Sharp (decided 5 Nov 2026): a picture of few colours (a
		   screenshot, a diagram), more than the pens near them hold, on 16
		   colours or fewer: each pixel its nearest pen, no dither (a dither
		   made its letters dots); photos (EConvert's have 256) keep it */
		sharp = ok && n <= 128 && nplanes <= 4;
		if (n > 16) {
			/* a picture in the screen's own pens (EConvert's Faster
			   display): colour i is register i's, to vq_color's rounding;
			   any other palette (a converted photo's own 256) is dithered
			   as before, never mapped to near pens (it would band) */
			ok = ok && n <= pl->n;
			for (i = 0; ok && i < n; i++) {
				int c;

				for (c = 0; c < 3; c++) {
					int dv = ip[3 * i + c] - pl->rgb[i][c];

					if (dv > 4 || dv < -4)
						ok = 0;
				}
				k.dc[i] = (unsigned short)(((ip[3 * i] & 0xF8) << 8) | ((ip[3 * i + 1] & 0xFC) << 3) | (ip[3 * i + 2] >> 3));
				k.dp[i] = (unsigned char)i;
			}
		} else
			for (i = 0; ok && i < n; i++) {
				int q = pic_pal_nearest(pl, ip[3 * i], ip[3 * i + 1], ip[3 * i + 2]), c;

				for (c = 0; c < 3; c++) {
					int dv = ip[3 * i + c] - pl->rgb[q][c];

					if (dv > 48 || dv < -48)
						ok = 0;
				}
				k.dc[i] = (unsigned short)(((ip[3 * i] & 0xF8) << 8) | ((ip[3 * i + 1] & 0xFC) << 3) | (ip[3 * i + 2] >> 3));
				k.dp[i] = (unsigned char)q;
			}
		if (n == 2)
			k.dark0 = ip[0] * 3 + ip[1] * 6 + ip[2] < ip[3] * 3 + ip[4] * 6 + ip[5];
		if (shown >= 0 && n != pl->n)
			ok = 0;		/* (a copy for a screen of other pens: fewer would show worse) */
		if (shown >= 0 && !ok) {
			shown = -1;	/* (made for another screen's pens: the picture itself, as before) */
			goto again;
		}
		k.dn = n;
		k.direct = ok;
		if (sharp && !k.direct)
			pic_dither_sharp(k.dt);	/* (common's: the dither's nearest pens) */
	}
	sink = &k;
	rows_oob = 0;
	if (e->obj >= PICS_PAGE) {
		/* a page drawn as printed: its rows dithered as a photo's. Its
		   bitmap taken first: render.ovl sizes its canvas from what is
		   left (in bands where it must). Taken at the first row, it came
		   after the canvas: on a 4 MB Falcon in 256 colours it was refused
		   once the page was drawn, the page drawn again from 0 % and
		   refused again (a sharper page that went 50 % to 80 % to 0 %,
		   13 Nov 2026); without it the page isn't drawn at all */
		if (!bm_first(&k)) {
			*why = PIC_MEMORY;	/* (doc.c gives the text store's memory back and tries once more) */
			how = 0;
		} else
			how = pics_page_rows ? pics_page_rows(e->obj - PICS_PAGE, e->w, e->h, sink_row, sink_planes,
							      nplanes <= 8 && !e->flip ? pl : NULL, nplanes, &k, why) : -1;	/* (render.ovl's pens: 256 colours too) */
		if (how < 0) {
			*why = PIC_UNSUPPORTED;
			how = 0;
		}
	} else {
		long use = k.direct && shown >= 0 ? shown : e->obj;
		POBJ *o = k.direct && !e->flip ? pdf_get(d, use) : NULL;

		k.bpc = o ? (int)pd_int(d, o, "BitsPerComponent", 8) : 0;
		k.sw = o ? pd_int(d, o, "Width", 0) : 0;
		k.sh = o ? pd_int(d, o, "Height", 0) : 0;
		if (o && k.sw > 0 && k.sh > 0 && k.sw != e->w && (k.xs = malloc((size_t)e->w * sizeof *k.xs)) != NULL) {
			long x;

			for (x = 0; x < e->w; x++)
				k.xs[x] = x * k.sw / e->w;
			if (k.bpc == 1 && k.sw > e->w) {
				k.ink0 = nplanes == 1 ? k.dp[0] == 1 : k.dark0;	/* (pen 1: black) */
				mono_masks(&k);
				if (k.cv && (k.racc = malloc((size_t)(k.sw + 7) / 8)) != NULL)
					memset(k.racc, k.ink0 ? 0xFF : 0, (size_t)(k.sw + 7) / 8);
			}
		}
		if (o && k.bpc >= 2 && k.bpc <= 8 && k.dn >= 2 && (k.sw > e->w || k.sh > e->h) &&
		    (k.dkx = malloc((size_t)e->w)) != NULL) {
			int i;

			for (i = 0; i < k.dn; i++)
				k.lum[i] = (unsigned short)(((k.dc[i] >> 11) & 31) * 3 * 2 + ((k.dc[i] >> 5) & 63) * 6 +
							     (k.dc[i] & 31) * 2);
			for (; i < 256; i++)
				k.lum[i] = 0xFFFF;
		}
		if (o && k.bpc == 1 && k.dn == 2 && k.dp[0] != k.dp[1] && nplanes > 1 && nplanes != 16 &&
		    !e->flip && (k.sw == e->w || k.cv))
			k.mrow = calloc(1, (size_t)(k.wd * 2));
		if (o && k.sw > 0 && k.sh > 0 && (k.sw == e->w || k.xs))
			/* its samples as they are, each colour its pen, a column
			   and a row taken where it is shown smaller */
			how = pdf_image_raw_rows(d, use, sink_raw, &k, 2L << 20, why);
		else
			how = pdf_image_rows(d, e->obj, e->w, e->h, sink_row, &k, 2L << 20, why);
		free(k.xs);
		free(k.mid);
		free(k.cv);
		free(k.racc);
		free(k.mrow);
		free(k.dkx);
	}
	sink = NULL;
	free(k.mir);
	free(k.pens);
	free(k.band);
	pic_dither_close(k.dt);
	if (how > 0 && (k.nomem || !e->bm.fd_addr)) {
		*why = PIC_MEMORY;
		how = 0;
	}
	return how;
}

static void free_bm(PICE *e)
{
	if (e->bm.fd_addr) {
		if (e->heap)
			free(e->bm.fd_addr);
		else
			Mfree(e->bm.fd_addr);
	}
	e->bm.fd_addr = NULL;
	e->ready = 0;
	e->vb0 = e->vb1 = 0;
}

static void let_go(PICE *e)
{
	free_bm(e);
	memset(e, 0, sizeof *e);
}

/* the picture obj at w x h: its slot (ready, wanted, decoding or failed) */
/* the largest block of ST RAM free: where the pictures' bitmaps go
   (bm_alloc). Malloc(-1) gives TT RAM's on a machine that has it (a
   Falcon, 128 MB): 24 pictures were kept and more taken while his 14 MB
   of ST RAM ran out, and the sharper page's bitmap was refused
   (13 Nov 2026) */
static int st_only(void);

long pics_st_free(void)
{
	long m;

	if (st_only())
		return (long)Malloc(-1L);
	m = (long)Mxalloc(-1L, 0);
	return m > 0 ? m : 0;
}

void pics_room(void)
{
	npics = pics_st_free() >= 6L * 1024 * 1024 ? MAXPICS : 8;
}

PICE *pics_get(long obj, int w, int h, int flip)
{
	int i, best = -1;

	tick++;
	for (i = 0; i < npics; i++)
		if (cache[i].state && cache[i].obj == obj && cache[i].w == w && cache[i].h == h &&
		    cache[i].flip == flip) {
			cache[i].used = tick;
			cache[i].ahead = 0;		/* (shown now) */
			return &cache[i];
		}
	{
		int used = 0, empty = -1;

		for (i = 0; i < npics; i++) {
			if (!cache[i].state) {
				if (empty < 0)
					empty = i;
				continue;
			}
			used++;
			if (cache[i].state != PICS_DECODING && (best < 0 || cache[i].used < cache[best].used))
				best = i;
		}
		/* (past eight kept, a new one only while 2 MB stay free; else the
		   one longest unseen makes room) */
		if (empty >= 0 && (used < 8 || best < 0 || pics_st_free() >= 2L * 1024 * 1024))
			best = empty;
	}
	if (best < 0)
		return NULL;
	let_go(&cache[best]);
	cache[best].obj = obj;
	cache[best].w = w;
	cache[best].h = h;
	cache[best].flip = flip;
	cache[best].made = 0;
	cache[best].state = PICS_WANTED;
	cache[best].used = tick;
	return &cache[best];
}

int pics_waiting(void)
{
	int i;

	for (i = 0; i < npics; i++)
		if (cache[i].state == PICS_WANTED)
			return 1;
	return 0;
}

/* a picture waiting to be decoded (now marked so), or NULL */
long pics_focus = -1;

PICE *pics_next(void)
{
	int i, pass;

	/* the page in focus's first (decided 8 Nov 2026), then the others the window shows, then one ahead */
	/* (and of those a stored page before the page drawn sharp over it: it
	   is shown in a moment, the sharp one takes seconds) */
	for (pass = 0; pass < 2; pass++)
		for (i = 0; pics_focus >= 0 && i < npics; i++)
			if (cache[i].state == PICS_WANTED && !cache[i].ahead && cache[i].page == pics_focus &&
			    (pass || cache[i].obj < PICS_PAGE)) {
				cache[i].state = PICS_DECODING;
				return &cache[i];
			}
	for (pass = 0; pass < 3; pass++)
		for (i = 0; i < npics; i++)
			if (cache[i].state == PICS_WANTED && cache[i].ahead == (pass == 2) &&
			    (pass || cache[i].obj < PICS_PAGE)) {
				cache[i].state = PICS_DECODING;
				return &cache[i];
			}
	return NULL;
}

int pics_focus_busy(void)
{
	int i;

	for (i = 0; pics_focus >= 0 && i < npics; i++)
		if ((cache[i].state == PICS_WANTED || cache[i].state == PICS_DECODING) && !cache[i].ahead &&
		    cache[i].page == pics_focus)
			return 1;
	return 0;
}

int pics_shown_waiting(void)
{
	int i;

	for (i = 0; i < npics; i++)
		if (cache[i].state == PICS_WANTED && !cache[i].ahead)
			return 1;
	return 0;
}

void pics_release(PICE *e)
{
	let_go(e);
}

/*
 * A picture ahead of the view, decoded quietly in the turns nothing else
 * wants (decided 4 Nov 2026): only into a free slot, at most AHEAD of them
 * waiting or decoding, and only while the memory has room to spare (its
 * bitmap twice and AHEAD_SPARE more: a 1 MB ST seldom has, and never goes
 * short for it). One shown always comes first (pics_next), and stops one
 * ahead that is being made (doc_pic_drop_ahead).
 */
#define AHEAD 2
#define AHEAD_SPARE (384L * 1024)

int pics_ahead(long obj, int w, int h, int flip, long page)
{
	int i, n = 0, slot = -1;
	long bytes;

	for (i = 0; i < npics; i++) {
		if (cache[i].state && cache[i].obj == obj && cache[i].w == w && cache[i].h == h && cache[i].flip == flip)
			return 0;
		if (cache[i].ahead && (cache[i].state == PICS_WANTED || cache[i].state == PICS_DECODING))
			n++;
		if (!cache[i].state && slot < 0)
			slot = i;
	}
	if (n >= AHEAD || slot < 0 || w <= 0 || h <= 0)
		return -1;
	bytes = (long)((w + 15) / 16) * 2 * pics_pixbits() * h;
	if (pics_st_free() + rdraw_spare() < 2 * bytes + AHEAD_SPARE)
		return -1;	/* (render.ovl's room counted: a refusal gives it back, doc.c) */
	memset(&cache[slot], 0, sizeof cache[slot]);
	cache[slot].obj = obj;
	cache[slot].w = w;
	cache[slot].h = h;
	cache[slot].flip = flip;
	cache[slot].page = page;
	cache[slot].state = PICS_WANTED;
	cache[slot].ahead = 1;
	cache[slot].used = 0;		/* (the first let go when a shown one needs the room) */
	return 1;
}

static int in_st_ram(const void *p)
{
	return (unsigned long)p < 0x01000000UL;
}

/* no TT or Fast RAM (TOS 1.x has no Mxalloc: none) */
static int st_only(void)
{
	static int only = -1;

	if (only < 0) {
		long tt = (long)Mxalloc(-1L, 1);

		only = tt == -32 || tt <= 0;
	}
	return only;
}

/* a bitmap the screen can be copied from (ST RAM): without TT RAM the
   heap's (ST RAM), so what it holds free is used before GEMDOS is asked
   for more (a 1 MB ST, 0.3); else GEMDOS's ST RAM, then the heap's if it
   is ST RAM. *heap: malloc's */
static void *bm_alloc(long bytes, int *heap)
{
	void *m = NULL;

	doc_heap_main(1);	/* (shown after the picture's work: not in its zone) */
	*heap = 1;
	if (st_only())
		m = malloc((size_t)bytes);
	else {
		m = Mxalloc(bytes, 0);
		if ((long)m <= 0)
			m = NULL;
		else
			*heap = 0;
	}
	if (!m) {
		m = malloc((size_t)bytes);
		if (m && !in_st_ram(m)) {
			free(m);
			m = NULL;
		}
		*heap = 1;
	}
	doc_heap_main(0);
	return m;
}

static void failed(PICE *e, int why, const char *how)
{
	char a[48];

	if (e->ahead && (!why || why == PIC_MEMORY || why == PIC_STOPPED)) {
		let_go(e);		/* (ahead: tried again when it is shown) */
		return;
	}

	e->state = PICS_FAILED;
	e->why = why ? why : PIC_MEMORY;
	if (e->why == PIC_STOPPED)
		return;			/* (the document closing, the font changing) */
	snprintf(a, sizeof a, "%ld %dx%d %s", e->obj, e->w, e->h, how);
	log_event("picture-failed", a, NULL);	/* the rigs count them */
}

void pics_made(PICE *e, int ok, int why)
{
	char a[16];

	if (!ok) {
		free_bm(e);
		snprintf(a, sizeof a, "why %d", why ? why : PIC_MEMORY);
		failed(e, why, a);
		return;
	}
	if (e->flip & DV_FLIPV) {
		/* made top row first where its page shows it at the bottom:
		   turned over now that it is whole (rows are the screen's
		   format's whole words, so a row moves as it is) */
		long row = e->bm.fd_wdwidth * (long)(planes > 8 ? pics_pixbits() : e->bm.fd_nplanes), y;	/* words */

		for (y = 0; y < e->h / 2; y++) {
			unsigned short *a = (unsigned short *)e->bm.fd_addr + y * row,
				       *b = (unsigned short *)e->bm.fd_addr + (e->h - 1 - y) * row, t;
			long i;

			for (i = 0; i < row; i++, a++, b++)
				t = *a, *a = *b, *b = t;
		}
	}
	e->ready = e->h;
	e->state = PICS_READY;
	log_event("picture", "ready", NULL);
}

/* the reading's answer: the standard bitmap made the screen's own, in
   ST RAM (the screen can't be copied from TT RAM) */
void pics_done(PICE *e, unsigned char *std, long bytes, int why)
{
	MFDB src;
	void *dst;
	char a[40];

	if (!std) {
		snprintf(a, sizeof a, "why %d", why ? why : PIC_MEMORY);
		failed(e, why, a);
		return;
	}
	if (in_st_ram(std) && (planes == 1 || planes > 8)) {
		/* one plane, or pixels: the standard bitmap is the screen's own */
		dst = std;
		std = NULL;
		e->heap = 1;
	} else if (!(dst = bm_alloc(bytes, &e->heap))) {
		free(std);
		snprintf(a, sizeof a, "ST RAM %ld", bytes);
		failed(e, PIC_MEMORY, a);
		return;
	}
	memset(&src, 0, sizeof src);
	src.fd_w = (short)(((e->w + 15) / 16) * 16);
	src.fd_h = (short)e->h;
	src.fd_wdwidth = (short)((e->w + 15) / 16);
	src.fd_nplanes = planes;
	src.fd_stand = 1;
	src.fd_addr = std ? std : dst;
	e->bm = src;
	e->bm.fd_addr = dst;
	e->bm.fd_stand = 0;
	if (std && (planes == 1 || planes > 8))
		memcpy(dst, std, (size_t)bytes);	/* in TT RAM: copied to ST RAM as it is */
	else if (std)
		vr_trnfm(vdi_h, &src, &e->bm);
	free(std);
	e->ready = e->h;
	e->state = PICS_READY;
	log_event("picture", "ready", NULL);
}

/* src's bitmap made w x h, each pixel the nearest of src's (a picture
   enlarged at once, while a sharp one is made: decided 8 Nov 2026); out a bitmap the screen copies from, device
   format; *heap as bm_alloc's. 0, or -1 (memory) */
int pics_enlarge(const PICE *src, int w, int h, MFDB *out, int *heap)
{
	const MFDB *sb = &src->bm;
	int np = sb->fd_nplanes, p;
	long swd = sb->fd_wdwidth, dwd = (w + 15) / 16, y, x, prev = -1;
	long splane = swd * 2 * (long)sb->fd_h, dplane = dwd * 2 * (long)h;
	long bpp = np > 8 ? pics_pixbits() / 8 : 0;		/* (true colour's bytes a pixel) */
	long bytes = np > 8 ? dwd * 16 * bpp * h : dwd * 2 * (long)np * h;
	unsigned char *sstd = NULL, *dstd = NULL, *dev;
	long *xs;
	unsigned long *tab = NULL;
	int nb;
	MFDB a, b;

	if (!sb->fd_addr || src->state != PICS_READY || w <= 0 || h <= 0 || sb->fd_w <= 0 || sb->fd_h <= 0 ||
	    (np == 4 && planes == 8))	/* (a page in 16 colours on 256: the sharp one comes) */
		return -1;
	if (!(xs = malloc((size_t)w * sizeof *xs)))
		return -1;
	for (x = 0; x < w; x++)
		xs[x] = x * (long)src->w / w;
	/* the zoom's steps (1.5, 2, 3, 4 times exactly): a source byte's 8
	   pixels become nb by a table, a row in a few hundred lookups rather
	   than a test a pixel (5 s for a page at 200 % on the emulated Falcon) */
	nb = 0;
	if ((long)w * 2 == (long)src->w * 3)
		nb = 12;
	else if (w == src->w * 2)
		nb = 16;
	else if (w == src->w * 3)
		nb = 24;
	else if (w == src->w * 4)
		nb = 32;
	if (nb && !(tab = malloc(256 * sizeof *tab)))
		nb = 0;
	if (nb) {
		int v, b, k;

		for (v = 0; v < 256; v++) {
			unsigned long t = 0;

			for (k = 0; k < nb; k++) {
				b = k * 8 / nb;		/* (the source pixel nearest: as xs[] has it) */
				t = t << 1 | ((v >> (7 - b)) & 1);
			}
			tab[v] = t;
		}
	}
	if (!(dev = bm_alloc(bytes, heap))) {
		free(xs);
		return -1;
	}
	memset(&a, 0, sizeof a);
	a.fd_w = (short)(dwd * 16);
	a.fd_h = (short)h;
	a.fd_wdwidth = (short)dwd;
	a.fd_nplanes = (short)np;
	if (np > 8 && bpp == 2) {
		/* (chunky: a pixel a word) */
		const unsigned short *sp = sb->fd_addr;
		unsigned short *dp = (unsigned short *)dev;

		for (y = 0; y < h; y++) {
			long sy = y * (long)src->h / h;

			if (sy == prev)
				memcpy(dp + y * dwd * 16, dp + (y - 1) * dwd * 16, (size_t)dwd * 32);
			else
				for (x = 0; x < w; x++)
					dp[y * dwd * 16 + x] = sp[sy * swd * 16 + xs[x]];
			prev = sy;
		}
	} else if (np > 8) {
		/* (chunky: a pixel 3 or 4 bytes) */
		const unsigned char *sp = sb->fd_addr;
		unsigned char *dp = dev;
		long srow = swd * 16 * bpp, drow = dwd * 16 * bpp;

		for (y = 0; y < h; y++) {
			long sy = y * (long)src->h / h;

			if (sy == prev)
				memcpy(dp + y * drow, dp + (y - 1) * drow, (size_t)drow);
			else
				for (x = 0; x < w; x++)
					memcpy(dp + y * drow + x * bpp, sp + sy * srow + xs[x] * bpp, (size_t)bpp);
			prev = sy;
		}
	} else {
		/* (planes apart, the standard format: the device's turned to it
		   and back, but on one plane, where they are the same) */
		if (np > 1) {
			if (!(sstd = malloc((size_t)(splane * np))) || !(dstd = malloc((size_t)(dplane * np)))) {
				free(sstd);
				free(xs);
				free(tab);
				if (*heap)
					free(dev);
				else
					Mfree(dev);
				return -1;
			}
			b = *sb;
			b.fd_addr = sstd;
			b.fd_stand = 1;
			vr_trnfm(vdi_h, (MFDB *)sb, &b);
		}
		{
			const unsigned char *S = np > 1 ? sstd : sb->fd_addr;
			unsigned char *D = np > 1 ? dstd : dev;

			for (y = 0; y < h; y++) {
				long sy = y * (long)src->h / h;

				for (p = 0; p < np; p++) {
					unsigned char *dr = D + p * dplane + y * dwd * 2;

					if (sy == prev)
						memcpy(dr, dr - dwd * 2, (size_t)dwd * 2);
					else if (nb) {
						/* a byte's 8 pixels to nb at once (the table),
						   streamed out a byte at a time */
						const unsigned char *sr = S + p * splane + sy * swd * 2;
						unsigned long acc = 0;
						int bits = 0;
						long i, o = 0, n = (src->w + 7) / 8, lim = dwd * 2;

						for (i = 0; i < n && o < lim; i++) {
							unsigned long v = tab[sr[i]];
							int k = nb;

							while (k > 0) {
								int take = k > 16 ? 16 : k;

								acc = acc << take | (v >> (k - take) & ((1UL << take) - 1));
								bits += take;
								k -= take;
								while (bits >= 8 && o < lim) {
									dr[o++] = (unsigned char)(acc >> (bits - 8));
									bits -= 8;
								}
							}
						}
						if (bits > 0 && o < lim)
							dr[o++] = (unsigned char)(acc << (8 - bits));
						while (o < lim)
							dr[o++] = 0;
					} else {
						const unsigned char *sr = S + p * splane + sy * swd * 2;

						memset(dr, 0, (size_t)dwd * 2);
						for (x = 0; x < w; x++)
							if (sr[xs[x] >> 3] & (0x80 >> (xs[x] & 7)))
								dr[x >> 3] |= (unsigned char)(0x80 >> (x & 7));
					}
				}
				prev = sy;
			}
		}
		if (np > 1) {
			a.fd_addr = dstd;
			a.fd_stand = 1;
			b = a;
			b.fd_addr = dev;
			b.fd_stand = 0;
			vr_trnfm(vdi_h, &a, &b);
			free(sstd);
			free(dstd);
		}
	}
	free(xs);
	free(tab);
	*out = a;
	out->fd_addr = dev;
	out->fd_stand = 0;
	return 0;
}

void pics_enlarge_free(MFDB *m, int heap)
{
	if (m->fd_addr) {
		if (heap)
			free(m->fd_addr);
		else
			Mfree(m->fd_addr);
	}
	m->fd_addr = NULL;
}

/* the font or the window changed: the pictures are made again at their new sizes */
void pics_forget(void)
{
	int i;

	for (i = 0; i < npics; i++)
		if (cache[i].state != PICS_DECODING)
			let_go(&cache[i]);
}

void pics_exit(void)
{
	pics_forget();
	if (pal) {
		pic_pal_free(pal);
		free(pal);
		pal = NULL;
	}
}

/* the view moved to pages p0 to p1 (#96): the pictures it asked for on
   the pages it passed over and left, not begun, are forgotten (asked for
   again when drawn again); those ahead of it and those under way stay */
void pics_unwant_outside(long p0, long p1)
{
	int i;

	EPAD(EPAD_PU);
	for (i = 0; i < npics; i++)
		if (cache[i].state == PICS_WANTED && !cache[i].ahead && (cache[i].page < p0 || cache[i].page > p1))
			let_go(&cache[i]);
}

/* a new document's pictures: none (epdoc.h); their slots on its heap, -1
   no memory */
int pics_doc_init(void)
{
	return (cache = calloc(MAXPICS, sizeof *cache)) ? 0 : -1;
}

/* the slots given back (its pictures already let go: doc_close) */
void pics_doc_free(void)
{
	free(cache);
	cache = NULL;
}
