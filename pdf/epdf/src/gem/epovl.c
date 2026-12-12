/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * epovl.c - EPDF.PRG's side of its overlays (epovl.h): epdfnet.ovl, epdfedit.ovl,
 * epdflib.ovl, epdfpic.ovl and epdfui.ovl.
 *
 * epovl_need loads an overlay the first time a command needs it (the
 * command asks first, and stops when it can't be had: the alert says
 * why). The rest of EPDF calls the overlays' functions by their own names
 * here: each passes the call on while its overlay is loaded and otherwise
 * answers that nothing is under way. What View > Translate and the
 * Gateway are told at the start (the Gateway's address, the language, the
 * folder for its copies) is kept here and given to epdfnet.ovl when it
 * loads, so EPDF starts without it unless View > Translate is on.
 *
 * epdfnet.ovl stays loaded once it is (a translation or a Gateway copy
 * belongs to the document); epdfedit.ovl is given back when no edit,
 * save or printing is under way (epovl_idle).
 *
 * epdfpic.ovl (the JPX and JBIG2 decoders) is asked for by pdfimg.c on the
 * picture stack, where nothing may call the AES: it loads quietly, and when
 * it can't be had the picture is left out as one refused memory is ("ovl-
 * failed" in the log; missing, damaged or another build's isn't tried
 * again). It stays while documents are open and is given back when the
 * last one closes or a page or picture is refused memory (epovl_pic_free,
 * from doc.c), never while a decoder is open (pic_open).
 *
 * epdfui.ovl (Options > Settings..., Help > Keys...) is loaded by the first
 * of them and kept, given back with epdfpic.ovl (epovl_spare), never while
 * its dialog is up (ui_open).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "util.h"
#include "alert.h"
#include "ovl.h"
#include "tos.h"
#include "gemui.h"
#include "epdf.h"
#include "epovl.h"
#include "pdf.h"

#ifndef EP_OVL_ABI
#error "EP_OVL_ABI: the Makefile gives it"
#endif

/* mkovl.py's lists (build/gen/epnet_imports.c, epedit_imports.c) */
extern const void *const epnet_imports[], *const epedit_imports[], *const eplib_imports[], *const eppic_imports[],
	*const epui_imports[];
extern const unsigned long epnet_imports_n, epnet_imports_crc, epedit_imports_n, epedit_imports_crc, eplib_imports_n,
	eplib_imports_crc, eppic_imports_n, eppic_imports_crc, epui_imports_n, epui_imports_crc;

/* the rigs' (epdf.inf's PRINTTO= and PRINTRANGE=), read by prjob.c */
const char *prjob_device;
long prjob_first, prjob_last;

typedef struct {
	const char *file, *name, *tag;
	const void *const *list;
	const unsigned long *n, *crc;
	unsigned long magic;
	char *path;
	void *image;
	long taken;
	int loads;
} OV;

static OV ov[EPOVL_N] = {
	{ "epdfnet.ovl", "EPDFNET.OVL", "EPNI", epnet_imports, &epnet_imports_n, &epnet_imports_crc, EPOVL_NET_MAGIC, NULL, NULL, 0, 0 },
	{ "epdfedit.ovl", "EPDFEDIT.OVL", "EPEI", epedit_imports, &epedit_imports_n, &epedit_imports_crc, EPOVL_EDIT_MAGIC, NULL, NULL, 0, 0 },
	{ "epdflib.ovl", "EPDFLIB.OVL", "EPLI", eplib_imports, &eplib_imports_n, &eplib_imports_crc, EPOVL_LIB_MAGIC, NULL, NULL, 0, 0 },
	{ "epdfpic.ovl", "EPDFPIC.OVL", "EPPI", eppic_imports, &eppic_imports_n, &eppic_imports_crc, EPOVL_PIC_MAGIC, NULL, NULL, 0, 0 },
	{ "epdfui.ovl", "EPDFUI.OVL", "EPUI", epui_imports, &epui_imports_n, &epui_imports_crc, EPOVL_UI_MAGIC, NULL, NULL, 0, 0 },
};
#define NET ((const EPOVL_NET *)ov[EPOVL_NET_ID].image)
#define EDIT ((const EPOVL_EDIT *)ov[EPOVL_EDIT_ID].image)
#define LIB ((const EPOVL_LIB *)ov[EPOVL_LIB_ID].image)
#define PIC ((const EPOVL_PIC *)ov[EPOVL_PIC_ID].image)
#define UI ((const EPOVL_UI *)ov[EPOVL_UI_ID].image)

