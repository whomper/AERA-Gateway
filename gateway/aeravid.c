/* SPDX-License-Identifier: GPL-2.0-or-later
 * Copyright (C) 2026 AERA | Erez Yaary */
/*
 * aeravid: EVideo's picture encoder on the Gateway (docs/DESIGN.md 3.5).
 * videogate.py feeds it the frames it has chosen to send, decoded and
 * scaled by ffmpeg; it reduces each to the Atari screen's own format with
 * an ordered dither and sends only the 16-pixel groups that changed by
 * more than the threshold, against what it has sent before (so a frame
 * videogate leaves out costs nothing: the next one carries the change).
 * The reduction and the runs are AERA-Atari's common/tests/vidbench
 * videnc.py's, computed the same way, so the same frames and palette give
 * the same bytes (video/test_aeravid.py checks it).
 *
 *   aeravid FORMAT W H [--pal FILE] [--merge B] [--vq] [--band N] [--gauge] [--tiles auto|on]
 *
 * FORMAT mono, st2, st4, f6, f8, tc16, c8. W a multiple of 16.
 * --pal FILE: the palette, N x (R, G, B) bytes; without it the palette is
 * chosen (a median cut) from the first frame and sent with it.
 *
 * In, on stdin, for each frame: an 8-byte head ("F", flags, u16 threshold
 * x 16, u32 time in ms, big-endian), then W x H x 3 bytes of RGB. The
 * flags: bit 0 the book cleared (--vq), bit 1 a whole picture, every
 * group sent as the first frame's (videogate's refresh over UDP).
 * "Q" as a head's first byte ends it.
 *
 * "W" (videogate 1.11, 23 Dec 2026): a window of the frames to come, before them: "W", u8 N (1-32), then N
 * frames of W x H x 3 bytes (no heads). The palette is chosen from them (a median cut of all N at once): before
 * the first frame, as its palette (so a stream does not take the colors of one dark first frame); after it, put
 * in where it is 25% nearer the frames than the palette in use (the 4 x 4 cells' mean difference over the N):
 * the next frame then goes with the new "P" packet, whole, and the book cleared. Only for the formats with
 * a palette and without --pal.
 * "--gauge" (videogate 1.12, 24 Dec 2026): after the first 40 frames a child process codes them as 16 x 1 groups
 * and as 8 x 8 tiles (the study's models) and puts a "G" packet out, once: a line of text, the verdict ("tiles",
 * "marginal", "groups", "unsure"), the tiles' bytes over the groups' at the same error, and the figures. A report
 * for the Gateway's log, not for the Atari. AERAVID_GAUGE_DEBUG=1: its points on stderr.
 * Out, on stdout: the stream's packets (DESIGN.md 3.2): a "P" packet
 * before the first frame where there is a palette, then a "V" packet for
 * every frame, written whole and flushed.
 *
 * --band N (videogate 1.9, 19 Dec 2026): each frame, one Nth of the picture's rows, a different Nth each time
 * round, is compared exactly (any change at all, as threshold 0), whatever the threshold: a change too small
 * for the threshold, left unsent frame after frame when the network is short, is sent within N frames and
 * the picture stops carrying what it no longer shows. N 1: every row, every frame.
 *
 * --vq (st4, f6, f8, tc16; decided 12 Dec 2026, docs/FRAMESTUDY.md): a
 * "Q" packet for every frame instead, the codebook's. Both ends keep a
 * book of VQ_K groups, the oldest replaced first. A group changed (its
 * four 4-pixel cells' average color moved more than the threshold) and
 * near one in the book (by that measure, within 0.7 of the threshold, one
 * put on a row of the same dither phase, the row & 3) goes as the book's number, u16
 * under 0x8000; one near none goes whole, as 0x8000 | its place in the
 * book, then its bytes, and is put there. A frame head's second byte's
 * bit 0 clears the book first (videogate's, each 5 s of the video: the
 * Atari keeps its pictures for a jump there); the packet's flags then
 * have bit 1 set.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <errno.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>

enum { F_MONO, F_ST2, F_ST4, F_F6, F_F8, F_TC16, F_C8 };
static const struct { const char *name; int planes, gbytes, pal, bits; } FMT[] = {
	{ "mono", 1, 2, 0, 0 },
	{ "st2", 2, 4, 4, 4 },
	{ "st4", 4, 8, 16, 4 },
	{ "f6", 6, 12, 64, 6 },
	{ "f8", 8, 16, 256, 6 },
	{ "tc16", 0, 32, 0, 0 },
	{ "c8", 0, 16, 64, 6 },
};

static int fmt, W, H, upr, gb, npal, merge = 4;
/* f8 with its own palette: the registers from RES_FIRST to RES_LAST the
   picture's (239 colors), 0-15 and 255 left to GEM, its pens 0-15 (the
   window's frame, the strip, the menus and the desktop as they were,
   decided 10 Dec 2026: the whole palette but those) */
#define RES_FIRST 16
#define RES_N 239
static int resv;
static uint8_t pal[256][3];
static uint8_t lut[32][32][32];
static float bayer[4][4];

static void die(const char *s)
{
	fprintf(stderr, "aeravid: %s\n", s);
	exit(2);
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v >> 16); put16(p + 2, v & 0xffff); }

/* videnc.py's nearest_lut: each cell of a 5-bit cube to its nearest pen
   (the first of equals) */
static void make_lut(void)
{
	int r, g, b, i;
	for (r = 0; r < 32; r++)
		for (g = 0; g < 32; g++)
			for (b = 0; b < 32; b++) {
				int cr = r * 255 / 31, cg = g * 255 / 31, cb = b * 255 / 31, best = 0;
				long bd = -1;
				for (i = resv ? RES_FIRST : 0; i < (resv ? RES_FIRST + RES_N : npal); i++) {
					long dr = cr - pal[i][0], dg = cg - pal[i][1], db = cb - pal[i][2];
					long d = dr * dr + dg * dg + db * db;
					if (bd < 0 || d < bd)
						bd = d, best = i;
				}
				lut[r][g][b] = (uint8_t)best;
			}
}

/* ---- the palette when none is given: a median cut of the first frame,
   then each color at the hardware's bits a gun (videnc.py's rounding) ---- */
typedef struct { int lo, hi; } BOX;
static uint8_t *cut_px;
static int cut_ch;

static int by_ch(const void *a, const void *b)
{
	return ((const uint8_t *)a)[cut_ch] - ((const uint8_t *)b)[cut_ch];
}

