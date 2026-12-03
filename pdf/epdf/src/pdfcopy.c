/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfcopy.c - pages copied from one PDF into another (pdfcopy.h).
 *
 * An object is copied from its text: the bytes from its "N G obj" (or its
 * place in an object stream) to "endobj" or "stream", token by token, a
 * reference "N G R" given the copy's number and everything else as it was
 * written (a number's digits, a string's bytes), comments left out. A
 * stream's stored bytes follow as they are, its /Length the one the reader
 * found (pdf_stream_span: a wrong one is put right). Where an object's text
 * can't be read so (its offset wrong), the reader's parse of it is written
 * instead (reals to five places).
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pdfcopy.h"
#include "pdfint.h"

#define MAP_PAGE (-2)			/* a page not copied: a reference to it is null */
#define CHUNK 16384

struct pcopy {
	PDOC *d;
	PCOUT out;
	int32_t *map;			/* d's object -> the copy's (0 not yet) */
	long nmap;
	int32_t *q;			/* d's objects to write, in the order asked */
	long nq, capq, qdone;
	long done;
	int bad;
	char err[80];
	SBUF ob;			/* the object being written */
};

static void set_err(PCOPY *c, const char *s)
{
	if (!c->bad) {
		strncpy(c->err, s, sizeof c->err - 1);
		c->err[sizeof c->err - 1] = 0;
	}
	c->bad = 1;
}

const char *pcopy_err(const PCOPY *c)
{
	return c->err;
}

long pcopy_done(const PCOPY *c)
{
	return c->done;
}

PCOPY *pcopy_new(PDOC *d, const PCOUT *out, char *err, int errlen)
{
	PCOPY *c;
	long i, np;

	if (d->encrypted) {
		snprintf(err, errlen, "the PDF is encrypted");
		return NULL;
	}
	np = pdf_pages(d);
	if (np < 0) {
		snprintf(err, errlen, "its page tree is damaged");
		return NULL;
	}
	c = calloc(1, sizeof *c);
	if (!c || !(c->map = calloc((size_t)d->nxe + 1, sizeof *c->map))) {
		free(c);
		snprintf(err, errlen, "not enough memory");
		return NULL;
	}
	c->d = d;
	c->out = *out;
	c->nmap = d->nxe;
	for (i = 0; i < np; i++)
		if (d->pageidx[i] > 0 && d->pageidx[i] < c->nmap)
			c->map[d->pageidx[i]] = MAP_PAGE;
	sb_init(&c->ob);
	return c;
}

void pcopy_free(PCOPY *c)
{
	if (!c)
		return;
	free(c->map);
	free(c->q);
	sb_free(&c->ob);
	free(c);
}

long pcopy_page_num(PCOPY *c, long n)
{
	long num;

	if (n < 0 || n >= c->d->npages)
		return -1;
	num = c->d->pageidx[n];
	if (num <= 0 || num >= c->nmap)
		return -1;
	if (c->map[num] <= 0)
		c->map[num] = (int32_t)c->out.new_obj(c->out.u);
	return c->map[num];
}

long pcopy_ref(PCOPY *c, long num)
{
	int32_t *nq;

	if (num <= 0 || num >= c->nmap)
		return -1;
	if (c->map[num] == MAP_PAGE)
		return -1;
	if (c->map[num] > 0)
		return c->map[num];
	if (c->nq == c->capq) {
		long cap = c->capq ? c->capq * 2 : 256;

		nq = realloc(c->q, (size_t)cap * sizeof *nq);
		if (!nq) {
			set_err(c, "not enough memory");
			return -1;
		}
		c->q = nq;
		c->capq = cap;
	}
	c->map[num] = (int32_t)c->out.new_obj(c->out.u);
	c->q[c->nq++] = (int32_t)num;
	return c->map[num];
}

/* ------------------------------------------------------------------ writing */
static void ob_add(PCOPY *c, const void *s, long n)
{
	if (!sb_add(&c->ob, (const char *)s, n))
		set_err(c, "not enough memory");
}

static void ob_str(PCOPY *c, const char *s)
{
	ob_add(c, s, (long)strlen(s));
}

static void ob_ref(PCOPY *c, long num)
{
	char b[24];
	long n = pcopy_ref(c, num);

	if (n < 0)
		ob_str(c, "null");
	else {
		snprintf(b, sizeof b, "%ld 0 R", n);
		ob_str(c, b);
	}
}

