/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * conv.h - EConvert's converter: a PDF in, a converted PDF out
 * (docs/CONVERTED-PDF.md). Portable C: EConvert on a Falcon or TT, and
 * this computer's tools (and AERA-Gateway's later).
 */
#ifndef CONV_H
#define CONV_H

/* whole pages: none, mono, mono and colour, colour only (decided 10 Nov
   2026: a page with colour then has no mono one, a page without colour
   its mono one) */
enum { CV_PAGES_NONE, CV_PAGES_MONO, CV_PAGES_COLOUR, CV_PAGES_COLOUR_ONLY };
#define CV_THUMB_W 96			/* a page's /Thumb, its pixels across */
enum { CV_PHOTOS_INDEXED, CV_PHOTOS_JPEG };
/* a picture's stored size: its size on the page (a point a pixel), or its
   own pixels (a drawing: the page drawn's) up to pic_w, for EPDF to show
   whole when it is clicked; its line keeps its size on the page */
enum { CV_PIC_PAGE, CV_PIC_SCREEN };

typedef struct {
	int pages;			/* whole pages: CV_PAGES_* (mono) */
	int photos;			/* CV_PHOTOS_* (indexed) */
	int pic_size;			/* CV_PIC_* (screen) */
	/* the screen's: the whole page's pictures' width (EPDF's text column
	   in a window the size of the desktop) and a picture's most; 0: 640 */
	int page_w, pic_w;
	/* the mono page at twice page_w where there is memory to draw it in
	   one piece (EPDF shows it at page_w, and whole when clicked); 1 */
	int page_double;
	/* 1: each page carries a /Thumb (its preview, CV_THUMB_W wide, 16
	   colours: EPDF's page strip); 0, the default, none (decided 15 Nov 2026: 1.9 s a page on a 4 MB Falcon) */
	int thumbs;
	/* Faster display (decided 17 Nov 2026: the default): the screen's pens,
	   by hardware register as EPDF's bitmaps hold them (2 .. 256; 0:
	   Smaller files). A picture is dithered once to them (common's dither,
	   EPDF's own, with its Sharp rule) and kept Indexed with their colours
	   at the fewest bits a pixel that hold them: EPDF on a screen of these
	   pens copies it, any other dithers it as before */
	int pen_n;
	unsigned char pen_rgb[256][3];
	/* that screen's: EPDF's text column in pixels (a picture shows at its
	   width in points up to it; 0: page_w) and its pixels' shape (16 a
	   square pixel, 32 ST medium's: docview's pic_aspect; 0: 16) */
	int pen_col, pen_aspect;
	/* 1: the screen is true colour (16 bits a pixel or more; decided 8 Dec
	   2026: the page as the Atari draws it there): every page's whole page
	   in 8-bit RGB, no mono page; pen_n is then 0 */
	int true_colour;
	long canvas_max;		/* the page canvas's most bytes, 0 any: a page drawn in
				   bands under it (slower) */
	/* the memory free now (EConvert: GEMDOS's), or NULL: a page refused
	   memory with the canvas whole is made again in bands of an eighth of
	   it (256 KB without it), and the rest of the file so */
	long (*mem_free)(void);
	const char *fontdir;		/* the standard fonts' files (Liberation*.ttf), or NULL */
	long font_budget;		/* with no mem_free: the fonts' bytes kept at most (0 any) */
	/* asked between pieces of work: done and total for this file, in
	   thousandths of its pages; 1 stops the conversion */
	int (*progress)(void *u, long done, long total);
	void *u;
	/* asked often while a page is worked (every few operators, rows,
	   symbols): it may hand the machine back for a while (EConvert's
	   window: the work on a stack of its own); 1 stops the conversion */
	int (*turn)(void *u);
	/* the Gateway's translation (decided 8 Nov 2026; docs/CONVERTED-PDF.md,
	   "The translation"): with translate_to (an ISO 639-1 code) set, each
	   page's paragraphs (UTF-8, an empty line between) go to translate,
	   which gives the same paragraphs in that language (*out, malloc's)
	   and the language they were in (from: a code, or "same" when they
	   were in translate_to already). 0 done; 2 the pair isn't installed,
	   3 busy, 4 too long, other failed: the conversion stops (CVSTAT's
	   tr_fail) */
	const char *translate_to;
	/* the original's path as this machine names it, written as /Source's
	   /Path (EConvert on the Atari: EPDF finds the original by it to draw a
	   page sharp and zoomed); NULL none (the Gateway, econvert on the host:
	   their files the same byte for byte wherever the original was) */
	const char *source_path;
	int (*translate)(void *u, const char *to, const char *utf8, long len, char **out, long *outlen, char from[8]);
	/* 1: each page keeps its original as a form XObject, /AERA /Original
	   (decided 29 Nov 2026: "Keep the original pages", off by default),
	   copied as stored (src/pdfcopy.c): EPDF draws it sharp and zoomed
	   with the original gone; the file about the original's size bigger */
	int keep_original;
	/* the Library's protected copy (decided 3 Dec 2026, LIBRARY.md "The
	   protected copy"): the copy encrypted, revision 6, AES-256, under this
	   password (UTF-8; the one it was opened with), its streams encrypted and
	   its strings as they are (/StrF /Identity); NULL: written as now.
	   random fills n bytes with random ones (the file key, the salts, each
	   stream's IV): 0 done; without it nothing is encrypted and it fails */
	const char *keep_password;
	int (*random)(unsigned char *b, int n);
} CVOPT;

/* the turn the long loops (dithers, deflate, fills) ask for; set by
   cv_convert while it runs (NULL none) */
extern int (*cv_turn)(void);
/* what the converter is at ("render", "text", "picture", "mono"...), for a log */
extern const char *cv_phase;

typedef struct {
	long pages, in_bytes, out_bytes, ms;
	long pictures, drawings;
	/* translated: the language most pages were in ("" none), and 1 when
	   every page was in translate_to already; the translator's failure (2,
	   3, 4, other) when it stopped the conversion, else 0 */
	char tr_from[8];
	int tr_same, tr_fail;
} CVSTAT;

void cv_defaults(CVOPT *o);
/* 0 done; -1 failed (err says why), -2 stopped (out removed) */
int cv_convert(const char *in, const char *out, const CVOPT *o, CVSTAT *st, char *err, int errlen);

#endif
