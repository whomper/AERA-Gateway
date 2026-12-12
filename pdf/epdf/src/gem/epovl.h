/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * epovl.h - EPDF.PRG's cold code in two overlays beside it, loaded the
 * first time they are needed (decided 1 Dec 2026: 2.50's 31 KB given
 * back to the reader on a 1 MB ST):
 *
 *   epdfnet.ovl   the Gateway (gwopen.c, pigate.c), translation (trview.c,
 *                 trpara.c, common's translate.c) and Settings' Languages...
 *                 (common's langs.c)
 *   epdfedit.ovl  page editing (edjob.c, pdfcopy.c, pdfsave.c) and printing
 *                 (prjob.c, common's print.c)
 *   epdflib.ovl   the Library (libcli.c, common's repo.c and ftp.c; decided
 *                 1 Dec 2026), into TT RAM where the machine has it
 *   epdfpic.ovl   the JPX and JBIG2 decoders (jpx.c, jbig2.c, mq.c, jb2t0.S:
 *                 40 KB a 1 MB ST had resident for pictures few PDFs carry;
 *                 10 Dec 2026), loaded quietly on the picture stack the
 *                 first time such a picture comes and given back when none
 *                 is being decoded
 *
 * Each overlay's text starts with its head (ovhead.c): a magic, EP_OVL_ABI
 * and the addresses of its entry points, in the order of the lists below.
 * EPDF.PRG calls them through epovl.c's functions of the same names, which
 * load the overlay for what starts work (Print..., Open on the Gateway,
 * View > Translate) and answer "nothing under way" while it isn't loaded.
 * What the overlays take from EPDF.PRG (the reader, the window, libc, the
 * AES) is placed by common's ovl_imports (tools/mkovl.py's lists).
 */
#ifndef EPOVL_H
#define EPOVL_H

#include "util.h"
#include "gwopen.h"
#include "trview.h"
#include "translate.h"
#include "langs.h"
#include "edjob.h"
#include "prjob.h"
#include "libcli.h"
#include "libview.h"
#include "conv/picpdf.h"
#include "gatedlg.h"
#include "jpx.h"
#include "jbig2.h"

#define EPOVL_NET_MAGIC 0x45504E31UL	/* "EPN1" */
#define EPOVL_EDIT_MAGIC 0x45504531UL	/* "EPE1" */
#define EPOVL_LIB_MAGIC 0x45504C31UL	/* "EPL1" */
#define EPOVL_UI_MAGIC 0x45505531UL	/* "EPU1" */
/* epdfui.ovl (12 Dec 2026): Options > Settings... and Help > Keys... (gatedlg.c
   and common's settings.c, about 12 KB); kept once loaded, given back with
   epdfpic.ovl when a page or a picture is refused memory (epovl_spare) */
#define EPOVL_UI_LIST(X) \
	X(gate_dialog_host, const char *, (void)) \
	X(gate_dialog_tr, int, (char *, int, unsigned short *, char *, int, const char *, \
				int (*)(char *, int, char *, int, short, short), void (*)(void), GWCONV *)) \
	X(keys_dialog, void, (void))

#define EPOVL_PIC_MAGIC 0x45505031UL	/* "EPP1" */

/* X(name, the type it returns, its parameters) */
#define EPOVL_NET_LIST(X) \
	X(gw_busy, int, (void)) \
	X(gw_forget, void, (const char *)) \
	X(gw_host, const char *, (void)) \
	X(gw_is_temp, int, (const char *)) \
	X(gw_result, int, (char *, int, char *, int)) \
	X(gw_set_conv, void, (int, int, int, int)) \
	X(gw_set_keep, void, (int)) \
	X(gw_set_password, void, (const char *)) \
	X(gw_set_temp_dir, void, (const char *)) \
	X(gw_set_thumbs, void, (int)) \
	X(gw_set_translate, void, (const char *)) \
	X(gw_slice, int, (int)) \
	X(gw_source, const char *, (void)) \
	X(gw_start, int, (const char *, const char *, const char *, unsigned short)) \
	X(gw_stop, void, (void)) \
	X(gw_words, const char *, (char *, int, long *, long *)) \
	X(langs_job_begin, void, (langs_job *, const char *, unsigned short, int, int, unsigned long)) \
	X(langs_job_permille, short, (const langs_job *)) \
	X(langs_job_step, int, (langs_job *, unsigned long)) \
	X(langs_run, int, (langs *)) \
	X(tr_busy, int, (void)) \
	X(tr_failed, const char *, (void)) \
	X(tr_halt, void, (void)) \
	X(tr_new_document, void, (void)) \
	X(tr_on, int, (void)) \
	X(tr_page, int, (long *)) \
	X(tr_set, void, (int, const char *)) \
	X(tr_setup, void, (const char *, unsigned short)) \
	X(tr_slice, long, (int)) \
	X(tr_stop, void, (void)) \
	X(tr_to, const char *, (void)) \
	X(translate_atari, char *, (const char *, unsigned short, const char *, const char *, const char *, long, \
				    translate_turn_fn, char *, long *, char *, int)) \
	X(translate_code_ok, int, (const char *)) \
	X(translate_languages, int, (const char *, unsigned short, SBUF *, char *, int))

#define EPOVL_EDIT_LIST(X) \
	X(cv_picture_pdf, int, (int, const char *, const char *, char *, int)) \
	X(edjob_copy, int, (const char *, const char *)) \
	X(edjob_edit, int, (const char *const *, int, const PSPAGE *, long, const char *)) \
	X(edjob_on, int, (void)) \
	X(edjob_progress, int, (long *, long *)) \
	X(edjob_slice, int, (unsigned long, char *, int)) \
	X(edjob_stop, void, (void)) \
	X(prjob_begin, int, (void)) \
	X(prjob_on, int, (void)) \
	X(prjob_progress, int, (char *, int, long *, long *)) \
	X(prjob_slice, void, (unsigned long)) \
	X(prjob_stop, void, (void))

#define EPOVL_LIB_LIST(X) \
	X(lib_busy, int, (void)) \
	X(lib_close, void, (void)) \
	X(lib_copy, int, (const char *, const char *, long)) \
	X(lib_edit, int, (const char *, long, const char *const *, int, const char *)) \
	X(lib_open, int, (const char *, const char *)) \
	X(lib_place, const FP_PLACE *, (void)) \
	X(lib_result, int, (char *, int, long *, long *, char *, int, char *, int)) \
	X(lib_set_conv, void, (int, int, int, int, int, int)) \
	X(lib_set_save, void, (int, const char *)) \
	X(lib_setup, void, (const char *, unsigned short, const char *, const char *)) \
	X(lib_slice, int, (int)) \
	X(lib_stop, void, (void)) \
	X(lib_store, int, (const char *, const char *, long)) \
	X(lib_title, void, (const char *, char *, int)) \
	X(lib_warm, int, (void)) \
	X(lib_words, const char *, (char *, int, long *, long *)) \
	X(libview_click, int, (short, short, short, short, short)) \
	X(libview_close, void, (void)) \
	X(libview_handle, short, (void)) \
	X(libview_key, int, (short, short)) \
	X(libview_message, void, (const short *)) \
	X(libview_open, int, (void)) \
	X(libview_opened, void, (int)) \
	X(libview_store, int, (const char *)) \
	X(libview_stored, void, (int)) \
	X(libview_turn, int, (void))

#define EPOVL_PIC_LIST(X) \
	X(jb2_close, void, (JB2 *)) \
	X(jb2_error, int, (const JB2 *)) \
	X(jb2_open, JB2 *, (const uint8_t *, long, const uint8_t *, long, int (*)(void), int *)) \
	X(jb2_row, int, (JB2 *, uint8_t *)) \
	X(jb2_size, void, (const JB2 *, int *, int *)) \
	X(jpx_decode, int, (const uint8_t *, long, int, JPX_ROW, void *, int (*)(void), int *, int *, int *)) \
	X(jpx_info, int, (const uint8_t *, long, int, int *, int *, int *, int *))

#define EPOVL_MEMBER(name, ret, args) ret (*name) args;
typedef struct {
	unsigned long magic, abi;
	EPOVL_NET_LIST(EPOVL_MEMBER)
} EPOVL_NET;
typedef struct {
	unsigned long magic, abi;
	EPOVL_EDIT_LIST(EPOVL_MEMBER)
} EPOVL_EDIT;
typedef struct {
	unsigned long magic, abi;
	EPOVL_LIB_LIST(EPOVL_MEMBER)
} EPOVL_LIB;

typedef struct {
	unsigned long magic, abi;
	EPOVL_PIC_LIST(EPOVL_MEMBER)
	/* the decoders' progress hooks, set by pdfimg.c in EPDF.PRG (epovl.c's)
	   and copied into the overlay's before each call */
	void (**jpx_progress)(long, long);
	void (**jb2_progress)(long, long);
} EPOVL_PIC;

typedef struct {
	unsigned long magic, abi;
	EPOVL_UI_LIST(EPOVL_MEMBER)
} EPOVL_UI;

enum { EPOVL_NET_ID, EPOVL_EDIT_ID, EPOVL_LIB_ID, EPOVL_PIC_ID, EPOVL_UI_ID, EPOVL_N };

/* (epovl.c) where the overlays are: the program's folder */
void epovl_at(const char *dir);
/* the overlay loaded for a command that needs it: 1, or 0 when it can't
   be had (an alert has said why: missing, damaged, another version's, or
   not enough memory, which is tried again next time) */
int epovl_need(int id);
/* the main loop's, when nothing is under way: epdfedit.ovl given back once
   no edit, save or printing needs it */
void epovl_idle(void);
/* memory wanted (doc.c: a page or a picture refused it, or the last
   document closed): epdfpic.ovl given back where no decoder is open,
   epdfui.ovl where its dialog isn't up */
void epovl_spare(void);
/* the rigs' (log_event "ovl-..."): loaded now, and loads so far */
int epovl_loaded(int which);

#endif
