/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * conv.c - EConvert's converter (conv.h): a PDF in, a converted PDF out
 * (docs/CONVERTED-PDF.md).
 *
 * Each page is drawn (render.c) 640 pixels wide: the drawings found on it
 * become pictures cut from that drawing, and the page whole its mono and
 * colour pictures. Its text is read by the reader as EPDF reads it, with
 * the drawings' boxes left out (PTEXT.cut), and stored as EPDF's store
 * keeps it; its pictures decoded at the size EPDF shows them. The file is
 * written as it goes: objects one after another, the table at the end.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "conv.h"
#include "cvio.h"
#include "picpdf.h"
#include "pdfint.h"
#include "pdfcopy.h"
#include "deflate.h"
#include "../rovl/pens.h"
#include "quant.h"
#include "jpegenc.h"
#include "render.h"
#include "cvjpeg.h"
#include "charset.h"
#include "pdf.h"
#include "trpara.h"
#include "marks.h"
#include "pic.h"

#define PAGE_W 640			/* the whole page's pictures' width when the caller gives none */
#define NDRAW 16			/* drawings a page at most */
#define DRAW_ID 900000000L		/* a drawing's number in the text until it has its object */
#define TURN_PX 2048L			/* pixels between turns in w_picture's loops (4096: 55 ms of a Falcon's) */
#define GREY_PX 4096L			/* the grey test's, some 16 ms (2048 compiled it to a slower loop: 1.6 s more on CONVTEST's page 6) */

/* padding in a branch a conversion that opens never takes: the code after
   it at the same places in a 68030's instruction cache (addresses mod 256)
   as before pic_poll was set here (tools/rpad.py; render.c's RPAD) */
#ifndef VPAD_A
#define VPAD_A 248
#endif
#ifndef VPAD_G
#define VPAD_G 6		/* (grey_test's loop where 2.33 had it, mod 256) */
#endif
/* (each executed once a call: the code after grey_test and w_picture
   where 2.33 had it, mod 256; the compiler copies each onto two paths, so
   each moves what follows twice its size) */
#ifndef VPAD_GT
#define VPAD_GT 128
#endif
#ifndef VPAD_W
#define VPAD_W 238
#endif
#define VPAD_S2(n) #n
#define VPAD_S(n) VPAD_S2(n)
#if defined(__m68k__) || defined(__mc68000__)
#define VPAD(n) __asm__ volatile("bra.w 1f\n\t.skip " VPAD_S(n) "\n1:")
#else
#define VPAD(n) ((void)0)		/* (the host's build: no 68030 cache) */
#endif

int (*cv_turn)(void);
const char *cv_phase = "";
static const CVOPT *turn_o;
static int stopped;

/* the caller's turn (CVOPT.turn), for the loops and the reader's stop hook */
static int turn_now(void)
{
	/* (asked after a stop too: the closing hands the machine back) */
	if (turn_o && turn_o->turn && turn_o->turn(turn_o->u))
		stopped = 1;
	return stopped;
}

/* pic_poll's: 1 to go on (a picture's decoding turns too: EConvert's held
   the machine for a whole photo, 14 Nov 2026) */
static int pic_turn(void)
{
	return !turn_now();
}

static int reader_turn(void *ctx)
{
	(void)ctx;
	return turn_now();
}

void cv_defaults(CVOPT *o)
{
	memset(o, 0, sizeof *o);
	o->pages = CV_PAGES_MONO;
	o->photos = CV_PHOTOS_INDEXED;
	o->pic_size = CV_PIC_SCREEN;
	o->page_double = 1;
}

/* ------------------------------------------------------------------ the writer */
typedef struct {
	void *h;
	long pos;
	int bad;
	long *off;			/* each object's offset, by its number */
	long capoff;
	long next;			/* the next object number */
	unsigned char buf[8192];
	int bl;
	SBUF *hold;			/* a page's bytes kept here till it is done (w_commit), or NULL */
	/* a protected copy (CVOPT's keep_password): the file key, each stream's IV from random */
	int enc;
	unsigned char key[32];
	int (*random)(unsigned char *b, int n);
} PW;

static void w_flush(PW *w)
{
	if (w->bl && !w->bad && cv_write(w->h, w->buf, w->bl) != w->bl)
		w->bad = 1;
	w->bl = 0;
}

static void w_bytes(PW *w, const void *p, long n)
{
	const unsigned char *s = p;

	w->pos += n;
	if (w->hold) {
		if (!sb_add(w->hold, p, n))
			w->bad = 1;
		return;
	}
	while (n > 0) {
		long k = (long)sizeof w->buf - w->bl;

		if (k > n)
			k = n;
		memcpy(w->buf + w->bl, s, (size_t)k);
		w->bl += (int)k;
		s += k;
		n -= k;
		if (w->bl == (int)sizeof w->buf)
			w_flush(w);
	}
}

