/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * EPDF - what its GEM files share. ui.h (GRECT) comes first.
 */
#ifndef EPDF_H
#define EPDF_H

struct DOCVIEW_s;

extern const char app_version[];
extern short ap_id;
extern short pix_aspect;			/* a pixel's height / its width x 16 (16 square) */

/* epdf.c */
void log_event(const char *what, const char *a, const char *b);
int settings_lines(void);		/* View > The page's lines: 1, else paragraphs joined */

/* about.c */
void about_box(void);
void about_ready(void);	/* (the About box made ready: the first timer event) */
/* an iconified window drawn as the icon, status under it */
void app_icon_redraw(short h, const GRECT *area, const char *status);

/* doc.c: the open document */
int doc_open(const char *path, int cols, int lines_mode, const char *cache);
/* the open goes on in doc_slice, on the reader's stack (an AES-256 file's
   key: a minute on a 68000): DOC_OPENED when it is done, DOC_FAILED when
   the file can't be read; doc_opening() 1 meanwhile */
#define DOC_OPENED (-2)
#define DOC_FAILED (-3)
/* why an open failed (doc_open_why): a password is needed (or another
   than the one given: pdf_password), or an encryption this can't read */
#define DOC_WHY_PASSWORD 1
#define DOC_WHY_CRYPT 2
int doc_open_why(void);
/* the open document's author's restrictions (decided 1 Dec 2026): 0 when
   it may not be printed, or its text not copied */
int doc_may_print(void);
int doc_may_copy(void);
int doc_encrypted(void);	/* page editing refused for it (decided 1 Dec 2026) */
int doc_opening(void);
void doc_close(void);
int doc_is_open(void);
const char *doc_path(void);
const char *doc_name(void);
void doc_title(char *out, int n);	/* its /Info /Title, the Atari's set, as a name in the Library may be */
void doc_set_name(const char *n);	/* the name shown (an edit file's: the document's own) */
/* View > Translate: each page's translation (doc.c keeps them, in memory
   only), the page's state */
enum { TR_NONE, TR_DONE, TR_SAME, TR_FAILED, TR_NOTHING, TR_PARTIAL };
int doc_tr_begin(const char *to);	/* the translations' store for language to: 0, -1 */
void doc_tr_forget(void);
void doc_set_translate(int on);		/* the view shows the translations, or the pages as read */
int doc_tr_state(long n);
const char *doc_tr_from(long n);
/* page n's translation (Atari text; NULL with TR_SAME, TR_FAILED, TR_NOTHING) */
int doc_tr_put(long n, int state, const char *text, long len, const char *from);
const char *doc_page_original(long n, long *len);	/* the page as read */
/* its words as read (UTF-8) where the store lost letters, for its translation:
   NULL none; *wait 1 being read again (doc.c) */
const char *doc_page_source(long n, long *len, int *wait);
int doc_tr_from_file(void);
const char *lang_name(const char *code);	/* epdf.c: "he" -> "Hebrew" */		/* a converted PDF translated into it: nothing to ask */
const char *doc_tr_file_to(void);
/* the document open is a copy made from path (its name shown) */
void doc_set_original(const char *path);
/* that PDF, or the document's own path */
const char *doc_original(void);
long doc_pages(void);
long doc_read(void);			/* pages whose text is read */
int doc_pending(void);			/* pages still to read */
void doc_want(long page);		/* read from this page on next */
long doc_slice(unsigned long ms);	/* the reading on for ms: the page it finished, or -1 */
int doc_pic_start(void);		/* a picture the window wants: its decoding begun */
int doc_pic_slice(unsigned long ms, long *obj);	/* 1 when it is done: *obj */
int doc_pic_rows(long *obj, long *from, long *to);	/* rows made since asked: from, to */
/* the window's rows of picture obj (w x h): its part drawn first (doc.c) */
extern int (*doc_view_rows)(long obj, int w, int h, long *y0, long *y1);
int win_pic_view(long obj, int w, int h, long *y0, long *y1);
int doc_pic_busy(void);
int doc_pic_ahead_only(void);
int win_ahead_due(void);		/* pictures ahead of the view to look for */
void win_ahead(void);			/* (a few rows a turn) */
void doc_pic_drop_ahead(void);	/* a picture ahead stopped for one shown */
int doc_pic_hold(void);
void doc_pics_pause(int on);
void doc_print_room(void);	/* printing: the decoded pictures and the store's spare memory let go */	/* printing: the picture being made stopped, none begun till 0 */		/* Esc: the picture or page being made stopped, none begun till the view moves */
/* the progress row's: the page being read (-1 none), *prog how far
   through it in thousandths; the picture being made, its page and
   rows made of all (*of 0: not made a row at a time) */
