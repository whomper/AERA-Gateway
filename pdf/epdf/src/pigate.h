/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * pigate.h - a PDF converted by the AERA Gateway (pdfgate, AERA-Gateway's pdf
 * service) instead of by the Atari: EConvert's Gateway mode and EPDF's. The
 * exchange is docs/PI-GATEWAY.md: POST /convert, 102 Processing with
 * X-Progress while the Gateway works, the converted PDF back.
 *
 * The PDF is read from disk and the result written to disk a piece at a
 * time (nothing held whole: an ST with 1 MB can do it). The waits are
 * conn.c's, which give pf_idle its turns; conn_stop (Esc, Stop) ends
 * them. Nothing here runs unless the caller asks for the Gateway.
 */
#ifndef PIGATE_H
#define PIGATE_H

/* what the Gateway is asked for: EConvert's settings (CVOPT's), as the query */
typedef struct {
	const char *pages;		/* "none", "mono", "colour"; NULL: the Gateway's default */
	const char *photos;		/* "indexed", "jpeg"; NULL */
	const char *pictures;		/* "page", "screen"; NULL */
	int page_w, pic_w;		/* 0: the Gateway's default */
	int page_double;		/* 1, 0; -1: the Gateway's default */
	const char *translate;		/* a language (ISO 639-1): each page's text translated too
					   (docs/PI-GATEWAY.md, "translate"); NULL: not asked */
	int thumbs;			/* 1: each page's /Thumb (thumbs=1; AERA-Gateway with it only:
					   an older one refuses the option); 0: not asked */
	/* Faster display (EPDF 2.41): the screen's pens by hardware register,
	   EPDF's text column in pixels and a pixel's height to its width x 16:
	   each picture also comes as a copy in those pens at the size EPDF
	   shows it (pens=, column=, aspect=; AERA-Gateway with them only: an
	   older one refuses them, "no option pens"); pen_n 0: not asked */
	int pen_n, pen_col, pen_aspect;
	const unsigned char (*pen_rgb)[3];
	/* 1: a true-colour screen (truecolour=1, decided 8 Dec 2026): the whole
	   pages in 8-bit RGB as the Atari draws them there; a Gateway without
	   it refuses it, "no option truecolour", and is asked again without */
	int true_colour;
	/* the original's path as this Atari names it: added to the copy as it
	   comes (an update at its end: the catalog's /Source /Path, as
	   EConvert's own conversion writes it, docs/CONVERTED-PDF.md), so EPDF
	   draws its pages from the original; never sent. NULL: none */
	const char *source_path;
	/* 1: each page keeps its original (keep=1, decided 29 Nov 2026: "Keep
	   the original pages"; AERA-Gateway with it only: an older one refuses
	   it, "no option keep", and is asked again without); 0 not asked */
	int keep;
	/* a protected PDF's password, UTF-8 (decided 1 Dec 2026; docs/PI-GATEWAY.md):
	   sent as X-PDF-Password (Base64), never in the query; NULL none. A
	   Gateway answering 401 (none, or a wrong one) gives -1 and an err
	   holding "needs a password" */
	const char *password;
} PGOPT;

/* where the job is, for the progress bar (PG_SEND, PG_WORK, PG_RECV), and
   how far it is by time (pg_share) */
#include "pgshare.h"

/* progress: called between pieces with the phase and how far it is (done
   of total; bytes, or for PG_WORK thousandths of the file's pages); 1
   stops the job */
typedef int (*pg_progress)(void *u, int phase, long done, long total);

/* in converted by the Gateway at host:port into out. 0 done; -1 failed
   (err: the Gateway's own "pdfgate: ..." line, or what the network
   said); -2 stopped (conn_stop or progress); -3 the Gateway didn't
   answer (no connection: err says why). out is removed unless whole */
int pg_convert(const char *host, unsigned short port, const PGOPT *o, const char *in, const char *out,
	       pg_progress progress, void *u, char *err, int errlen);

/* the query for o and the PDF's name (its own, for the result's AERA
   entry: characters pdfgate doesn't take become '_'), into q; its length */
/* the share of the exchange gone by time, in thousandths (pgshare.c),
   as of the progress call being made: what the bar shows */
long pg_share(void);

int pg_query(const PGOPT *o, const char *name, char *q, int qlen);

#endif