static void w_printf(PW *w, const char *fmt, ...)
{
	char b[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(b, sizeof b, fmt, ap);
	va_end(ap);
	if (n > (int)sizeof b - 1)
		n = (int)sizeof b - 1;
	w_bytes(w, b, n);
}

/* a page's bytes held from here (the page may be made again: w_undo) */
typedef struct {
	long pos, next;
	int bad;
} WMARK;

static void w_hold(PW *w, SBUF *b, WMARK *m)
{
	sb_init(b);
	m->pos = w->pos;
	m->next = w->next;
	m->bad = w->bad;
	w->hold = b;
}

/* what was held written out */
static void w_commit(PW *w)
{
	SBUF *b = w->hold;

	w->hold = NULL;
	if (b) {
		w->pos -= b->len;	/* (w_bytes counts them again) */
		if (b->len)
			w_bytes(w, b->s, b->len);
		sb_free(b);
	}
}

/* what was held thrown away: the file as it was at w_hold */
static void w_undo(PW *w, const WMARK *m)
{
	if (w->hold)
		sb_free(w->hold);
	w->hold = NULL;
	w->pos = m->pos;
	w->next = m->next;
	w->bad = m->bad;
}

static void hexs(char *out, const unsigned char *b, int n)
{
	static const char hx[] = "0123456789ABCDEF";
	int i;

	for (i = 0; i < n; i++) {
		out[2 * i] = hx[b[i] >> 4];
		out[2 * i + 1] = hx[b[i] & 15];
	}
	out[2 * n] = 0;
}

/* a stream's stored bytes as the file holds them: encrypted for a
   protected copy (*cipher malloc'd, the caller frees it); their length,
   -1 out of memory */
static long w_sealed(PW *w, const unsigned char *d, long n, unsigned char **cipher)
{
	unsigned char iv[16];

	*cipher = NULL;
	if (!w->enc)
		return n;
	if (!(*cipher = malloc((size_t)n + 32)) || w->random(iv, 16)) {
		free(*cipher);
		*cipher = NULL;
		w->bad = 1;
		return -1;
	}
	return pc_aes256_out(w->key, iv, d, n, *cipher);
}

/* a string for a protected copy: its bytes sealed as a stream's are
   (AESV3 seals strings too: poppler decrypts them whatever StrF says), in hex */
static void w_seal_hex(PW *w, const unsigned char *b, long n)
{
	unsigned char *e;
	long k = w_sealed(w, b, n, &e), i;
	char hx[2];

	if (k < 0)
		return;
	w_bytes(w, "<", 1);
	for (i = 0; i < k; i++) {
		hx[0] = "0123456789ABCDEF"[e[i] >> 4];
		hx[1] = "0123456789ABCDEF"[e[i] & 15];
		w_bytes(w, hx, 2);
	}
	w_bytes(w, ">", 1);
	free(e);
}

static int hexval(int c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

/* a stream's dictionary written: its hex strings (the palettes of
   /Indexed) sealed for a protected copy */
static void w_dict(PW *w, const char *dict)
{
	const char *p = dict, *q;

	if (!w->enc) {
		w_bytes(w, dict, (long)strlen(dict));
		return;
	}
	while ((q = strchr(p, '<')) != NULL) {
		if (q[1] == '<') {
			w_bytes(w, p, (long)(q + 2 - p));
			p = q + 2;
			continue;
		}
		{
			const char *e = strchr(q, '>');
			unsigned char *b;
			long n = 0;

			if (!e)
				break;
			w_bytes(w, p, (long)(q - p));
			if (!(b = malloc((size_t)(e - q) / 2 + 1))) {
				w->bad = 1;
				return;
			}
			for (q++; q + 1 < e; q += 2)
				if (hexval(q[0]) >= 0 && hexval(q[1]) >= 0)
					b[n++] = (unsigned char)(hexval(q[0]) * 16 + hexval(q[1]));
			w_seal_hex(w, b, n);
			free(b);
			p = e + 1;
		}
	}
	w_bytes(w, p, (long)strlen(p));
}

static long w_new(PW *w)
{
	return w->next++;
}

static void w_obj(PW *w, long num)
{
	if (num >= w->capoff) {
		long nc = num * 2 + 64, i;
		long *q = realloc(w->off, (size_t)nc * sizeof *q);

		if (!q) {
			w->bad = 1;
			return;
		}
		for (i = w->capoff; i < nc; i++)
			q[i] = 0;
		w->off = q;
		w->capoff = nc;
	}
	w->off[num] = w->pos;
	w_printf(w, "%ld 0 obj\n", num);
}

/* a stream object whose bytes are packed already (z: a zlib stream) */
static void w_packed(PW *w, long num, const char *dict, SBUF *z)
{
	const char *was = cv_phase;
	unsigned char *e;
	long n = w_sealed(w, (const unsigned char *)z->s, z->len, &e);

	if (n < 0)
		return;
	w_obj(w, num);
	w_bytes(w, "<< ", 3);
	w_dict(w, dict);
	w_printf(w, " /Filter /FlateDecode /Length %ld >>\nstream\n", n);
	cv_phase = "file";
	w_bytes(w, e ? (const char *)e : z->s, n);
	w_printf(w, "\nendstream\nendobj\n");
	cv_phase = was;
	free(e);
}

/* a stream object: its dictionary's own entries in dict, its bytes packed */
static void w_stream(PW *w, long num, const char *dict, const unsigned char *d, long n)
{
	SBUF z;
	const char *was = cv_phase;

	sb_init(&z);
	cv_phase = "deflate";
	if (zdeflate(d, n, &z)) {
		cv_phase = was;
		w->bad = 1;
		sb_free(&z);
		return;
	}
	w_packed(w, num, dict, &z);	/* (a palette's string is longer than w_printf's) */
	sb_free(&z);
	cv_phase = was;
}

/* a string for the file: ( ) \ escaped, the rest as it is (Latin-1) */
static void w_str(PW *w, const char *s)
{
	if (w->enc) {
		w_seal_hex(w, (const unsigned char *)s, (long)strlen(s));
		return;
	}
	w_bytes(w, "(", 1);
	for (; *s; s++) {
		if (*s == '(' || *s == ')' || *s == '\\')
			w_bytes(w, "\\", 1);
		w_bytes(w, s, 1);
	}
	w_bytes(w, ")", 1);
}

/* ------------------------------------------------------------------ pictures */
#define R8(c) ((((c) >> 11) << 3) | ((c) >> 13))
#define G8(c) (((((c) >> 5) & 63) << 2) | (((c) >> 9) & 3))
#define B8(c) ((((c) & 31) << 3) | (((c) >> 2) & 7))

/* a picture's pixels written as an image XObject: 1 bit when it is black
   and white, grey when it is grey, else 256 colours of its own */
/* a stream's object with its bytes as they are (a JPEG: DCTDecode) */
static void w_raw(PW *w, long num, const char *dict, const unsigned char *d, long n)
{
	unsigned char *e;

	if ((n = w_sealed(w, d, n, &e)) < 0)
		return;
	w_obj(w, num);
	w_bytes(w, "<< ", 3);
	w_dict(w, dict);
	w_printf(w, " /Length %ld >>\nstream\n", n);
	w_bytes(w, e ? e : d, n);
	w_printf(w, "\nendstream\nendobj\n");
	free(e);
}

/* a palette's n colours as hex at s (cap bytes with the NUL), while they
   fit; its length. (snprintf's "%02X" each: a picture's 256 colours held a
   Falcon 140 ms between turns) */
static int pal_hex(char *s, int cap, const unsigned char (*pal)[3], int n)
{
	int o = 0, k, c;

	/* (the digits in the merged strings, not an array of their own: the
	   tables after them at their places, mod 256) */
	for (k = 0; k < n && o + 7 <= cap; k++)
		for (c = 0; c < 3; c++) {
			s[o++] = "0123456789ABCDEF"[pal[k][c] >> 4];
			s[o++] = "0123456789ABCDEF"[pal[k][c] & 15];
		}
	s[o] = '\0';
	return o;
}

/* 1 when the n pixels are all grey, their mid greys counted in *mid; a
   turn every GREY_PX of them. (A function of its own: inside w_picture its
   loop's registers came out as the rest of w_picture's code allowed, and a
   change elsewhere there made it 1.6 s slower on CONVTEST's page 6) */
static int __attribute__((noinline)) grey_test(const uint16_t *px, long n, long *midp)
{
	long i0, mid = 0;
	int all = 1;

	VPAD(VPAD_G);
	for (i0 = 0; i0 < n && all; i0 += GREY_PX) {
		long e = n - i0 > GREY_PX ? i0 + GREY_PX : n;
#if (defined(__m68k__) || defined(__mc68000__)) && !defined(__mcoldfire__)
		/* 2.33's loop as its compiler made it, instruction for
		   instruction (its store to the stack included): on a 68030
		   it stays in the instruction cache where every loop compiled
		   from this C since missed it on about half its instructions,
		   CONVTEST's page 6 1.4 s slower (Hatari's profile) */
		const uint16_t *p = px + i0;
		long i = i0, spill;
		int grey;

		__asm__ volatile(
			"1:\tclrl %%d1\n\t"
			"movew %[p]@+,%%d1\n\t"
			"movel %%d1,%%d0\n\t"
			"moveq #11,%%d2\n\t"
			"asrl %%d2,%%d0\n\t"
			"lsll #3,%%d0\n\t"
			"movel %%d1,%%d2\n\t"
			"moveq #13,%%d5\n\t"
			"asrl %%d5,%%d2\n\t"
			"orl %%d2,%%d0\n\t"
			"movel %%d1,%%d2\n\t"
			"lsrl #3,%%d2\n\t"
			"moveq #3,%%d6\n\t"
			"notb %%d6\n\t"
			"andl %%d6,%%d2\n\t"
			"bfextu %%d1{#21:#2},%%d6\n\t"
			"orl %%d2,%%d6\n\t"
			"movel %%d1,%%d2\n\t"
			"lsll #3,%%d2\n\t"
			"moveq #0,%%d5\n\t"
			"notb %%d5\n\t"
			"andl %%d5,%%d2\n\t"
			"movel %%d2,%[spill]\n\t"
			"bfextu %%d1{#27:#3},%%d1\n\t"
			"orl %%d1,%%d2\n\t"
			"movel %%d0,%%d1\n\t"
			"cmpl %%d0,%%d2\n\t"
			"bles 2f\n\t"
			"movel %%d2,%%d1\n"
			"2:\tcmpl %%d1,%%d6\n\t"
			"bles 3f\n\t"
			"movel %%d6,%%d1\n"
			"3:\tcmpl %%d0,%%d2\n\t"
			"bges 4f\n\t"
			"movel %%d2,%%d0\n"
			"4:\tcmpl %%d0,%%d6\n\t"
			"bges 5f\n\t"
			"movel %%d6,%%d0\n"
			"5:\tsubl %%d0,%%d1\n\t"
			"moveq #24,%%d0\n\t"
			"cmpl %%d1,%%d0\n\t"
			"blts 8f\n\t"
			"moveaw #-49,%%a3\n\t"
			"addal %%d6,%%a3\n\t"
			"cmpaw #158,%%a3\n\t"
			"bhis 6f\n\t"
			"addql #1,%[mid]\n"
			"6:\taddql #1,%[i]\n\t"
			"cmpal %[e],%[i]\n\t"
			"bnes 1b\n\t"
			"moveq #1,%[grey]\n\t"
			"bras 9f\n"
			"8:\tmoveq #0,%[grey]\n"
			"9:"
			: [p] "+a" (p), [i] "+a" (i), [mid] "+d" (mid), [grey] "=d" (grey), [spill] "=m" (spill)
			: [e] "d" (e)
			: "d0", "d1", "d2", "d5", "d6", "a3", "cc");
		if (!grey) {
			all = 0;
			break;
		}
#else
		long i;

		for (i = i0; i < e; i++) {
			int c = px[i], r = R8(c), g = G8(c), b = B8(c), mx, mn;

			mx = r > g ? r : g;
			mx = b > mx ? b : mx;
			mn = r < g ? r : g;
			mn = b < mn ? b : mn;
			if (mx - mn > 24) {
				all = 0;
				break;
			}
			if (g > 48 && g < 208)
				mid++;
		}
		if (!all)
			break;
#endif
		turn_now();
	}
	VPAD(VPAD_GT);
	*midp = mid;
	return all;
}

/* jpeg: the batch's "JPEG (small)": a photo or a grey picture as a JPEG */
/* a picture in the screen's own pens (CVOPT.pen_n, Faster display):
   dithered once as EPDF would, kept Indexed with the pens' colours at 1, 2,
   4 or 8 bits a pixel; -1 no memory */
static int w_pens(PW *w, long num, const uint16_t *px, int pw, int ph, const CVOPT *o)
{
	static PIC_PAL pal;
	PIC_DITHER *dt;
	int bpc = o->pen_n > 16 ? 8 : o->pen_n > 4 ? 4 : o->pen_n > 2 ? 2 : 1, y, x;
	long rb = ((long)pw * bpc + 7) / 8;
	unsigned char *d, *row;
	char dict[2048];
	int k;

	pic_pal_init(&pal, o->pen_n, (const unsigned char (*)[3])o->pen_rgb);
	dt = pic_dither_open(pw, &pal);
	d = calloc((size_t)rb * ph, 1);
	row = malloc((size_t)pw);
	if (!dt || !d || !row) {
		pic_dither_close(dt);
		free(d);
		free(row);
		return -1;
	}
	if (o->pen_n <= 16) {
		/* Sharp (EPDF's, decided 5 Nov 2026): a picture of 128 colours or
		   fewer on 16 pens or fewer takes each pixel's nearest pen */
		unsigned char *seen = calloc(8192, 1);
		long n = (long)pw * ph, i, nc = 0;

		if (seen) {
			for (i = 0; i < n && nc <= 128; i++)
				if (!(seen[px[i] >> 3] & (1 << (px[i] & 7)))) {
					seen[px[i] >> 3] |= (unsigned char)(1 << (px[i] & 7));
					nc++;
				}
			free(seen);
			if (nc <= 128)
				pic_dither_sharp(dt);
		}
	}
	for (y = 0; y < ph; y++) {
		unsigned char *o8 = d + (long)y * rb;

		if ((y & 7) == 7)
			turn_now();
		pic_dither_row(dt, px + (long)y * pw, NULL, row);
		if (bpc == 8)
			memcpy(o8, row, (size_t)pw);
		else
			for (x = 0; x < pw; x++)
				o8[x * bpc >> 3] |= (unsigned char)(row[x] << (8 - bpc - (x * bpc & 7)));
	}
	pic_dither_close(dt);
	free(row);
	k = snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d "
		     "/ColorSpace [/Indexed /DeviceRGB %d <", pw, ph, o->pen_n - 1);
	k += pal_hex(dict + k, (int)sizeof dict - k - 32, (const unsigned char (*)[3])o->pen_rgb, o->pen_n);
	snprintf(dict + k, sizeof dict - (size_t)k, ">] /BitsPerComponent %d", bpc);
	w_stream(w, num, dict, d, rb * ph);
	free(d);
	return 0;
}

/* a picture's dictionary with one more entry (its /AERAShown), or as it is */
static const char *with_extra(const char *dict, const char *extra)
{
	static char b[2304];

	if (!extra || !*extra)
		return dict;
	snprintf(b, sizeof b, "%s %s", dict, extra);
	return b;
}

static int w_picture(PW *w, long num, const uint16_t *px, int pw, int ph, int jpeg, const CVOPT *pens, const char *extra)
{
	long n = (long)pw * ph, i, i0, mid = 0;
	int grey = 1;
	unsigned char *d;
	char dict[2048];

	/* (each loop over the pixels turns between blocks of TURN_PX of them,
	   nothing more inside: a 640 x 850 scan held EConvert 780 ms, 14 Nov
	   2026) */
	grey = grey_test(px, n, &mid);
	if (grey && mid * 50 < n) {
		/* black and white (a scan, a line drawing) */
		long rb = (pw + 7) / 8;
		int x, y;

		d = calloc((size_t)rb * ph, 1);
		if (!d)
			return -1;
		for (y = 0; y < ph; y++) {
			/* (a turn every 8 rows, 5120 pixels at the 640 a picture is
			   kept at: every 32, a drawing's held a Falcon 60 ms) */
			if ((y & 7) == 7)
				turn_now();
			for (x = 0; x < pw; x++)
				if (G8(px[(long)y * pw + x]) >= 128)
					d[y * rb + (x >> 3)] |= (unsigned char)(0x80 >> (x & 7));
		}
		snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray "
			 "/BitsPerComponent 1", pw, ph);
		w_stream(w, num, with_extra(dict, extra), d, rb * ph);
		free(d);
		return 0;
	}
	if (pens && pens->pen_n >= 2 && !jpeg)
		return w_pens(w, num, px, pw, ph, pens);
	if (jpeg) {
		/* a photo only: a picture of 256 colours or fewer is kept exact
		   (a chart, a drawing, a few-coloured graphic: smaller packed than
		   as a JPEG, and sharp) */
		unsigned char *seen = calloc(8192, 1);
		long nc = 0;

		if (seen) {
			for (i0 = 0; i0 < n && nc <= 256; i0 += TURN_PX) {
				long e = n - i0 > TURN_PX ? i0 + TURN_PX : n;

				for (i = i0; i < e && nc <= 256; i++)
					if (!(seen[px[i] >> 3] & (1 << (px[i] & 7)))) {
						seen[px[i] >> 3] |= (unsigned char)(1 << (px[i] & 7));
						nc++;
					}
				turn_now();
			}
			free(seen);
			if (nc <= 256)
				jpeg = 0;
		}
	}
	if (jpeg) {
		SBUF j;
		char dict[160];

		sb_init(&j);
		if (jpeg_encode(px, pw, ph, grey, 75, &j) == 0) {
			snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /%s "
				 "/BitsPerComponent 8 /Filter /DCTDecode", pw, ph, grey ? "DeviceGray" : "DeviceRGB");
			w_raw(w, num, with_extra(dict, extra), (const unsigned char *)j.s, j.len);
			sb_free(&j);
			return 0;
		}
		sb_free(&j);
	}
	if (n <= 0)
		return -1;
	d = malloc((size_t)n);
	if (!d)
		return -1;
	if (grey) {
		for (i0 = 0; i0 < n; i0 += TURN_PX) {
			long e = n - i0 > TURN_PX ? i0 + TURN_PX : n;

			for (i = i0; i < e; i++)
				d[i] = (unsigned char)((R8(px[i]) * 77 + G8(px[i]) * 150 + B8(px[i]) * 29) >> 8);
			turn_now();
		}
		snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray "
			 "/BitsPerComponent 8", pw, ph);
	} else {
		unsigned char pal[256][3], *map = malloc(65536);
		int nc, o;

		if (!map || !(nc = quant(px, n, 256, pal, map))) {
			free(map);
			free(d);
			return -1;
		}
		for (i0 = 0; i0 < n; i0 += TURN_PX) {
			long e = n - i0 > TURN_PX ? i0 + TURN_PX : n;

			for (i = i0; i < e; i++)
				d[i] = map[px[i]];
			turn_now();
		}
		free(map);
		o = snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d "
			     "/ColorSpace [/Indexed /DeviceRGB %d <", pw, ph, nc - 1);
		o += pal_hex(dict + o, (int)sizeof dict - o - 32, (const unsigned char (*)[3])pal, nc);
		snprintf(dict + o, sizeof dict - (size_t)o, ">] /BitsPerComponent 8");
	}
	VPAD(VPAD_W);
	w_stream(w, num, with_extra(dict, extra), d, n);
	free(d);
	return 0;
}

