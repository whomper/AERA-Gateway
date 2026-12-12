/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfdoc.c - opening a document and the page tree.
 */
#include <stdlib.h>
#include <string.h>
#include "pdf.h"
#include "pdfint.h"

static void set_err(PDOC *d, const char *s)
{
	strncpy(d->err, s, sizeof d->err - 1);
	d->err[sizeof d->err - 1] = 0;
}

static int check_root(PDOC *d)
{
	POBJ *root, *pages;

	if (!d->trailer)
		return 0;
	root = pd_get(d, d->trailer, "Root");
	if (!root || root->t != PO_DICT)
		return 0;
	pages = pd_get(d, root, "Pages");
	if (!pages || pages->t != PO_DICT)
		return 0;
	d->root = root;
	return 1;
}

static void start_crypt(PDOC *d)
{
	POBJ *enc = d->trailer ? pd_get(d, d->trailer, "Encrypt") : NULL;

	if (enc && !d->crypt) {
		POBJ *id = pd_get(d, d->trailer, "ID");

		int r = pc_open(d, enc, id);

		d->encrypted = r == 0 ? 1 : r == 2 ? 2 : 3;
		/* what was read before the key was known is read again */
		memset(d->cache, 0, sizeof d->cache);
	}
}

int pdf_open(PDOC *d, const char *path)
{
	return pdf_open_hook(d, path, NULL, NULL);
}

int pdf_open_hook(PDOC *d, const char *path, int (*stop)(void *ctx), void *ctx)
{
	unsigned char head[1024];
	long n, i;

	memset(d, 0, sizeof *d);
	d->stop = stop;
	d->stop_ctx = ctx;
	d->os_num = -1;
	d->h = pdf_os_open(path, &d->size);
	if (!d->h) {
		set_err(d, "cannot open the file");
		return -1;
	}
	d->wcap = pdf_os_window();
	d->win = pdf_malloc(d, d->wcap);
	d->owin = pdf_malloc(d, POWIN);
	if (!d->win || !d->owin) {
		set_err(d, "no memory");
		return -1;
	}
	d->cur = &d->doc_a;
	n = pdf_rd(d, 0, head, sizeof head);
	for (i = 0; i + 8 < n; i++)
		/* "%PDF-1.x" or "%PDF-2.0" (ISO 32000-2): the version only for the log, 1.x as x, 2.x as 1x */
		if (memcmp(head + i, "%PDF-", 5) == 0 && (head[i + 5] == '1' || head[i + 5] == '2') && head[i + 6] == '.') {
			d->ver = (head[i + 5] - '1') * 10 + head[i + 7] - '0';
			break;
		}
	if (i + 8 >= n) {
		set_err(d, "not a PDF file");
		return -1;
	}
	if (xref_load(d) == 0) {
		start_crypt(d);
		if (d->encrypted >= 2 || check_root(d))
			goto ok;
		/* the table loads but leads nowhere: rebuild */
	}
	{
		long r0 = d->st.reads;

		(void)r0;
		memset(d->cache, 0, sizeof d->cache);
		if (xref_rebuild(d) != 0) {
			set_err(d, "damaged: no catalogue found");
			return -1;
		}
		start_crypt(d);
		if (d->encrypted < 2 && !check_root(d)) {
			set_err(d, "damaged: no page tree");
			return -1;
		}
	}
ok:
	if (d->encrypted == 2) {
		set_err(d, "encrypted: needs a password");
		return -2;
	}
	if (d->encrypted == 3) {
		set_err(d, "encrypted in a way this can't read");
		return -1;
	}
	{
		/* a converted PDF: the catalog's /AERA, a version this reads */
		POBJ *a = d->root ? pd_get(d, d->root, "AERA") : NULL;

		if (a && a->t == PO_DICT && pdf_is_name(pd_get(d, a, "Type"), "AERAPrepared") &&
		    pd_int(d, a, "Version", 0) == 1) {
			POBJ *t = pd_get(d, a, "Translate");
			const char *nm = t && t->t == PO_DICT ? pd_name(d, t, "To") : NULL;

			POBJ *so = pd_get(d, a, "Source"), *sn, *sp;

			d->prepared = 1;
			{
				POBJ *pr = pd_get(d, a, "Prepared");
				long k;

				for (k = 0; pr && pr->t == PO_ARR && k < pr->a; k++)
					if (pdf_is_name(pdf_res(d, &pr->u.v[k]), "Original"))
						d->has_original = 1;
			}
			if (nm && strlen(nm) < sizeof d->tr_to)
				strcpy(d->tr_to, nm);
			if (so && so->t == PO_DICT) {
				sn = pd_get(d, so, "Name");
				sp = pd_get(d, so, "Path");
				if (sn && sn->t == PO_STR && sn->a > 0 && sn->a < (int32_t)sizeof d->src_name)
					memcpy(d->src_name, sn->u.p, (size_t)sn->a + 1);
				if (sp && sp->t == PO_STR && sp->a > 0 && sp->a < (int32_t)sizeof d->src_path)
					memcpy(d->src_path, sp->u.p, (size_t)sp->a + 1);
				d->src_bytes = pd_int(d, so, "Bytes", -1);
			}
		}
	}
	d->cur = &d->a;
	return 0;
}

