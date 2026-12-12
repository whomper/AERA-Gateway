/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libview.h - the Library window (libview.c, in epdflib.ovl; option B,
 * docs/LIBRARY.md), and what it takes from EPDF.PRG (epdf.c).
 */
#ifndef LIBVIEW_H
#define LIBVIEW_H

/* (the overlay's) */
int libview_open(void);			/* opened, or brought to the front: 1 */
short libview_handle(void);		/* its AES handle, -1 none */
void libview_close(void);
void libview_message(const short *msg);	/* a WM_* message for its handle */
/* a press in it (right: the right button); a key while it is in front:
   1 taken */
int libview_click(short mx, short my, short clicks, short kstate, short right);
int libview_key(short kstate, short key);
int libview_turn(void);			/* the main loop's turn: 1 while it wants another soon */
int libview_store(const char *local);	/* Store document... with that file: 1 begun */
void libview_stored(int ok);		/* EPDF's store ended */
void libview_opened(int ok);		/* a document opened from it ended */

/* (EPDF.PRG's, epdf.c) */
/* the Library document at path (the dialog's form) opened, as the file
   dialog's place does (libcli.c's lib_original before it: the master as
   stored); page: the page to show (1 the first, 0 as ever) */
void epdf_lib_open(const char *path, int page);
/* local stored at path (the dialog's form) as a new document: 1 begun */
int epdf_lib_store(const char *local, const char *path);
/* the PDF's own title (its /Info /Title), where it has one, into out */
void epdf_lib_title_of(const char *local, char *out, int n);
/* 1 when the file is open in one of EPDF's windows */
int epdf_file_open(const char *path);

#endif