/* the object held in ob written out, then the stored bytes of d's stream at
   [off, off + len) when len >= 0 */
static int ob_flush(PCOPY *c, long num, long off, long len)
{
	c->out.begin(c->out.u, num);
	c->out.bytes(c->out.u, c->ob.s, c->ob.len);
	c->done += c->ob.len;
	sb_reset(&c->ob);
	if (len >= 0) {
		unsigned char *b = malloc(CHUNK);
		long k;

		if (!b) {
			set_err(c, "not enough memory");
			return -1;
		}
		c->out.bytes(c->out.u, "\nstream\n", 8);
		for (k = 0; k < len && !c->bad;) {
			long n = len - k < CHUNK ? len - k : CHUNK, got = pdf_rd(c->d, off + k, b, n);

			if (got != n) {
				set_err(c, "couldn't read the PDF");
				break;
			}
			c->out.bytes(c->out.u, b, n);
			k += n;
			c->done += n;
			if (k < len && c->out.turn && c->out.turn(c->out.u)) {
				free(b);
				return -2;
			}
		}
		free(b);
		c->out.bytes(c->out.u, "\nendstream", 10);
	}
	c->out.bytes(c->out.u, "\nendobj\n", 8);
	return c->bad ? -1 : 0;
}

/* a name with what isn't a regular character as #xx */
static void w_name(PCOPY *c, const char *s)
{
	char b[4];

	ob_add(c, "/", 1);
	for (; *s; s++) {
		unsigned char u = (unsigned char)*s;

		if (u <= 0x20 || u >= 0x7F || strchr("#()<>[]{}/%", u)) {
			snprintf(b, sizeof b, "#%02X", u);
			ob_add(c, b, 3);
		} else
			ob_add(c, s, 1);
	}
}

/* a value from the reader's parse (a page's dictionary, a fallback) */
static void w_val(PCOPY *c, const POBJ *o)
{
	char b[32];
	long i;

	if (!o) {
		ob_str(c, "null");
		return;
	}
	switch (o->t) {
	case PO_BOOL:
		ob_str(c, o->a ? "true" : "false");
		break;
	case PO_INT:
		snprintf(b, sizeof b, "%ld", (long)o->a);
		ob_str(c, b);
		break;
	case PO_REAL: {
		long v = o->a < 0 ? -(long)o->a : o->a;
		long ip = v >> 16, fr = ((v & 0xFFFF) * 100000L + 32768) >> 16;
		int k;

		if (fr >= 100000) {
			ip++;
			fr -= 100000;
		}
		k = snprintf(b, sizeof b, "%s%ld.%05ld", o->a < 0 ? "-" : "", ip, fr);
		while (k > 0 && b[k - 1] == '0')
			b[--k] = 0;
		if (k > 0 && b[k - 1] == '.')
			b[--k] = 0;
		ob_str(c, b);
		break;
	}
	case PO_STR:
		ob_add(c, "<", 1);
		for (i = 0; i < o->a; i++) {
			snprintf(b, sizeof b, "%02X", (unsigned char)o->u.p[i]);
			ob_add(c, b, 2);
		}
		ob_add(c, ">", 1);
		break;
	case PO_NAME:
		w_name(c, o->u.p);
		break;
	case PO_ARR:
		ob_add(c, "[", 1);
		for (i = 0; i < o->a; i++) {
			if (i)
				ob_add(c, " ", 1);
			w_val(c, &o->u.v[i]);
		}
		ob_add(c, "]", 1);
		break;
	case PO_DICT:
		ob_add(c, "<<", 2);
		for (i = 0; i < o->a; i++) {
			if (o->u.e[i].key[0] == '$')
				continue;
			ob_add(c, " ", 1);
			w_name(c, o->u.e[i].key);
			ob_add(c, " ", 1);
			w_val(c, &o->u.e[i].v);
		}
		ob_add(c, " >>", 3);
		break;
	case PO_REF:
		ob_ref(c, o->a);
		break;
	default:
		ob_str(c, "null");
	}
}

/* ------------------------------------------------------------------ an object's text */
enum { K_END, K_TRUNC, K_OPEN, K_CLOSE, K_STR, K_NAME, K_INT, K_WORD };

static int regular(int ch)
{
	return !(ch == 0 || ch == 9 || ch == 10 || ch == 12 || ch == 13 || ch == 32 || strchr("()<>[]{}/%", ch));
}