/* pixels turned as the page shows them (PIMG_V, PIMG_H) */
static void flip_px(uint16_t *px, int w, int h, int flip)
{
	int x, y;

	if (flip & PIMG_H)
		for (y = 0; y < h; y++)
			for (x = 0; x < w / 2; x++) {
				uint16_t t = px[(long)y * w + x];

				px[(long)y * w + x] = px[(long)y * w + w - 1 - x];
				px[(long)y * w + w - 1 - x] = t;
			}
	if (flip & PIMG_V)
		for (y = 0; y < h / 2; y++)
			for (x = 0; x < w; x++) {
				uint16_t t = px[(long)y * w + x];

				px[(long)y * w + x] = px[(long)(h - 1 - y) * w + x];
				px[(long)(h - 1 - y) * w + x] = t;
			}
}

/* the size a picture of wpt x hpt points is stored at: a point a pixel,
   at most cap wide */
static void stored_size(long wpt, long hpt, int cap, int *pw, int *ph)
{
	long w = wpt < cap ? wpt : cap, h;

	if (w < 1)
		w = 1;
	h = hpt * w / (wpt > 0 ? wpt : 1);
	if (h < 1)
		h = 1;
	if (h > 4L * cap)
		h = 4L * cap;
	*pw = (int)w;
	*ph = (int)h;
}

/* a part of the canvas (a drawing) at pw x ph, each pixel the average of
   those it covers */
/* the canvas holding rows y .. y + n - 1 of page pg: drawn again from the
   band they start in when it holds a band elsewhere (only on a machine
   short of memory: CVOPT.canvas_max); 0 ok */
static int band_at(RPAGE *r, long pg, int y, int n)
{
	if (y >= r->c.y0 && y + n <= r->c.y0 + r->c.rows)
		return 0;
	return render_page_from(r, pg, r->c.w, y & ~7);
}

static uint16_t *crop(RPAGE *r, long pg, const RCLIP *b, int pw, int ph)
{
	const RCANVAS *c = &r->c;
	uint16_t *o = malloc((size_t)pw * ph * 2);
	int x, y, bw = b->x1 - b->x0, bh = b->y1 - b->y0;

	if (!o || bw <= 0 || bh <= 0) {
		free(o);
		return NULL;
	}
	for (y = 0; y < ph; y++) {
		int y0 = b->y0 + (int)((long)y * bh / ph), y1 = b->y0 + (int)((long)(y + 1) * bh / ph);

		if ((y & 15) == 15)
			turn_now();

		if (y1 <= y0)
			y1 = y0 + 1;
		if (y1 > c->h)
			y1 = c->h;
		if (y0 < y1 && band_at(r, pg, y0, y1 - y0)) {
			free(o);
			return NULL;
		}
		for (x = 0; x < pw; x++) {
			int x0 = b->x0 + (int)((long)x * bw / pw), x1 = b->x0 + (int)((long)(x + 1) * bw / pw), i, j;
			long r = 0, g = 0, bl = 0, n = 0;

			if (x1 <= x0)
				x1 = x0 + 1;
			for (j = y0; j < y1 && j < c->h; j++)
				for (i = x0; i < x1 && i < c->w; i++) {
					uint16_t p = c->px[(long)(j - c->y0) * c->w + i];

					r += R8(p);
					g += G8(p);
					bl += B8(p);
					n++;
				}
			if (!n)
				n = 1;
			o[(long)y * pw + x] = (uint16_t)((((r / n) & 0xF8) << 8) | (((g / n) & 0xFC) << 3) | ((bl / n) >> 3));
		}
	}
	return o;
}

/* ------------------------------------------------------------------ the converter */
typedef struct {
	long src;			/* the original's image object */
	int pw, flip;
	long obj;
	long sk;			/* Faster display: the size it shows at, its points (w << 16 | h); 0 none */			/* its object here */
} PICMAP;

typedef struct {
	PW w;
	PDOC d;
	RPAGE r;
	const CVOPT *o;
	CVSTAT *st;
	long font;			/* Helvetica's object */
	PICMAP *pm;
	long npm, cappm;
	long npages;
	long *pages;			/* each page's object */
	int short_mem;			/* the page was refused memory somewhere (made worse or not at all) */
	int page_w, pic_w;		/* the whole page's width, a picture's most (CVOPT's)*/
	int banded;			/* the canvas in bands for the rest of the file */
	/* translated: the languages the pages were in, and how many each */
	char tr_code[8][8];
	long tr_count[8];
	long tr_pages, tr_same;
	/* the original pages kept (CVOPT.keep_original): the copier, and the
	   page being made's /Original object (-1 none) */
	PCOPY *cp;
	long orig_obj;
} CV;

/* the page's text as read, in UTF-8, where the Atari's set lost letters
   (more '?' in txt than in src: Greek and the like): its /Unicode stream's
   object, for EPDF's own translation of the copy (CONVERTED-PDF.md); -1
   none (nothing lost) */
static long unicode_page(PW *w, const char *txt, long len, const char *src, long srclen)
{
	long qa = 0, qu = 0, i, obj;

	for (i = 0; i < len; i++)
		qa += txt[i] == '?';
	for (i = 0; i < srclen; i++)
		qu += src[i] == '?';
	if (qa <= qu)
		return -1;
	obj = w_new(w);
	w_stream(w, obj, "", (const unsigned char *)src, srclen);
	return obj;
}

/* page n's text translated (CVOPT's translate): its /Translation stream's
   object (-1: none, the page was in translate_to already or had nothing
   to send), *from its language; -3 the translator failed (CVSTAT's
   tr_fail) or memory */
static long translate_page(CV *c, const char *txt, long len, const char *src, long srclen, char from[8])
{
	TPARA tp;
	char *u = NULL, *at;
	long ul = 0, al, obj = -1;
	int rc, k;

	from[0] = 0;
	/* (the page's own UTF-8 for what the Atari's set lost: Greek and the like) */
	if (tp_split_u(txt, len, src, srclen, &tp))
		return -3;
	if (tp.nsend == 0) {
		tp_free(&tp);
		return -1;
	}
	cv_phase = "translate";
	rc = c->o->translate(c->o->u, c->o->translate_to, tp.utf8, tp.ulen, &u, &ul, from);
	if (rc) {
		c->st->tr_fail = rc;
		free(u);
		tp_free(&tp);
		return -3;
	}
	from[7] = 0;
	c->tr_pages++;
	if (!strcmp(from, "same"))
		c->tr_same++;
	else {
		for (k = 0; k < 8 && c->tr_code[k][0] && strcmp(c->tr_code[k], from); k++)
			;
		if (k < 8) {
			strcpy(c->tr_code[k], from);
			c->tr_count[k]++;
		}
		at = tp_join(txt, len, &tp, u ? u : "", ul, &al);
		if (!at) {
			c->st->tr_fail = 1;	/* (its paragraphs didn't match what was sent) */
			free(u);
			tp_free(&tp);
			return -3;
		}
		obj = w_new(&c->w);
		w_stream(&c->w, obj, "", (const unsigned char *)at, al);
		free(at);
	}
	free(u);
	tp_free(&tp);
	return obj;
}

static void flip_px(uint16_t *px, int w, int h, int flip);

/* a picture turned a quarter (PIMG_T): its rows made its columns, the
   first row the leftmost column; 0, -1 no memory */
static int turn_pic(PIC *p)
{
	long n = (long)p->w * p->h, x, y;
	unsigned short *q = malloc((size_t)n * sizeof *q);
	unsigned char *a = p->alpha ? malloc((size_t)n) : NULL;
	int t;

	if (!q || (p->alpha && !a)) {
		free(q);
		free(a);
		return -1;
	}
	for (y = 0; y < p->h; y++)
		for (x = 0; x < p->w; x++) {
			q[x * p->h + y] = p->px[y * p->w + x];
			if (a)
				a[x * p->h + y] = p->alpha[y * p->w + x];
		}
	free(p->px);
	p->px = q;
	if (a) {
		free(p->alpha);
		p->alpha = a;
	}
	t = p->w;
	p->w = p->h;
	p->h = t;
	return 0;
}

/* image src as the page shows it, w x h: made the other way round and
   turned where it is placed a quarter turned (PIMG_T), then flipped */
