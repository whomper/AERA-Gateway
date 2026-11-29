/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfsave.h - a PDF written from pages of one or more PDFs, in any order
 * (decided 29 Nov 2026: EPDF's Insert PDF..., Delete page, Save and Save
 * as...). Each page is copied as it is stored (pdfcopy.c), a converted
 * page with its prepared parts and its own /Source (CONVERTED-PDF.md, "A
 * page from another file"). The file is a classic cross-reference table's.
 */
#ifndef PDFSAVE_H
#define PDFSAVE_H

#include "pdf.h"

typedef struct {
	int doc;			/* an index into pdf_save's docs */
	long page;			/* 0-based */
} PSPAGE;

typedef struct {
	const char *creator;		/* a converted file's /AERA /Creator: "(EPDF 2.50)" */
	/* asked between objects: done of total (bytes, about); 1 stops */
	int (*progress)(void *u, long done, long total);
	void *u;
} PSAVEOPT;

/* the pages written to path, the document information the first page's
   document's: 0, -1 failed (err says why; path removed), -2 stopped
   (path removed). Each docs[i] a PDOC of its own, opened for the save */
int pdf_save(const char *path, PDOC **docs, int ndocs, const PSPAGE *pages, long n, const PSAVEOPT *o,
	     char *err, int errlen);

#endif
