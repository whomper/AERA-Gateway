/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * ovhead.c - an overlay's head (epovl.h), first in its text
 * (common/tlsovl/ovl.ld keeps the .tlsovl section there): built with
 * -DOVHEAD_NET for epdfnet.ovl, -DOVHEAD_EDIT for epdfedit.ovl, -DOVHEAD_LIB
 * for epdflib.ovl, -DOVHEAD_PIC for epdfpic.ovl, -DOVHEAD_UI for epdfui.ovl, and
 * EP_OVL_ABI (the Makefile's: the program's headers), which epovl.c
 * checks against its own.
 */
#include "epovl.h"

#ifndef EP_OVL_ABI
#error "EP_OVL_ABI: the Makefile gives it"
#endif

#define EPOVL_ENTRY(name, ret, args) name,

#if defined(OVHEAD_NET)
__attribute__((section(".tlsovl"), used)) const EPOVL_NET epovl_head = {
	EPOVL_NET_MAGIC, EP_OVL_ABI,
	EPOVL_NET_LIST(EPOVL_ENTRY)
};
#elif defined(OVHEAD_EDIT)
__attribute__((section(".tlsovl"), used)) const EPOVL_EDIT epovl_head = {
	EPOVL_EDIT_MAGIC, EP_OVL_ABI,
	EPOVL_EDIT_LIST(EPOVL_ENTRY)
};
#elif defined(OVHEAD_LIB)
__attribute__((section(".tlsovl"), used)) const EPOVL_LIB epovl_head = {
	EPOVL_LIB_MAGIC, EP_OVL_ABI,
	EPOVL_LIB_LIST(EPOVL_ENTRY)
};
#elif defined(OVHEAD_PIC)
__attribute__((section(".tlsovl"), used)) const EPOVL_PIC epovl_head = {
	EPOVL_PIC_MAGIC, EP_OVL_ABI,
	EPOVL_PIC_LIST(EPOVL_ENTRY)
	&jpx_progress, &jb2_progress
};
#elif defined(OVHEAD_UI)
__attribute__((section(".tlsovl"), used)) const EPOVL_UI epovl_head = {
	EPOVL_UI_MAGIC, EP_OVL_ABI,
	EPOVL_UI_LIST(EPOVL_ENTRY)
};
#else
#error "OVHEAD_NET, OVHEAD_EDIT, OVHEAD_LIB, OVHEAD_PIC or OVHEAD_UI"
#endif