static void median_cut(const uint8_t *rgb, long n)
{
	BOX box[256];
	int nb = 1, i, k;
	long step = n > 40000 ? n / 40000 : 1, m = 0;
	cut_px = malloc((size_t)(n / step + 1) * 3);
	if (!cut_px)
		die("no memory");
	for (i = 0; (long)i * step < n; i++, m++)
		memcpy(cut_px + m * 3, rgb + (long)i * step * 3, 3);
	box[0].lo = 0, box[0].hi = (int)m;
	while (nb < npal) {
		int best = -1, bch = 0, brange = 0;
		for (i = 0; i < nb; i++) {
			int c;
			if (box[i].hi - box[i].lo < 2)
				continue;
			for (c = 0; c < 3; c++) {
				int lo = 255, hi = 0, j;
				for (j = box[i].lo; j < box[i].hi; j++) {
					int v = cut_px[j * 3 + c];
					lo = v < lo ? v : lo;
					hi = v > hi ? v : hi;
				}
				if (hi - lo > brange)
					brange = hi - lo, best = i, bch = c;
			}
		}
		if (best < 0)
			break;
		cut_ch = bch;
		qsort(cut_px + box[best].lo * 3, (size_t)(box[best].hi - box[best].lo), 3, by_ch);
		box[nb].hi = box[best].hi;
		box[best].hi = box[nb].lo = (box[best].lo + box[best].hi) / 2;
		nb++;
	}
	for (i = 0; i < npal; i++) {
		long s[3] = { 0, 0, 0 }, c = 0;
		int j;
		if (i < nb)
			for (j = box[i].lo; j < box[i].hi; j++, c++)
				for (k = 0; k < 3; k++)
					s[k] += cut_px[j * 3 + k];
		for (k = 0; k < 3; k++) {
			int lv = (1 << FMT[fmt].bits) - 1;
			long v = c ? (s[k] + c / 2) / c : 0;
			/* np.round(v * lv / 255) * 255 // lv */
			double q = (double)v * lv / 255;
			long r = (long)q;
			if (q - r > 0.5 || (q - r == 0.5 && (r & 1)))
				r++;
			pal[i][k] = (uint8_t)(r * 255 / lv);
		}
	}
	free(cut_px);
}

/* ---- one frame reduced: palette indices, or RGB565 (videnc.py's reduce) ---- */
static uint16_t *px;		/* W x H */
static int16_t *rgb, *shown_rgb;	/* the frame's colors as the Atari shows them, and what it shows */
static uint8_t *gr, *shown;	/* the groups: this frame's, and the screen's */
static uint8_t *chg;

/* ---- the codebook (--vq) ---- */
#define VQ_K 4096
#define VQ_CUBE 32		/* the buckets a gun: 256 / 8 */
static int vq;
static uint8_t *vq_bytes;		/* VQ_K x gb */
static int16_t *vq_rgb;		/* VQ_K x 16 x 3: its colors as the Atari shows them */
static int16_t vq_feat[VQ_K][12];	/* its cells' sums (4 pixels a cell: 0-1020 a gun) */
static int vq_head[4 * VQ_CUBE * VQ_CUBE * VQ_CUBE], vq_nxt[VQ_K], vq_prv[VQ_K], vq_where[VQ_K];
static int vq_slot, vq_used;
/* the group's row & 3, the dither's row: a group is found only among those
   put on rows of its phase (another row's dither, put here, lines up with
   the rows round it as vertical lines; 0.12's fault, 12 Dec 2026) */
static int vq_phase;

static void vq_clear(void)
{
	int i;
	for (i = 0; i < 4 * VQ_CUBE * VQ_CUBE * VQ_CUBE; i++)
		vq_head[i] = -1;
	for (i = 0; i < VQ_K; i++)
		vq_where[i] = -1;
	vq_slot = vq_used = 0;
}

/* a group's cells' sums, from the colors as shown (x the group's first pixel) */
static void vq_cells(const int16_t *c, int16_t *f)
{
	int k, i, g;
	for (k = 0; k < 4; k++)
		for (g = 0; g < 3; g++) {
			int t = 0;
			for (i = 0; i < 4; i++)
				t += c[(k * 4 + i) * 3 + g];
			f[k * 3 + g] = (int16_t)t;
		}
}

static int vq_dist(const int16_t *a, const int16_t *b, int stop)
{
	int i, d = 0;
	for (i = 0; i < 12; i++) {
		int e = a[i] - b[i];
		d += e < 0 ? -e : e;
		if (d > stop)
			break;
	}
	return d;
}

static int vq_bucket(const int16_t *f, int *c)
{
	int g;
	for (g = 0; g < 3; g++) {
		int v = (f[g] + f[3 + g] + f[6 + g] + f[9 + g]) / 16 / (256 / VQ_CUBE);
		c[g] = v < 0 ? 0 : v >= VQ_CUBE ? VQ_CUBE - 1 : v;
	}
	return ((vq_phase * VQ_CUBE + c[0]) * VQ_CUBE + c[1]) * VQ_CUBE + c[2];
}

/* the book's entry nearest f within lim (the sum over the 12 cells' guns), or -1:
   the buckets within one of f's */
static int vq_find(const int16_t *f, int lim)
{
	int c[3], x, y, z, e, best = -1, bd = lim;
	vq_bucket(f, c);
	for (x = c[0] - 1; x <= c[0] + 1; x++)
		for (y = c[1] - 1; y <= c[1] + 1; y++)
			for (z = c[2] - 1; z <= c[2] + 1; z++) {
				if (x < 0 || y < 0 || z < 0 || x >= VQ_CUBE || y >= VQ_CUBE || z >= VQ_CUBE)
					continue;
				for (e = vq_head[((vq_phase * VQ_CUBE + x) * VQ_CUBE + y) * VQ_CUBE + z]; e >= 0; e = vq_nxt[e]) {
					int d = vq_dist(f, vq_feat[e], bd);
					if (d <= bd)
						bd = d, best = e;
				}
			}
	return best;
}

/* a group into the book at its next place: that place's number */
static int vq_put(const int16_t *f, const uint8_t *bytes, const int16_t *rgb16)
{
	int e = vq_slot, c[3], b;
	if (vq_where[e] >= 0) {		/* (out of its bucket) */
		if (vq_prv[e] >= 0)
			vq_nxt[vq_prv[e]] = vq_nxt[e];
		else
			vq_head[vq_where[e]] = vq_nxt[e];
		if (vq_nxt[e] >= 0)
			vq_prv[vq_nxt[e]] = vq_prv[e];
	}
	memcpy(vq_feat[e], f, sizeof(vq_feat[e]));
	memcpy(vq_bytes + (long)e * gb, bytes, (size_t)gb);
	memcpy(vq_rgb + (long)e * 48, rgb16, 48 * sizeof(int16_t));
	b = vq_bucket(f, c);
	vq_prv[e] = -1;
	vq_nxt[e] = vq_head[b];
	if (vq_head[b] >= 0)
		vq_prv[vq_head[b]] = e;
	vq_head[b] = e;
	vq_where[e] = b;
	vq_slot = (vq_slot + 1) % VQ_K;
	if (vq_used < VQ_K)
		vq_used++;
	return e;
}