static PIC *image_shown(CV *c, long src, int w, int h, int flip, int *why)
{
	PIC *p;

	if (!(flip & PIMG_T))
		p = cv_image(&c->d, src, w, h, why);
	else {
		p = cv_image(&c->d, src, h, w, why);
		if (p && p->w == h && p->h == w && turn_pic(p)) {
			pic_free(p);
			*why = PIC_MEMORY;
			return NULL;
		}
	}
	if (p && p->w == w && p->h == h)
		flip_px(p->px, w, h, flip);
	return p;
}

/* Faster display: a picture's copy at the size EPDF's text view shows it
   (docview.c's pic_rows: its width in points up to the column, its height
   by the pixels' shape), dithered once in the screen's pens (w_pens); the
   picture written after it names it /AERAShown. A black-and-white picture
   has none (EPDF copies its bits already). Its object, or -1 */
static long w_shown(CV *c, PW *w, long src, PIC *p, long wpt, long hpt, int flip)
{
	long col = c->o->pen_col > 0 ? c->o->pen_col : c->page_w, x, y, mid = 0, obj;
	int aspect = c->o->pen_aspect > 0 ? c->o->pen_aspect : 16, why = 0, r;
	PIC *q = p;

	if (wpt <= 0 || hpt <= 0)
		return -1;
	if (grey_test(p->px, (long)p->w * p->h, &mid) && mid * 50 < (long)p->w * p->h)
		return -1;
	x = wpt < col ? wpt : col;
	y = x * hpt / wpt * 16 / aspect;
	if (y < 1)
		y = 1;
	if (x != p->w || y != p->h) {
		q = image_shown(c, src, (int)x, (int)y, flip, &why);
		if (!q || q->w != x || q->h != y) {
			pic_free(q);
			return -1;
		}
	}
	obj = w_new(w);
	r = w_pens(w, obj, q->px, (int)x, (int)y, c->o);
	if (q != p)
		pic_free(q);
	return r ? -1 : obj;
}

static long pic_known(CV *c, long src, int pw, int flip, long sk)
{
	long i;

	/* (with Faster display a picture shown at two sizes is written twice,
	   each with its /AERAShown at its size: the showcase's page 6) */
	for (i = 0; i < c->npm; i++)
		if (c->pm[i].src == src && c->pm[i].pw == pw && c->pm[i].flip == flip && c->pm[i].sk == sk)
			return c->pm[i].obj;
	return -1;
}

static void pic_remember(CV *c, long src, int pw, int flip, long obj, long sk)
{
	if (c->npm == c->cappm) {
		long nc = c->cappm ? c->cappm * 2 : 64;
		PICMAP *q = realloc(c->pm, (size_t)nc * sizeof *q);

		if (!q)
			return;
		c->pm = q;
		c->cappm = nc;
	}
	c->pm[c->npm].src = src;
	c->pm[c->npm].pw = pw;
	c->pm[c->npm].flip = flip;
	c->pm[c->npm].obj = obj;
	c->pm[c->npm].sk = sk;
	c->npm++;
}

/* the text set in Helvetica for viewers that don't know the format: from
   the page's top, the largest size from 10 points down to 6 that fits */
typedef struct {
	long obj;
	long wpt, hpt;
} XPIC;

static long helv_w(const char *s, long n, int fs)
{
	long w = 0, i;

	for (i = 0; i < n; i++) {
		unsigned long u = atari_to_uni((unsigned char)s[i]);
		int k = pdf_helv_width(u < 256 ? (int)u : '?');

		w += k ? k : 556;
	}
	return w * fs / 1000;
}

/* the text's lines laid out at size fs in width wid: the height it takes
   (points); with out, the content written */
static long layout(const char *t, long n, int fs, long wid, long top, const XPIC *xp, int nxp, SBUF *out)
{
	long y = top, i = 0, lead = fs + fs / 5;

	while (i < n) {
		long e = i, ln;

		while (e < n && t[e] != '\n' && t[e] != '\r')
			e++;
		ln = e - i;
		if (ln > 0 && (unsigned char)t[i] == 0x7F) {
			/* a picture's line: drawn at its size, scaled to the width */
			long obj = atol(t + i + 1), k;

			for (k = 0; k < nxp; k++)
				if (xp[k].obj == obj) {
					long pw = xp[k].wpt, ph = xp[k].hpt;

					if (pw > wid) {
						ph = ph * wid / pw;
						pw = wid;
					}
					y -= ph;
					if (out)
						sb_printf(out, "q %ld 0 0 %ld 36 %ld cm /I%ld Do Q\n", pw, ph, y, obj);
					y -= fs / 2;
					break;
				}
		} else {
			/* words onto lines as wide as the page lets them */
			long a = i;

			while (a < e) {
				long b = a, last = -1;

				while (b < e && helv_w(t + a, b - a + 1, fs) <= wid) {
					if (t[b] == ' ')
						last = b;
					b++;
				}
				if (b < e && last > a)
					b = last + 1;
				if (b == a)
					b = a + 1;
				y -= lead;
				if (out) {
					long k;

					sb_printf(out, "BT /F1 %d Tf 36 %ld Td (", fs, y);
					for (k = a; k < b; k++) {
						unsigned long u = atari_to_uni((unsigned char)t[k]);
						char ch = u < 256 && u >= 32 ? (char)u : '?';

						if (ch == '(' || ch == ')' || ch == '\\')
							sb_addc(out, '\\');
						sb_addc(out, ch);
					}
					sb_adds(out, ") Tj ET\n");
				}
				a = b;
			}
			if (ln == 0 || (e < n && t[e] == '\n'))
				y -= fs / 3;	/* (a paragraph's end) */
		}
		i = e < n ? e + 1 : e;
	}
	return top - y;
}

/* a page with colour on it (a pixel in four, each row in four; a few
   red words aren't): one without has no colour picture, EPDF shows its
   mono one (a novel's 330 pages in 16 colours were 22 MB) */
static int has_colour(RPAGE *r, long pg)
{
	const RCANVAS *cv = &r->c;
	long y, x, n = 0;

	for (y = 0; y < cv->h; y += 4) {
		if (band_at(r, pg, (int)y, 1))
			return 0;
		for (x = 0; x < cv->w; x += 4) {
			uint16_t p = cv->px[(y - cv->y0) * cv->w + x];
			int r = R8(p), g = G8(p), b = B8(p), mx = r > g ? r : g, mn = r < g ? r : g;

			mx = b > mx ? b : mx;
			mn = b < mn ? b : mn;
			if (mx - mn > 48 && ++n >= 200)
				return 1;
		}
	}
	return 0;
}

static int stop_asked(CV *c, long page, long sub)
{
	if (stopped || turn_now())
		return 1;
	if (!c->o->progress)
		return 0;
	if (c->o->progress(c->o->u, page * 1000 + sub, c->npages * 1000))
		stopped = 1;
	return stopped;
}

/* ------------------------------------------------------------------ the page's /Thumb */
/* TOS's 16 colours, in their registers' order (the colour page's) */
static const unsigned char thumb_pal[16][3] = {
	{ 255, 255, 255 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 }, { 0, 0, 255 },
	{ 255, 0, 255 }, { 0, 255, 255 }, { 187, 187, 187 }, { 136, 136, 136 }, { 170, 0, 0 },
	{ 0, 170, 0 }, { 170, 170, 0 }, { 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 }, { 0, 0, 0 } };

/* the page made tw wide as its rows come (the canvas whole, or a band at a
   time as the whole page's loops walk it): each pixel the mean of the
   canvas's pixels under it (a hairline fainter than a pen's step is lost:
   the darkest of them made the text a block). The page is never drawn
   again for it: drawn again 96 wide, a 4 MB Falcon's canvas in bands
   wasn't had back for the next page (econv.py, 15 Nov 2026) */
typedef struct {
	int sw, sh, tw, th;
	int ty, next;			/* the row being made; the canvas's row it wants next */
	int *xs;
	long *acc;
	uint16_t *row;			/* the row being made, 5-6-5 */
	unsigned char *t;		/* the preview in TOS's 16 colours, 4 bits, each row as it is made
					   (the 5-6-5 page held whole, 26 KB, cost a 4 MB Falcon under
					   NVDI its page 3: econv.py, 15 Nov 2026) */
} THUMB;

static int tb_start(THUMB *b, int sw, int sh, int tw)
{
	int tx;

	memset(b, 0, sizeof *b);
	if (sw < tw || sh < 1 || sw / tw + 1 > 64)
		return -1;			/* (a cell's row of more than 64 pixels: blue's sum into red's) */
	b->sw = sw;
	b->sh = sh;
	b->tw = tw;
	b->th = (int)(((long)sh * tw + sw / 2) / sw);
	if (b->th < 1)
		b->th = 1;
	b->t = malloc((size_t)(tw + 1) / 2 * b->th);
	b->row = malloc((size_t)tw * sizeof *b->row);
	b->acc = calloc((size_t)tw * 3, sizeof *b->acc);
	b->xs = malloc((size_t)(tw + 1) * sizeof *b->xs);
	if (!b->t || !b->row || !b->acc || !b->xs) {
		free(b->t);
		free(b->row);
		free(b->acc);
		free(b->xs);
		memset(b, 0, sizeof *b);
		return -1;
	}
	for (tx = 0; tx <= tw; tx++)
		b->xs[tx] = (int)((long)tx * sw / tw);
	return 0;
}

/* rows y .. y + k - 1 of the canvas (px their first), taken only in turn;
   a turn after each row made (about TURN_PX of the canvas's pixels) */
static void tb_rows(THUMB *b, const uint16_t *px, int y, int k)
{
	int yy;

	if (!b->t || y != b->next)
		return;
	for (yy = y; yy < y + k && b->ty < b->th; yy++, px += b->sw) {
		int y1 = (int)((long)(b->ty + 1) * b->sh / b->th), tx;
		long *a = b->acc;

		/* the fields added as they lie: red and blue in one sum along the
		   row's pixels under a cell (blue's six bits of room above it hold
		   64), green in another: two ANDs and two adds a pixel (each made
		   8-bit first, CONVTEST 2.8 s a page on a Falcon) */
		for (tx = 0; tx < b->tw; tx++, a += 3) {
			const uint16_t *q = px + b->xs[tx], *e = px + b->xs[tx + 1];
			unsigned long rb = 0, g = 0;

			while (q < e) {
				unsigned int c = *q++;

				rb += c & 0xF81Fu;
				g += c & 0x07E0u;
			}
			a[0] += (long)(rb >> 11);
			a[1] += (long)(g >> 5);
			a[2] += (long)(rb & 0x7FFu);
		}
		if (yy + 1 >= y1) {
			int y0 = (int)((long)b->ty * b->sh / b->th);
			long n = (long)(yy + 1 - y0);

			for (tx = 0; tx < b->tw; tx++) {
				long kk = (long)(b->xs[tx + 1] - b->xs[tx]) * n;
				unsigned int rr, gg, bb;

				if (kk < 1)
					kk = 1;
				rr = (unsigned int)(b->acc[tx * 3] / kk);
				gg = (unsigned int)(b->acc[tx * 3 + 1] / kk);
				bb = (unsigned int)(b->acc[tx * 3 + 2] / kk);
				b->row[tx] = (uint16_t)((rr << 11) | (gg << 5) | bb);
			}
			dither_pal_rows(b->row, b->tw, 1, b->ty, (const unsigned char (*)[3])thumb_pal, 16,
					b->t + (long)b->ty * ((b->tw + 1) / 2));
			memset(b->acc, 0, (size_t)b->tw * 3 * sizeof *b->acc);
			b->ty++;
			turn_now();
		}
	}
	b->next = yy;
}

