/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdftext - a page's text as EPDF's text view has it, on the host:
 *
 *     [PDF_PASSWORD=...] pdftext FILE.pdf PAGE [marks]
 *
 * the paragraphs joined (a soft break is a space); with "marks" every
 * soft break shows as " ~ " instead, to see where the paragraphs were taken
 * (PDFTEXT_MARKS=1: the highlights' text as [[RGB:...]])
 * to go on.
 *
 *     pdftext --index FILE.pdf
 *
 * the whole document's text for the Library's index on the Gateway (docs/
 * LIBRARY.md), in one run: a first line "pages N kind K title T" (K master,
 * master-pages or optimised; T the /Info /Title, maybe empty, to the end of
 * the line), then each page's text after a form feed, in UTF-8, pictures
 * left out. A master-pages copy is read from the original pages it keeps,
 * an optimised one from its prepared text. 0, or 1 with the reader's words.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pdf.h"
#include "charset.h"

/* a PDF text string (UTF-16BE with its mark, else PDFDocEncoding, taken as
   Latin-1) as UTF-8 on one line */
static void put_title(const POBJ *t)
{
	const unsigned char *p;
	long i, n;

	if (!t || t->t != PO_STR)
		return;
	p = (const unsigned char *)t->u.p;
	n = t->a;
	if (n >= 2 && p[0] == 0xFE && p[1] == 0xFF) {
		for (i = 2; i + 1 < n; i += 2) {
			unsigned long u = (unsigned long)p[i] << 8 | p[i + 1];

			if (u >= 0xD800 && u < 0xDC00 && i + 3 < n) {
				u = 0x10000 + ((u - 0xD800) << 10) + (((unsigned long)p[i + 2] << 8 | p[i + 3]) - 0xDC00);
				i += 2;
			}
			if (u < 0x20)
				u = ' ';
			if (u < 0x80)
				putchar((int)u);
			else if (u < 0x800)
				printf("%c%c", (int)(0xC0 | u >> 6), (int)(0x80 | (u & 63)));
			else if (u < 0x10000)
				printf("%c%c%c", (int)(0xE0 | u >> 12), (int)(0x80 | (u >> 6 & 63)), (int)(0x80 | (u & 63)));
			else
				printf("%c%c%c%c", (int)(0xF0 | u >> 18), (int)(0x80 | (u >> 12 & 63)),
				       (int)(0x80 | (u >> 6 & 63)), (int)(0x80 | (u & 63)));
		}
	} else
		for (i = 0; i < n; i++) {
			unsigned c = p[i] < 0x20 ? ' ' : p[i];

			if (c < 0x80)
				putchar((int)c);
			else
				printf("%c%c", (int)(0xC0 | c >> 6), (int)(0x80 | (c & 63)));
		}
}

/* text without the picture lines ("\x7F..." to the line's end); a soft
   break (soft) as a space */
static void put_text(const char *s, long n, int soft)
{
	long i;
	int pic = 0, start = 1;

	for (i = 0; i < n; i++) {
		char c = s[i];

		if (start && c == 0x7F)
			pic = 1;
		start = c == '\n' || c == '\r';
		if (pic) {
			if (start)
				pic = 0;
			continue;
		}
		if (c == soft)
			c = ' ';
		else if (c == '\r')
			c = '\n';
		putchar(c);
	}
}

static int index_of(const char *path)
{
	PDOC d;
	POBJ *info;
	long n;

	pdf_password(getenv("PDF_PASSWORD"));
	if (pdf_open(&d, path) != 0) {
		fprintf(stderr, "pdftext: %s\n", d.err);
		return d.encrypted == 2 ? 5 : 1;	/* 5: needs a password (the Library's AERA.locked), as aerapdf's */
	}
	/* a copy that keeps its original pages is read from them */
	d.use_original = d.has_original;
	if (pdf_pages(&d) < 0) {
		fprintf(stderr, "pdftext: its pages can't be found\n");
		pdf_close(&d);
		return 1;
	}
	printf("pages %ld kind %s title ", d.npages,
	       !d.prepared ? "master" : d.has_original ? "master-pages" : "optimised");
	info = d.trailer ? pd_get(&d, d.trailer, "Info") : NULL;
	if (info && info->t == PO_DICT)
		put_title(pd_get(&d, info, "Title"));
	putchar('\n');
	for (n = 0; n < d.npages; n++) {
		putchar('\f');
		if (d.prepared && !d.has_original) {
			/* an optimised copy's own text, in the Atari's set */
			SBUF t;
			PPREP pp;
			long len = 0;
			char *u;

			sb_init(&t);
			if (!pdf_prepared_page(&d, n, &t, &pp) && t.len && (u = atari_to_utf8(t.s, t.len, &len)) != NULL) {
				put_text(u, len, '\r');
				free(u);
			}
			sb_free(&t);
		} else {
			PTEXT t;

			ptext_init(&t);
			t.soft = 1;
			t.pics = 1;
			if (pdf_page_text(&d, n, &t) == 0)
				put_text(t.text.s, t.text.len, '\v');
			ptext_free(&t);
		}
		putchar('\n');
	}
	pdf_close(&d);
	return 0;
}

int main(int argc, char **argv)
{
	PDOC d;
	PTEXT t;
	long i, n;

	if (argc == 3 && !strcmp(argv[1], "--index"))
		return index_of(argv[2]);
	if (argc < 3) {
		fprintf(stderr, "usage: pdftext FILE.pdf PAGE [marks] | pdftext --index FILE.pdf\n");
		return 2;
	}
	pdf_password(getenv("PDF_PASSWORD"));	/* (a protected PDF: tests/password.py) */
	if (pdf_open(&d, argv[1]) != 0) {
		fprintf(stderr, "pdftext: %s\n", d.err);
		return 1;
	}
	if (getenv("PDF_PASSWORD"))	/* (what it opened as, and what it allows: tests/password.py) */
		fprintf(stderr, "crypt encrypted %d owner %d print %d copy %d\n", d.encrypted, d.crypt_owner,
			pdf_may_print(&d), pdf_may_copy(&d));
	if (getenv("PDFTEXT_SOURCE"))	/* (a converted PDF's /Source as EPDF reads it: tests/pigate/run.sh) */
		fprintf(stderr, "source prepared %d name \"%s\" path \"%s\" bytes %ld\n", d.prepared, d.src_name, d.src_path,
			d.src_bytes);
	n = atol(argv[2]) - 1;
	ptext_init(&t);
	t.soft = 1;
	t.pics = 1;
	t.marks = getenv("PDFTEXT_MARKS") != NULL;	/* (highlights as [[RGB:...]]: tests/marks.py) */
	if (pdf_page_text(&d, n, &t) != 0)
		fprintf(stderr, "pdftext: page %ld not read\n", n + 1);
	for (i = 0; i < t.text.len; i++) {
		if (t.text.s[i] == '\v')
			fputs(argc > 3 ? " ~ " : " ", stdout);
		else if (t.text.s[i] == 0x7F)
			fputs("[picture ", stdout);
		else if (t.text.s[i] == PT_MARK_ON && i + 3 < t.text.len) {
			printf("[[%.3s:", t.text.s + i + 1);
			i += 3;
		} else if (t.text.s[i] == PT_MARK_OFF)
			fputs("]]", stdout);
		else
			putchar(t.text.s[i]);
	}
	if (getenv("PDFTEXT_OOM"))	/* (allocations refused: tests/contentmem.py) */
		fprintf(stderr, "oom %ld\n", d.st.oom);
	i = t.failed;	/* (a page not read is told apart from an empty one: tests/contentmem.py) */
	ptext_free(&t);
	pdf_close(&d);
	if (i) {
		fprintf(stderr, "pdftext: page %ld failed\n", n + 1);
		return 3;
	}
	return 0;
}
