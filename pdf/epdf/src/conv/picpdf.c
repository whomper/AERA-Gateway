/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * picpdf.c - a picture file made a one-page PDF for the converter
 * (decided 29 Nov 2026: EConvert converts a JPEG to an optimised PDF; its
 * page shaped as the photo shows, the longer side 842 points, A4's; a photo
 * stored on its side turned upright by its EXIF orientation).
 *
 * The page draws the JPEG as it is stored (/DCTDecode), placed by the
 * orientation's matrix, so whatever reads the PDF shows it upright. Its
 * segments are copied but for APP1 to APP13 and APP15 (EXIF with its GPS,
 * XMP, ICC and the like: nothing of the camera's or the owner's goes into
 * a file; JFIF's APP0 and Adobe's APP14, which says how CMYK is stored,
 * stay) and comments. Streamed in pieces: the photo is never held whole.
 * Takes a picture kind (pic_kind) so another kind can follow.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdf.h"
#include "pic.h"
#include "cvio.h"
#include "picpdf.h"

#define PIECE 16384

typedef struct {
	void *h;
	long size, pos;			/* the file's, where reading is */
	unsigned char b[PIECE];
	long bpos, blen;		/* b holds the file's bytes [bpos, bpos + blen) */
} RD;

static int rd_byte(RD *r)
{
	if (r->pos >= r->size)
		return -1;
	if (r->pos < r->bpos || r->pos >= r->bpos + r->blen) {
		r->bpos = r->pos;
		r->blen = pdf_os_read(r->h, r->pos, r->b, PIECE);
		if (r->blen <= 0) {
			r->blen = 0;
			return -1;
		}
	}
	return r->b[r->pos++ - r->bpos];
}

static long rd_u16(RD *r)
{
	int a = rd_byte(r), b = rd_byte(r);

	return a < 0 || b < 0 ? -1 : (long)a << 8 | b;
}

/* the EXIF orientation in an APP1 segment's n bytes at d (1 none) */
static int exif_orientation(const unsigned char *d, long n)
{
	long ifd, k, cnt;
	int be;

	if (n < 14 || memcmp(d, "Exif\0\0", 6))
		return 1;
	d += 6;
	n -= 6;
	if (!memcmp(d, "MM", 2))
		be = 1;
	else if (!memcmp(d, "II", 2))
		be = 0;
	else
		return 1;
#define U16(p) (be ? ((p)[0] << 8 | (p)[1]) : ((p)[1] << 8 | (p)[0]))
#define U32(p) (be ? ((long)(p)[0] << 24 | (long)(p)[1] << 16 | (p)[2] << 8 | (p)[3]) : \
		     ((long)(p)[3] << 24 | (long)(p)[2] << 16 | (p)[1] << 8 | (p)[0]))
	ifd = U32(d + 4);
	if (ifd < 8 || ifd + 2 > n)
		return 1;
	cnt = U16(d + ifd);
	for (k = 0; k < cnt && ifd + 2 + k * 12 + 12 <= n; k++) {
		const unsigned char *e = d + ifd + 2 + k * 12;

		if (U16(e) == 0x0112) {
			int v = U16(e + 8);

			return v >= 1 && v <= 8 ? v : 1;
		}
	}
	return 1;
#undef U16
#undef U32
}

/* where the photo's picture is, from its markers: its size, components,
   orientation and whether Adobe's APP14 is there; 0, -1 not a JPEG we read */
static int jpeg_scan(RD *r, long *w, long *h, int *comps, int *orient, int *adobe)
{
	int m;

	*w = *h = 0;
	*comps = 0;
	*orient = 1;
	*adobe = 0;
	r->pos = 2;
	for (;;) {
		long len;

		if ((m = rd_byte(r)) != 0xFF)
			return -1;
		while ((m = rd_byte(r)) == 0xFF)
			;
		if (m < 0 || m == 0xD9 || m == 0xDA)
			break;
		if (m == 0x01 || (m >= 0xD0 && m <= 0xD7))
			continue;
		len = rd_u16(r);
		if (len < 2)
			return -1;
		if (m == 0xE1 && len <= 65535) {
			unsigned char *d = malloc((size_t)len);
			long i;

			if (d) {
				for (i = 0; i < len - 2; i++)
					d[i] = (unsigned char)rd_byte(r);
				if (*orient == 1)
					*orient = exif_orientation(d, len - 2);
				free(d);
				continue;
			}
		}
		if (m == 0xEE)
			*adobe = 1;
		if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
			rd_byte(r);	/* (precision) */
			*h = rd_u16(r);
			*w = rd_u16(r);
			*comps = rd_byte(r);
			r->pos += len - 2 - 6;
			continue;
		}
		r->pos += len - 2;
	}
	return *w > 0 && *h > 0 && (*comps == 1 || *comps == 3 || *comps == 4) ? 0 : -1;
}