static void reduce(const uint8_t *in)
{
	int x, y;
	float spread = npal <= 16 ? 48.0f : 20.0f;
	for (y = 0; y < H; y++)
		for (x = 0; x < W; x++) {
			const uint8_t *p = in + ((long)y * W + x) * 3;
			float b = bayer[y & 3][x & 3];
			long o = (long)y * W + x;
			if (fmt == F_MONO) {
				float g = (float)p[0] * 0.299f + (float)p[1] * 0.587f + (float)p[2] * 0.114f;
				px[o] = g + b * 255.0f < 128.0f;	/* 1 black */
			} else if (fmt == F_TC16) {
				int c[3], k;
				static const float m[3] = { 8.0f, 4.0f, 8.0f };
				for (k = 0; k < 3; k++) {
					float f = (float)p[k] + b * m[k];
					f = f < 0 ? 0 : f > 255 ? 255 : f;
					c[k] = (int)f;
				}
				px[o] = (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | (c[2] >> 3));
			} else {
				int c[3], k;
				for (k = 0; k < 3; k++) {
					float f = (float)p[k] + b * spread;
					f = f < 0 ? 0 : f > 255 ? 255 : f;
					c[k] = (int)f >> 3;
				}
				px[o] = lut[c[0]][c[1]][c[2]];
			}
		}
}

static void colors(void)
{
	long i, n = (long)W * H;
	for (i = 0; i < n; i++) {
		int16_t *c = rgb + i * 3;
		unsigned v = px[i];
		if (fmt == F_MONO)
			c[0] = c[1] = c[2] = (int16_t)((1 - (int)v) * 255);
		else if (fmt == F_TC16) {
			c[0] = (int16_t)((v >> 11) * 255 / 31);
			c[1] = (int16_t)((v >> 5 & 63) * 255 / 63);
			c[2] = (int16_t)((v & 31) * 255 / 31);
		} else
			c[0] = pal[v][0], c[1] = pal[v][1], c[2] = pal[v][2];
	}
}

/* the screen's bytes, group by group: planes interleaved a word each
   (planar), 16 big-endian RGB565 words (tc16), or 16 pen bytes from 192 (c8) */
static void groups(void)
{
	int y, gx, i, p;
	for (y = 0; y < H; y++)
		for (gx = 0; gx < upr; gx++) {
			const uint16_t *s = px + (long)y * W + gx * 16;
			uint8_t *d = gr + ((long)y * upr + gx) * gb;
			if (fmt == F_TC16) {
				for (i = 0; i < 16; i++)
					put16(d + i * 2, s[i]);
			} else if (fmt == F_C8) {
				for (i = 0; i < 16; i++)
					d[i] = (uint8_t)(192 + s[i]);
			} else
				for (p = 0; p < FMT[fmt].planes; p++) {
					unsigned w = 0;
					for (i = 0; i < 16; i++)
						w |= (unsigned)(s[i] >> p & 1) << (15 - i);
					put16(d + p * 2, w);
				}
		}
}

static uint8_t *out;
static long outcap;

static void need(long n)
{
	if (n > outcap) {
		outcap = n * 2;
		out = realloc(out, (size_t)outcap);
		if (!out)
			die("no memory");
	}
}

static void packet(int type, int flags, const uint8_t *body, long n)
{
	uint8_t h[8];
	h[0] = (uint8_t)type, h[1] = (uint8_t)flags, h[2] = h[3] = 0;
	put32(h + 4, (uint32_t)n);
	if (fwrite(h, 1, 8, stdout) != 8 || fwrite(body, 1, (size_t)n, stdout) != (size_t)n)
		exit(1);
}

/* the runs of groups that changed (videnc.py's encode), as a "V" body:
   u32 time, u16 runs, then u16 skip, u16 count and the groups for each */
static int refresh;		/* the head's bit 1 after the first: every group sent */
static int band;		/* --band N: see the head of this file */
static long band_k;		/* the frames since the first */
/* row y compared exactly this frame */
static int band_row(int y)
{
	long k;
	if (band <= 0)
		return 0;
	if (band == 1)
		return 1;
	k = band_k % band;
	return y >= (int)(k * H / band) && y < (int)((k + 1) * H / band);
}

static long encode(uint32_t ms, double thresh, int first)
{
	long n = 6, pos = 0, nruns = 0;
	int y, x, k;
	need(6 + (long)H * upr * (gb + 4));
	for (y = 0; y < H; y++)
		for (x = 0; x < upr; x++) {
			long g = (long)y * upr + x;
			int c = 0;
			if (refresh)
				c = 1;		/* (every group: the Atari's screen may be wrong) */
			else if (first || thresh <= 0 || band_row(y))
				c = memcmp(gr + g * gb, shown + g * gb, (size_t)gb) != 0;
			else {
				long s = 0;
				for (k = 0; k < 48; k++) {
					long d = rgb[((long)y * W + x * 16) * 3 + k] - shown_rgb[((long)y * W + x * 16) * 3 + k];
					s += d < 0 ? -d : d;
				}
				c = (double)s / 48.0 > thresh;
			}
			chg[g] = (uint8_t)c;
		}
	for (y = 0; y < H; y++) {
		int x0 = -1, x1 = 0;
		for (x = 0; x <= upr; x++) {
			int c = x < upr && chg[(long)y * upr + x];
			if (c && x0 >= 0 && (x - x1) * gb <= merge) {
				x1 = x + 1;
				continue;
			}
			if ((c || x == upr) && x0 >= 0) {
				long lin = (long)y * upr + x0, cnt = x1 - x0;
				put16(out + n, (unsigned)(lin - pos));
				put16(out + n + 2, (unsigned)cnt);
				memcpy(out + n + 4, gr + lin * gb, (size_t)(cnt * gb));
				memcpy(shown + lin * gb, gr + lin * gb, (size_t)(cnt * gb));
				if (!first)
					for (k = x0 * 16; k < x1 * 16; k++)
						memcpy(shown_rgb + ((long)y * W + k) * 3, rgb + ((long)y * W + k) * 3, 6);
				n += 4 + cnt * gb;
				pos = (long)y * upr + x1;
				nruns++;
				x0 = -1;
			}
			if (c && x0 < 0)
				x0 = x, x1 = x + 1;
		}
	}
	if (first)
		memcpy(shown_rgb, rgb, (size_t)W * H * 3 * sizeof(int16_t));
	put32(out, ms);
	put16(out + 4, (unsigned)nruns);
	return n;
}

