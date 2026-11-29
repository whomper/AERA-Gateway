/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/* edjob.h - page editing's file work in turns (edjob.c) */
#ifndef EDJOB_H
#define EDJOB_H

#include "pdfsave.h"

#define ED_MAXSRC 2
enum { ED_EDIT = 1, ED_COPY };
enum { ED_RUNNING, ED_DONE, ED_FAILED, ED_STOPPED };

/* the pages (of srcs[pg.doc]) written to to: 1 begun */
int edjob_edit(const char *const *srcs, int n, const PSPAGE *pg, long np, const char *to);
/* the file from copied to to: 1 begun */
int edjob_copy(const char *from, const char *to);
int edjob_on(void);
void edjob_stop(void);			/* Esc: stopped, what it wrote removed */
/* the job on for up to ms: ED_RUNNING (0), or how it ended (err why) */
int edjob_slice(unsigned long ms, char *err, int errlen);
/* the status bar's: 1 an edit, 2 a save, 0 none */
int edjob_progress(long *done, long *total);

#endif
