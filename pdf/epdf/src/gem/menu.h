/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
#ifndef EPDF_MENU_H
#define EPDF_MENU_H

#include "mbar.h"

enum {
	CMD_NONE, CMD_ABOUT, CMD_OPEN, CMD_CLOSE, CMD_QUIT, CMD_PREV, CMD_NEXT, CMD_FIRST, CMD_LAST,
	CMD_COPY, CMD_GUIDE, CMD_LINES, CMD_SELALL, CMD_FIND, CMD_FINDNEXT, CMD_FINDPREV, CMD_FONT, CMD_PAGES, CMD_GATEWAY, CMD_LOG, CMD_SETTINGS, CMD_SAVEOPT,
	CMD_ZOOMIN, CMD_ZOOMOUT, CMD_TRANSLATE, CMD_TRSEL, CMD_KEYS, CMD_ZOOMACTUAL, CMD_ZOOMTOGGLE, CMD_STRIP, CMD_PRINT,
	CMD_INSERT, CMD_SAVE, CMD_SAVEAS, CMD_DELPAGE, CMD_NEXTWIN, CMD_GOTO, CMD_LIBOPEN, CMD_LIBSTORE, CMD_LIBFIND, CMD_COUNT
};

/* the Window menu (decided 1 Dec 2026, as EWeb's): its entries CMD_WIN + i,
   Close window and Next window, a line, then the open documents (common's
   winset_menu fills menu_win_items from WIN_FIXED) */
#define WIN_MENU 8
#define WIN_FIXED 3
#define CMD_WIN 100
extern MBAR_ITEM menu_win_items[WIN_FIXED + WIN_MENU + 1];

int menu_build(MBAR *m, short cw, short ch, short screen_w, short screen_h);

#endif