/* the preview made whole: its 4-bit rows (the caller frees them), else
   NULL; the rest let go either way */
static unsigned char *tb_done(THUMB *b)
{
	unsigned char *t = b->t && b->ty >= b->th ? b->t : NULL;

	if (!t)
		free(b->t);
	free(b->row);
	free(b->acc);
	free(b->xs);
	memset(b, 0, sizeof *b);
	return t;
}

/* the preview (pw x ph, 4 bits a pixel, TOS's 16 colours) as its image
   XObject; its object */
static long thumb_write(PW *w, const unsigned char *dp, int pw, int ph)
{
	long rb4 = (pw + 1) / 2, obj;
	char dc[512];
	int o, q;

	obj = w_new(w);
	o = snprintf(dc, sizeof dc, "/Type /XObject /Subtype /Image /Width %d /Height %d "
		     "/ColorSpace [/Indexed /DeviceRGB 15 <", pw, ph);
	for (q = 0; q < 16; q++)
		o += snprintf(dc + o, sizeof dc - (size_t)o, "%02X%02X%02X", thumb_pal[q][0], thumb_pal[q][1], thumb_pal[q][2]);
	snprintf(dc + o, sizeof dc - (size_t)o, ">] /BitsPerComponent 4");
	w_stream(w, obj, dc, dp, rb4 * ph);
	return obj;
}

#define CV_MARKS 64			/* a page's highlighted runs kept (pdftext.c's HL_MAX boxes) */

/* the ends of the marks in at's [i, e) (a line copied as it is to txt
   from to) moved with it */
static void marks_moved(const long *a, long *t, int n, long i, long e, long to)
{
	int k;

	for (k = 0; k < n; k++)
		if (a[k] >= i && a[k] < e)
			t[k] = a[k] - i + to;
}

