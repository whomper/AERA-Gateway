/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pdfcopy.h - pages copied from one PDF into another (decided 29 Nov 2026:
 * EPDF's page editing, Insert PDF... and Save, and a converted copy's
 * original pages, /AERA /Original). Each object a page reaches is written
 * with its bytes as they are, only its references renumbered: numbers keep
 * their digits, strings their bytes, streams their stored bytes (nothing
 * decoded), so a 1 MB ST can copy what it couldn't show. A reference to a
 * page that isn't copied becomes null (a link to it goes nowhere).
 *
 * The copy reads the document through the reader's objects and drops its
 * page arena between objects (pdf_page_reset): give it a PDOC of its own,
 * opened for the copy, never the one a view is reading.
 */
#ifndef PDFCOPY_H
#define PDFCOPY_H

#include "pdf.h"

/* where the copy goes: the writer's own (EPDF's save, conv.c's file) */
typedef struct {
	void *u;
	long (*new_obj)(void *u);			/* a new object's number */
	void (*begin)(void *u, long num);		/* "num 0 obj\n" written, its offset noted */
	void (*bytes)(void *u, const void *b, long n);
	/* asked between objects and every 16 KB of a stream: 1 stops the copy
	   (NULL: never) */
	int (*turn)(void *u);
	/* a page's content in pieces made one stream for a form (pcopy_form):
	   its bytes packed into z (0 ok); NULL: written as they are */
	int (*deflate)(void *u, const unsigned char *b, long n, SBUF *z);
} PCOUT;

typedef struct pcopy PCOPY;

/* a copy from d (its pages counted): NULL, and why in err, when d is
   encrypted (its strings would need its key) or memory is refused */
PCOPY *pcopy_new(PDOC *d, const PCOUT *out, char *err, int errlen);
void pcopy_free(PCOPY *c);
/* page n (0-based) to be copied: its object's number in the copy, given
   before any object is written so links between copied pages hold; -1 */
long pcopy_page_num(PCOPY *c, long n);
/* page n's dictionary written (pcopy_page_num's number), its parent the
   copy's object parent; its inherited Resources, MediaBox, CropBox and
   Rotate written into it, its /Parent, /B and /StructParents left out.
   aera, when set, is written into the page's /AERA dictionary (made when
   it has none) unless that has the same first key already (a converted
   page's /Source, CONVERTED-PDF.md). 0, or -1 */
int pcopy_page(PCOPY *c, long n, long parent, const char *aera);
/* page n as a form XObject (its content one stream, its resources, its
   box as /BBox), written as the copy's object num (0: a new one): its
   number, or -1 */
long pcopy_form(PCOPY *c, long n, long num);
/* the copy's number for d's object num (written by pcopy_flush) */
long pcopy_ref(PCOPY *c, long num);
/* every object asked for so far written: 0, -1 failed (pcopy_err), -2
   stopped by the turn */
int pcopy_flush(PCOPY *c);
const char *pcopy_err(const PCOPY *c);
/* the objects and stored bytes written so far (a progress bar's) */
long pcopy_done(const PCOPY *c);

#endif