/* the next token at *p (whitespace and comments passed over): its kind and
   its bytes [*s, *p) */
static int tok(const unsigned char **p, const unsigned char *e, const unsigned char **s)
{
	const unsigned char *q = *p;

	for (;;) {
		while (q < e && (*q == 0 || *q == 9 || *q == 10 || *q == 12 || *q == 13 || *q == 32))
			q++;
		if (q < e && *q == '%') {
			while (q < e && *q != 10 && *q != 13)
				q++;
			continue;
		}
		break;
	}
	*s = q;
	if (q >= e) {
		*p = q;
		return K_END;
	}
	if (*q == '(') {
		int depth = 0;

		for (; q < e; q++) {
			if (*q == '\\') {
				q++;
				continue;
			}
			if (*q == '(')
				depth++;
			else if (*q == ')' && --depth == 0)
				break;
		}
		if (q >= e)
			return K_TRUNC;
		*p = q + 1;
		return K_STR;
	}
	if (*q == '<' && q + 1 < e && q[1] == '<') {
		*p = q + 2;
		return K_OPEN;
	}
	if (*q == '>' && q + 1 < e && q[1] == '>') {
		*p = q + 2;
		return K_CLOSE;
	}
	if (*q == '<') {
		while (q < e && *q != '>')
			q++;
		if (q >= e)
			return K_TRUNC;
		*p = q + 1;
		return K_STR;
	}
	if (*q == '[' || *q == '{') {
		*p = q + 1;
		return K_OPEN;
	}
	if (*q == ']' || *q == '}') {
		*p = q + 1;
		return K_CLOSE;
	}
	if (*q == '/') {
		q++;
		while (q < e && regular(*q))
			q++;
		*p = q;
		return q >= e ? K_TRUNC : K_NAME;
	}
	if (*q == '>' || *q == ')') {		/* a stray one */
		*p = q + 1;
		return K_WORD;
	}
	{
		const unsigned char *r = q;
		int digits = 1;

		while (q < e && regular(*q))
			q++;
		if (q >= e)
			return K_TRUNC;
		if (*r == '+' || *r == '-')
			r++;
		if (r == q)
			digits = 0;
		for (; r < q; r++)
			if (*r < '0' || *r > '9')
				digits = 0;
		*p = q;
		return digits ? K_INT : K_WORD;
	}
}

static int is_word(const unsigned char *s, const unsigned char *t, const char *w)
{
	size_t n = strlen(w);

	return (size_t)(t - s) == n && !memcmp(s, w, n);
}

static long num_of(const unsigned char *s, const unsigned char *t)
{
	long v = 0;
	int neg = 0;

	if (s < t && (*s == '+' || *s == '-'))
		neg = *s++ == '-';
	for (; s < t; s++)
		v = v * 10 + (*s - '0');
	return neg ? -v : v;
}

/* an object's text [b, e) copied into ob, references renumbered: in an
   object stream (one value, inobj 0) or from the file (after "N G obj",
   inobj 1; *stream set when "stream" follows its dictionary, whose /Length
   is left out for the caller's). 0; 1 cut off (more of it needed); -1 not
   an object */