static int convert_page(CV *c, long n)
{
	PW *w = &c->w;
	RPAGE *r = &c->r;
	RDRAWING dw[NDRAW];
	int nd = 0, k, drawn;
	fx cut[NDRAW * 4];
	long cut_obj[NDRAW], textobj, mono = -1, colour = -1, dbl = -1, contobj, pageobj = c->pages[n], trobj = -1, thumb = -1, uobj;
	THUMB tb = { 0 };
	char trfrom[8] = "";
	PTEXT t;
	char *at = NULL;
	long alen = 0, i;
	/* its highlights (marks.h): each run's ends in at, then in txt */
	MKSPAN mk[CV_MARKS];
	long mk_a[2 * CV_MARKS], mk_t[2 * CV_MARKS];
	int nmk = 0;
	SBUF txt, cont, xo;
	XPIC xp[80];
	int nxp = 0;
	long pwpt, phpt;

	/* the page drawn: its drawings, and its whole pictures */
	cv_phase = "render";
	/* mono pages only (the default): the page drawn with the mono page's
	   crisp glyphs from the start; with colour pages too, drawn as ever
	   for them and the drawings, and again for the mono page */
	r->mono_glyphs = c->o->pages == CV_PAGES_MONO;
	drawn = render_page(r, n, c->page_w) == 0;
	if (!drawn)
		c->short_mem = 1;	/* (or damaged: made again in bands once, the same then) */
	if (drawn)
		nd = render_drawings(r, dw, NDRAW);
	pwpt = drawn ? r->pw >> 16 : 612;
	phpt = drawn ? r->ph >> 16 : 792;
	if (stop_asked(c, n, 400))
		return -2;
	for (k = 0; k < nd; k++) {
		cut[4 * k] = dw[k].x0;
		cut[4 * k + 1] = dw[k].y0;
		cut[4 * k + 2] = dw[k].x1;
		cut[4 * k + 3] = dw[k].y1;
		cut_obj[k] = DRAW_ID + k;
	}
	/* its text as EPDF reads it, the drawings left out */
	pdf_page_reset(&c->d);
	ptext_init(&t);
	t.soft = 1;
	t.pics = 1;
	t.turns = 1;
	t.marks = 1;
	t.cut = cut;
	t.cut_obj = cut_obj;
	t.ncut = nd;
	cv_phase = "text";
	pdf_page_text(&c->d, n, &t);
	for (i = 0; i < t.text.len; i++)
		if (t.text.s[i] == '\v')
			t.text.s[i] = '\r';	/* the soft break as EPDF's store keeps it */
	if (t.text.s && t.text.len > 0) {
		at = mk_to_atari(t.text.s, t.text.len, &alen, mk, CV_MARKS, &nmk);
		if (nmk)
			t.text.len = mk_strip(t.text.s, t.text.len);	/* (/Unicode, the translation) */
		for (k = 0; k < nmk; k++) {
			mk_a[2 * k] = mk[k].off;
			mk_a[2 * k + 1] = mk[k].off + mk[k].len;
			mk_t[2 * k] = mk_t[2 * k + 1] = -1;
		}
	}
	sb_init(&txt);
	sb_init(&cont);
	sb_init(&xo);
	/* the pictures: each line "\x7F<object> <w>x<h>[v][h]" made the
	   picture stored, its number this file's */
	for (i = 0; i < alen;) {
		long e = i;
		int skip = 0;

		while (e < alen && at[e] != '\n' && at[e] != '\r')
			e++;
		if (e > i && (unsigned char)at[i] == 0x7F) {
			long src = atol(at + i + 1), wpt = 0, hpt = 0, obj = -1;
			int flip = 0, pw, ph;
			const char *q = at + i + 1;

			while (q < at + e && *q != ' ')
				q++;
			if (q < at + e)
				wpt = atol(++q);
			while (q < at + e && *q != 'x')
				q++;
			if (q < at + e)
				hpt = atol(++q);
			while (q < at + e && *q >= '0' && *q <= '9')
				q++;
			for (; q < at + e; q++)
				flip |= *q == 'v' ? PIMG_V : *q == 'h' ? PIMG_H : *q == 't' ? PIMG_T : 0;
			stored_size(wpt, hpt, c->page_w, &pw, &ph);
			if (c->o->pic_size == CV_PIC_SCREEN && wpt > 0 && hpt > 0) {
				/* more pixels than its size on the page has, up to the
				   screen's (EPDF shows it at its size on the page, and
				   whole when it is clicked: decided 5 Nov): a picture its
				   own, a drawing what the page drawn gives it */
				long sw = 0;

				if (src >= DRAW_ID && src < DRAW_ID + nd)
					sw = dw[src - DRAW_ID].px.x1 - dw[src - DRAW_ID].px.x0;
				else {
					POBJ *io = pdf_get(&c->d, src), *wo = io && io->t == PO_DICT ? pd_get(&c->d, io, "Width") : NULL;

					if (flip & PIMG_T)	/* (its height the columns shown) */
						wo = io && io->t == PO_DICT ? pd_get(&c->d, io, "Height") : NULL;
					sw = wo && wo->t == PO_INT ? (long)wo->a : 0;
				}
				if (sw > pw) {
					pw = (int)(sw < c->pic_w ? sw : c->pic_w);
					ph = (int)(hpt * pw / wpt);
					if (ph < 1)
						ph = 1;
					if (ph > 4 * c->pic_w)
						ph = 4 * c->pic_w;
				}
			}
			if (src >= DRAW_ID && src < DRAW_ID + nd) {
				/* a drawing: cut from the page drawn */
				const RDRAWING *g = &dw[src - DRAW_ID];
				uint16_t *px;

				cv_phase = "drawing";
				px = crop(r, n, &g->px, pw, ph);
				if (!px)
					c->short_mem = 1;

				if (px) {
					obj = w_new(w);
					if (w_picture(w, obj, px, pw, ph, 0, NULL, NULL)) {	/* (a drawing: never a JPEG) */
						obj = -1;
						c->short_mem = 1;
					}
					free(px);
					c->st->drawings++;
				}
			} else if ((obj = pic_known(c, src, pw, flip, c->o->pen_n >= 2 ? wpt << 16 | hpt : 0)) < 0) {
				int why = 0;
				PIC *p;

				cv_phase = "picture";
				p = image_shown(c, src, pw, ph, flip, &why);
				if (!p && why == PIC_MEMORY)
					c->short_mem = 1;

				if (p && p->w == pw && p->h == ph) {
					char extra[40] = "";
					long sobj;

					sobj = c->o->pen_n >= 2 ? w_shown(c, w, src, p, wpt, hpt, flip) : -1;
					if (sobj >= 0)
						snprintf(extra, sizeof extra, "/AERAShown %ld 0 R", sobj);
					obj = w_new(w);
					if (w_picture(w, obj, p->px, pw, ph, c->o->photos == CV_PHOTOS_JPEG, NULL, extra)) {
						obj = -1;
						c->short_mem = 1;
					}
					else {
						pic_remember(c, src, pw, flip, obj, c->o->pen_n >= 2 ? wpt << 16 | hpt : 0);
						c->st->pictures++;
					}
				}
				pic_free(p);
			}
			if (obj >= 0) {
				sb_printf(&txt, "\x7F%ld %ldx%ld", obj, wpt, hpt);
				if (nxp < 80) {
					xp[nxp].obj = obj;
					xp[nxp].wpt = wpt;
					xp[nxp].hpt = hpt;
					nxp++;
				}
				sb_printf(&xo, " /I%ld %ld 0 R", obj, obj);
			} else
				skip = 1;	/* (a picture that couldn't be made: its line left out) */
		} else {
			if (nmk)
				marks_moved(mk_a, mk_t, 2 * nmk, i, e + 1, (long)txt.len);
			sb_add(&txt, at + i, e - i);
		}
		if (e < alen) {
			if (!skip)
				sb_addc(&txt, at[e]);
			e++;
		}
		i = e;
		if (stop_asked(c, n, 400 + (int)(i * 400 / (alen ? alen : 1)))) {
			free(at);
			ptext_free(&t);
			sb_free(&txt);
			sb_free(&cont);
			sb_free(&xo);
			return -2;
		}
	}
	free(at);
	for (k = 0; k < nmk; k++)
		if (mk_a[2 * k + 1] >= alen)	/* (a run to the text's end) */
			mk_t[2 * k + 1] = (long)txt.len;
	textobj = w_new(w);
	cv_phase = "write";
	w_stream(w, textobj, "", (const unsigned char *)(txt.s ? txt.s : ""), txt.len);
	uobj = unicode_page(w, txt.s, txt.len, t.text.s, t.text.len);
	if (c->o->translate_to && c->o->translate) {
		trobj = translate_page(c, txt.s ? txt.s : "", txt.len, t.text.s, t.text.len, trfrom);
		if (trobj == -3) {
			ptext_free(&t);
			sb_free(&txt);
			sb_free(&cont);
			sb_free(&xo);
			return -1;
		}
	}
	ptext_free(&t);
	/* the page's own preview, its /Thumb (ISO 32000 12.3.4; #97, 15
	   Nov 2026: every page carries one for EPDF's page strip), made from
	   the page as drawn: the canvas whole here, else as the whole page's
	   loops below walk its bands (a page in bands with no whole page asked
	   has none) */
	if (c->o->thumbs && drawn && tb_start(&tb, r->c.w, r->c.h, CV_THUMB_W) == 0) {
		cv_phase = "thumb";
		if (r->c.y0 == 0 && r->c.rows >= r->c.h)
			tb_rows(&tb, r->c.px, 0, r->c.h);
	}
	/* the page whole */
	if (drawn && c->o->pages != CV_PAGES_NONE) {
		long rb = (r->c.w + 7) / 8;
		unsigned char *d;
		char dict[256];

		/* the colour page: where the screen's pens are known (Faster
		   display, 4 to 256 of them) every page, as the Atari draws it on
		   that screen (decided 8 Dec 2026: the Gateway works exactly as
		   the Atari; a page of greys and a small logo had come as the
		   mono page); else a page with colour enough */
		if ((c->o->pages == CV_PAGES_COLOUR || c->o->pages == CV_PAGES_COLOUR_ONLY) &&
		    (c->o->pen_n >= 4 || c->o->true_colour || has_colour(r, n))) {
			/* TOS's 16 colours, in their registers' order: EPDF shows
			   the page with each colour's pen, no dither of its own */
			static const unsigned char pal_tos[16][3] = {
				{ 255, 255, 255 }, { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 }, { 0, 0, 255 },
				{ 255, 0, 255 }, { 0, 255, 255 }, { 187, 187, 187 }, { 136, 136, 136 }, { 170, 0, 0 },
				{ 0, 170, 0 }, { 170, 170, 0 }, { 0, 0, 170 }, { 170, 0, 170 }, { 0, 170, 170 }, { 0, 0, 0 } };
			/* a screen of 16 colours: its own pens where they are known */
			const unsigned char (*pal)[3] = c->o->pen_n == 16 ?
							(const unsigned char (*)[3])c->o->pen_rgb : pal_tos;
			long rb4 = (r->c.w + 1) / 2;
			int nc = 16;
			unsigned char *dp = NULL;

			if (c->o->true_colour) {
				/* a true-colour screen: the page in 8-bit RGB as drawn,
				   packed a band at a time as the 256 colours' are */
				unsigned char *band;
				SBUF zb;
				ZSTREAM *zs;

				sb_init(&zb);
				band = malloc((size_t)r->c.w * 3 * r->c.rows);
				zs = band ? zs_open(&zb) : NULL;
				if (zs) {
					int y, i, ok = 1;

					cv_phase = "colour";
					for (y = 0; ok && y < r->c.h; y += r->c.rows) {
						int k = r->c.h - y < r->c.rows ? r->c.h - y : r->c.rows;
						const uint16_t *px = r->c.px + (long)(y - r->c.y0) * r->c.w;
						unsigned char *o = band;
						long m = (long)k * r->c.w;

						if (band_at(r, n, y, k)) {
							ok = 0;
							break;
						}
						tb_rows(&tb, px, y, k);
						turn_now();
						for (i = 0; i < m; i++) {
							uint16_t p = px[i];

							*o++ = (unsigned char)R8(p);
							*o++ = (unsigned char)G8(p);
							*o++ = (unsigned char)B8(p);
						}
						if (zs_write(zs, band, m * 3))
							ok = 0;
					}
					if (zs_close(zs))
						ok = 0;
					zs = NULL;
					if (ok) {
						char dc[160];

						colour = w_new(w);
						snprintf(dc, sizeof dc, "/Type /XObject /Subtype /Image /Width %d /Height %d "
							 "/ColorSpace /DeviceRGB /BitsPerComponent 8", r->c.w, r->c.h);
						w_packed(w, colour, dc, &zb);
					}
				}
				zs_free(zs);
				sb_free(&zb);
				free(band);
				/* (refused memory: TOS's 16 colours below) */
			} else if (c->o->pen_n > 16) {
				/* for a screen of 256 colours (Faster display: its pens,
				   CVOPT.pen_n; decided 30 Nov 2026: the 16 colours'
				   pattern made a coloured page hard to read): the page in
				   those pens, a byte a pixel, dithered as w_pens does;
				   EPDF copies it as it is (pics.c's direct path), another
				   screen fits its colours as any picture's */
				unsigned char *band;
				SBUF zb;
				ZSTREAM *zs;

				/* a band's rows to the pens as render.ovl draws a page
				   (pens.c: a colour near a pen is that pen, the rest
				   diffused; common's dither diffused a grey glyph's edge
				   and thin letters lost pixels) and packed as they come
				   (the page whole at a byte a pixel, 580 KB, left a 4 MB
				   Falcon's bands no room to be drawn) */
				sb_init(&zb);
				band = malloc((size_t)r->c.w * r->c.rows);
				zs = band ? zs_open(&zb) : NULL;
				if (zs) {
					char dc[2048];
					int y, k2, i, ok = 1;

					cv_phase = "colour";
					for (y = 0; ok && y < r->c.h; y += r->c.rows) {
						int k = r->c.h - y < r->c.rows ? r->c.h - y : r->c.rows;

						if (band_at(r, n, y, k)) {
							ok = 0;
							break;
						}
						tb_rows(&tb, r->c.px + (long)(y - r->c.y0) * r->c.w, y, k);
						for (i = 0; i < k && ok; i += 8) {
							int m = k - i < 8 ? k - i : 8;

							turn_now();
							if (pens_rows(r->c.px + (long)(y - r->c.y0 + i) * r->c.w, r->c.w, m, y + i,
								      (const unsigned char (*)[3])c->o->pen_rgb, c->o->pen_n,
								      band + (long)i * r->c.w))
								ok = 0;
						}
						if (ok && zs_write(zs, band, (long)k * r->c.w))
							ok = 0;
					}
					if (zs_close(zs))
						ok = 0;
					zs = NULL;
					if (ok) {
						colour = w_new(w);
						k2 = snprintf(dc, sizeof dc, "/Type /XObject /Subtype /Image /Width %d /Height %d "
							      "/ColorSpace [/Indexed /DeviceRGB %d <", r->c.w, r->c.h, c->o->pen_n - 1);
						k2 += pal_hex(dc + k2, (int)sizeof dc - k2 - 32, (const unsigned char (*)[3])c->o->pen_rgb,
							      c->o->pen_n);
						snprintf(dc + k2, sizeof dc - (size_t)k2, ">] /BitsPerComponent 8");
						w_packed(w, colour, dc, &zb);
					}
				}
				zs_free(zs);
				sb_free(&zb);
				pens_free();
				free(band);
				/* (refused memory for a byte a pixel: TOS's 16 colours below) */
			}
			if (colour < 0) {
				dp = malloc((size_t)rb4 * r->c.h);
				if (!dp)
					c->short_mem = 1;
			}
			if (dp) {
				char dc[512];
				int o, q;

				int y;

				cv_phase = "colour";
				/* a band at a time where the canvas holds one */
				for (y = 0; y < r->c.h; y += r->c.rows) {
					int k = r->c.h - y < r->c.rows ? r->c.h - y : r->c.rows;

					if (band_at(r, n, y, k))
						break;
					tb_rows(&tb, r->c.px + (long)(y - r->c.y0) * r->c.w, y, k);
					dither_pal_rows(r->c.px + (long)(y - r->c.y0) * r->c.w, r->c.w, k, y,
							(const unsigned char (*)[3])pal, nc, dp + (long)y * rb4);
				}
				colour = w_new(w);
				o = snprintf(dc, sizeof dc, "/Type /XObject /Subtype /Image /Width %d /Height %d "
					     "/ColorSpace [/Indexed /DeviceRGB %d <", r->c.w, r->c.h, nc - 1);
				for (q = 0; q < nc; q++)
					o += snprintf(dc + o, sizeof dc - (size_t)o, "%02X%02X%02X", pal[q][0], pal[q][1], pal[q][2]);
				snprintf(dc + o, sizeof dc - (size_t)o, ">] /BitsPerComponent 4");
				w_stream(w, colour, dc, dp, rb4 * r->c.h);
				free(dp);
			}
		}
		int was = r->mono_glyphs;

		if (colour >= 0 && c->o->pages == CV_PAGES_COLOUR_ONLY)
			goto whole_done;	/* (the colour page only: no mono, no double) */
		if (!r->mono_glyphs) {
			/* drawn again with the mono page's glyphs (the colour page and
			   the drawings had the grey-edged ones) */
			r->mono_glyphs = 1;
			cv_phase = "render-mono";
			drawn = render_page(r, n, c->page_w) == 0;
		}
		rb = (r->c.w + 7) / 8;
		d = drawn ? malloc((size_t)rb * r->c.h) : NULL;
		if (!d)
			c->short_mem = 1;
		if (d) {
			int y;

			cv_phase = "mono";
			/* a band at a time where the canvas holds one (the glyphs the
			   mono page's while they are drawn again) */
			for (y = 0; y < r->c.h; y += r->c.rows) {
				int k = r->c.h - y < r->c.rows ? r->c.h - y : r->c.rows;

				if (band_at(r, n, y, k))
					break;
				tb_rows(&tb, r->c.px + (long)(y - r->c.y0) * r->c.w, y, k);
				dither_mono_rows(r->c.px + (long)(y - r->c.y0) * r->c.w, r->c.w, k, y, d + (long)y * rb);
			}
			mono = w_new(w);
			snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d /ColorSpace /DeviceGray "
				 "/BitsPerComponent 1", r->c.w, r->c.h);
			w_stream(w, mono, dict, d, rb * r->c.h);
			free(d);
		}
		{
			/* the mono page again at twice the width, where the machine
			   has room to draw it in one piece (decided 5 Nov 2026: View >
			   Pages, a click on the page shows it at double size, its text
			   twice as high); the page as wide as the window stays what
			   View > Pages shows (a 1-bit page halved spoilt its shading) */
			int dw2 = 2 * c->page_w;
			long need = (long)dw2 * (dw2 * 1414L / 1000) * 2;

			if (mono >= 0 && c->o->page_double && !c->banded && (!c->o->mem_free || c->o->mem_free() > need * 5 / 2)) {
				r->mono_glyphs = 1;
				cv_phase = "render-double";
				/* (only whole: a canvas held to bands, canvas_max, has
				   fewer rows than the page; dithered as one piece it read
				   past them, ASan with --canvas on the rigs' showcase) */
				if (render_page(r, n, dw2) == 0 && r->c.y0 == 0 && r->c.rows >= r->c.h) {
					long rb2 = (r->c.w + 7) / 8;
					unsigned char *d2 = malloc((size_t)rb2 * r->c.h);

					if (d2) {
						cv_phase = "double";
						dither_mono_rows(r->c.px, r->c.w, r->c.h, 0, d2);
						dbl = w_new(w);
						snprintf(dict, sizeof dict, "/Type /XObject /Subtype /Image /Width %d /Height %d "
							 "/ColorSpace /DeviceGray /BitsPerComponent 1", r->c.w, r->c.h);
						w_stream(w, dbl, dict, d2, rb2 * r->c.h);
						free(d2);
					}
				}
			}
		}
whole_done:
		r->mono_glyphs = was;
	}
	{
		int th = tb.th;
		unsigned char *t = tb_done(&tb);

		if (t) {
			thumb = thumb_write(w, t, CV_THUMB_W, th);
			free(t);
		}
	}
	/* what other viewers draw */
	if (colour >= 0 || mono >= 0)
		sb_printf(&cont, "q %ld 0 0 %ld 0 0 cm /%s Do Q\n", pwpt, phpt, colour >= 0 ? "Pc" : "Pm");
	else {
		int fs;
		long wid = pwpt - 72;

		for (fs = 10; fs > 6; fs--)
			if (layout(txt.s, txt.len, fs, wid, phpt - 36, xp, nxp, NULL) <= phpt - 72)
				break;
		sb_printf(&cont, "q 36 36 %ld %ld re W n\n", wid, phpt - 72);
		layout(txt.s, txt.len, fs, wid, phpt - 36, xp, nxp, &cont);
		sb_adds(&cont, "Q\n");
	}
	contobj = w_new(w);
	w_stream(w, contobj, "", (const unsigned char *)(cont.s ? cont.s : ""), cont.len);
	w_obj(w, pageobj);
	w_printf(w, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %ld %ld] /Contents %ld 0 R\n", pwpt, phpt, contobj);
	if (thumb >= 0)
		w_printf(w, "/Thumb %ld 0 R\n", thumb);
	w_printf(w, "/Resources << /Font << /F1 %ld 0 R >> /XObject <<", c->font);
	if (mono >= 0)
		w_printf(w, " /Pm %ld 0 R", mono);
	if (colour >= 0)
		w_printf(w, " /Pc %ld 0 R", colour);
	if (xo.len)
		w_bytes(w, xo.s, xo.len);
	w_printf(w, " >> >>\n/AERA << /Text %ld 0 R", textobj);
	if (mono >= 0)
		w_printf(w, " /Mono %ld 0 R", mono);
	if (colour >= 0)
		w_printf(w, " /Colour %ld 0 R", colour);
	if (dbl >= 0)
		w_printf(w, " /Double %ld 0 R", dbl);
	if (uobj >= 0)
		w_printf(w, " /Unicode %ld 0 R", uobj);
	if (nmk) {
		int any = 0;

		/* its highlights: offset and length in /Text, and the colour */
		for (k = 0; k < nmk; k++)
			if (mk_t[2 * k] >= 0 && mk_t[2 * k + 1] > mk_t[2 * k]) {
				w_printf(w, any ? " %ld %ld %u" : " /Marks [%ld %ld %u", mk_t[2 * k],
					 mk_t[2 * k + 1] - mk_t[2 * k], (unsigned)mk[k].rgb);
				any = 1;
			}
		if (any)
			w_printf(w, "]");
	}
	if (trobj >= 0)
		w_printf(w, " /Translation %ld 0 R", trobj);
	if (c->orig_obj > 0)
		w_printf(w, " /Original %ld 0 R", c->orig_obj);
	if (trfrom[0] && !strcmp(trfrom, "same"))
		w_printf(w, " /From /Same");
	else if (trfrom[0] && strspn(trfrom, "abcdefghijklmnopqrstuvwxyz") == strlen(trfrom))
		w_printf(w, " /From /%s", trfrom);
	w_printf(w, " >> >>\nendobj\n");
	sb_free(&txt);
	sb_free(&cont);
	sb_free(&xo);
	return w->bad ? -1 : 0;
}

