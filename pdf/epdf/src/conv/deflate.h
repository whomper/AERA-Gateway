/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
#ifndef DEFLATE_H
#define DEFLATE_H

#include "util.h"

/* d[0..n) as a zlib stream (FlateDecode's) added to out; 0 ok, -1 memory */
int zdeflate(const unsigned char *d, long n, SBUF *out);

/* the same made a piece at a time: zs_open writes its head to out (NULL:
   memory), zs_write adds bytes (0 ok, -1 memory), zs_close ends the
   stream and frees it (0 ok); zs_free gives one up */
typedef struct zstream ZSTREAM;
ZSTREAM *zs_open(SBUF *out);
int zs_write(ZSTREAM *z, const unsigned char *d, long n);
int zs_close(ZSTREAM *z);
void zs_free(ZSTREAM *z);

#endif