/* (--vq) a frame as a "Q" body: u32 time, u16 runs; each run u16 skip,
   u16 count, then a u16 a group (the book's number, or 0x8000 | its place
   and the group's bytes). A group changed: its cells' average color more
   than thresh from the screen's, each gun (any change the first frame);
   the screen then shows the book's group, or this one */
static long encode_vq(uint32_t ms, double thresh, int first)
{
	long n = 6, pos = 0, nruns = 0;
	int y, x;
	int lim = (int)(thresh * 48 + 0.5);	/* (the mean over 12 cells' guns of 4 pixels' sum: x 4 x 12) */
	need(6 + (long)H * upr * (gb + 2) + (long)H * 4);
	for (y = 0; y < H; y++)
		for (x = 0; x < upr; x++) {
			long g = (long)y * upr + x, o = ((long)y * W + x * 16) * 3;
			int16_t a[12], b[12];
			if (first) {
				chg[g] = 1;
				continue;
			}
			vq_cells(rgb + o, a);
			vq_cells(shown_rgb + o, b);
			chg[g] = vq_dist(a, b, (band_row(y) ? 0 : lim) + 1) > (band_row(y) ? 0 : lim);
		}
	for (y = 0; y < H; y++) {
		for (x = 0; x < upr; x++) {
			long lin = (long)y * upr + x, cnt = 0, k;
			if (!chg[lin])
				continue;
			while (x + cnt < upr && chg[lin + cnt])
				cnt++;
			put16(out + n, (unsigned)(lin - pos));
			put16(out + n + 2, (unsigned)cnt);
			n += 4;
			for (k = 0; k < cnt; k++) {
				long g = lin + k, o = ((long)y * W + (x + k) * 16) * 3;
				int16_t f[12];
				int e;
				vq_cells(rgb + o, f);
				vq_phase = y & 3;
				e = vq_find(f, band_row(y) ? 0 : (lim * 7 + 5) / 10);	/* (a band's row: the book's only where as exact) */
				if (e >= 0) {
					put16(out + n, (unsigned)e);
					n += 2;
					memcpy(shown + g * gb, vq_bytes + (long)e * gb, (size_t)gb);
					memcpy(shown_rgb + o, vq_rgb + (long)e * 48, 48 * sizeof(int16_t));
				} else {
					e = vq_put(f, gr + g * gb, rgb + o);
					put16(out + n, 0x8000u | (unsigned)e);
					memcpy(out + n + 2, gr + g * gb, (size_t)gb);
					n += 2 + gb;
					memcpy(shown + g * gb, gr + g * gb, (size_t)gb);
					memcpy(shown_rgb + o, rgb + o, 48 * sizeof(int16_t));
				}
			}
			pos = lin + cnt;
			nruns++;
			x += (int)cnt - 1;
		}
	}
	put32(out, ms);
	put16(out + 4, (unsigned)nruns);
	return n;
}

/* the lighter first (the sum of the guns; equal: the bytes, so the order is fixed) */
static int lighter_first(const void *a, const void *b)
{
	const uint8_t *p = a, *q = b;
	int d = (q[0] + q[1] + q[2]) - (p[0] + p[1] + p[2]);
	return d ? d : memcmp(p, q, 3);
}

/* the palette for these pixels: the median cut and the pens the formats keep (once for the stream's first
   frame, or for a window: aeravid's "W"). npal is the format's own again each time */
static void choose_palette(const uint8_t *buf, long n)
{
	/* (f6, c8: the last pen, 255, is black whatever is set: TOS's VDI shows hardware register 255 as its
	   pen 1. The median cut has the other 63) */
	int last = fmt == F_F6 || fmt == F_C8;
	/* (st4: the first pen white and the last black, the screen's pens 0 and 1, which the strip under the
	   picture is drawn in, black and white (decided 6 Dec 2026); the median cut has the other 14. st2 can't
	   spare two of its 4: the lightest first and the darkest last. f8: its median cut in the registers from 16,
	   resv) */
	int bw = fmt == F_ST4;
	npal = FMT[fmt].pal;
	npal -= last + 2 * bw;
	if (resv) {
		npal = RES_N;
		median_cut(buf, n);
		memmove(pal[RES_FIRST], pal[0], (size_t)RES_N * 3);
		memset(pal, 0, (size_t)RES_FIRST * 3);
		memset(pal[255], 0, 3);
		npal = 256;
	} else
		median_cut(buf, n);
	npal += last + 2 * bw;
	if (bw) {
		memmove(pal[1], pal[0], (size_t)(npal - 2) * 3);
		pal[0][0] = pal[0][1] = pal[0][2] = 255;
	}
	if (last || bw)
		pal[npal - 1][0] = pal[npal - 1][1] = pal[npal - 1][2] = 0;
	if (fmt == F_ST2)
		qsort(pal, (size_t)npal, 3, lighter_first);
	make_lut();
}

static int pal_ready, pal_new;		/* the palette chosen (a window's or the first frame's); a new one waits for the next frame */

/* the 4 x 4 cells' mean difference between a frame and the colors drawn for it (0-255 a gun; the study's error) */
static double cell_err(const uint8_t *src)
{
	long cy, cx, cells = 0;
	double sum = 0;
	int k;
	for (cy = 0; cy + 4 <= H; cy += 4)
		for (cx = 0; cx + 4 <= W; cx += 4, cells++)
			for (k = 0; k < 3; k++) {
				int a = 0, b = 0, j, i;
				for (j = 0; j < 4; j++)
					for (i = 0; i < 4; i++) {
						long o = ((cy + j) * W + cx + i) * 3 + k;
						a += src[o];
						b += rgb[o];
					}
				sum += abs(a - b) / 16.0;
			}
	return cells ? sum / (cells * 3) : 0;
}