/* what epdfnet.ovl is given when it loads */
static char paths[EPOVL_N][256];	/* (in BSS) */
static char tr_host[64], tr_lang[8], gw_dir[200];
static unsigned short tr_port_set;
static int tr_host_set, gw_dir_set;

void epovl_at(const char *dir)
{
	int i;

	for (i = 0; i < EPOVL_N; i++) {
		ov[i].path = paths[i];
		path_join(paths[i], sizeof paths[i], dir, ov[i].file);
	}
}

/* what epdflib.ovl is given when it loads (the start's settings) */
static char lib_host[64], lib_dir[200];
static unsigned short lib_port;
static int lib_conv[6], lib_conv_set, lib_host_set;

static void lib_loaded(void)
{
	if (lib_host_set)
		LIB->lib_setup(lib_host, lib_port, "", lib_dir);
	if (lib_conv_set)
		LIB->lib_set_conv(lib_conv[0], lib_conv[1], lib_conv[2], lib_conv[3], lib_conv[4], lib_conv[5]);
}

/* ovl.c's TT RAM for epdflib.ovl (ovl_load_tail_pf): Mxalloc's alternative
   RAM where the machine has it, else NULL (the heap's tail then) */
void *pf_ovl_alloc(long n)
{
	long tt = (long)Mxalloc(-1L, 1);	/* (TT RAM's largest block: 0 without it, -32 on a TOS without Mxalloc) */

	if (tt < n + 4096L)
		return NULL;
	return Mxalloc(n, 1);
}

void pf_ovl_free(void *p)
{
	Mfree(p);
}

static void net_loaded(void)
{
	if (gw_dir_set)
		NET->gw_set_temp_dir(gw_dir);
	if (tr_host_set)
		NET->tr_setup(tr_host, tr_port_set);
	/* (the language was taken unchecked at the start: checked now) */
	NET->tr_set(0, NET->translate_code_ok(tr_lang) ? tr_lang : "");
}

/* the overlay loaded: 1, or 0 with *kind (its log's word) */
static int load(int id, const char **kind)
{
	OV *o = &ov[id];
	OVL_IMPORTS im;
	char err[120], kb[48];
	int later = 0;
	void *img;
	long taken;

	if (o->image)
		return 1;
	ovl_imports_start(&im, o->tag, o->list, *o->n, *o->crc);
	/* epdflib.ovl into TT RAM where there is some (pf_ovl_alloc below): the
	   ST RAM kept for the screen and the reader */
	img = id == EPOVL_LIB_ID ? ovl_load_tail_pf(o->path, &taken, err, sizeof err, ovl_imports, &im, &later) :
				   ovl_load_tail(o->path, &taken, err, sizeof err, ovl_imports, &im, &later);
	if (img && (((const unsigned long *)img)[0] != o->magic || ((const unsigned long *)img)[1] != EP_OVL_ABI)) {
		free(img);
		img = NULL;
		im.result = OVL_IMP_OTHER;
	}
	if (!img) {
		*kind = pf_size(o->path) < 0 ? "missing" : later ? "memory" : im.result == OVL_IMP_OTHER ? "other" : "damaged";
		log_event("ovl-failed", o->file, *kind);
		return 0;
	}
	ovl_flush();			/* (its code was written as data) */
	o->image = img;
	o->taken = taken;
	o->loads++;
	snprintf(kb, sizeof kb, "%ld at %lx room %ld", taken, (unsigned long)img, heap_room());
	log_event("ovl-load", o->file, kb);
	if (id == EPOVL_NET_ID)
		net_loaded();
	if (id == EPOVL_LIB_ID)
		lib_loaded();
	return 1;
}

