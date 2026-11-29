/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/* picpdf.h - a picture file made a one-page PDF for the converter */
#ifndef PICPDF_H
#define PICPDF_H

/* the file's picture kind by its first bytes (common's pic_kind: PIC_JPEG
   ...), PIC_NONE for a PDF or what can't be read */
int cv_picture_kind(const char *in);
/* the picture at in written to out as a one-page PDF (kind: PIC_JPEG
   only): 0, -1 (err says why; out removed) */
int cv_picture_pdf(int kind, const char *in, const char *out, char *err, int errlen);

#endif
