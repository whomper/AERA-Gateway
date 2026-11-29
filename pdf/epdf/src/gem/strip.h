/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/* The page strip (strip.c): a column of the pages' previews at the
   window's left (View > Page strip, PAGESTRIP= in the INF) */
#ifndef STRIP_H
#define STRIP_H
#include "gemui.h"
void strip_set(int on);
int strip_on(void);
short strip_width(short whole_w);	/* the column it takes from a work area that wide: 0 none */
/* its place in the window: the cells and their bar; redraw draws an area
   of the window over, through its rectangles */
int strip_layout(short x, short y, short w, short h, void (*redraw)(const GRECT *a));	/* 1 if it changed */
void strip_refresh(void);		/* what the cells show changed (View > Pages): all of them again, in turns */
void strip_draw(const GRECT *clip);
int strip_in(short mx, short my);	/* the point is in the strip (its cells or its bar) */
/* a press in it, the button still down: its bar's (pb_click), or a cell's
   (press_track): the page let go over, else -1 */
long strip_press(short mx, short my, void (*held)(short *msg));
/* the view's top page now page: its frame drawn at once, or the cells due
   when they move on */
void strip_follow(long page);
void strip_blank(void);			/* laid out again: its ground now, its cells due */
void strip_pic_ready(long obj);		/* a preview made: its cell due */
void strip_page_ready(long page);	/* a page read: its cell due */
/* the cells' parts due, drawn one a turn of the event loop after the
   text's (an 8 MHz ST's cell some 50 ms whole): 1 while some are due */
int strip_turn_due(void);
int strip_turn(void);			/* the next one drawn: 1, 0 none */
void strip_forget(void);		/* a document closed: from its first page again */
/* the pages selected (decided 29 Nov 2026: page editing): a click selects
   one (none kept but it, and it the anchor), shift adds or takes it,
   ctrl the pages from the anchor to it */
void strip_select_click(long page, int shift, int ctrl);
void strip_select_all(void);
void strip_select_none(void);
/* how many are selected (up to n into out, in order; out may be NULL) */
int strip_selected(long *out, long n);
/* the keys the strip's (Del, ^A): shown by a frame round it */
void strip_focus(int on);
int strip_focused(void);
/* the grid of the selected pages in the window's middle (two or more) */
int strip_grid_on(void);
void strip_grid_draw(const GRECT *area, const GRECT *clip);
long strip_grid_hit(const GRECT *area, short mx, short my);	/* its page there, or -1 */
#endif