int epovl_need(int id)
{
	const OV *o = &ov[id];
	const char *kind;

	if (o->image)
		return 1;
	if (load(id, &kind))
		return 1;
	/* the words of render.ovl's (rdraw.c) */
	if (kind[0] == 'm' && kind[1] == 'i')
		alert(1, "[1][%s is missing: copy it from EPDF's release, beside EPDF.PRG.][ OK ]", o->name);
	else if (kind[0] == 'm')
		alert(1, "[1][Not enough memory for %s.][ OK ]", o->name);
	else if (kind[0] == 'o')
		alert(1, "[1][%s doesn't suit this EPDF: take the one from its release.][ OK ]", o->name);
	else
		alert(1, "[1][%s is damaged: copy it again from EPDF's release.][ OK ]", o->name);
	return 0;
}

int epovl_loaded(int id)
{
	return ov[id].image ? ov[id].loads : -ov[id].loads;
}

static int pic_open;			/* decoders open: jpx_decode under way, jb2_open's not closed */

static void give_back(OV *o)
{
	char room[24];

	free(o->image);
	o->image = NULL;
	snprintf(room, sizeof room, "room %ld", heap_room());
	log_event("ovl-free", o->file, room);
}

void epovl_idle(void)
{
	if (EDIT && !EDIT->edjob_on() && !EDIT->prjob_on())
		give_back(&ov[EPOVL_EDIT_ID]);
}

/* epdfpic.ovl kept while documents are open (a book of JBIG2 scans would
   load it again for every page) and epdfui.ovl once Settings has been
   opened (opened again without the disk): both given back when the last
   document closes or a page or a picture is refused memory (doc.c), unless
   a decoder is open or the dialog is up */
static int ui_open;

void epovl_spare(void)
{
	if (PIC && !pic_open)
		give_back(&ov[EPOVL_PIC_ID]);
	if (UI && !ui_open)
		give_back(&ov[EPOVL_UI_ID]);
}

/* ---------------------------------------------------------------- epdfui.ovl */

short settings_fsel;			/* (gatedlg.c's tick, read by epdf.c after OK) */

const char *gate_dialog_host(void) { return UI ? UI->gate_dialog_host() : ""; }

int gate_dialog_tr(char *host, int hostcap, unsigned short *port, char *to, int tocap, const char *to_name,
		   int (*pick)(char *, int, char *, int, short, short), void (*languages)(void), GWCONV *gw)
{
	int r;

	if (!epovl_need(EPOVL_UI_ID))
		return 0;
	ui_open++;
	r = UI->gate_dialog_tr(host, hostcap, port, to, tocap, to_name, pick, languages, gw);
	ui_open--;
	return r;
}

void keys_dialog(void)
{
	if (!epovl_need(EPOVL_UI_ID))
		return;
	ui_open++;
	UI->keys_dialog();
	ui_open--;
}

/* ---------------------------------------------------------------- epdfnet.ovl */

int gw_busy(void) { return NET ? NET->gw_busy() : 0; }
void gw_forget(const char *open_now) { if (NET) NET->gw_forget(open_now); }
const char *gw_host(void) { return NET ? NET->gw_host() : ""; }
int gw_is_temp(const char *path) { return NET ? NET->gw_is_temp(path) : 0; }
int gw_result(char *copy, int ncopy, char *why, int nwhy)
{
	if (NET)
		return NET->gw_result(copy, ncopy, why, nwhy);
	copy[0] = why[0] = '\0';
	return 0;
}
void gw_set_conv(int pages, int photos, int optimise, int previews) { if (NET) NET->gw_set_conv(pages, photos, optimise, previews); }
void gw_set_keep(int on) { if (NET) NET->gw_set_keep(on); }
void gw_set_password(const char *pw) { if (NET) NET->gw_set_password(pw); }
void gw_set_temp_dir(const char *dir)
{
	snprintf(gw_dir, sizeof gw_dir, "%s", dir);
	gw_dir_set = 1;
	if (NET)
		NET->gw_set_temp_dir(dir);
}
void gw_set_thumbs(int on) { if (NET) NET->gw_set_thumbs(on); }
void gw_set_translate(const char *to) { if (NET) NET->gw_set_translate(to); }
int gw_slice(int ms) { return NET ? NET->gw_slice(ms) : 0; }
const char *gw_source(void) { return NET ? NET->gw_source() : ""; }
int gw_start(const char *pdf, const char *open_now, const char *host, unsigned short port)
{
	return NET ? NET->gw_start(pdf, open_now, host, port) : GW_NO_MEMORY;
}
void gw_stop(void) { if (NET) NET->gw_stop(); }
const char *gw_words(char *w, int n, long *done, long *total)
{
	if (NET)
		return NET->gw_words(w, n, done, total);
	w[0] = '\0';
	*done = *total = 0;
	return w;
}