static int copy_text(PCOPY *c, long num, const unsigned char *b, const unsigned char *e, int inobj, int *stream,
		     long *close_at)
{
	const unsigned char *p = b, *s, *s2, *s3;
	int k, depth = 0, started = 0, skip = 0;

	*stream = 0;
	*close_at = -1;
	if (inobj) {
		const unsigned char *q = p;

		if (tok(&q, e, &s) != K_INT || num_of(s, q) != num)
			return -1;
		if (tok(&q, e, &s) != K_INT)
			return -1;
		k = tok(&q, e, &s);
		if (k == K_TRUNC || k == K_END)
			return 1;
		if (!is_word(s, q, "obj"))
			return -1;
		p = q;
	}
	for (;;) {
		k = tok(&p, e, &s);
		if (k == K_TRUNC || (k == K_END && inobj))
			return 1;
		if (k == K_END)
			return started ? 0 : -1;
		if (inobj && depth == 0 && k == K_WORD) {
			if (is_word(s, p, "endobj"))
				return started ? 0 : -1;
			if (is_word(s, p, "stream")) {
				*stream = 1;
				return started ? 0 : -1;
			}
		}
		if (!inobj && depth == 0 && started)
			return 0;
		/* "N G R" */
		if (k == K_INT) {
			const unsigned char *q = p;
			int k2 = tok(&q, e, &s2), k3;

			if (k2 == K_TRUNC || (k2 == K_END && inobj))
				return 1;
			if (k2 == K_INT) {
				const unsigned char *q3 = q;

				k3 = tok(&q3, e, &s3);
				if (k3 == K_TRUNC || (k3 == K_END && inobj))
					return 1;
				if (k3 == K_WORD && is_word(s3, q3, "R")) {
					if (skip)
						skip = 0;
					else {
						if (c->ob.len)
							ob_add(c, " ", 1);
						ob_ref(c, num_of(s, p));
					}
					p = q3;
					started = 1;
					continue;
				}
			}
		}
		if (skip) {			/* /Length's value, left out */
			skip = 0;
			continue;
		}
		if (depth == 1 && inobj && k == K_NAME && is_word(s, p, "/Length")) {
			skip = 1;
			continue;
		}
		if (k == K_CLOSE)
			depth--;
		if (k == K_CLOSE && depth == 0 && inobj)
			*close_at = c->ob.len;
		if (c->ob.len && k != K_CLOSE)
			ob_add(c, " ", 1);
		else if (k == K_CLOSE && c->ob.len && c->ob.s[c->ob.len - 1] != '[' && c->ob.s[c->ob.len - 1] != '<')
			ob_add(c, " ", 1);
		ob_add(c, s, (long)(p - s));
		started = 1;
		if (k == K_OPEN)
			depth++;
		if (depth < 0)
			return -1;
	}
}

/* d's object num written as the copy's object to */
static int copy_obj(PCOPY *c, long num, long to)
{
	PDOC *d = c->d;
	long off = 0, n = 0, want = 4096, sz;
	const unsigned char *p;
	int where = pdf_obj_where(d, num, &off, &p, &n), r = -1, stream = 0;
	long close_at = -1;

	sb_reset(&c->ob);
	if (where == 2) {
		/* (the stream's text ends in a NUL: its last value whole) */
		r = copy_text(c, num, p, p + n + 1, 0, &stream, &close_at);
		if (r)
			sb_reset(&c->ob);
	} else if (where == 1) {
		for (;;) {
			unsigned char *b = malloc((size_t)want);

			if (!b) {
				set_err(c, "not enough memory");
				return -1;
			}
			sz = pdf_rd(d, off, b, want);
			r = sz > 0 ? copy_text(c, num, b, b + sz, 1, &stream, &close_at) : -1;
			free(b);
			if (r != 1 || off + sz >= d->size || want >= (16L << 20)) {
				if (r)
					sb_reset(&c->ob);
				break;
			}
			sb_reset(&c->ob);
			want *= 4;
		}
	}
	if (r == 0 && stream) {
		POBJ *o = pdf_get(d, num);
		long soff, slen;
		char lb[32];

		if (!o || o->t != PO_DICT || !o->flag || pdf_stream_span(d, o, &soff, &slen) || close_at < 0) {
			r = -1;
			sb_reset(&c->ob);
		} else {
			/* its /Length, the one the reader found, before the dictionary's >> */
			int k = snprintf(lb, sizeof lb, " /Length %ld", slen);
			SBUF t;

			sb_init(&t);
			if (!sb_add(&t, c->ob.s, close_at) || !sb_add(&t, lb, k) ||
			    !sb_add(&t, c->ob.s + close_at, c->ob.len - close_at)) {
				sb_free(&t);
				set_err(c, "not enough memory");
				return -1;
			}
			sb_free(&c->ob);
			c->ob = t;
			return ob_flush(c, to, soff, slen);
		}
	}
	if (r != 0) {
		/* its text not where the table says: the reader's parse of it */
		POBJ *o = pdf_get(d, num);

		if (o && o->t == PO_DICT && o->flag) {
			long soff, slen;

			if (!pdf_stream_span(d, o, &soff, &slen)) {
				long i;

				ob_add(c, "<<", 2);
				for (i = 0; i < o->a; i++) {
					const char *key = o->u.e[i].key;

					if (key[0] == '$' || !strcmp(key, "Length"))
						continue;
					ob_add(c, " ", 1);
					w_name(c, key);
					ob_add(c, " ", 1);
					w_val(c, &o->u.e[i].v);
				}
				{
					char lb[32];

					snprintf(lb, sizeof lb, " /Length %ld >>", slen);
					ob_str(c, lb);
				}
				return ob_flush(c, to, soff, slen);
			}
			o = NULL;
		}
		w_val(c, o);
	}
	return ob_flush(c, to, 0, -1);
}

