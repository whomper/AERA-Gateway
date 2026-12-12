/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * The menu bar in the guidelines' order (3.1): the Desk menu under the
 * program's name, File, Edit, View, Page, Library, Window, Options, Help; built by
 * common/ui/mbar.c, and a Window menu after Page (several documents,
 * decided 1 Dec 2026, as EWeb's). Options as the family's (EMail's, EWeb's): Settings...
 * first, Font..., a line, then the ticks; Help: the program's help and
 * Keys... (the hub's review, 9 Nov 2026).
 */
#include <stddef.h>
#include "menu.h"

static const MBAR_ITEM desk_items[] = {
	{ "About EPDF...", NULL, CMD_ABOUT },
	{ NULL, NULL, CMD_NONE }
};

static const MBAR_ITEM file_items[] = {
	{ "Open...", "^O", CMD_OPEN },
	{ "Insert PDF...", NULL, CMD_INSERT },	/* its pages after the page in view (decided 29 Nov 2026) */
	{ "-", NULL, CMD_NONE },
	{ "Save", "^S", CMD_SAVE },		/* greyed with no changes */
	{ "Save as...", "\x01^S", CMD_SAVEAS },
	{ "Save Optimised...", NULL, CMD_SAVEOPT },	/* greyed but for a converted PDF (decided 8 Nov 2026) */
	{ "-", NULL, CMD_NONE },
	{ "Print...", "^P", CMD_PRINT },	/* through NVDI (decided 21 Nov 2026); ^P the family's */
	{ "-", NULL, CMD_NONE },
	{ "Quit", "^Q", CMD_QUIT },
	{ NULL, NULL, CMD_NONE }
};

/* Find next and previous: the Mac's keys (the guidelines, 3.2: an app
   that copies a Mac app takes its Command key as Control) */
static const MBAR_ITEM edit_items[] = {
	{ "Copy", "^C", CMD_COPY },
	{ "Select all", "^A", CMD_SELALL },
	{ "-", NULL, CMD_NONE },
	{ "Find...", "^F", CMD_FIND },
	{ "Find next", "^G", CMD_FINDNEXT },
	{ "Find previous", "\x01^G", CMD_FINDPREV },
	{ NULL, NULL, CMD_NONE }
};

/* a tick: each line as on the page, else the paragraphs joined and wrapped to the window */
static const MBAR_ITEM view_items[] = {
	{ "The page's lines", NULL, CMD_LINES },
	{ "Pages", NULL, CMD_PAGES },
	{ "Page strip", NULL, CMD_STRIP },	/* a tick: the pages' column at the left (decided 15 Nov 2026) */
	{ "Translate", NULL, CMD_TRANSLATE },	/* a tick: the text view translated (decided 8 Nov 2026) */
	/* a tick while View > Pages' page is zoomed: two sizes, Normal and
	   Zoom (decided 14 Nov 2026); ^+ and the keypad's + zoom in, ^-, the keypad's - and
	   ^0 back (EWeb's keys, 9 Nov 2026) */
	{ "Zoom In", "^+", CMD_ZOOMTOGGLE },
	{ NULL, NULL, CMD_NONE }
};

static const MBAR_ITEM page_items[] = {
	{ "Previous page", "^Left", CMD_PREV },
	{ "Next page", "^Right", CMD_NEXT },
	{ "-", NULL, CMD_NONE },
	{ "First page", "^Home", CMD_FIRST },
	{ "Last page", "\x01^Home", CMD_LAST },
	{ "Go to page...", NULL, CMD_GOTO },	/* a page by its number (4 Dec 2026) */
	{ "-", NULL, CMD_NONE },
	/* the page in view, or the pages selected in the strip ("Delete pages"
	   then); Del while the strip has the keys (decided 29 Nov 2026) */
	{ "Delete page", "Del", CMD_DELPAGE },
	{ NULL, NULL, CMD_NONE }
};

/* the Library (option B, decided 3 Dec 2026): its own menu between Page
   and Window, as the family puts Window last of its own titles; greyed
   where no Gateway is given */
static const MBAR_ITEM library_items[] = {
	{ "Open the Library", NULL, CMD_LIBOPEN },
	{ "Store document...", "^T", CMD_LIBSTORE },
	{ "Find in the Library", NULL, CMD_LIBFIND },
	{ NULL, NULL, CMD_NONE }
};

static const MBAR_ITEM options_items[] = {
	{ "Settings...", "^,", CMD_SETTINGS },
	{ "Font...", NULL, CMD_FONT },		/* no key (decided 9 Nov 2026, D6) */
	{ "-", NULL, CMD_NONE },
	{ "Open on the Gateway", NULL, CMD_GATEWAY },	/* a tick: on (decided 7 Nov 2026) */
	{ "Write a log", NULL, CMD_LOG },	/* a tick, last (6.5, D8): epdf.log beside EPDF.PRG (decided 22 Nov 2026) */
	{ NULL, NULL, CMD_NONE }
};

static const MBAR_ITEM help_items[] = {
	{ "EPDF help", "Help", CMD_GUIDE },
	{ "Keys...", NULL, CMD_KEYS },
	{ NULL, NULL, CMD_NONE }
};

/* Close window and Next window at the Window menu's top, a line, then the
   open documents (decided 3 Dec 2026: the window commands with the windows,
   not in File). The first entry after the line is padded to a title's whole
   length, so the menu is built that wide and a name is written into it in
   place: epdf.c's wins_menu */
MBAR_ITEM menu_win_items[WIN_FIXED + WIN_MENU + 1] = {
	{ "Close window", "^U", CMD_CLOSE },
	{ "Next window", "^W", CMD_NEXTWIN },
	{ "-", NULL, CMD_NONE },
	{ "No window                              ", NULL, CMD_WIN },
	{ NULL, NULL, CMD_NONE } };

static const MBAR_TITLE titles[] = {
	{ " EPDF ", desk_items },
	{ " File ", file_items },
	{ " Edit ", edit_items },
	{ " View ", view_items },
	{ " Page ", page_items },
	{ " Library ", library_items },
	{ " Window ", menu_win_items },
	{ " Options ", options_items },
	{ " Help ", help_items },
	{ NULL, NULL }
};

int menu_build(MBAR *m, short cw, short ch, short screen_w, short screen_h)
{
	return mbar_build(m, titles, cw, ch, screen_w, screen_h);
}