void langs_job_begin(langs_job *j, const char *host, unsigned short port, int id, int adding_mb, unsigned long now_ms)
{
	if (NET)
		NET->langs_job_begin(j, host, port, id, adding_mb, now_ms);
}
short langs_job_permille(const langs_job *j) { return NET ? NET->langs_job_permille(j) : 0; }
int langs_job_step(langs_job *j, unsigned long now_ms) { return NET ? NET->langs_job_step(j, now_ms) : LJ_LOST; }
int langs_run(langs *l) { return NET ? NET->langs_run(l) : 0; }

int tr_busy(void) { return NET ? NET->tr_busy() : 0; }
const char *tr_failed(void) { return NET ? NET->tr_failed() : NULL; }
void tr_halt(void) { if (NET) NET->tr_halt(); }
void tr_new_document(void) { if (NET) NET->tr_new_document(); }
int tr_on(void) { return NET ? NET->tr_on() : 0; }
int tr_page(long *n)
{
	if (NET)
		return NET->tr_page(n);
	*n = -1;
	return 0;
}
void tr_set(int on, const char *lang)
{
	if (lang)
		snprintf(tr_lang, sizeof tr_lang, "%s", lang);
	if (NET)
		NET->tr_set(on, lang);
}
void tr_setup(const char *host, unsigned short port)
{
	snprintf(tr_host, sizeof tr_host, "%s", host ? host : "");
	tr_port_set = port;
	tr_host_set = 1;
	if (NET)
		NET->tr_setup(host, port);
}
long tr_slice(int ms) { return NET ? NET->tr_slice(ms) : -1; }
void tr_stop(void) { if (NET) NET->tr_stop(); }
const char *tr_to(void) { return NET ? NET->tr_to() : tr_lang; }

char *translate_atari(const char *host, unsigned short port, const char *to, const char *from, const char *atari, long n,
		      translate_turn_fn turn, char *from_used, long *outlen, char *err, int errlen)
{
	if (NET)
		return NET->translate_atari(host, port, to, from, atari, n, turn, from_used, outlen, err, errlen);
	snprintf(err, (size_t)errlen, "EPDFNET.OVL isn't loaded");
	return NULL;
}
/* (before epdfnet.ovl is loaded, the start's language is taken as it is
   and checked when it loads: net_loaded) */
int translate_code_ok(const char *code) { return NET ? NET->translate_code_ok(code) : code && code[0]; }
int translate_languages(const char *host, unsigned short port, SBUF *out, char *err, int errlen)
{
	if (NET)
		return NET->translate_languages(host, port, out, err, errlen);
	snprintf(err, (size_t)errlen, "EPDFNET.OVL isn't loaded");
	return 0;
}

/* ---------------------------------------------------------------- epdfedit.ovl */

