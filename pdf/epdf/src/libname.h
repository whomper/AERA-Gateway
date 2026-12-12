/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * libname.h - the Library's names and words between the Gateway's UTF-8 and the
 * Atari's character set (docs/LIBRARY.md: names are UTF-8, Hebrew included).
 */
#ifndef LIBNAME_H
#define LIBNAME_H

/* a Library name (UTF-8) as the system font draws it: the Atari's character for each one it has, '_' for the
   rest, and Hebrew in the order it reads (right to left, numbers and Latin as they read) */
void lib_name_shown(const char *utf8, char *out, int n);

/* words typed on the Atari (its character set) as the Library takes them, in UTF-8; cut at a whole character */
void lib_typed(const char *atari, char *out, int n);

#endif
