/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * epdoc.c - the current document's state, switched as one block
 * (epdoc.h).
 */
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "epdoc.h"
#include "tos.h"

extern char __appdoc_start[], __appdoc_end[];

/* each file's first values for a new document (EPDOC variables are zero) */
int doc_doc_init(void);
int win_doc_init(void);
int epdf_doc_init(void);
int strip_doc_init(void);
int pics_doc_init(void);
/* and each file's heap for it given back, the document current */
void doc_doc_free(void);
void win_doc_free(void);
void epdf_doc_free(void);
void pics_doc_free(void);

static void parts_free(void)
{
	doc_doc_free();
	win_doc_free();
	epdf_doc_free();
	pics_doc_free();
}

struct epdoc {
	char *save;			/* the block, while another document is current */
	int number;			/* 1, 2, ...: the lowest free */
	char title[64];			/* the document's name, "" none yet */
	char path[256];			/* the file open in it, "" none */
	int behind_work;		/* behind the front window, work left (epdoc.h) */
	struct epdoc *next;
};

static EPDOC_T *all;			/* every document's, the newest first */

static EPDOC_T *cur;
static unsigned long switches, switch_ms;

long epdoc_bytes(void)
{
	return (long)(__appdoc_end - __appdoc_start);
}

EPDOC_T *epdoc_current(void)
{
	return cur;
}

unsigned long epdoc_switches(void)
{
	return switches;
}

EPDOC_T *epdoc_new(void)
{
	long n = epdoc_bytes();
	EPDOC_T *d = malloc(sizeof *d);

	if (!d)
		return NULL;
	if (!(d->save = malloc(n > 0 ? n : 1))) {
		free(d);
		return NULL;
	}
	{
		int k;
		EPDOC_T *o;

		for (k = 1; k < 100; k++) {	/* (the lowest free) */
			for (o = all; o && o->number != k; o = o->next)
				;
			if (!o)
				break;
		}
		d->number = k;
	}
	d->title[0] = 0;
	d->path[0] = 0;
	d->behind_work = 1;
	d->next = all;
	all = d;
	if (cur)			/* (the one in front kept) */
		memcpy(cur->save, __appdoc_start, n);
	memset(__appdoc_start, 0, n);
	cur = d;
	if (doc_doc_init() || win_doc_init() || epdf_doc_init() || strip_doc_init() || pics_doc_init()) {
		epdoc_free(d);	/* (no memory: its parts given back; none current) */
		return NULL;
	}
	return d;
}

void epdoc_use(EPDOC_T *d)
{
	long n = epdoc_bytes();

	unsigned long t0;

	if (!d || d == cur)
		return;
	t0 = tos_ms();
	if (cur) {
		memcpy(cur->save, __appdoc_start, n);
		cur->behind_work = 1;	/* (not known: a turn of its own finds out) */
	}
	memcpy(__appdoc_start, d->save, n);
	cur = d;
	switches++;
	switch_ms += tos_ms() - t0;	/* (the 200 Hz clock: a sum over many) */
}

unsigned long epdoc_switch_ms(void)
{
	return switch_ms;
}

void epdoc_free(EPDOC_T *d)
{
	EPDOC_T **pp;

	if (!d)
		return;
	epdoc_use(d);			/* (its parts are in the block: given back with it current) */
	parts_free();
	for (pp = &all; *pp && *pp != d; pp = &(*pp)->next)
		;
	if (*pp)
		*pp = d->next;
	if (d == cur)
		cur = NULL;
	free(d->save);
	free(d);
}

int epdoc_number(const EPDOC_T *d)
{
	return d ? d->number : 0;
}

const char *epdoc_title(const EPDOC_T *d)
{
	return d ? d->title : "";
}

void epdoc_set_title(EPDOC_T *d, const char *t)
{
	if (!d)
		return;
	strncpy(d->title, t ? t : "", sizeof d->title - 1);
	d->title[sizeof d->title - 1] = 0;
}

void epdoc_set_path(EPDOC_T *d, const char *p)
{
	if (!d)
		return;
	strncpy(d->path, p ? p : "", sizeof d->path - 1);
	d->path[sizeof d->path - 1] = 0;
}

int doc_open_anywhere(const char *path)
{
	const EPDOC_T *d;

	for (d = all; d; d = d->next)
		if (d->path[0] && !strcasecmp(d->path, path))
			return 1;
	return 0;
}

void epdoc_set_behind_work(EPDOC_T *d, int on)
{
	if (d)
		d->behind_work = on;
}

EPDOC_T *epdoc_next_with_work(const EPDOC_T *after, const EPDOC_T *skip)
{
	EPDOC_T *d = after ? after->next : NULL;
	int i;

	for (i = 0; i < 2; i++) {	/* (from after's next to the end, then from the first) */
		for (; d; d = d->next)
			if (d != skip && d->behind_work)
				return d;
		d = all;
	}
	return NULL;
}
