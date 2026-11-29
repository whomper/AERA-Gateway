/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * edjob.c - page editing's file work (decided 29 Nov 2026: Insert PDF...,
 * Delete page, Save, Save as...), on a stack of its own in turns, as
 * printing's (prjob.c): nothing of it may call the AES.
 *
 * An edit writes the pages wanted, from the document and an inserted one,
 * into an edit file beside EPDF.PRG (edit1.pdf and edit2.pdf by turns,
 * src/pdfsave.c: each page copied as stored), each source opened for the
 * job alone (the view reads its own). A save copies a file to the target's
 * name with its last letter '$', in its folder; the caller renames it over
 * the target once every handle on that is closed (6.4's safe save).
 */
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "tos.h"
#include "gemui.h"
#include "plat.h"
#include "epdf.h"
#include "coro.h"
#include "edjob.h"
#include "pdfsave.h"

#define ED_STACK 16384L
#define ED_PIECE 32768L

int pf_wopen(const char *path);
long pf_wwrite(int h, const void *data, long len);
int pf_wclose(int h, const char *path, int keep);

static CORO ed_co, ed_main;
static char *stack;
static int on, finished, failed, stop_req, kind;
static unsigned long slice_end;
static long k_done, k_total;
static char why[96];
/* an edit's */
static char src[ED_MAXSRC][200];
static int nsrc;
static PSPAGE *pages;
static long npages;
static char out[200];

static int ed_turn(void)
{
	if (!on || finished)
		return 0;
	if (tos_ms() >= slice_end)
		coro_switch(&ed_co, &ed_main);
	return stop_req;
}

static int ed_progress(void *u, long done, long total)
{
	(void)u;
	k_done = done;
	k_total = total > 0 ? total : 1;
	return ed_turn();
}

static void do_edit(void)
{
	PDOC *docs = calloc(ED_MAXSRC, sizeof *docs), *dp[ED_MAXSRC];	/* (taken while it runs) */
	PSAVEOPT o;
	int i, opened = 0, r;

	if (!docs) {
		snprintf(why, sizeof why, "not enough memory");
		failed = 1;
		return;
	}
	memset(&o, 0, sizeof o);
	o.creator = "(EPDF)";
	o.progress = ed_progress;
	for (i = 0; i < nsrc; i++) {
		if (pdf_open(&docs[i], src[i]) != 0) {
			snprintf(why, sizeof why, "%s", docs[i].err[0] ? docs[i].err : "can't be read");
			failed = 1;
			break;
		}
		dp[i] = &docs[i];
		opened++;
		if (ed_turn())
			break;
	}
	if (!failed && !stop_req) {
		r = pdf_save(out, dp, nsrc, pages, npages, &o, why, (int)sizeof why);
		if (r == -1)
			failed = 1;
	}
	for (i = 0; i < opened; i++)
		pdf_close(&docs[i]);
	free(docs);
}

static void do_copy(void)
{
	int in, w;
	long n, size = pf_size(src[0]);
	char *buf = malloc(ED_PIECE);
	int ok = 1;

	k_total = size > 0 ? size : 1;
	if (!buf || (in = pf_open(src[0], PF_READ)) < 0) {
		free(buf);
		snprintf(why, sizeof why, "can't be read");
		failed = 1;
		return;
	}
	if ((w = pf_wopen(out)) < 0) {
		pf_close(in);
		free(buf);
		snprintf(why, sizeof why, "can't be written there");
		failed = 1;
		return;
	}
	while ((n = pf_read(in, buf, ED_PIECE)) > 0) {
		if (pf_wwrite(w, buf, n) != n) {
			ok = 0;
			break;
		}
		k_done += n;
		if (ed_turn())
			break;
	}
	if (n < 0)
		ok = 0;
	pf_close(in);
	free(buf);
	if (stop_req)
		ok = 0;
	if (pf_wclose(w, out, ok) != 0 || !ok) {
		if (!stop_req) {
			snprintf(why, sizeof why, "couldn't be written: the disk may be full");
			failed = 1;
		}
	}
}

static void job(void)
{
	if (kind == ED_EDIT)
		do_edit();
	else
		do_copy();
	finished = 1;
	for (;;)
		coro_switch(&ed_co, &ed_main);
}

static int begin(int k)
{
	if (on || (!stack && !(stack = malloc(ED_STACK))))
		return 0;
	kind = k;
	stop_req = finished = failed = 0;
	why[0] = '\0';
	k_done = 0;
	k_total = 1;
	coro_start_long(&ed_co, stack, ED_STACK, job);
	on = 1;
	return 1;
}

int edjob_edit(const char *const *srcs, int n, const PSPAGE *pg, long np, const char *to)
{
	int i;

	if (on || n < 1 || n > ED_MAXSRC || np < 1)
		return 0;
	free(pages);
	pages = malloc((size_t)np * sizeof *pages);
	if (!pages)
		return 0;
	memcpy(pages, pg, (size_t)np * sizeof *pages);
	npages = np;
	for (i = 0; i < n; i++)
		snprintf(src[i], sizeof src[i], "%s", srcs[i]);
	nsrc = n;
	snprintf(out, sizeof out, "%s", to);
	return begin(ED_EDIT);
}

int edjob_copy(const char *from, const char *to)
{
	if (on)
		return 0;
	snprintf(src[0], sizeof src[0], "%s", from);
	nsrc = 1;
	snprintf(out, sizeof out, "%s", to);
	return begin(ED_COPY);
}

int edjob_on(void)
{
	return on;
}

void edjob_stop(void)
{
	if (on)
		stop_req = 1;
}

int edjob_slice(unsigned long ms, char *err, int errlen)
{
	if (!on)
		return 0;
	slice_end = tos_ms() + ms;
	coro_switch(&ed_main, &ed_co);
	if (!finished)
		return 0;
	on = 0;
	free(stack);
	stack = NULL;
	free(pages);
	pages = NULL;
	snprintf(err, (size_t)errlen, "%s", why);
	return failed ? ED_FAILED : stop_req ? ED_STOPPED : ED_DONE;
}

int edjob_progress(long *done, long *total)
{
	if (!on)
		return 0;
	*done = k_done < k_total ? k_done : k_total;
	*total = k_total;
	return kind == ED_EDIT ? 1 : 2;
}
