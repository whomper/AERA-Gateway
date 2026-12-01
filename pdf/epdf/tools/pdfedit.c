/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfedit - pages of PDFs written as one, on the host, as EPDF's Save does
 * (src/pdfsave.c; tests/pdfedit.py):
 *
 *     pdfedit OUT.pdf IN.pdf [PAGES] [IN.pdf [PAGES]]...
 *
 * PAGES: "1-3,5,7-" (1-based; "-" all; "x" every page but those listed
 * after it: "x2,4"); without it, every page.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "pdf.h"
#include "pdfsave.h"

#define MAXDOC 16

static int is_spec(const char *s)
{
	return s[0] && strspn(s, "0123456789,-x") == strlen(s);
}

/* the pages of a spec into pg (n so far), d's np pages */
static long add_spec(PSPAGE **pg, long n, long *cap, int doc, const char *spec, long np)
{
	long i, a, b;
	int but = spec[0] == 'x';
	char *keep = calloc((size_t)np + 1, 1);
	const char *p = spec + but;

	while (*p) {
		a = 1;
		b = np;
		if (isdigit((unsigned char)*p))
			a = strtol(p, (char **)&p, 10);
		if (*p == '-') {
			p++;
			b = isdigit((unsigned char)*p) ? strtol(p, (char **)&p, 10) : np;
		} else
			b = a;
		for (i = a; i <= b && i <= np; i++)
			if (i >= 1)
				keep[i - 1] = 1;
		if (*p == ',')
			p++;
		else if (*p)
			break;
	}
	for (i = 0; i < np; i++)
		if (keep[i] != but) {
			if (n == *cap) {
				*cap = *cap * 2 + 64;
				*pg = realloc(*pg, (size_t)*cap * sizeof **pg);
			}
			(*pg)[n].doc = doc;
			(*pg)[n++].page = i;
		}
	free(keep);
	return n;
}

int main(int argc, char **argv)
{
	static PDOC docs[MAXDOC];
	PDOC *dp[MAXDOC];
	PSPAGE *pg = NULL;
	long n = 0, cap = 0;
	int nd = 0, i;
	char err[120];
	PSAVEOPT o = { "(pdfedit)", NULL, NULL };

	if (argc < 3) {
		fprintf(stderr, "usage: pdfedit OUT.pdf IN.pdf [PAGES] [IN.pdf [PAGES]]...\n");
		return 2;
	}
	for (i = 2; i < argc; i++) {
		long np;

		if (nd == MAXDOC || pdf_open(&docs[nd], argv[i]) != 0) {
			fprintf(stderr, "pdfedit: %s: %s\n", argv[i], nd == MAXDOC ? "too many" : docs[nd].err);
			if (nd < MAXDOC)
				pdf_close(&docs[nd]);
			while (nd > 0)
				pdf_close(&docs[--nd]);
			free(pg);
			return 1;
		}
		dp[nd] = &docs[nd];
		np = pdf_pages(&docs[nd]);
		if (np < 0) {
			fprintf(stderr, "pdfedit: %s: no pages\n", argv[i]);
			return 1;
		}
		if (i + 1 < argc && is_spec(argv[i + 1]))
			n = add_spec(&pg, n, &cap, nd, argv[++i], np);
		else
			n = add_spec(&pg, n, &cap, nd, "-", np);
		nd++;
	}
	if (pdf_save(argv[1], dp, nd, pg, n, &o, err, sizeof err) != 0) {
		fprintf(stderr, "pdfedit: %s\n", err);
		while (nd > 0)
			pdf_close(&docs[--nd]);
		free(pg);
		return 1;
	}
	for (i = 0; i < nd; i++)
		pdf_close(&docs[i]);
	free(pg);
	return 0;
}