/* a window of N frames: the palette from them, adopted at once before the first frame, after it where 25% nearer */
static void window(const uint8_t *buf, int nfr, int first)
{
	long fb = (long)W * H * 3;
	uint8_t save[256][3];
	uint8_t savelut[sizeof(lut)];
	double cur = 0, cand = 0;
	int f, savenpal = npal;
	if (fmt == F_MONO || fmt == F_TC16 || !FMT[fmt].pal)
		return;
	if (first) {
		choose_palette(buf, (long)W * H * nfr);
		pal_ready = 1;
		return;
	}
	if (!pal_ready)
		return;
	memcpy(save, pal, sizeof(pal));
	memcpy(savelut, lut, sizeof(lut));
	for (f = 0; f < nfr; f++) {
		reduce(buf + fb * f);
		colors();
		cur += cell_err(buf + fb * f);
	}
	choose_palette(buf, (long)W * H * nfr);
	for (f = 0; f < nfr; f++) {
		reduce(buf + fb * f);
		colors();
		cand += cell_err(buf + fb * f);
	}
	if (cand < 0.75 * cur)
		pal_new = 1;
	else {
		memcpy(pal, save, sizeof(pal));
		memcpy(lut, savelut, sizeof(lut));
		npal = savenpal;
	}
}

/* ---- the tile gauge (--gauge, videogate 1.12): would 8 x 8 tiles in a book serve this film better than the
   16 x 1 groups? Report only: the Atari has no tiles yet (docs/FRAMESTUDY.md 7.1). The first GAUGE_N frames are
   kept; a child process (fork, nice) then codes them both ways as the study's models do (studytile.py): groups
   (a book of 4096, threshold 8) and tiles (a book of 2048, at 4 thresholds) and gives the bytes a frame and
   the error (the 4 x 4 cells' mean difference to the film). The tiles' bytes at the groups' error are found
   between its points, and the verdict is a "G" packet: tiles where they are 15% fewer or better, groups where
   they are not, and "unsure" where the groups' error lies outside the tiles' points. The packet's text:
   "verdict ratio | B/frame groups, tiles, at error | frames, changed units a frame" ---- */
static float t_rho = 0.75f;	/* the tiles' threshold over the groups' at the same error (the gauge's; 0.75 the study's) */
#define GAUGE_N 40
#define GAUGE_G_THR 8.0
static const double GAUGE_T_THR[4] = { 4, 6, 9, 14 };
static uint8_t *gauge_fr[GAUGE_N];
static int gauge_have;

typedef struct { double bytes, err, chg; } GRES;

static float absf(float v)
{
	return v < 0 ? -v : v;
}

static void unit_feat(const int16_t *r, int ux, int uy, int uw, int uh, float *f)
{
	int c, k, i, j;
	if (uh == 1) {
		const int16_t *p = r + ((long)uy * W + ux * uw) * 3;
		for (c = 0; c < 4; c++)
			for (k = 0; k < 3; k++) {
				int s = 0;
				for (i = 0; i < 4; i++)
					s += p[(c * 4 + i) * 3 + k];
				f[c * 3 + k] = s * 0.25f;
			}
	} else
		for (c = 0; c < 4; c++)
			for (k = 0; k < 3; k++) {
				const int16_t *p = r + (((long)uy * uh + (c >> 1) * 4) * W + ux * uw + (c & 1) * 4) * 3 + k;
				int s = 0;
				for (j = 0; j < 4; j++)
					for (i = 0; i < 4; i++)
						s += p[((long)j * W + i) * 3];
				f[c * 3 + k] = s * (1.0f / 16.0f);
			}
}

/* the coder of one kind of unit, over the frames; frame 0 only fills the screen and the book */
static GRES gauge_run(int16_t *const *R, uint8_t *const *F, int nfr, int uw, int uh, double thr, int K, long unit_b)
{
	int gx = W / uw, gy = H / uh, f, x, y, j, k, slot = 0, used = 0;
	float *sf = malloc((size_t)gx * gy * 12 * sizeof(float));
	float *bf = malloc((size_t)K * 12 * sizeof(float));
	int16_t *br = malloc((size_t)K * uw * uh * 3 * sizeof(int16_t));
	int16_t *sh = calloc((size_t)W * H * 3, sizeof(int16_t));
	float *cf = malloc((size_t)gx * gy * 12 * sizeof(float));
	GRES g = { 0, 0, 0 };
	if (!sf || !bf || !br || !sh || !cf)
		_exit(1);
	for (j = 0; j < gx * gy * 12; j++)
		sf[j] = 1e9f;
	for (f = 0; f < nfr; f++) {
		long body = 0, heads = 0, chn = 0;
		double e = 0;
		int cells = 0;
		for (y = 0; y < gy; y++)
			for (x = 0; x < gx; x++)
				unit_feat(R[f], x, y, uw, uh, cf + ((long)y * gx + x) * 12);
		for (y = 0; y < gy; y++) {
			int prev = 0;
			for (x = 0; x < gx; x++) {
				float *c = cf + ((long)y * gx + x) * 12, *s = sf + ((long)y * gx + x) * 12;
				float d = 0;
				int hit = -1, r;
				for (k = 0; k < 12; k++)
					d += absf(c[k] - s[k]);
				if (d / 12.0f <= (float)thr) {
					prev = 0;
					continue;
				}
				chn++;
				if (!prev)
					heads++;
				prev = 1;
				for (j = 0; j < used && hit < 0; j++) {
					float dd = 0;
					for (k = 0; k < 12 && dd <= (float)thr * 12; k++)
						dd += absf(c[k] - bf[j * 12 + k]);
					if (dd <= (float)thr * 12)
						hit = j;
				}
				if (hit >= 0) {
					body += 2;
				} else {
					hit = slot;
					slot = (slot + 1) % K;
					if (used < K)
						used++;
					memcpy(bf + hit * 12, c, 12 * sizeof(float));
					for (r = 0; r < uh; r++)
						memcpy(br + ((long)hit * uh + r) * uw * 3, R[f] + (((long)y * uh + r) * W + x * uw) * 3,
						       (size_t)uw * 3 * sizeof(int16_t));
					body += 2 + unit_b;
				}
				memcpy(s, bf + hit * 12, 12 * sizeof(float));
				for (r = 0; r < uh; r++)
					memcpy(sh + (((long)y * uh + r) * W + x * uw) * 3, br + ((long)hit * uh + r) * uw * 3,
					       (size_t)uw * 3 * sizeof(int16_t));
			}
		}
		if (uh == 1)
			body += 6 + 4 * heads;
		else
			body += 4L * gx * ((gy + 31) / 32) + 24;
		for (y = 0; y + 4 <= H; y += 4)
			for (x = 0; x + 4 <= W; x += 4, cells++)
				for (k = 0; k < 3; k++) {
					int a = 0, b = 0, j2, i2;
					for (j2 = 0; j2 < 4; j2++)
						for (i2 = 0; i2 < 4; i2++) {
							long o = (((long)y + j2) * W + x + i2) * 3 + k;
							a += sh[o], b += F[f][o];
						}
					e += abs(a - b) / 16.0;
				}
		if (f) {
			g.bytes += 8 + body;
			g.err += cells ? e / (cells * 3.0) : 0;
			g.chg += (double)chn;
		}
	}
	g.bytes /= nfr - 1, g.err /= nfr - 1, g.chg /= nfr - 1;
	free(sf), free(bf), free(br), free(sh), free(cf);
	return g;
}