static long ref_num(POBJ *o)
{
	return o && o->t == PO_REF ? o->a : -1;
}

int pdf_prepared_page(PDOC *d, long n, SBUF *text, PPREP *pp)
{
	POBJ *res, *box, *pg, *a, *t;
	long rot;
	const char *term = NULL;

	pp->mono = pp->colour = -1;
	pp->trans = -1;
	pp->utext = -1;
	pp->from[0] = '\0';
	pp->same = 0;
	pp->w = 612;
	pp->h = 792;
	if (!d->prepared || !(pg = pdf_page(d, n, &res, &box, &rot)))
		return -1;
	if (box && box->t == PO_ARR && box->a >= 4) {
		POBJ *x0 = pa_at(box, 0), *y0 = pa_at(box, 1), *x1 = pa_at(box, 2), *y1 = pa_at(box, 3);
		long v[4];
		int k;
		POBJ *e[4] = { x0, y0, x1, y1 };

		for (k = 0; k < 4; k++)
			v[k] = e[k]->t == PO_INT ? e[k]->a : e[k]->t == PO_REAL ? e[k]->a >> 16 : 0;
		pp->w = v[2] - v[0];
		pp->h = v[3] - v[1];
	}
	a = pd_get(d, pg, "AERA");
	if (!a || a->t != PO_DICT)
		return -1;
	pp->mono = ref_num(pd_getraw(a, "Mono"));
	pp->colour = ref_num(pd_getraw(a, "Colour"));
	pp->dbl = ref_num(pd_getraw(a, "Double"));
	{
		/* each one's own pixels */
		long *const o[3] = { &pp->mono, &pp->colour, &pp->dbl };
		long *const wh[3][2] = { { &pp->mono_w, &pp->mono_h }, { &pp->colour_w, &pp->colour_h },
					 { &pp->dbl_w, &pp->dbl_h } };
		int k;

		for (k = 0; k < 3; k++) {
			POBJ *im = *o[k] >= 0 ? pdf_get(d, *o[k]) : NULL;

			*wh[k][0] = im && im->t == PO_DICT ? pd_int(d, im, "Width", 0) : 0;
			*wh[k][1] = im && im->t == PO_DICT ? pd_int(d, im, "Height", 0) : 0;
		}
	}
	pp->trans = ref_num(pd_getraw(a, "Translation"));
	pp->utext = ref_num(pd_getraw(a, "Unicode"));
	{
		const char *nm = pd_name(d, a, "From");

		if (nm && !strcmp(nm, "Same"))
			pp->same = 1;
		else if (nm && strlen(nm) < sizeof pp->from)
			strcpy(pp->from, nm);
	}
	t = pd_get(d, a, "Text");
	if (!t || t->t != PO_DICT)
		return -1;
	if (pdf_stream(d, t, ref_num(pd_getraw(a, "Text")), text, &term, 4L << 20) != 0 || term)
		return -1;
	return 0;
}

static int prepared_stream(PDOC *d, long obj, SBUF *text)
{
	POBJ *t = obj >= 0 ? pdf_get(d, obj) : NULL;
	const char *term = NULL;

	if (!t || t->t != PO_DICT)
		return -1;
	if (pdf_stream(d, t, obj, text, &term, 4L << 20) != 0 || term)
		return -1;
	return 0;
}

int pdf_prepared_translation(PDOC *d, const PPREP *pp, SBUF *text)
{
	return prepared_stream(d, pp->trans, text);
}

int pdf_prepared_unicode(PDOC *d, const PPREP *pp, SBUF *text)
{
	return prepared_stream(d, pp->utext, text);
}

int pdf_prepared_marks(PDOC *d, long n, long *v, int max)
{
	POBJ *res, *box, *pg, *a, *m;
	long rot, i;
	int k = 0;

	if (!d->prepared || !(pg = pdf_page(d, n, &res, &box, &rot)))
		return 0;
	a = pd_get(d, pg, "AERA");
	m = a && a->t == PO_DICT ? pd_get(d, a, "Marks") : NULL;
	if (!m || m->t != PO_ARR)
		return 0;
	for (i = 0; i + 2 < m->a && k < max; i += 3) {
		POBJ *o = pa_at(m, i), *l = pa_at(m, i + 1), *c = pa_at(m, i + 2);

		if (!o || !l || !c || o->t != PO_INT || l->t != PO_INT || c->t != PO_INT || o->a < 0 || l->a <= 0)
			continue;
		v[3 * k] = o->a;
		v[3 * k + 1] = l->a;
		v[3 * k + 2] = c->a & 0xFFF;
		k++;
	}
	return k;
}

