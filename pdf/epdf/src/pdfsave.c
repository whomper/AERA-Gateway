/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfsave.c - a PDF written from pages of one or more PDFs (pdfsave.h).
 *
 * The file: its header, then each page and what it reaches (pdfcopy.c, a
 * copy for each document), one /Pages over them all, the catalog, the first
 * document's /Info, and a classic cross-reference table. Written through
 * cvio (the host's stdio or GEMDOS) in pieces of 16 KB.
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdfsave.h"
#include "pdfcopy.h"
#include "conv/cvio.h"

#define WBUF 16384

typedef struct {
	void *h;
	long pos;			/* bytes written (and held) so far */
	long *off;			/* each object's offset (0 not written) */
	long cap, next;
	unsigned char *buf;
	long blen;
	int bad;
	int (*progress)(void *u, long done, long total);
	void *u;
	long total;
	PCOPY **cp;
	int ncp;
} SW;

static void sw_drain(SW *w)
{
	if (w->blen && !w->bad && cv_write(w->h, w->buf, w->blen) != w->blen)
		w->bad = 1;
	w->blen = 0;
}

static void sw_bytes(void *u, const void *b, long n)
{
	SW *w = u;
	const unsigned char *p = b;

	w->pos += n;
	while (n > 0 && !w->bad) {
		long k = WBUF - w->blen < n ? WBUF - w->blen : n;

		memcpy(w->buf + w->blen, p, (size_t)k);
		w->blen += k;
		p += k;
		n -= k;
		if (w->blen == WBUF)
			sw_drain(w);
	}
}

static void sw_str(SW *w, const char *s)
{
	sw_bytes(w, s, (long)strlen(s));
}

static long sw_new(void *u)
{
	SW *w = u;

	if (w->next >= w->cap) {
		long nc = w->cap * 2 + 256, i;
		long *q = realloc(w->off, (size_t)nc * sizeof *q);

		if (!q) {
			w->bad = 1;
			return w->next++;
		}
		for (i = w->cap; i < nc; i++)
			q[i] = 0;
		w->off = q;
		w->cap = nc;
	}
	return w->next++;
}

static void sw_begin(void *u, long num)
{
	SW *w = u;
	char b[24];

	if (num > 0 && num < w->cap)
		w->off[num] = w->pos;
	snprintf(b, sizeof b, "%ld 0 obj\n", num);
	sw_str(w, b);
}

static int sw_turn(void *u)
{
	SW *w = u;
	long done = 0;
	int i;

	if (!w->progress)
		return 0;
	for (i = 0; i < w->ncp; i++)
		if (w->cp[i])
			done += pcopy_done(w->cp[i]);
	return w->progress(w->u, done < w->total ? done : w->total, w->total);
}

static void hex_into(char *o, size_t cap, const char *s)
{
	size_t k = 0;

	if (cap < 3)
		return;
	o[k++] = '<';
	for (; *s && k + 3 < cap; s++)
		k += (size_t)snprintf(o + k, cap - k, "%02X", (unsigned char)*s);
	o[k++] = '>';
	o[k] = 0;
}

/* a converted document's catalog /AERA (NULL none) */
static POBJ *aera_of(PDOC *d)
{
	return d->prepared && d->root ? pd_get(d, d->root, "AERA") : NULL;
}

static int has_name(PDOC *d, POBJ *arr, const char *name)
{
	long i;

	for (i = 0; arr && arr->t == PO_ARR && i < arr->a; i++) {
		POBJ *x = pdf_res(d, &arr->u.v[i]);

		if (pdf_is_name(x, name))
			return 1;
	}
	return 0;
}

int pdf_save(const char *path, PDOC **docs, int ndocs, const PSPAGE *pages, long n, const PSAVEOPT *o,
	     char *err, int errlen)
{
	SW w;
	PCOUT out;
	long pagesnum, catnum, i, xref, info = -1;
	int k, r = 0, all_prep = 1;
	char b[160];
	static const char *const parts[] = { "Text", "Pictures", "Drawings", "PageMono", "PageColour", "Original" };

	memset(&w, 0, sizeof w);
	w.buf = malloc(WBUF);
	w.cp = calloc((size_t)ndocs, sizeof *w.cp);
	w.ncp = ndocs;
	if (!w.buf || !w.cp) {
		free(w.buf);
		free(w.cp);
		snprintf(err, errlen, "not enough memory");
		return -1;
	}
	w.next = 1;
	w.progress = o ? o->progress : NULL;
	w.u = o ? o->u : NULL;
	for (k = 0; k < ndocs; k++) {
		long used = 0;

		for (i = 0; i < n; i++)
			used += pages[i].doc == k;
		if (used && docs[k]->npages > 0)
			w.total += docs[k]->size / docs[k]->npages * used;
	}
	out.u = &w;
	out.new_obj = sw_new;
	out.begin = sw_begin;
	out.bytes = sw_bytes;
	out.turn = sw_turn;
	out.deflate = NULL;
	w.h = cv_create(path);
	if (!w.h) {
		free(w.buf);
		free(w.cp);
		snprintf(err, errlen, "the file can't be made");
		return -1;
	}
	sw_bytes(&w, "%PDF-1.7\n%\xE2\xE3\xCF\xD3\n", 15);
	pagesnum = sw_new(&w);
	catnum = sw_new(&w);
	/* every page's number first, so links between the pages hold */
	for (i = 0; i < n && !r; i++) {
		int dk = pages[i].doc;

		if (dk < 0 || dk >= ndocs) {
			snprintf(err, errlen, "a page from no document");
			r = -1;
			break;
		}
		if (!w.cp[dk] && !(w.cp[dk] = pcopy_new(docs[dk], &out, err, errlen)))
			r = -1;
		else if (pcopy_page_num(w.cp[dk], pages[i].page) < 0) {
			snprintf(err, errlen, "page %ld isn't there", pages[i].page + 1);
			r = -1;
		}
		if (!aera_of(docs[dk]))
			all_prep = 0;
	}
	if (!r && n > 0 && docs[pages[0].doc]->trailer) {
		POBJ *ir = pd_getraw(docs[pages[0].doc]->trailer, "Info");

		if (ir && ir->t == PO_REF)
			info = pcopy_ref(w.cp[pages[0].doc], ir->a);
	}
	for (i = 0; i < n && !r; i++) {
		PDOC *d = docs[pages[i].doc];
		char aera[600], *ap = NULL;

		/* a converted page's own /Source: its original and its page there */
		if (d->prepared && d->src_name[0]) {
			char nm[140], pt[330];
			POBJ *a = aera_of(d), *src = a ? pd_get(d, a, "Source") : NULL;
			long np = src ? pd_int(d, src, "Pages", -1) : -1;

			hex_into(nm, sizeof nm, d->src_name);
			hex_into(pt, sizeof pt, d->src_path);
			snprintf(aera, sizeof aera, "/Source << /Name %s /Bytes %ld%s%s /Pages %ld /Page %ld >>", nm,
				 d->src_bytes, d->src_path[0] ? " /Path " : "", d->src_path[0] ? pt : "", np,
				 pages[i].page + 1);
			ap = aera;
		}
		if (pcopy_page(w.cp[pages[i].doc], pages[i].page, pagesnum, ap) < 0) {
			snprintf(err, errlen, "%s", pcopy_err(w.cp[pages[i].doc])[0] ? pcopy_err(w.cp[pages[i].doc]) :
				 "a page can't be read");
			r = -1;
		} else
			r = pcopy_flush(w.cp[pages[i].doc]);
		if (r == -1)
			snprintf(err, errlen, "%s", pcopy_err(w.cp[pages[i].doc]));
		if (w.bad && !r) {
			snprintf(err, errlen, "the disk is full or can't be written");
			r = -1;
		}
	}
	for (k = 0; k < ndocs && !r; k++)
		if (w.cp[k] && (r = pcopy_flush(w.cp[k])) == -1)
			snprintf(err, errlen, "%s", pcopy_err(w.cp[k]));
	if (!r) {
		sw_begin(&w, pagesnum);
		snprintf(b, sizeof b, "<< /Type /Pages /Count %ld /Kids [", n);
		sw_str(&w, b);
		for (i = 0; i < n; i++) {
			snprintf(b, sizeof b, "%s%ld 0 R", i % 10 ? " " : "\n", pcopy_page_num(w.cp[pages[i].doc], pages[i].page));
			sw_str(&w, b);
		}
		sw_str(&w, "] >>\nendobj\n");
		sw_begin(&w, catnum);
		snprintf(b, sizeof b, "<< /Type /Catalog /Pages %ld 0 R", pagesnum);
		sw_str(&w, b);
		if (all_prep && n > 0) {
			/* a converted file still: what every page carries */
			PDOC *d0 = docs[pages[0].doc];
			POBJ *a0 = aera_of(d0);
			const char *photos = pd_name(d0, a0, "Photos"), *to = d0->tr_to;
			unsigned p;

			for (i = 0; i < n; i++) {
				PDOC *d = docs[pages[i].doc];
				const char *ph = pd_name(d, aera_of(d), "Photos");

				if (!photos || !ph || strcmp(photos, ph))
					photos = NULL;
				if (strcmp(to, d->tr_to))
					to = "";
			}
			sw_str(&w, " /AERA << /Type /AERAPrepared /Version 1 /Creator ");
			sw_str(&w, o && o->creator ? o->creator : "(EPDF)");
			sw_str(&w, " /Prepared [");
			for (p = 0; p < sizeof parts / sizeof parts[0]; p++) {
				int every = 1;

				for (k = 0; k < ndocs; k++) {
					int used = 0;

					for (i = 0; i < n && !used; i++)
						used = pages[i].doc == k;
					if (used && !has_name(docs[k], pd_get(docs[k], aera_of(docs[k]), "Prepared"), parts[p]))
						every = 0;
				}
				if (every) {
					sw_str(&w, " /");
					sw_str(&w, parts[p]);
				}
			}
			sw_str(&w, " ]");
			if (photos) {
				sw_str(&w, " /Photos /");
				sw_str(&w, photos);
			}
			if (to[0]) {
				sw_str(&w, " /Translate << /To /");
				sw_str(&w, to);
				sw_str(&w, " >>");
			}
			sw_str(&w, " >>");
		}
		sw_str(&w, " >>\nendobj\n");
		xref = w.pos;
		snprintf(b, sizeof b, "xref\n0 %ld\n0000000000 65535 f \n", w.next);
		sw_str(&w, b);
		for (i = 1; i < w.next; i++) {
			if (w.off[i])
				snprintf(b, sizeof b, "%010ld 00000 n \n", w.off[i]);
			else
				snprintf(b, sizeof b, "0000000000 00001 f \n");
			sw_bytes(&w, b, 20);
		}
		snprintf(b, sizeof b, "trailer\n<< /Size %ld /Root %ld 0 R", w.next, catnum);
		sw_str(&w, b);
		if (info > 0) {
			snprintf(b, sizeof b, " /Info %ld 0 R", info);
			sw_str(&w, b);
		}
		snprintf(b, sizeof b, " >>\nstartxref\n%ld\n%%%%EOF\n", xref);
		sw_str(&w, b);
		sw_drain(&w);
		if (w.bad) {
			snprintf(err, errlen, "the disk is full or can't be written");
			r = -1;
		}
	}
	if (cv_close(w.h) && !r) {
		snprintf(err, errlen, "the disk is full or can't be written");
		r = -1;
	}
	if (r)
		cv_remove(path);
	for (k = 0; k < ndocs; k++)
		pcopy_free(w.cp[k]);
	free(w.cp);
	free(w.off);
	free(w.buf);
	return r;
}