static void gauge_child(int fd)
{
	int16_t *R[GAUGE_N];
	GRES g, t[4];
	double ratio = 0, bt = 0, rho = 0;
	const char *verdict;
	char line[200];
	int f, i, n = gauge_have;
	if (nice(10) < 0) {
		/* (no matter) */
	}
	for (f = 0; f < n; f++) {
		reduce(gauge_fr[f]);
		colors();
		R[f] = malloc((size_t)W * H * 3 * sizeof(int16_t));
		if (!R[f])
			_exit(1);
		memcpy(R[f], rgb, (size_t)W * H * 3 * sizeof(int16_t));
	}
	g = gauge_run(R, gauge_fr, n, 16, 1, GAUGE_G_THR, VQ_K, gb);
	for (i = 0; i < 4; i++)
		t[i] = gauge_run(R, gauge_fr, n, 8, 8, GAUGE_T_THR[i], 2048, 4L * gb);
	if (getenv("AERAVID_GAUGE_DEBUG")) {
		fprintf(stderr, "gauge: %.2f s of processor\n", (double)clock() / CLOCKS_PER_SEC);
		for (i = 0; i < 4; i++)
			fprintf(stderr, "gauge: tiles@%.0f %.0f B/frame err %.2f; groups %.0f err %.2f\n", GAUGE_T_THR[i], t[i].bytes, t[i].err, g.bytes, g.err);
	}
	verdict = "unsure";
	for (i = 0; i < 3; i++)
		if (g.err >= t[i].err && g.err <= t[i + 1].err && t[i + 1].err > t[i].err) {
			double u = (g.err - t[i].err) / (t[i + 1].err - t[i].err);
			bt = t[i].bytes * (1 - u) + t[i + 1].bytes * u;
			ratio = bt / g.bytes;
			rho = (GAUGE_T_THR[i] * (1 - u) + GAUGE_T_THR[i + 1] * u) / GAUGE_G_THR;
			verdict = ratio <= 0.85 ? "tiles" : ratio >= 0.95 ? "groups" : "marginal";
		}
	snprintf(line, sizeof(line), "%s %.2f | %.0f B/frame groups, %.0f tiles, at error %.2f | %d frames, %.0f groups, %.0f tiles changed a frame | tiles at %.2f of the threshold",
		 verdict, ratio, g.bytes, bt, g.err, n, g.chg, t[1].chg, rho);
	if (write(fd, line, strlen(line)) < 0) {
		/* (nobody listens) */
	}
	_exit(0);
}

static int gauge_fd = -1;
static int gauge_on;
static int gauge_verdict;		/* the last answer: 0 none yet, 1 tiles, 2 anything else */
static int gauge_again;			/* --tiles auto: another gauge after this many frames (every 300, 24 s) */
static int gauge_wait;

/* each frame: kept while the first ones come, then the child; the child's answer put out as a "G" packet */
static void gauge_frame(const uint8_t *frame)
{
	if (!gauge_on)
		return;
	if (gauge_wait > 0) {
		gauge_wait--;
		return;
	}
	if (gauge_have < GAUGE_N) {
		gauge_fr[gauge_have] = malloc((size_t)W * H * 3);
		if (!gauge_fr[gauge_have]) {
			gauge_on = 0;
			return;
		}
		memcpy(gauge_fr[gauge_have++], frame, (size_t)W * H * 3);
		if (gauge_have == GAUGE_N) {
			int pf[2];
			pid_t pid;
			if (pipe(pf)) {
				gauge_on = 0;
				return;
			}
			fflush(stdout);
			signal(SIGCHLD, SIG_IGN);
			pid = fork();
			if (pid == 0) {
				close(pf[0]);
				close(0);
				close(1);	/* (the stream's pipes are the parent's) */
				gauge_child(pf[1]);
			}
			close(pf[1]);
			if (pid < 0) {
				close(pf[0]);
				gauge_on = 0;
				return;
			}
			fcntl(pf[0], F_SETFL, O_NONBLOCK);
			gauge_fd = pf[0];
		}
	}
}

/* the child's answer, when it has come (a nonblocking read) */
static void gauge_done(int again)
{
	int i;
	close(gauge_fd);
	gauge_fd = -1;
	for (i = 0; i < gauge_have; i++)
		free(gauge_fr[i]);
	gauge_have = 0;
	if (again)
		gauge_wait = 300;
	else
		gauge_on = 0;
}

static void gauge_poll(void)
{
	char line[256];
	ssize_t n;
	if (gauge_fd < 0)
		return;
	n = read(gauge_fd, line, sizeof(line) - 1);
	if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
		gauge_done(gauge_again);
		return;
	}
	if (n > 0) {
		line[n] = 0;
		gauge_verdict = !strncmp(line, "tiles ", 6) ? 1 : 2;
		if (getenv("AERAVID_GAUGE_VERDICT"))	/* (the tests: the verdict said) */
			gauge_verdict = atoi(getenv("AERAVID_GAUGE_VERDICT"));
		{
			const char *r = strstr(line, "| tiles at ");
			if (r && atof(r + 11) > 0.2 && atof(r + 11) < 3)
				t_rho = (float)atof(r + 11);
		}
		packet('G', 0, (const uint8_t *)line, n);
		gauge_done(gauge_again);
	}
}

/* ---- the tiles' frame ("T", --tiles, videogate 1.12; DESIGN.md 3.2): the picture as 8 x 8 tiles in a book of 2048
   that both ends keep. u32 time, u16 n new tiles (u16 book number, the tile's bytes: 8 rows of one byte a plane),
   then for each column of tiles and each chunk of 32 tile rows a u32 mask (top bit the first row, set: unchanged)
   and a u16 book number for each clear bit. A tile changed by more than the threshold (its four 4 x 4 cells'
   mean color, as the gauge's) is found in the book within the threshold, or put in it, the oldest place first
   (not one this frame already uses: a tile named in the frame is the book's as the frame ends) ---- */
#define TILE_K 2048
static int tiles_opt;			/* 0 off, 1 auto (the gauge's verdict), 2 always */
static int tmode, tnew;			/* sending T frames now; the mode just changed: whole, book cleared */
static float *t_shown, *t_bfeat;	/* the screen's tiles' features (1e9: none yet), the book's */
static int t_slot, t_used;
/* the book's tiles in buckets of their color sum (the four cells' three guns' means added, 0-765, in steps of 8): a
   tile within t of another (the 12 features' mean difference) has a sum within 3 t of it, so only the buckets near
   its sum are looked at (the Pi's search was 5 ms a frame on this computer, brute force) */