void pdf_close(PDOC *d)
{
	pdf_inflate_hold(d, 0);
	pdf_text_cleanup(d);
	pdf_free(d, d->pageidx, d->npages * 4);
	pdf_free(d, d->os_buf, d->os_len);
	pdf_free(d, d->os_off, d->os_n * 2 * (long)sizeof(long));
	pdf_free(d, d->xe, d->nxe * (long)sizeof(PXE));
	pdf_free(d, d->lz, d->caplz * (long)sizeof *d->lz);
	pdf_free(d, d->xx, d->capxx * (long)sizeof(PXX));
	pdf_free(d, d->win, d->wcap);
	pdf_free(d, d->owin, POWIN);
	pc_close(d);
	pa_free(d, &d->a);
	pa_free(d, &d->doc_a);
	if (d->h)
		pdf_os_close(d->h);
	d->h = NULL;
}

/* ------------------------------------------------------------------ page tree */
/* The page objects, in order. A node whose /Count equals the number of its
   kids has only pages among them, so they are taken without being read:
   a flat tree of 600 pages costs one array, not 600 objects. */
static long pages_walk(PDOC *d, POBJ *node, int32_t *idx, long n, long cap, int depth)
{
	POBJ *kids, *count;
	long i, nk;

	if (depth > 24 || !node || node->t != PO_DICT)
		return n;
	kids = pd_get(d, node, "Kids");
	if (!kids || kids->t != PO_ARR) {
		return n;
	}
	nk = kids->a;
	count = pd_get(d, node, "Count");
	if (count && count->t == PO_INT && count->a == nk) {
		for (i = 0; i < nk; i++) {
			POBJ *k = &kids->u.v[i];

			if (k->t == PO_REF) {
				if (idx && n < cap)
					idx[n] = k->a;
				n++;
			}
		}
		return n;
	}
	for (i = 0; i < nk; i++) {
		POBJ *kr = &kids->u.v[i], *k;

		if (kr->t != PO_REF)
			continue;
		k = pdf_get(d, kr->a);
		if (!k || k->t != PO_DICT)
			continue;
		if (pd_getraw(k, "Kids"))
			n = pages_walk(d, k, idx, n, cap, depth + 1);
		else {
			if (idx && n < cap)
				idx[n] = kr->a;
			n++;
		}
	}
	return n;
}

long pdf_pages(PDOC *d)
{
	POBJ *pages;
	long n, cnt;

	if (d->pageidx)
		return d->npages;
	pages = pd_get(d, d->root, "Pages");
	if (!pages)
		return -1;
	n = pages_walk(d, pages, NULL, 0, 0, 0);
	if (n <= 0)
		return -1;
	cnt = n;
	d->pageidx = pdf_malloc(d, cnt * 4);
	if (!d->pageidx)
		return -1;
	d->npages = cnt;
	if (pages_walk(d, pages, d->pageidx, 0, cnt, 0) != cnt)
		return -1;
	return cnt;
}

POBJ *pdf_page(PDOC *d, long n, POBJ **res, POBJ **box, long *rot)
{
	POBJ *pg, *p;
	int depth;

	if (pdf_pages(d) < 0 || n < 0 || n >= d->npages)
		return NULL;
	d->skip_kids = 1;
	pg = pdf_get(d, d->pageidx[n]);
	if (!pg || pg->t != PO_DICT) {
		d->skip_kids = 0;
		return NULL;
	}
	*res = NULL;
	*box = NULL;
	*rot = 0;
	{
		int have_rot = 0;

		for (p = pg, depth = 0; p && depth < 32; depth++) {
			POBJ *x, *par;

			if (!*res && (x = pd_get(d, p, "Resources")) && x->t == PO_DICT)
				*res = x;
			if (!*box && (x = pd_get(d, p, "CropBox")) && x->t == PO_ARR)
				*box = x;
			if (!*box && (x = pd_get(d, p, "MediaBox")) && x->t == PO_ARR)
				*box = x;
			if (!have_rot && (x = pd_get(d, p, "Rotate"))) {
				*rot = x->a;
				have_rot = 1;
			}
			par = pd_get(d, p, "Parent");
			if (!par || par == p)
				break;
			p = par;
		}
	}
	d->skip_kids = 0;
	if (d->use_original) {
		/* drawn as its original: the original page's own box (the copy's
		   is whole points: 595 x 842 for 595.28 x 841.89) */
		POBJ *a = pd_get(d, pg, "AERA"), *f = a && a->t == PO_DICT ? pd_get(d, a, "Original") : NULL;
		POBJ *bb = f && f->t == PO_DICT ? pd_get(d, f, "BBox") : NULL;

		if (bb && bb->t == PO_ARR && bb->a >= 4) {
			*box = bb;
			*rot = pd_int(d, f, "AERARotate", 0);
		}
	}
	return pg;
}
