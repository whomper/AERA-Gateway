/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libname.c - the Library's names and words between the Gateway's UTF-8 and the
 * Atari's character set (3 Dec 2026: Hebrew names were shown in the order
 * stored, and Hebrew words typed in Find went to the Gateway in the Atari's set).
 */
#include <stdlib.h>
#include <string.h>
#include "charset.h"
#include "bidi.h"
#include "libname.h"

void lib_name_shown(const char *name, char *out, int n)
{
	const unsigned char *s = (const unsigned char *)name;
	int k = 0;
	while (*s && k < n - 1) {
		unsigned long u = *s++;
		int more = u >= 0xf0 ? 3 : u >= 0xe0 ? 2 : u >= 0xc0 ? 1 : 0;
		char a[4];
		if (u >= 0x80) {
			u &= more == 3 ? 0x07 : more == 2 ? 0x0f : 0x1f;
			while (more-- > 0 && (*s & 0xc0) == 0x80)
				u = u << 6 | (*s++ & 0x3f);
		}
		if (uni_to_atari(u, a) == 1 && (unsigned char)a[0] >= 32)
			out[k++] = a[0];
		else
			out[k++] = '_';
	}
	out[k] = 0;
	if (k > 0 && k <= BIDI_MAX && bidi_has_rtl(out, (short)k)) {
		char vis[BIDI_MAX];
		bidi_visual(out, (short)k, bidi_is_rtl(out, (short)k), vis);
		memcpy(out, vis, (size_t)k);
	}
}

void lib_typed(const char *atari, char *out, int n)
{
	long len;
	char *u = atari_to_utf8(atari, (long)strlen(atari), &len);
	const char *s = u ? u : atari;
	int k = (int)strlen(s);
	if (k > n - 1) {
		k = n - 1;
		while (k > 0 && ((unsigned char)s[k] & 0xc0) == 0x80)
			k--;		/* (not in the middle of a character) */
	}
	memcpy(out, s, (size_t)k);
	out[k] = 0;
	free(u);
}