#define TB 96
static int t_head[TB], t_nxt[TILE_K], t_prv[TILE_K], t_bk[TILE_K];
static int tsum_bucket(const float *f)
{
	float s = 0;
	int k, b;
	for (k = 0; k < 12; k++)
		s += f[k];
	b = (int)(s * 0.25f) >> 3;
	return b < 0 ? 0 : b >= TB ? TB - 1 : b;
}
static uint8_t *t_inuse;		/* TILE_K: named in this frame */
static int *t_ref;			/* the frame's tiles: book number or -1 */

/* the book emptied (a frame whose flag 2 is set): what is on the screen stays, its features kept: the picture
   is not sent again; whole (the first frame, a new palette, a change of kind, a refresh): the screen unknown too */
static void tiles_clear(int whole)
{
	long i, n = (long)(W / 8) * (H / 8) * 12;
	if (whole)
		for (i = 0; i < n; i++)
			t_shown[i] = 1e9f;
	t_slot = t_used = 0;
	for (i = 0; i < TB; i++)
		t_head[i] = -1;
	for (i = 0; i < TILE_K; i++)
		t_bk[i] = -1;
}

static long encode_tiles(uint32_t ms, double thr)
{
	int gx = W / 8, gy = H / 8, x, y, k, j, planes = gb / 2, tb = 8 * planes, nnew = 0, r, p;
	long n = 6, at;
	float t = (float)(thr * t_rho < 2 ? 2 : thr * t_rho);
	need(6 + (long)gx * gy * (tb + 4) + (long)gx * ((gy + 31) / 32) * 4 + 64);
	memset(t_inuse, 0, TILE_K);
	/* (the new tiles first, as the Atari puts them in its book before it reads the references) */
	for (y = 0; y < gy; y++)
		for (x = 0; x < gx; x++) {
			float f[12], *s = t_shown + ((long)y * gx + x) * 12, d = 0;
			int hit = -1;
			unit_feat(rgb, x, y, 8, 8, f);
			for (k = 0; k < 12; k++)
				d += absf(f[k] - s[k]);
			if (d / 12.0f <= t) {
				t_ref[(long)y * gx + x] = -1;
				continue;
			}
			{
				float sum = 0;
				int b0, b1, b;
				for (k = 0; k < 12; k++)
					sum += f[k];
				sum *= 0.25f;
				b0 = (int)((sum - 3 * t) / 8) - 1, b1 = (int)((sum + 3 * t) / 8) + 1;
				if (b0 < 0)
					b0 = 0;
				if (b1 >= TB)
					b1 = TB - 1;
				for (b = b0; b <= b1 && hit < 0; b++)
					for (j = t_head[b]; j >= 0 && hit < 0; j = t_nxt[j]) {
						float dd = 0;
						for (k = 0; k < 12 && dd <= t * 12; k++)
							dd += absf(f[k] - t_bfeat[j * 12 + k]);
						if (dd <= t * 12)
							hit = j;
					}
			}
			if (hit < 0) {
				int tries = 0;
				while (t_inuse[t_slot] && tries++ < TILE_K)
					t_slot = (t_slot + 1) % TILE_K;
				hit = t_slot;
				t_slot = (t_slot + 1) % TILE_K;
				if (t_used < TILE_K && hit >= t_used)
					t_used = hit + 1;
				if (t_bk[hit] >= 0) {		/* (a place taken again: out of its old bucket) */
					int o = t_bk[hit];
					if (t_prv[hit] >= 0)
						t_nxt[t_prv[hit]] = t_nxt[hit];
					else
						t_head[o] = t_nxt[hit];
					if (t_nxt[hit] >= 0)
						t_prv[t_nxt[hit]] = t_prv[hit];
				}
				memcpy(t_bfeat + hit * 12, f, sizeof(f));
				t_bk[hit] = tsum_bucket(f);
				t_prv[hit] = -1;
				t_nxt[hit] = t_head[t_bk[hit]];
				if (t_nxt[hit] >= 0)
					t_prv[t_nxt[hit]] = hit;
				t_head[t_bk[hit]] = hit;
				put16(out + n, (unsigned)hit);
				n += 2;
				for (r = 0; r < 8; r++)
					for (p = 0; p < planes; p++)
						out[n++] = gr[((long)(y * 8 + r) * upr + (x >> 1)) * gb + 2 * p + (x & 1)];
				nnew++;
			}
			t_inuse[hit] = 1;
			memcpy(s, t_bfeat + hit * 12, 12 * sizeof(float));
			t_ref[(long)y * gx + x] = hit;
		}
	put32(out, ms);
	put16(out + 4, (unsigned)nnew);
	at = n;
	for (x = 0; x < gx; x++)
		for (y = 0; y < gy; y += 32) {
			uint32_t m = 0;
			long mpos = at;
			at += 4;
			for (r = 0; r < 32; r++) {
				if (y + r >= gy || t_ref[(long)(y + r) * gx + x] < 0)
					m |= 1UL << (31 - r);
				else {
					put16(out + at, (unsigned)t_ref[(long)(y + r) * gx + x]);
					at += 2;
				}
			}
			put32(out + mpos, m);
		}
	return at;
}

