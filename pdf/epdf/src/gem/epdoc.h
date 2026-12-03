/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * epdoc.h - EPDF's several documents, each in its own window (decided
 * 1 Dec 2026). Each file keeps a document's state in its own file-scope
 * variables, as when EPDF showed one, each marked EPDOC: common's link.ld
 * puts them all in one block (.bss.appdoc, __appdoc_start..__appdoc_end),
 * and a document is made the current one by copying that block out to the
 * one in front's save area and in from its own (epdoc_use). Nothing on the
 * drawing and reading paths changes: they use the variables as before.
 *
 * The rules (the AERA Orchestrator, 1 Dec 2026):
 *  - an EPDOC variable is zero at first (GCC refuses an initialiser in the
 *    block); a document's other first values are set by the files' *_doc_init
 *    functions, which epdoc_new calls;
 *  - nothing that outlives a switch keeps a pointer into the block (the
 *    AES, another document, a callback, a job): a pointer out of it, to the
 *    document's heap, travels with the copy;
 *  - a switch comes only between turns, never inside a reader's or a
 *    picture's slice: each document has its own stacks (their pointers in
 *    the block).
 */
#ifndef EPDOC_H
#define EPDOC_H

#define EPDOC __attribute__((section(".bss.appdoc")))

typedef struct epdoc EPDOC_T;

EPDOC_T *epdoc_new(void);		/* a new document's state made current (its files' inits run); NULL no memory */
void epdoc_use(EPDOC_T *d);		/* d's state made current (nothing when it is) */
void epdoc_free(EPDOC_T *d);		/* its save area (its state already closed); current: none after */
EPDOC_T *epdoc_current(void);
long epdoc_bytes(void);			/* the block's size */
unsigned long epdoc_switches(void);	/* how many epdoc_use copied (the log, the rigs) */
unsigned long epdoc_switch_ms(void);	/* and the time they took, in all */

/* outside the block, so the Window menu and the log read any document's
   without a switch: its number (1, 2, ...: the lowest free; its text
   cache file's, epdf.txc for 1, epdfN.txc after) and its title */
int epdoc_number(const EPDOC_T *d);
const char *epdoc_title(const EPDOC_T *d);
void epdoc_set_title(EPDOC_T *d, const char *t);
/* the file open in it ("" none; doc.c sets the current one's as it opens
   and closes), and whether any document has path open (the Gateway's and
   the edit files' copies: never one that is open) */
void epdoc_set_path(EPDOC_T *d, const char *p);
/* a document behind the front window with work left (its reading): 1 as it
   goes behind, 0 once a turn of its own found none; the next such after
   d (round the documents; NULL none) */
void epdoc_set_behind_work(EPDOC_T *d, int on);
EPDOC_T *epdoc_next_with_work(const EPDOC_T *after, const EPDOC_T *skip);
int doc_open_anywhere(const char *path);

#endif