int pcopy_flush(PCOPY *c)
{
	while (c->qdone < c->nq && !c->bad) {
		long num = c->q[c->qdone++];
		int r;

		/* the reader's parses of the objects written so far dropped */
		pdf_page_reset(c->d);
		r = copy_obj(c, num, c->map[num]);
		if (r == -2)
			return -2;
		if (r < 0)
			break;
		if (c->out.turn && c->out.turn(c->out.u))
			return -2;
	}
	pdf_page_reset(c->d);
	return c->bad ? -1 : 0;
}

/* ------------------------------------------------------------------ pages */
/* key's value on page pg or the first of its parents that has it, as written */
static POBJ *inherited(PDOC *d, POBJ *pg, const char *key)
{
	POBJ *p = pg, *x;
	int depth;

	for (depth = 0; p && p->t == PO_DICT && depth < 32; depth++) {
		if ((x = pd_getraw(p, key)) != NULL && x->t != PO_NULL)
			return x;
		x = pd_get(d, p, "Parent");
		if (!x || x == p)
			break;
		p = x;
	}
	return NULL;
}

int pcopy_page(PCOPY *c, long n, long parent, const char *aera)
{
	PDOC *d = c->d;
	long num = pcopy_page_num(c, n), i;
	POBJ *pg;
	static const char *const inh[] = { "Resources", "MediaBox", "CropBox", "Rotate" };
	char b[32];
	int had_aera = 0;

	if (num < 0)
		return -1;
	pdf_page_reset(d);
	d->skip_kids = 1;		/* (its parents' /Kids not parsed) */
	pg = pdf_get(d, d->pageidx[n]);
	if (!pg || pg->t != PO_DICT) {
		d->skip_kids = 0;
		set_err(c, "a page can't be read");
		return -1;
	}
	sb_reset(&c->ob);
	ob_add(c, "<<", 2);
	for (i = 0; i < pg->a; i++) {
		const char *key = pg->u.e[i].key;
		POBJ *v = &pg->u.e[i].v;

		if (key[0] == '$' || !strcmp(key, "Parent") || !strcmp(key, "B") || !strcmp(key, "StructParents"))
			continue;
		ob_add(c, " ", 1);
		w_name(c, key);
		ob_add(c, " ", 1);
		if (!strcmp(key, "AERA") && aera) {
			POBJ *a = pdf_res(d, v);
			long j;
			int has = 0;
			const char *k0 = aera + (aera[0] == '/');
			size_t kl = strcspn(k0, " /<[(");

			had_aera = 1;
			ob_add(c, "<<", 2);
			for (j = 0; a && a->t == PO_DICT && j < a->a; j++) {
				if (a->u.e[j].key[0] == '$')
					continue;
				if (strlen(a->u.e[j].key) == kl && !strncmp(a->u.e[j].key, k0, kl))
					has = 1;
				ob_add(c, " ", 1);
				w_name(c, a->u.e[j].key);
				ob_add(c, " ", 1);
				w_val(c, &a->u.e[j].v);
			}
			if (!has) {
				ob_add(c, " ", 1);
				ob_str(c, aera);
			}
			ob_add(c, " >>", 3);
		} else
			w_val(c, v);
	}
	for (i = 0; i < (long)(sizeof inh / sizeof inh[0]); i++)
		if (!pd_getraw(pg, inh[i])) {
			POBJ *v = inherited(d, pg, inh[i]);

			if (v) {
				ob_add(c, " /", 2);
				ob_str(c, inh[i]);
				ob_add(c, " ", 1);
				w_val(c, v);
			}
		}
	if (aera && !had_aera) {
		ob_str(c, " /AERA << ");
		ob_str(c, aera);
		ob_str(c, " >>");
	}
	snprintf(b, sizeof b, " /Parent %ld 0 R >>", parent);
	ob_str(c, b);
	d->skip_kids = 0;
	if (c->bad)
		return -1;
	return ob_flush(c, num, 0, -1) ? -1 : 0;
}