int main(int argc, char **argv)
{
	int i, x, y, first = 1, whole;
	const char *palf = 0;
	uint8_t *in;
	long fbytes;
	static const int B4[4][4] = { { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 } };
	if (argc < 4)
		die("usage: aeravid FORMAT W H [--pal FILE] [--merge B] [--vq] [--band N] [--gauge] [--tiles auto|on]");
	for (fmt = 0; fmt < (int)(sizeof(FMT) / sizeof(FMT[0])); fmt++)
		if (!strcmp(argv[1], FMT[fmt].name))
			break;
	if (fmt == (int)(sizeof(FMT) / sizeof(FMT[0])))
		die("no such format");
	W = atoi(argv[2]);
	H = atoi(argv[3]);
	if (W < 16 || W > 1024 || W % 16 || H < 1 || H > 768)
		die("the size: W a multiple of 16 up to 1024, H up to 768");
	for (i = 4; i < argc; i++)
		if (!strcmp(argv[i], "--pal") && i + 1 < argc)
			palf = argv[++i];
		else if (!strcmp(argv[i], "--merge") && i + 1 < argc)
			merge = atoi(argv[++i]);
		else if (!strcmp(argv[i], "--vq"))
			vq = 1;
		else if (!strcmp(argv[i], "--gauge"))
			gauge_on = 1;
		else if (!strcmp(argv[i], "--tiles") && i + 1 < argc)
			tiles_opt = !strcmp(argv[++i], "on") ? 2 : !strcmp(argv[i], "auto") ? 1 : 0;
		else if (!strcmp(argv[i], "--band") && i + 1 < argc)
			band = atoi(argv[++i]);
		else
			die("an argument it doesn't know");
	for (y = 0; y < 4; y++)
		for (x = 0; x < 4; x++)
			bayer[y][x] = ((float)B4[y][x] + 0.5f) / 16.0f - 0.5f;
	upr = W / 16;
	gb = FMT[fmt].gbytes;
	if (gauge_on && (fmt == F_MONO || fmt == F_TC16 || !FMT[fmt].pal || W % 8 || H % 8))
		gauge_on = 0;
	if (tiles_opt && ((fmt != F_ST4 && fmt != F_F6 && fmt != F_F8) || H % 8))
		tiles_opt = 0;		/* (no tiles for this format or this height: V and Q as before) */
	if (tiles_opt == 1)
		gauge_on = 1;		/* (its verdict decides) */
	if (getenv("AERAVID_GAUGE_DEBUG"))
		fprintf(stderr, "gauge: tiles %d, gauge %d, %s %d x %d\n", tiles_opt, gauge_on, FMT[fmt].name, W, H);
	npal = FMT[fmt].pal;
	resv = fmt == F_F8 && !palf;
	fbytes = (long)W * H * 3;
	in = malloc((size_t)fbytes);
	px = malloc((size_t)W * H * sizeof(uint16_t));
	rgb = malloc((size_t)W * H * 3 * sizeof(int16_t));
	shown_rgb = malloc((size_t)W * H * 3 * sizeof(int16_t));
	gr = malloc((size_t)H * upr * gb);
	shown = calloc((size_t)H * upr, (size_t)gb);
	chg = malloc((size_t)H * upr);
	if (!in || !px || !rgb || !shown_rgb || !gr || !shown || !chg)
		die("no memory");
	if (vq) {
		if (fmt != F_ST4 && fmt != F_F6 && fmt != F_F8 && fmt != F_TC16)
			die("--vq: st4, f6, f8 or tc16");
		vq_bytes = malloc((size_t)VQ_K * gb);
		vq_rgb = malloc((size_t)VQ_K * 48 * sizeof(int16_t));
		if (!vq_bytes || !vq_rgb)
			die("no memory");
		vq_clear();
	}
	if (tiles_opt) {
		t_shown = malloc((size_t)(W / 8) * (H / 8) * 12 * sizeof(float));
		t_bfeat = malloc((size_t)TILE_K * 12 * sizeof(float));
		t_inuse = malloc(TILE_K);
		t_ref = malloc((size_t)(W / 8) * (H / 8) * sizeof(int));
		if (!t_shown || !t_bfeat || !t_inuse || !t_ref)
			die("no memory");
		tiles_clear(1);
		gauge_again = tiles_opt == 1;
	}
	if (palf) {
		FILE *f = fopen(palf, "rb");
		if (!f || fread(pal, 3, (size_t)npal, f) != (size_t)npal)
			die("the palette file: N x 3 bytes");
		fclose(f);
	}
	for (;;) {
		uint8_t h[8];
		long n;
		if (fread(h, 1, 1, stdin) != 1 || h[0] == 'Q')
			break;
		if (h[0] == 'W') {
			int nfr;
			uint8_t *wb;
			if (fread(h + 1, 1, 1, stdin) != 1 || (nfr = h[1]) < 1 || nfr > 32)
				die("a window's head");
			wb = malloc((size_t)fbytes * (size_t)nfr);
			if (!wb)
				die("no memory");
			if (fread(wb, 1, (size_t)fbytes * (size_t)nfr, stdin) != (size_t)fbytes * (size_t)nfr)
				die("a window cut short");
			if (!palf)
				window(wb, nfr, first);
			free(wb);
			continue;
		}
		if (h[0] != 'F' || fread(h + 1, 1, 7, stdin) != 7)
			die("a frame's head");
		if (fread(in, 1, (size_t)fbytes, stdin) != (size_t)fbytes)
			die("a frame cut short");
		if ((first || pal_new) && npal) {
			uint8_t b[4 + 256 * 3];
			if (!palf && !pal_ready)
				choose_palette(in, (long)W * H);
			else if (palf)
				make_lut();
			pal_ready = 1;
			put16(b, fmt == F_F6 || fmt == F_C8 ? 192 : resv ? RES_FIRST : 0);
			put16(b + 2, resv ? RES_N : (unsigned)npal);
			memcpy(b + 4, resv ? pal[RES_FIRST] : pal[0], (size_t)(resv ? RES_N : npal) * 3);
			packet('P', 0, b, 4 + (resv ? RES_N : npal) * 3);
		}
		reduce(in);
		colors();
		groups();
		gauge_poll();
		if (tiles_opt) {
			int want = tiles_opt == 2 || (tiles_opt == 1 && gauge_verdict == 1);
			if (want != tmode)
				tmode = want, tnew = 1;
		}
		/* (the head's bit 1: a whole picture, every group, as the first:
		   videogate's refresh, a UDP stream's frame lost too late, docs/UDP.md 3) */
		whole = first || pal_new || tnew || (h[1] & 2);
		refresh = !first && (pal_new || tnew || (h[1] & 2));
		pal_new = 0;
		if (tmode) {
			int clear = whole || (h[1] & 1);
			if (clear)
				tiles_clear(whole);
			n = encode_tiles((uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7],
					 (double)((unsigned)h[2] << 8 | h[3]) / 16.0);
			packet('T', whole | clear << 1, out, n);
		} else if (vq) {
			int clear = whole || (h[1] & 1);
			if (clear)
				vq_clear();
			n = encode_vq((uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7],
				      (double)((unsigned)h[2] << 8 | h[3]) / 16.0, whole);
			packet('Q', whole | clear << 1, out, n);
		} else {
			n = encode((uint32_t)h[4] << 24 | (uint32_t)h[5] << 16 | (uint32_t)h[6] << 8 | h[7],
				   (double)((unsigned)h[2] << 8 | h[3]) / 16.0, whole);
			packet('V', whole, out, n);
		}
		tnew = 0;
		fflush(stdout);
		gauge_frame(in);
		first = 0;
		band_k++;
	}
	free(in), free(px), free(rgb), free(shown_rgb), free(gr), free(shown), free(chg), free(out), free(vq_bytes), free(vq_rgb), free(t_shown), free(t_bfeat), free(t_inuse), free(t_ref);
	return 0;
}