long doc_reading(int *prog);
int doc_pic_progress(long *page, long *made, long *of);
const char *doc_status(void);
void epdf_net_line(char *out, int n);	/* the About box's connection line, or "" */		/* the About box's line */
const char *doc_page_text(long n, long *len);
/* page n's highlights (decided 5 Dec 2026), in order of offset in its
   stored text; NULL none (*k their number) */
typedef struct { long page, off, len; unsigned short rgb; } DMARK;
const DMARK *doc_page_marks(long n, int *k);	/* NULL when not read yet */
long doc_page_thumb(long n);		/* the page's /Thumb picture, -1 none (or not read yet) */
int doc_thumb_size(long n, long *w, long *h);	/* its own pixels: 1, else 0 (none) */
const char *doc_page_first(long n);	/* its first line of text, "" none or not read yet */
long doc_page_len(long n);		/* -1 when not read yet; nothing read */
#include "docview.h"
DOCVIEW *doc_view(void);		/* NULL without a document */
int doc_prepared(void);			/* a converted PDF (EConvert's) */
/* a page can be drawn at any size here (render.ovl on a Falcon or TT: a
   PDF's own pages, or a converted copy's from its original) */
int doc_page_drawable(void);
int doc_drawn(void);			/* its pages drawn as printed by render.ovl (stage 2) */
int doc_pic_drawing(void);		/* the picture being made is a page drawn */
void doc_pic_stop_page_unless(long obj, int w, int h);	/* a zoom: another page's drawing stopped */
/* padding run past once (bra.w over it): the code after it at 2.32's
   places in a 68030's instruction cache, mod 256 (EPDF.PRG's pads); NOPs,
   not zeros, so objdump reads the code after it in step (oddaccess.py:
   zeros it skips four bytes at a time, and an odd count of words left it
   reading doc_view_moved from the middle of an instruction) */
#ifndef EPAD_DS
#define EPAD_DS 190
#endif
#ifndef EPAD_TM
#define EPAD_TM 246
#endif
#ifndef EPAD_DV
#define EPAD_DV 74
#endif
#ifndef EPAD_PR
#define EPAD_PR 116		/* doc.c's put_page_rows (2.47: the band in view first) */
#endif
#ifndef EPAD_PG
#define EPAD_PG 198		/* doc.c's page_rows */
#endif
#ifndef EPAD_RW
#define EPAD_RW 184		/* doc.c's doc_pic_rows (2.47: the window's rows first) */
#endif
#ifndef EPAD_CL
#define EPAD_CL 244		/* doc.c's doc_close (2.47: render.ovl's turn let go) */
#endif
#ifndef EPAD_ZD
#define EPAD_ZD 180		/* textwin.c's draw_zoom (2.47: the window's rows first) */
#endif
#ifndef EPAD_DR
#define EPAD_DR 118		/* textwin.c's draw_rows (2.47: draw_pic's rows made first) */
#endif
#ifndef EPAD_WP
#define EPAD_WP 64		/* textwin.c's win_progress (2.47: printing's time left) */
#endif
#ifndef EPAD_PV
#define EPAD_PV 92		/* textwin.c's win_pic_view (2.47) */
#endif
#ifndef EPAD_PU
#define EPAD_PU 66
#endif
#define EPAD_S2(n) #n
#define EPAD_S(n) EPAD_S2(n)
#if defined(__m68k__) || defined(__mc68000__)
#define EPAD(n) __asm__ volatile("bra.w 1f\n\t.fill " EPAD_S(n) "/2,2,0x4e71\n1:")
#else
#define EPAD(n) ((void)0)
#endif
void doc_heap_main(int on);		/* a picture's block that outlives it: from the main heap, (1) before, (0) after */
void doc_view_moved(void);		/* the window scrolled: pictures wait till it rests */
int doc_view_resting(void);		/* ... and it has */
extern char doc_font_dir[200];
int doc_has_pages(void);		/* ... with its pages whole (View > Pages) */
int doc_pages_mode(void);		/* the view shows them */
void doc_set_pages(int on);