typedef struct {
	void *h;
	long pos;
	long off[8];
	int bad;
} WR;

static void wr(WR *w, const void *b, long n)
{
	if (!w->bad && cv_write(w->h, b, n) != n)
		w->bad = 1;
	w->pos += n;
}

static void wrs(WR *w, const char *s)
{
	wr(w, s, (long)strlen(s));
}

static void wobj(WR *w, int n)
{
	char b[16];

	w->off[n] = w->pos;
	snprintf(b, sizeof b, "%d 0 obj\n", n);
	wrs(w, b);
}

/* EPDF passes only a JPEG (PICPDF_JPEG_ONLY): pic_kind_name and libc's labs then stay out of
   EPDF.PRG, whose overlays would import them and move the code after them off its places */
#ifdef PICPDF_JPEG_ONLY
#define labs(v) ((v) < 0 ? -(v) : (v))
#endif

/* a length in points as "123.45" */
static void pts(char *b, size_t cap, long hundredths)
{
	snprintf(b, cap, "%ld.%02ld", hundredths / 100, hundredths % 100);
}

int cv_picture_pdf(int kind, const char *in, const char *out, char *err, int errlen)
{
	static RD r;
	WR w;
	long pw, ph, sw, sh, big, wpt, hpt, start, len_at, k;
	int comps, orient, adobe, m;
	char b[256], a[32], bb[32], cc[32], dd[32], ee[32], ff[32], W[32], H[32];

	if (kind != PIC_JPEG) {
#ifdef PICPDF_JPEG_ONLY
		snprintf(err, (size_t)errlen, "isn't a JPEG this reads");
#else
		snprintf(err, (size_t)errlen, "a %s picture can't be converted", pic_kind_name(kind));
#endif
		return -1;
	}
	memset(&r, 0, sizeof r);
	r.h = pdf_os_open(in, &r.size);
	if (!r.h) {
		snprintf(err, (size_t)errlen, "can't be read");
		return -1;
	}
	if (jpeg_scan(&r, &pw, &ph, &comps, &orient, &adobe)) {
		pdf_os_close(r.h);
		snprintf(err, (size_t)errlen, "isn't a JPEG this reads");
		return -1;
	}
	/* as shown: orientations 5 to 8 lie on their side */
	sw = orient >= 5 ? ph : pw;
	sh = orient >= 5 ? pw : ph;
	big = sw > sh ? sw : sh;
	wpt = (sw * 84200 + big / 2) / big;	/* hundredths of a point */
	hpt = (sh * 84200 + big / 2) / big;
	pts(W, sizeof W, wpt);
	pts(H, sizeof H, hpt);
	{
		/* the matrix placing the unit square (a b c d e f), by orientation */
		static const signed char mx[9][6] = {
			{ 0 }, { 1, 0, 0, 1, 0, 0 }, { -1, 0, 0, 1, 1, 0 }, { -1, 0, 0, -1, 1, 1 },
			{ 1, 0, 0, -1, 0, 1 }, { 0, -1, -1, 0, 1, 1 }, { 0, -1, 1, 0, 0, 1 },
			{ 0, 1, 1, 0, 0, 0 }, { 0, 1, -1, 0, 1, 0 }
		};
		const signed char *x = mx[orient];
		/* a and c scale by the page's width (x), b and d by its height (y) */
		long av = x[0] * wpt, bv = x[1] * hpt, cv = x[2] * wpt, dv = x[3] * hpt;

		snprintf(a, sizeof a, "%s%ld.%02ld", av < 0 ? "-" : "", labs(av) / 100, labs(av) % 100);
		snprintf(bb, sizeof bb, "%s%ld.%02ld", bv < 0 ? "-" : "", labs(bv) / 100, labs(bv) % 100);
		snprintf(cc, sizeof cc, "%s%ld.%02ld", cv < 0 ? "-" : "", labs(cv) / 100, labs(cv) % 100);
		snprintf(dd, sizeof dd, "%s%ld.%02ld", dv < 0 ? "-" : "", labs(dv) / 100, labs(dv) % 100);
		pts(ee, sizeof ee, x[4] * wpt);
		pts(ff, sizeof ff, x[5] * hpt);
	}
	memset(&w, 0, sizeof w);
	w.h = cv_create(out);
	if (!w.h) {
		pdf_os_close(r.h);
		snprintf(err, (size_t)errlen, "can't be written");
		return -1;
	}
	wrs(&w, "%PDF-1.4\n%\xE2\xE3\xCF\xD3\n");
	wobj(&w, 1);
	wrs(&w, "<< /Type /Catalog /Pages 2 0 R >>\nendobj\n");
	wobj(&w, 2);
	wrs(&w, "<< /Type /Pages /Kids [3 0 R] /Count 1 >>\nendobj\n");
	wobj(&w, 3);
	snprintf(b, sizeof b, "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 %s %s] /Contents 4 0 R "
		 "/Resources << /XObject << /Im0 5 0 R >> >> >>\nendobj\n", W, H);
	wrs(&w, b);
	{
		char c4[160];
		int n = snprintf(c4, sizeof c4, "q %s %s %s %s %s %s cm /Im0 Do Q", a, bb, cc, dd, ee, ff);

		wobj(&w, 4);
		snprintf(b, sizeof b, "<< /Length %d >>\nstream\n", n);
		wrs(&w, b);
		wr(&w, c4, n);
		wrs(&w, "\nendstream\nendobj\n");
	}
	wobj(&w, 5);
	snprintf(b, sizeof b, "<< /Type /XObject /Subtype /Image /Width %ld /Height %ld /BitsPerComponent 8 "
		 "/ColorSpace /%s%s /Filter /DCTDecode /Length 6 0 R >>\nstream\n", pw, ph,
		 comps == 1 ? "DeviceGray" : comps == 3 ? "DeviceRGB" : "DeviceCMYK",
		 comps == 4 && adobe ? " /Decode [1 0 1 0 1 0 1 0]" : "");
	wrs(&w, b);
	/* the JPEG's segments, but the camera's */
	start = w.pos;
	wr(&w, "\xFF\xD8", 2);
	r.pos = 2;
	for (;;) {
		long len;

		if (rd_byte(&r) != 0xFF)
			break;
		while ((m = rd_byte(&r)) == 0xFF)
			;
		if (m < 0)
			break;
		if (m == 0x01 || (m >= 0xD0 && m <= 0xD7)) {
			unsigned char mk[2] = { 0xFF, (unsigned char)m };

			wr(&w, mk, 2);
			continue;
		}
		len = rd_u16(&r);
		if (len < 2)
			break;
		if ((m >= 0xE1 && m <= 0xED) || m == 0xEF || m == 0xFE) {
			r.pos += len - 2;	/* left out */
			continue;
		}
		{
			unsigned char mk[4] = { 0xFF, (unsigned char)m, (unsigned char)(len >> 8), (unsigned char)len };

			wr(&w, mk, 4);
		}
		for (k = 0; k < len - 2; k++) {
			unsigned char ch = (unsigned char)rd_byte(&r);

			wr(&w, &ch, 1);
		}
		if (m == 0xDA) {
			/* the scan and the rest as they are, to the end */
			while (r.pos < r.size) {
				long n0;

				if (r.pos < r.bpos || r.pos >= r.bpos + r.blen) {
					r.bpos = r.pos;
					r.blen = pdf_os_read(r.h, r.pos, r.b, PIECE);
					if (r.blen <= 0)
						break;
				}
				n0 = r.bpos + r.blen - r.pos;
				wr(&w, r.b + (r.pos - r.bpos), n0);
				r.pos += n0;
			}
			break;
		}
	}
	len_at = w.pos - start;
	wrs(&w, "\nendstream\nendobj\n");
	wobj(&w, 6);
	snprintf(b, sizeof b, "%ld\nendobj\n", len_at);
	wrs(&w, b);
	{
		long x = w.pos;
		int i;

		snprintf(b, sizeof b, "xref\n0 7\n0000000000 65535 f \n");
		wrs(&w, b);
		for (i = 1; i <= 6; i++) {
			snprintf(b, sizeof b, "%010ld 00000 n \n", w.off[i]);
			wrs(&w, b);
		}
		snprintf(b, sizeof b, "trailer\n<< /Size 7 /Root 1 0 R >>\nstartxref\n%ld\n%%%%EOF\n", x);
		wrs(&w, b);
	}
	pdf_os_close(r.h);
	if (cv_close(w.h) || w.bad) {
		cv_remove(out);
		snprintf(err, (size_t)errlen, "couldn't be written (the disk full?)");
		return -1;
	}
	return 0;
}

int cv_picture_kind(const char *in)
{
	unsigned char b[16];
	long size = 0, n;
	void *h = pdf_os_open(in, &size);

	if (!h)
		return PIC_NONE;
	n = pdf_os_read(h, 0, b, sizeof b);
	pdf_os_close(h);
	return n > 0 ? pic_kind(b, n) : PIC_NONE;
}