int cv_picture_pdf(int kind, const char *in, const char *out, char *err, int errlen)
{
	if (EDIT)
		return EDIT->cv_picture_pdf(kind, in, out, err, errlen);
	snprintf(err, (size_t)errlen, "EPDFEDIT.OVL isn't loaded");
	return -1;
}
int edjob_copy(const char *from, const char *to) { return EDIT ? EDIT->edjob_copy(from, to) : 0; }
int edjob_edit(const char *const *srcs, int n, const PSPAGE *pg, long np, const char *to)
{
	return EDIT ? EDIT->edjob_edit(srcs, n, pg, np, to) : 0;
}
int edjob_on(void) { return EDIT ? EDIT->edjob_on() : 0; }
int edjob_progress(long *done, long *total)
{
	if (EDIT)
		return EDIT->edjob_progress(done, total);
	*done = *total = 0;
	return 0;
}
int edjob_slice(unsigned long ms, char *err, int errlen)
{
	if (EDIT)
		return EDIT->edjob_slice(ms, err, errlen);
	snprintf(err, (size_t)errlen, "EPDFEDIT.OVL isn't loaded");
	return ED_FAILED;
}
void edjob_stop(void) { if (EDIT) EDIT->edjob_stop(); }
int prjob_begin(void) { return EDIT ? EDIT->prjob_begin() : 0; }
int prjob_on(void) { return EDIT ? EDIT->prjob_on() : 0; }
int prjob_progress(char *w, int n, long *done, long *total)
{
	if (EDIT)
		return EDIT->prjob_progress(w, n, done, total);
	*done = *total = 0;
	return 0;
}
void prjob_slice(unsigned long ms) { if (EDIT) EDIT->prjob_slice(ms); }
void prjob_stop(void) { if (EDIT) EDIT->prjob_stop(); }

/* ---------------------------------------------------------------- epdflib.ovl */

int lib_busy(void) { return LIB ? LIB->lib_busy() : LIBJ_NONE; }
void lib_close(void) { if (LIB) LIB->lib_close(); }
int lib_copy(const char *from, const char *to, long base) { return LIB ? LIB->lib_copy(from, to, base) : 0; }
int lib_edit(const char *path, long base, const char *const *files, int nfiles, const char *list)
{
	return LIB ? LIB->lib_edit(path, base, files, nfiles, list) : 0;
}
int lib_open(const char *path, const char *pw) { return LIB ? LIB->lib_open(path, pw) : 0; }
const FP_PLACE *lib_place(void) { return LIB ? LIB->lib_place() : NULL; }
int lib_result(char *local, int nlocal, long *id, long *ver, char *kept, int nkept, char *why, int nwhy)
{
	if (LIB)
		return LIB->lib_result(local, nlocal, id, ver, kept, nkept, why, nwhy);
	snprintf(why, (size_t)nwhy, "EPDFLIB.OVL isn't loaded");
	return 0;
}
void lib_set_conv(int pages, int photos, int optimise, int previews, int keep, int thumbs)
{
	lib_conv[0] = pages;
	lib_conv[1] = photos;
	lib_conv[2] = optimise;
	lib_conv[3] = previews;
	lib_conv[4] = keep;
	lib_conv[5] = thumbs;
	lib_conv_set = 1;
	if (LIB)
		LIB->lib_set_conv(pages, photos, optimise, previews, keep, thumbs);
}
void lib_set_save(int optimised_only, const char *title) { if (LIB) LIB->lib_set_save(optimised_only, title); }
void lib_setup(const char *host, unsigned short port, const char *pass, const char *dir)
{
	(void)pass;			/* (the Library's own password: asked for when it has one, never kept) */
	snprintf(lib_host, sizeof lib_host, "%s", host ? host : "");
	snprintf(lib_dir, sizeof lib_dir, "%s", dir ? dir : "");
	lib_port = port;
	lib_host_set = 1;
	if (LIB)
		LIB->lib_setup(lib_host, port, "", lib_dir);
}
int lib_slice(int ms) { return LIB ? LIB->lib_slice(ms) : 1; }
int lib_warm(void) { return LIB ? LIB->lib_warm() : 0; }
void lib_stop(void) { if (LIB) LIB->lib_stop(); }
int lib_store(const char *local, const char *path, long base) { return LIB ? LIB->lib_store(local, path, base) : 0; }
void lib_title(const char *path, char *out, int n)
{
	if (LIB)
		LIB->lib_title(path, out, n);
	else
		snprintf(out, (size_t)n, "%s", path);
}
int libview_click(short mx, short my, short clicks, short kstate, short right)
{
	return LIB ? LIB->libview_click(mx, my, clicks, kstate, right) : 0;
}
void libview_close(void) { if (LIB) LIB->libview_close(); }
short libview_handle(void) { return LIB ? LIB->libview_handle() : -1; }
int libview_key(short kstate, short key) { return LIB ? LIB->libview_key(kstate, key) : 0; }
void libview_message(const short *msg) { if (LIB) LIB->libview_message(msg); }
int libview_open(void) { return LIB ? LIB->libview_open() : 0; }
void libview_opened(int ok) { if (LIB) LIB->libview_opened(ok); }
int libview_store(const char *local) { return LIB ? LIB->libview_store(local) : 0; }
void libview_stored(int ok) { if (LIB) LIB->libview_stored(ok); }
int libview_turn(void) { return LIB ? LIB->libview_turn() : 0; }
const char *lib_words(char *w, int n, long *done, long *total)
{
	if (LIB)
		return LIB->lib_words(w, n, done, total);
	w[0] = '\0';
	*done = *total = 0;
	return w;
}

