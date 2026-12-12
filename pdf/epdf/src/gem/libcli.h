/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libcli.h - EPDF's side of the Library (docs/LIBRARY.md; epdflib.ovl):
 * the family dialog's Library place (common's filepick FP_PLACE) and the
 * jobs that open a Library document and store one, each on a stack of its
 * own over common's repo.c, in turns of the main loop (lib_slice).
 *
 * Paths given and taken are the dialog's: "LIB:\Manuals\Atari ST
 * Internals.pdf", its folders' names as the Library keeps them (UTF-8), a
 * name typed to save as in the Atari's set.
 */
#ifndef LIBCLI_H
#define LIBCLI_H

#include "filepick.h"

/* what a job came to: repo.h's REPO_* (1 done, 0 failed, < 0 the kinds) */
enum { LIBJ_NONE, LIBJ_OPEN, LIBJ_STORE };

/* the Gateway's address and the Library's port and password (Settings'
   Gateway page: GATE=, LIBPORT=, LIBPASS=), and the folder for its copies
   (beside EPDF.PRG) */
void lib_setup(const char *host, unsigned short port, const char *pass, const char *cache_dir);
/* how the documents are made for this Atari (Settings' Optimisation: the
   Gateway's choices, gwopen.c's gw_set_conv); thumbs: the page strip */
void lib_set_conv(int pages, int photos, int optimise, int previews, int keep, int thumbs);
/* the place for filepick_place: 0 while there is no address */
const FP_PLACE *lib_place(void);
/* save mode: the line under the list (0 the original kept, 1 the optimised
   copy kept as it is) and the name proposed (the PDF's title) */
void lib_set_save(int optimised_only, const char *title);

/* a document opened: path as the dialog gave it; password: a protected
   document's, UTF-8 (wiped here once sent) or 0. 1 begun, 0 busy */
int lib_open(const char *path, const char *password);
/* a document stored at path (the dialog's) from the file local; base: the
   version it was opened at (0 new, -1 whatever is there) */
int lib_store(const char *local, const char *path, long base);
/* an edit of the Library document at path, opened at version base: the
   page list (LIBRARY.md: "M 1-2", "A1 1-3") and the inserted PDFs (4 at
   most), the Gateway building the new master. 1 begun */
int lib_edit(const char *path, long base, const char *const *files, int nfiles, const char *list);
/* the Library document from stored again at to (another name: its master
   as it is), base as lib_store's */
int lib_copy(const char *from, const char *to, long base);
/* the job under way: LIBJ_* */
int lib_busy(void);
/* a slice of it, about ms; 1 once it has ended */
int lib_slice(int ms);
int lib_warm(void);		/* the session opening from the start: 1 while it opens */
/* the status line's words while it runs ("Making it for this Atari: page
   31 of 126", "Opening from the Library", "Storing in the Library"), and
   how far */
const char *lib_words(char *w, int n, long *done, long *total);
/* how it ended (REPO_*), the copy's file, the Library's id and version,
   what was kept ("master" ...), the Gateway's or the line's words */
int lib_result(char *local, int nlocal, long *id, long *ver, char *kept, int nkept, char *why, int nwhy);
/* Esc: the job stopped (the Gateway keeps nothing half made) */
void lib_stop(void);
/* the Library's own name of a dialog path's last part, without ".pdf",
   in the Atari's set: the window's title */
void lib_title(const char *path, char *out, int n);
/* The Library window's requests (libview.c; LIBRARY.md's calls of the AERA
   Gateway 1.90), on the session's own stack in the main loop's turns, one
   at a time, after any opening or storing under way */
#include "repo.h"
enum { LW_FOLDERS, LW_TITLES, LW_RECENT, LW_SEARCH, LW_TRASH, LW_RESTORE, LW_EMPTY, LW_LATER, LW_DELETE };
typedef struct {
	int what;		/* LW_* */
	const char *path;	/* the dialog's form ("LIB:\Manuals", "\" the top); a document's for LATER, DELETE */
	const char *words;	/* UTF-8: a find's words; RESTORE: the trash entry's name */
	int by, desc, from;	/* TITLES: REPO_BY_* and reversed; the first row (50 a request) */
	void (*ent)(const REPO_ENT *e, void *u);
	void (*hit)(const REPO_HIT *h, void *u);
	void (*trash)(const REPO_TRASH *t, void *u);
	void *u;
	long total, ready;	/* answers: rows in all, of them ready (TITLES); RESTORE: id, version; EMPTY: removed */
	char where[200];	/* RESTORE: where it went back to */
} LIBW;
/* 1 begun; 0 not now (the session opening, or busy with a document: asked
   again next turn); -1 the session failed (lib_w_state) */
int lib_w_begin(LIBW *w);
int lib_w_slice(int ms);		/* a slice: 1 once it ended */
int lib_w_end(char *why, int n);	/* its answer (REPO_*), the request let go */
int lib_w_state(void);			/* the session: 1 there, 0 opening, -1 failed */
void lib_original(int on);		/* the next lib_open fetches the master as stored, not this Atari's copy */

/* the session closed and its copies deleted (the quit) */
void lib_close(void);

#endif
