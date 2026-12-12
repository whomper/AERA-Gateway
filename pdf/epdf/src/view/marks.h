/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * marks.h - a page's highlights (decided 5 Dec 2026), from the extractor's
 * text (PTEXT.marks: PT_MARK_ON and three hex digits, 4:4:4 RGB, before a
 * highlighted run, PT_MARK_OFF after it) to the text view's: the text in
 * the Atari's set without them and the runs as offsets in it. Each run is
 * converted on its own (cs_to_atari), so an offset counts what the store
 * holds, whatever a character became.
 */
#ifndef MARKS_H
#define MARKS_H

#define MK_ON '\x01'			/* (pdf.h's PT_MARK_ON, PT_MARK_OFF) */
#define MK_OFF '\x02'

typedef struct {
	long off, len;			/* in the page's text as stored */
	unsigned short rgb;		/* 4:4:4 */
} MKSPAN;

/* u (ul bytes of UTF-8, with or without marks) in the Atari's set, its
   length in *alen (malloc'd; NULL no memory), the runs in sp[0..*nsp)
   (at most max, in order, none empty) */
char *mk_to_atari(const char *u, long ul, long *alen, MKSPAN *sp, int max, int *nsp);
/* the marks taken out of u in place: its new length */
long mk_strip(char *u, long ul);
/* whether u has any (a quick look before the slower way) */
int mk_any(const char *u, long ul);

#endif