long pcopy_form(PCOPY *c, long n, long want)
{
	PDOC *d = c->d;
	POBJ *pg, *res, *box, *cont;
	long rot = 0, num, soff, slen, i;
	SBUF all, z;
	int r;

	pdf_page_reset(d);
	pg = pdf_page(d, n, &res, &box, &rot);
	if (!pg)
		return -1;
	num = want > 0 ? want : c->out.new_obj(c->out.u);
	sb_reset(&c->ob);
	ob_str(c, "<< /Type /XObject /Subtype /Form /BBox ");
	w_val(c, box);
	rot = ((rot % 360) + 360) % 360;
	if (rot) {
		/* the page's turn, for a reader that draws the form as the page
		   (EPDF: /AERARotate, CONVERTED-PDF.md); another viewer ignores it */
		char rb[24];

		snprintf(rb, sizeof rb, " /AERARotate %ld", rot);
		ob_str(c, rb);
	}
	ob_str(c, " /Resources ");
	{
		POBJ *rr, *a, *f = NULL;

		/* a copy drawn as its original (PDOC.use_original): the original
		   page it keeps, its /AERA /Original form, is the page's form
		   again (its box and turn came from pdf_page), not the copy's own
		   prepared page (the Library's master-pages, decided 1 Dec 2026) */
		if (d->use_original && (a = pd_get(d, pg, "AERA")) && a->t == PO_DICT &&
		    (f = pd_get(d, a, "Original")) && (f->t != PO_DICT || !f->flag))
			f = NULL;
		d->skip_kids = 1;
		rr = f ? pd_get(d, f, "Resources") : inherited(d, pg, "Resources");
		d->skip_kids = 0;
		if (rr)
			w_val(c, rr);
		else
			ob_str(c, "<< >>");
		cont = f ? f : pd_get(d, pg, "Contents");
	}
	if (cont && cont->t == PO_DICT && cont->flag && !pdf_stream_span(d, cont, &soff, &slen)) {
		/* one stream: its filters and its stored bytes as they are */
		POBJ *f = pd_getraw(cont, "Filter"), *dp = pd_getraw(cont, "DecodeParms");

		if (f) {
			ob_str(c, " /Filter ");
			w_val(c, f);
		}
		if (dp) {
			ob_str(c, " /DecodeParms ");
			w_val(c, dp);
		}
		{
			char lb[32];

			snprintf(lb, sizeof lb, " /Length %ld >>", slen);
			ob_str(c, lb);
		}
		if (c->bad)
			return -1;
		r = ob_flush(c, num, soff, slen);
		return r ? r : num;
	}
	/* several (or none): decoded and joined */
	sb_init(&all);
	sb_init(&z);
	for (i = 0; cont && (cont->t == PO_ARR ? i < cont->a : i < 1); i++) {
		POBJ *s = cont->t == PO_ARR ? pdf_res(d, &cont->u.v[i]) : NULL;
		long sn = cont->t == PO_ARR && cont->u.v[i].t == PO_REF ? cont->u.v[i].a : -1;
		SBUF one;
		const char *term = NULL;

		if (!s || s->t != PO_DICT || !s->flag)
			continue;
		sb_init(&one);
		if (pdf_stream(d, s, sn, &one, &term, 64L << 20) == 0 && !term) {
			if (!sb_add(&all, one.s, one.len) || !sb_add(&all, "\n", 1))
				set_err(c, "not enough memory");
		}
		sb_free(&one);
	}
	if (!c->bad && c->out.deflate && all.len && c->out.deflate(c->out.u, (unsigned char *)all.s, all.len, &z) == 0) {
		char lb[48];

		snprintf(lb, sizeof lb, " /Filter /FlateDecode /Length %ld >>", z.len);
		ob_str(c, lb);
		sb_free(&all);
		all = z;
		sb_init(&z);
	} else {
		char lb[32];

		snprintf(lb, sizeof lb, " /Length %ld >>", all.len);
		ob_str(c, lb);
	}
	sb_free(&z);
	if (c->bad) {
		sb_free(&all);
		return -1;
	}
	c->out.begin(c->out.u, num);
	c->out.bytes(c->out.u, c->ob.s, c->ob.len);
	c->out.bytes(c->out.u, "\nstream\n", 8);
	c->out.bytes(c->out.u, all.s, all.len);
	c->out.bytes(c->out.u, "\nendstream\nendobj\n", 18);
	c->done += c->ob.len + all.len;
	sb_reset(&c->ob);
	sb_free(&all);
	pdf_page_reset(d);
	return num;
}