/* textwin.c: the window */
int win_open(short x, short y, short w, short h);
void win_close(void);
/* several documents (epdoc.h): the window's handle changed when it was
   made again (a zoom; -1 none), and a closed document's title given back */
extern void (*win_handle_moved)(short was, short now);
void win_doc_free(void);
short win_handle(void);
int win_iconified(void);
int win_rows(void);
int win_cols(void);
void win_title(void);
void win_info(void);
void win_layout(void);
void win_redraw(const GRECT *area);
void win_draw_all(void);
long win_grid_page(short mx, short my);	/* the strip's grid's page there, -1 */
void win_draw_rows(long r0, long r1);
void win_scroll(long d);
void win_scroll_to_abs(long r);
void win_goto_page(long n);
void win_page_ready(long n);
int win_sliders_due(void);
void win_sliders(void);
void win_where(short *x, short *y, short *w, short *h);
int win_message(const short *msg);
void win_status(const char *s);		/* after the info line's page, until cleared (NULL) */
/* the progress row (decided 2 Nov 2026): the job running now, kind > 0, its
   words and how far (done of total; total 0: not known), or kind 0
   none; called every turn. The row shows once a job has run half a
   second and goes when none has for a third; it is drawn in a turn of
   its own (win_progress_due, win_progress_draw), at most every 250 ms */
void win_progress(int kind, const char *what, long done, long total);
int win_progress_due(void);
void win_progress_draw(void);
int win_progress_shown(void);
long win_progress_wait(void);
void win_pages_shown(long *p0, long *p1);	/* the first and last page in the window */		/* ms until the row may go (-1: not waiting to) */
int win_hit(short mx, short my, long *page, long *off);
void win_draw_span(long p0, long o0, long p1, long o1);
/* the selection changed from span q to span p (p0 or q0 < 0: none): the rows whose look changed drawn */
void win_sel_change(long q0, long r0, long q1, long r1, long p0, long o0, long p1, long o1);
void win_show(long page, long off);		/* that place in view */
void win_pic_ready(long obj);		/* a picture decoded: its rows drawn */
void win_pic_rows(long obj, long from, long to);	/* its pixel rows from, to made: drawn */
/* a picture shown whole in the window (clicked: win_zoom_at, 1 when it was
   one); win_zoom_key takes the keys while it is (1 taken) */
int win_zoom_at(short mx, short my);
int win_zoomed(void);
void win_zoom_end(void);
int win_zoom_key(short scan);
/* View > Zoom in (dir 1) and Zoom out (-1) on View > Pages' page in view
   (100 to 400 %): can it, and do it */
int win_zoom_can(int dir);
void win_zoom_actual(void);		/* back to the page as View > Pages shows it */
void win_zoom_in(void);			/* the page zoomed (200 %, else the most there is room for) */
/* the zoomed picture dragged by (dx, dy): 1 when it moved */
int win_zoom_pan(long dx, long dy);
extern void (*has_menu_states)(void);
/* a new document: every zoom offered again */
void win_zoom_forget(void);
/* doc.c: a page's picture (View > Pages) and its double: 1, its object and size */
int doc_double_of(long obj, long *dbl, long *w, long *h);
int doc_pic_permille(long obj);	/* page picture obj being drawn: thousandths, or -1 */
void win_band_tick(void);	/* the sharper page's band: its per cent again */
long doc_stand_in(long obj);	/* the stored page shown till page picture obj is drawn sharp, or -1 */

/* font.c: the text view's font (FONT= in EPDF.INF) */
void font_init(const char *setting, const char *dir);
const char *font_setting(void);
int font_dialog(void);			/* View > Font...: 1 when another was chosen */
void font_exit(void);
/* the system's small font (6x6, the desktop's icon labels) on vdi_h and
   the text drawing told its cell (*w, *h), then the view's font back */
void font_small(short *w, short *h);
void font_for_dialog(void);
void font_back(void);
int font_gdos(void);
int font_cells_now(void);
void filepick_cell(short *w, short *h);
void font_touch(void);			/* the font told to the VDI again, after a family dialog */
void font_text(short id, short w, short h);	/* text_font, when the font or cell changed */			/* the view's font is a GDOS one */

/* find.c */
int find_dialog(char *text);		/* text: 65 bytes; 1 when Find was chosen */
int goto_dialog(long now, long last, long *page);	/* pages 1..last: 1 and *page (from 1) when Go was chosen */

#endif