/* the original's information kept (decided 5 Nov 2026): its title, author, subject, keywords, the program that
   made it and its dates, each string as it was (hex: UTF-16 and any
   bytes as they came); the Producer is EConvert's, which made this one */
static void w_info(CV *c)
{
	static const char *const keys[] = { "Title", "Author", "Subject", "Keywords", "Creator", "CreationDate",
					     "ModDate" };
	POBJ *info = c->d.trailer ? pd_get(&c->d, c->d.trailer, "Info") : NULL;
	int k;

	if (!info || info->t != PO_DICT)
		return;
	for (k = 0; k < (int)(sizeof keys / sizeof keys[0]); k++) {
		POBJ *v = pd_get(&c->d, info, keys[k]);
		long i;

		if (!v || v->t != PO_STR || v->a <= 0 || v->a > 2000)
			continue;
		w_printf(&c->w, "\n/%s ", keys[k]);
		if (c->w.enc) {
			w_seal_hex(&c->w, (const unsigned char *)v->u.p, v->a);
			continue;
		}
		w_printf(&c->w, "<");
		for (i = 0; i < v->a; i++)
			w_printf(&c->w, "%02X", (unsigned char)v->u.p[i]);
		w_printf(&c->w, ">");
	}
}

static const char *base_name(const char *p)
{
	const char *b = p, *s;

	for (s = p; *s; s++)
		if (*s == '/' || *s == '\\' || *s == ':')
			b = s + 1;
	return b;
}

/* the copier's way into this file (the original pages kept) */
static long po_new(void *u)
{
	return w_new(u);
}

static void po_begin(void *u, long num)
{
	w_obj(u, num);
}

static void po_bytes(void *u, const void *b, long n)
{
	w_bytes(u, b, n);
}

static int po_turn(void *u)
{
	(void)u;
	return turn_now();
}

static int po_deflate(void *u, const unsigned char *b, long n, SBUF *z)
{
	(void)u;
	return zdeflate(b, n, z);
}

