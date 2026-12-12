/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * marks.c - a page's highlights from the extractor's text: see marks.h.
 */
#include <stdlib.h>
#include <string.h>
#include "charset.h"
#include "marks.h"

static int hexv(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	return -1;
}

int mk_any(const char *u, long ul)
{
	return ul > 0 && memchr(u, MK_ON, (size_t)ul) != NULL;
}

/* a mark's length at u[i] (0: not one) and its colour */
static int mark_len(const char *u, long ul, long i, int *rgb)
{
	if (u[i] == MK_OFF)
		return 1;
	if (u[i] == MK_ON && i + 3 < ul) {
		int a = hexv(u[i + 1]), b = hexv(u[i + 2]), c = hexv(u[i + 3]);

		if (a >= 0 && b >= 0 && c >= 0) {
			*rgb = a << 8 | b << 4 | c;
			return 4;
		}
	}
	return 0;
}

char *mk_to_atari(const char *u, long ul, long *alen, MKSPAN *sp, int max, int *nsp)
{
	char *out, *seg;
	long cap, len = 0, i = 0, s;
	int on = -1;			/* the colour of the run open, -1 none */

	*nsp = 0;
	if (!mk_any(u, ul))
		return cs_to_atari(u, ul, CS_UTF8, alen);
	cap = ul + 16;
	if (!(out = malloc((size_t)cap)))
		return NULL;
	while (i < ul) {
		long sl;
		int rgb = 0, m;

		/* the run to the next mark */
		for (s = i; i < ul && !(m = mark_len(u, ul, i, &rgb)); i++)
			;
		if (i > s) {
			if (!(seg = cs_to_atari(u + s, i - s, CS_UTF8, &sl))) {
				free(out);
				return NULL;
			}
			if (len + sl > cap) {
				char *b;

				cap = (len + sl) * 2;
				if (!(b = realloc(out, (size_t)cap))) {
					free(seg);
					free(out);
					return NULL;
				}
				out = b;
			}
			memcpy(out + len, seg, (size_t)sl);
			free(seg);
			if (on >= 0 && *nsp < max) {
				MKSPAN *p = &sp[*nsp];

				/* (one run, though the converter met it in parts) */
				if (*nsp && p[-1].off + p[-1].len == len && p[-1].rgb == on)
					p[-1].len += sl;
				else if (sl > 0) {
					p->off = len;
					p->len = sl;
					p->rgb = (unsigned short)on;
					++*nsp;
				}
			}
			len += sl;
		}
		if (i >= ul)
			break;
		m = mark_len(u, ul, i, &rgb);
		on = u[i] == MK_ON ? rgb : -1;
		i += m;
	}
	*alen = len;
	return out;
}

long mk_strip(char *u, long ul)
{
	long i, o = 0;

	if (!mk_any(u, ul))
		return ul;
	for (i = 0; i < ul;) {
		int rgb, m = mark_len(u, ul, i, &rgb);

		if (m) {
			i += m;
			continue;
		}
		u[o++] = u[i++];
	}
	return o;
}