/* ---------------------------------------------------------------- epdfpic.ovl */

/* pdfimg.c's hooks (it sets them at the start), copied into the overlay's */
void (*jpx_progress)(long done, long of);
void (*jb2_progress)(long done, long of);
static int pic_bad;			/* missing, damaged or another build's: not tried again */

/* the decoders, loaded on the picture stack (no alert there): NULL when they
   can't be had, *memory 1 when for want of memory (tried again next time) */
static const EPOVL_PIC *pic(int *memory)
{
	const char *kind;

	*memory = 0;
	if (!PIC) {
		int ok;

		if (pic_bad)
			return NULL;
		/* (from the main heap: a picture's slices run in its zone, given
		   back when the picture ends; doc.c's doc_heap_main) */
		if (pdf_main_heap)
			pdf_main_heap(1);
		ok = load(EPOVL_PIC_ID, &kind);
		if (pdf_main_heap)
			pdf_main_heap(0);
		if (!ok) {
			if (kind[0] == 'm' && kind[1] == 'e')
				*memory = 1;
			else
				pic_bad = 1;
			return NULL;
		}
	}
	*PIC->jpx_progress = jpx_progress;
	*PIC->jb2_progress = jb2_progress;
	return PIC;
}

int jpx_info(const uint8_t *d, long n, int reduce, int *w, int *h, int *comps, int *levels)
{
	int memory;
	const EPOVL_PIC *p = pic(&memory);

	if (!p)
		return memory ? JPX_MEMORY : JPX_UNSUPPORTED;
	return p->jpx_info(d, n, reduce, w, h, comps, levels);
}

int jpx_decode(const uint8_t *d, long n, int reduce, JPX_ROW row, void *u, int (*poll)(void), int *w, int *h, int *comps)
{
	int memory, r;
	const EPOVL_PIC *p = pic(&memory);

	if (!p)
		return memory ? JPX_MEMORY : JPX_UNSUPPORTED;
	pic_open++;
	r = p->jpx_decode(d, n, reduce, row, u, poll, w, h, comps);
	pic_open--;
	return r;
}

JB2 *jb2_open(const uint8_t *globals, long gn, const uint8_t *data, long n, int (*poll)(void), int *err)
{
	int memory;
	const EPOVL_PIC *p = pic(&memory);
	JB2 *j;

	if (!p) {
		*err = memory ? JB2_MEMORY : JB2_UNSUPPORTED;
		return NULL;
	}
	if ((j = p->jb2_open(globals, gn, data, n, poll, err)) != NULL)
		pic_open++;
	return j;
}

/* (the rest only on a decoder jb2_open gave: the overlay is there till it
   is closed) */
void jb2_size(const JB2 *j, int *w, int *h) { PIC->jb2_size(j, w, h); }
int jb2_row(JB2 *j, uint8_t *row) { return PIC->jb2_row(j, row); }
int jb2_error(const JB2 *j) { return PIC->jb2_error(j); }
void jb2_close(JB2 *j)
{
	if (j && PIC) {
		PIC->jb2_close(j);
		pic_open--;
	}
}