static int convert_pdf(const char *in, const char *out, const CVOPT *o, CVSTAT *st, char *err, int errlen, int picture)
{
	CV *c;
	long t0 = pdf_ms(), n, xref, encobj = 0;
	int rc = 0;
	char idhex[33] = "";

	if (errlen > 0)
		err[0] = '\0';		/* (a page that failed said nothing: the alert showed what was there) */
	memset(st, 0, sizeof *st);
	c = calloc(1, sizeof *c);
	if (!c) {
		snprintf(err, (size_t)errlen, "not enough memory");
		return -1;
	}
	c->o = o;
	if (o->mem_free) {
		/* the fonts' share: a quarter of what is free, 500 KB at least
		   (render.c lets the least lately used go above it) */
		long fr = o->mem_free() / 4;

		render_font_budget = fr > 500L * 1024 ? fr : 500L * 1024;
	} else if (o->font_budget > 0)
		render_font_budget = o->font_budget;
	c->page_w = o->page_w >= 64 ? o->page_w : PAGE_W;
	c->pic_w = o->pic_w >= 64 ? o->pic_w : c->page_w;
	c->st = st;
	stopped = 0;
	turn_o = o;
	cv_turn = turn_now;
	pic_poll = pic_turn;		/* (no one else in a converter sets it: NULL after) */
	/* (opened with the turns: a big file's table, an AES-256 key) */
	if (pdf_open_hook(&c->d, in, reader_turn, c)) {
		cv_turn = NULL;
		turn_o = NULL;
		pic_poll = NULL;
		VPAD(VPAD_A);
		snprintf(err, (size_t)errlen, "%s", c->d.err[0] ? c->d.err : "can't be read");
		free(c);
		return -1;
	}
	/* a converted copy that keeps its original pages is converted from
	   them, as if from its original (the Library's master-pages, decided
	   1 Dec 2026): its own prepared pages would give a page's picture and
	   no text */
	c->d.use_original = c->d.has_original;
	if (c->d.encrypted == 2) {
		snprintf(err, (size_t)errlen, "needs a password");
		pdf_close(&c->d);
		free(c);
		return -1;
	}
	c->npages = pdf_pages(&c->d);
	if (c->npages <= 0) {
		snprintf(err, (size_t)errlen, "has no pages");
		pdf_close(&c->d);
		free(c);
		return -1;
	}
	st->pages = c->npages;
	st->in_bytes = c->d.size;
	c->d.stop = reader_turn;	/* (every few operators while a page is read or drawn) */
	c->d.stop_ctx = c;
	if (render_init(&c->r, &c->d, o->fontdir)) {
		snprintf(err, (size_t)errlen, "not enough memory");
		pdf_close(&c->d);
		free(c);
		return -1;
	}
	c->r.canvas_max = o->canvas_max;
	c->orig_obj = -1;
	if (o->keep_original) {
		static PCOUT po;

		po.u = &c->w;
		po.new_obj = po_new;
		po.begin = po_begin;
		po.bytes = po_bytes;
		po.turn = po_turn;
		po.deflate = po_deflate;
		if (!(c->cp = pcopy_new(&c->d, &po, err, errlen))) {
			render_done(&c->r);
			pdf_close(&c->d);
			free(c);
			return -1;
		}
	}
	c->w.h = cv_create(out);
	c->pages = malloc((size_t)c->npages * sizeof *c->pages);
	if (!c->w.h || !c->pages) {
		snprintf(err, (size_t)errlen, c->w.h ? "not enough memory" : "can't be written");
		rc = -1;
		goto done;
	}
	/* 1 the catalog, 2 the pages, 3 the information, 4 Helvetica; then
	   the pages' own objects, the rest as they come */
	c->w.next = 5;
	c->font = 4;
	for (n = 0; n < c->npages; n++)
		c->pages[n] = w_new(&c->w);
	if (o->keep_password && !picture) {
		/* the protected copy (LIBRARY.md): every stream sealed with this file key */
		if (!o->random || o->random(c->w.key, 32)) {
			snprintf(err, (size_t)errlen, "the protected copy couldn't be made");
			rc = -1;
			goto done;
		}
		c->w.enc = 1;
		c->w.random = o->random;
	}
	/* (AES-256 needs PDF 2.0's reader, or 1.7's extension level 3) */
	w_printf(&c->w, c->w.enc ? "%%PDF-1.7\n%%\xE2\xE3\xCF\xD3\n" : "%%PDF-1.4\n%%\xE2\xE3\xCF\xD3\n");
	for (n = 0; n < c->npages && !rc; n++) {
		if (stop_asked(c, n, 0)) {
			rc = -2;
			break;
		}
		{
			/* the page's bytes held till it is done: one refused memory
			   with the canvas whole (the fast way) is made again with it
			   in bands, and so is the rest of the file (a 4 MB Falcon's
			   2.2 MB free: a Calamus SL PDF) */
			SBUF hb;
			WMARK m;
			long npm = c->npm, pics = st->pictures, draws = st->drawings;
			/* (a page made again: its translation counted once) */
			long trp = c->tr_pages, trs = c->tr_same, trc[8];

			memcpy(trc, c->tr_count, sizeof trc);

			/* its original's object numbered before the page is held (a
			   page made again keeps it), written once the page is done */
			c->orig_obj = c->cp ? w_new(&c->w) : -1;
			w_hold(&c->w, &hb, &m);
			c->short_mem = 0;
			rc = convert_page(c, n);
			if (rc != -2 && !st->tr_fail && (c->short_mem || rc == -1) && !c->banded) {
				long fr = o->mem_free ? o->mem_free() : 0;

				w_undo(&c->w, &m);
				c->npm = npm;
				c->tr_pages = trp;
				c->tr_same = trs;
				memcpy(c->tr_count, trc, sizeof trc);
				st->pictures = pics;
				st->drawings = draws;
				c->banded = 1;
				rc_free(&c->r.c);
				fr += (long)c->page_w * (c->page_w * 1414L / 1000) * 2;	/* (the canvas just given back, about) */
				c->r.canvas_max = fr > 0 ? fr / 8 : 256L * 1024;
				w_hold(&c->w, &hb, &m);
				c->short_mem = 0;
				rc = convert_page(c, n);
			}
			if (rc == -2)
				w_undo(&c->w, &m);
			else
				w_commit(&c->w);
			if (c->orig_obj > 0 && rc == 0) {
				/* the original page, as stored (src/pdfcopy.c) */
				const char *was = cv_phase;
				int k;

				cv_phase = "original";
				pdf_page_reset(&c->d);
				if (pcopy_form(c->cp, n, c->orig_obj) < 0) {
					w_obj(&c->w, c->orig_obj);
					w_printf(&c->w, "null\nendobj\n");
				}
				k = pcopy_flush(c->cp);
				if (k == -2)
					rc = -2;
				else if (k == -1) {
					snprintf(err, (size_t)errlen, "page %ld: its original: %s", n + 1, pcopy_err(c->cp));
					rc = -1;
				}
				pdf_page_reset(&c->d);
				cv_phase = was;
			} else if (c->orig_obj > 0 && rc != -2) {
				w_obj(&c->w, c->orig_obj);
				w_printf(&c->w, "null\nendobj\n");
			}
		}
		if (!rc && stopped)
			rc = -2;
		if (rc == -1 && st->tr_fail && !err[0])
			snprintf(err, (size_t)errlen, "page %ld: %s", n + 1,
				 st->tr_fail == 2 ? "no translation into that language" :
				 st->tr_fail == 3 ? "the translation service is busy" :
				 st->tr_fail == 4 ? "the translation took too long" : "the translation failed");
		if (rc == -1 && !err[0])
			snprintf(err, (size_t)errlen, "page %ld: not enough memory (%s)", n + 1, cv_phase ? cv_phase : "");
	}
	if (rc)
		goto done;
	{
		/* the language most pages were in; every page in translate_to already */
		int k, best = -1;

		for (k = 0; k < 8 && c->tr_code[k][0]; k++)
			if (best < 0 || c->tr_count[k] > c->tr_count[best])
				best = k;
		if (best >= 0)
			strcpy(st->tr_from, c->tr_code[best]);
		else if (c->tr_same && o->translate_to)
			snprintf(st->tr_from, sizeof st->tr_from, "%s", o->translate_to);
		st->tr_same = c->tr_pages > 0 && c->tr_same == c->tr_pages;
	}
	w_obj(&c->w, 4);
	w_printf(&c->w, "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica /Encoding /WinAnsiEncoding >>\nendobj\n");
	w_obj(&c->w, 2);
	w_printf(&c->w, "<< /Type /Pages /Count %ld /Kids [", c->npages);
	for (n = 0; n < c->npages; n++)
		w_printf(&c->w, "%s%ld 0 R", n ? " " : "", c->pages[n]);
	w_printf(&c->w, "] >>\nendobj\n");
	w_obj(&c->w, 3);
	w_printf(&c->w, "<< /Producer ");
	w_str(&c->w, "EConvert 1.1 (AERA): prepared for the Atari");
	w_info(c);
	w_printf(&c->w, " >>\nendobj\n");
	w_obj(&c->w, 1);
	w_printf(&c->w, "<< /Type /Catalog /Pages 2 0 R\n/AERA << /Type /AERAPrepared /Version 1 /Creator ");
	w_str(&c->w, "EConvert 1.1");
	w_printf(&c->w, "\n/Prepared [/Text /Pictures /Drawings%s%s%s%s] /Photos /%s\n",
		 o->pages == CV_PAGES_MONO || o->pages == CV_PAGES_COLOUR ? " /PageMono" : "",
		 o->pages == CV_PAGES_COLOUR || o->pages == CV_PAGES_COLOUR_ONLY ? " /PageColour" : "",
		 o->translate_to && o->translate ? " /Translation" : "", c->cp ? " /Original" : "",
		 o->photos == CV_PHOTOS_JPEG ? "JPEG" : "Indexed");
	if (o->translate_to && o->translate)
		w_printf(&c->w, "/Translate << /To /%s >>\n", o->translate_to);
	if (picture)	/* (a photo's: no PDF to draw a page from) */
		w_printf(&c->w, ">> >>\nendobj\n");
	else {
		/* from a copy's kept original pages: the original it names, so
		   EPDF still finds it by its name and size (doc.c's find_original) */
		int theirs = c->d.use_original && c->d.src_name[0] && c->d.src_bytes >= 0;
		const char *path = o->source_path && o->source_path[0] ? o->source_path :
				   theirs && c->d.src_path[0] ? c->d.src_path : NULL;

		w_printf(&c->w, "/Source << /Name ");
		w_str(&c->w, theirs ? c->d.src_name : base_name(in));
		if (path) {
			w_printf(&c->w, " /Path ");
			w_str(&c->w, path);
		}
		w_printf(&c->w, " /Bytes %ld /Pages %ld >> >> >>\nendobj\n", theirs ? c->d.src_bytes : c->d.size,
			 c->npages);
	}
	if (c->w.enc) {
		/* the protected copy's /Encrypt (revision 6); its own strings in the clear, as every /Encrypt's */
		PCR6 r6;
		unsigned char rnd[68 + 16];
		char u[97], ue[65], ow[97], oe[65], pm[33];
		/* the original's restrictions carried (opened by its owner's password: none); the reserved bits set */
		long P = c->d.encrypted && !c->d.crypt_owner ? (long)(((unsigned long)c->d.crypt_p | 0xFFFFF0C0UL) & ~3UL) : -4L;

		memcpy(rnd, c->w.key, 32);
		if (o->random(rnd + 32, (int)sizeof rnd - 32) || pc_make_r6(&c->d, o->keep_password, rnd, P, &r6)) {
			snprintf(err, (size_t)errlen, "the protected copy couldn't be made");
			c->w.bad = 1;
		} else {
			hexs(u, r6.U, 48);
			hexs(ue, r6.UE, 32);
			hexs(ow, r6.O, 48);
			hexs(oe, r6.OE, 32);
			hexs(pm, r6.Perms, 16);
			hexs(idhex, rnd + 68, 16);
			encobj = w_new(&c->w);
			w_obj(&c->w, encobj);
			w_printf(&c->w, "<< /Filter /Standard /V 5 /R 6 /Length 256 /P %ld /EncryptMetadata true\n", P);
			w_printf(&c->w,
				 "/CF << /StdCF << /AuthEvent /DocOpen /CFM /AESV3 /Length 32 >> >> /StmF /StdCF /StrF /StdCF\n");
			w_printf(&c->w, "/U <%s>\n/UE <%s>\n", u, ue);
			w_printf(&c->w, "/O <%s>\n/OE <%s>\n/Perms <%s> >>\nendobj\n", ow, oe, pm);
			memset(&r6, 0, sizeof r6);
		}
		memset(rnd, 0, sizeof rnd);
	}
	xref = c->w.pos;
	w_printf(&c->w, "xref\n0 %ld\n0000000000 65535 f \n", c->w.next);
	for (n = 1; n < c->w.next; n++)
		w_printf(&c->w, "%010ld 00000 %c \n", n < c->w.capoff ? c->w.off[n] : 0,
			 n < c->w.capoff && c->w.off[n] ? 'n' : 'f');
	w_printf(&c->w, "trailer\n<< /Size %ld /Root 1 0 R /Info 3 0 R", c->w.next);
	if (c->w.enc)
		w_printf(&c->w, " /Encrypt %ld 0 R /ID [<%s> <%s>]", encobj, idhex, idhex);
	w_printf(&c->w, " >>\nstartxref\n%ld\n%%%%EOF\n", xref);
	w_flush(&c->w);
	if (c->w.bad) {
		snprintf(err, (size_t)errlen, "couldn't be written (the disk full?)");
		rc = -1;
	}
done:
	if (c->w.h) {
		w_flush(&c->w);
		if (cv_close(c->w.h) && !rc) {
			snprintf(err, (size_t)errlen, "couldn't be written");
			rc = -1;
		}
		st->out_bytes = c->w.pos;
		turn_now();
		if (rc) {
			cv_remove(out);
			turn_now();
		}
	}
	if (rc == -2)
		snprintf(err, (size_t)errlen, "stopped");
	pcopy_free(c->cp);
	render_done(&c->r);
	turn_now();
	pdf_close(&c->d);
	turn_now();
	cv_turn = NULL;
	turn_o = NULL;
	pic_poll = NULL;
	free(c->pages);
	free(c->w.off);
	memset(c->w.key, 0, sizeof c->w.key);
	free(c->pm);
	free(c);
	st->ms = pdf_ms() - t0;
	return rc;
}

/* a PDF, or a picture file (decided 29 Nov 2026: a JPEG) made a one-page
   PDF beside out first (its name's last letter '$'), converted, and that
   removed */
int cv_convert(const char *in, const char *out, const CVOPT *o, CVSTAT *st, char *err, int errlen)
{
	int kind = cv_picture_kind(in), rc;
	char tmp[256];
	size_t n = strlen(out);

	if (kind == PIC_NONE)
		return convert_pdf(in, out, o, st, err, errlen, 0);
	if (n < 2 || n >= sizeof tmp) {
		snprintf(err, (size_t)errlen, "can't be written");
		return -1;
	}
	memcpy(tmp, out, n + 1);
	tmp[n - 1] = '$';
	memset(st, 0, sizeof *st);
	if (cv_picture_pdf(kind, in, tmp, err, errlen))
		return -1;
	rc = convert_pdf(tmp, out, o, st, err, errlen, 1);
	cv_remove(tmp);
	return rc;
}
