/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * rastertocanonivec - CUPS filter for Canon IVEC inkjets (PIXMA/MAXIFY,
 * roughly 2013 onwards: G, E, TS, TR, MG, MB, GM, GX, iB ... series).
 *
 * Input:  8-bit RGB CUPS raster rendered by gstoraster from our PPD.
 * Output: IVEC command stream with one PWG Raster blob per page.
 *
 * Per-model knowledge is carried in the PPD:
 *   *cnivecProtocol: "1" | "2"
 *   *cnivecDateTime: "True"            (V2: send SetJobConfiguration clock)
 *   *cnivecColorMode: "monochrome"     (mono-only models)
 *   *cnivecPaperSize <PageSize>: "<pwg-name> <printable-w> <printable-h>"
 *   *cnivecMediaType <MediaType>: "<ivec papertype>"
 *   *cnivecRotateBack: "True"          (long-edge duplex: turn odd pages 180 degrees)
 *   *cnivecOptimization: "True"        (gray pages as 1-channel; colour jobs
 *                                       without colour go out as monochrome)
 */
#include <cups/cups.h>
#include <cups/raster.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ivec.h"
#include "status.h"

#define MAX_SIZES 96
#define MAX_MEDIA 48

typedef struct {
    char name[48];        /* PPD PageSize keyword */
    char pwg[64];
    int print_w, print_h; /* printable area in device pixels */
    float width, length;  /* points */
    int borderless;
} size_entry_t;

typedef struct {
    char name[48];
    char ivec[64];
} media_entry_t;

typedef struct {
    int protocol;
    int datetime;
    int mono_only;
    int rotate_back;
    int optimization;
    int manual_duplex;        /* no duplex unit: guided manual 2-sided */
    int manual_back_turned;   /* PPD default of CNManualBack */
    int default_preview;      /* PPD default of CNPrintPreview */
    int borderless_cover;     /* fill the borderless print area completely */
    int base_res;             /* resolution the printable areas are given in */
    char quality_high[24], quality_draft[24], draft_media[256];
    char default_quality[24];
    char default_size[48];
    char default_media[48];
    int default_gray;
    size_entry_t sizes[MAX_SIZES];
    int nsizes;
    media_entry_t media[MAX_MEDIA];
    int nmedia;
} model_t;

static volatile sig_atomic_t canceled;

static void on_term(int sig) {
    (void)sig;
    canceled = 1;
}

/* ---- PPD parsing (only the bits we need; avoids the deprecated ppd API) ---- */

static char *unquote(char *s) {
    char *q = strchr(s, '"');
    if (!q) return s;
    char *e = strrchr(q + 1, '"');
    if (e) *e = 0;
    return q + 1;
}

static int load_model(const char *path, model_t *m) {
    FILE *f = fopen(path, "r");
    if (!f) return -1;
    memset(m, 0, sizeof(*m));
    m->protocol = 2;
    m->base_res = 600;

    char line[1024];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = 0;
        char key[48], opt[48];
        if (sscanf(line, "*cnivecPaperSize %47[^:]:", opt) == 1 && m->nsizes < MAX_SIZES) {
            size_entry_t *s = &m->sizes[m->nsizes];
            if (sscanf(unquote(line), "%63s %d %d %f %f", s->pwg, &s->print_w, &s->print_h,
                       &s->width, &s->length) == 5) {
                snprintf(s->name, sizeof(s->name), "%s", opt);
                s->borderless = strstr(opt, ".bl") != NULL;
                m->nsizes++;
            }
        } else if (sscanf(line, "*cnivecQuality %47[^:]:", opt) == 1) {
            if (!strcmp(opt, "High")) snprintf(m->quality_high, sizeof(m->quality_high), "%s", unquote(line));
            else if (!strcmp(opt, "Draft")) snprintf(m->quality_draft, sizeof(m->quality_draft), "%s", unquote(line));
        } else if (sscanf(line, "*cnivecMediaType %47[^:]:", opt) == 1 && m->nmedia < MAX_MEDIA) {
            media_entry_t *e = &m->media[m->nmedia++];
            snprintf(e->name, sizeof(e->name), "%s", opt);
            snprintf(e->ivec, sizeof(e->ivec), "%s", unquote(line));
        } else if (sscanf(line, "*%47[^:]:", key) == 1) {
            char *val = line + 1 + strlen(key);     /* skip "*key" */
            if (*val == ':') val++;
            while (*val == ' ' || *val == '\t') val++;
            val = unquote(val);
            if (!strcmp(key, "cnivecProtocol")) m->protocol = atoi(val);
            else if (!strcmp(key, "cnivecDateTime")) m->datetime = !strcasecmp(val, "True");
            else if (!strcmp(key, "cnivecColorMode")) m->mono_only = !strcasecmp(val, "monochrome");
            else if (!strcmp(key, "cnivecRotateBack")) m->rotate_back = !strcasecmp(val, "True");
            else if (!strcmp(key, "cnivecOptimization")) m->optimization = !strcasecmp(val, "True");
            else if (!strcmp(key, "cnivecManualDuplex")) m->manual_duplex = !strcasecmp(val, "True");
            else if (!strcmp(key, "DefaultCNManualBack")) m->manual_back_turned = !strcasecmp(val, "Turned");
            else if (!strcmp(key, "DefaultCNPrintPreview")) m->default_preview = !strcasecmp(val, "True");
            else if (!strcmp(key, "cnivecBorderlessCover")) m->borderless_cover = !strcasecmp(val, "True");
            else if (!strcmp(key, "cnivecDraftMedia")) snprintf(m->draft_media, sizeof(m->draft_media), " %s ", val);
            else if (!strcmp(key, "DefaultResolution")) m->base_res = atoi(val);
            else if (!strcmp(key, "DefaultcupsPrintQuality")) snprintf(m->default_quality, sizeof(m->default_quality), "%s", val);
            else if (!strcmp(key, "DefaultPageSize")) snprintf(m->default_size, sizeof(m->default_size), "%s", val);
            else if (!strcmp(key, "DefaultMediaType")) snprintf(m->default_media, sizeof(m->default_media), "%s", val);
            else if (!strcmp(key, "DefaultCNGrayscale")) m->default_gray = !strcasecmp(val, "True");
            else if (!strcmp(key, "DefaultColorModel")) m->default_gray = !strcasecmp(val, "Gray");
        }
    }
    fclose(f);
    return m->nsizes > 0 ? 0 : -1;
}

/* The rendered page tells us which size was chosen: match geometry, and
 * treat a full-page imageable area as the borderless variant. */
static const size_entry_t *match_size(const model_t *m, const cups_page_header2_t *h) {
    int borderless = h->ImagingBoundingBox[0] == 0 && h->ImagingBoundingBox[1] == 0 &&
                     h->ImagingBoundingBox[2] == h->PageSize[0] &&
                     h->ImagingBoundingBox[3] == h->PageSize[1];
    const size_entry_t *any = NULL;
    for (int i = 0; i < m->nsizes; i++) {
        const size_entry_t *s = &m->sizes[i];
        if (abs((int)(s->width + 0.5f) - (int)h->PageSize[0]) > 1 ||
            abs((int)(s->length + 0.5f) - (int)h->PageSize[1]) > 1)
            continue;
        if (s->borderless == borderless) return s;
        if (!any) any = s;
    }
    if (any) return any;
    for (int i = 0; i < m->nsizes; i++)
        if (!strcmp(m->sizes[i].name, m->default_size)) return &m->sizes[i];
    return NULL;
}

static const char *media_for(const model_t *m, const char *name) {
    for (int i = 0; i < m->nmedia; i++)
        if (!strcasecmp(m->media[i].name, name)) return m->media[i].ivec;
    for (int i = 0; i < m->nmedia; i++)
        if (!strcasecmp(m->media[i].name, m->default_media)) return m->media[i].ivec;
    return "stationery";
}

static int want_gray(const model_t *m, int nopts, cups_option_t *opts) {
    const char *v;
    if (m->mono_only) return 1;
    if ((v = cupsGetOption("ColorModel", nopts, opts))) return !strcasecmp(v, "Gray");
    if ((v = cupsGetOption("print-color-mode", nopts, opts))) return !strcasecmp(v, "monochrome");
    if ((v = cupsGetOption("CNGrayscale", nopts, opts))) return !strcasecmp(v, "True");   /* Canon PPD name */
    return m->default_gray;
}

/* Chosen quality: "High", "Draft" or "Normal" (from cupsPrintQuality, the
 * IPP print-quality value, or the PPD default). */
static const char *quality_choice(const model_t *m, int nopts, cups_option_t *opts) {
    const char *v = cupsGetOption("cupsPrintQuality", nopts, opts);
    if (v) return v;
    if ((v = cupsGetOption("print-quality", nopts, opts)))
        return atoi(v) == 3 ? "Draft" : atoi(v) == 5 ? "High" : "Normal";
    return m->default_quality[0] ? m->default_quality : "Normal";
}

/* ---- PWG page generation ---- */

typedef struct {
    unsigned char *data;
    size_t len, cap;
} membuf_t;

static ssize_t membuf_write(void *ctx, unsigned char *buf, size_t len) {
    membuf_t *b = ctx;
    if (b->len + len > b->cap) {
        size_t cap = b->cap ? b->cap : 1 << 20;
        while (cap < b->len + len) cap *= 2;
        unsigned char *p = realloc(b->data, cap);
        if (!p) return -1;
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, buf, len);
    b->len += len;
    return (ssize_t)len;
}

/* Nearest source index for destination i when stretching n_src samples
 * across n_dst, endpoints pinned, halves rounded up. */
static long src_index(long i, long n_src, long n_dst) {
    if (n_dst <= 1) return 0;
    return (2 * i * (n_src - 1) + (n_dst - 1)) / (2 * (n_dst - 1));
}

static void to_rgb(const unsigned char *in, unsigned char *out, unsigned w, const cups_page_header2_t *h) {
    if (h->cupsNumColors == 3) {
        memcpy(out, in, (size_t)w * 3);
        return;
    }
    for (unsigned x = 0; x < w; x++) {
        unsigned char v = h->cupsColorSpace == CUPS_CSPACE_K ? 255 - in[x] : in[x];
        out[3 * x] = out[3 * x + 1] = out[3 * x + 2] = v;
    }
}

/* Canon's luminance for 1-channel pages (Rec. 709 weights, truncated) */
static void to_gray(const unsigned char *rgb, unsigned char *out, long w) {
    for (long x = 0; x < w; x++, rgb += 3)
        out[x] = (unsigned char)((2126 * rgb[0] + 7152 * rgb[1] + 722 * rgb[2]) / 10000);
}

static int has_color(const unsigned char *rgb, long w) {
    for (long x = 0; x < w; x++, rgb += 3)
        if (rgb[0] != rgb[1] || rgb[1] != rgb[2]) return 1;
    return 0;
}

/* Canon's own driver fills the PWG ImageBox words (cupsInteger[3..6])
 * with points * dpi, without the /72 libcups applies.  Firmware has only
 * ever been fed those values over IVEC, so reproduce them. */
static void patch_image_box(membuf_t *b, const cups_page_header2_t *h) {
    if (b->len < 4 + 1796) return;
    unsigned char *p = b->data + 4 + 452 + 3 * 4;
    for (int i = 0; i < 4; i++) {
        uint32_t v = (uint32_t)(h->cupsImagingBBox[i] * h->HWResolution[i & 1]);
        p[4 * i] = v >> 24; p[4 * i + 1] = v >> 16; p[4 * i + 2] = v >> 8; p[4 * i + 3] = v;
    }
}

static cups_raster_t *open_pwg(membuf_t *b, const cups_page_header2_t *h, long w, long ht, int gray) {
    cups_page_header2_t oh = *h;
    oh.cupsWidth = w;
    oh.cupsHeight = ht;
    oh.cupsNumColors = gray ? 1 : 3;
    oh.cupsBitsPerPixel = gray ? 8 : 24;
    oh.cupsBytesPerLine = w * oh.cupsNumColors;
    oh.cupsColorSpace = gray ? CUPS_CSPACE_SW : CUPS_CSPACE_SRGB;
    oh.cupsInteger[0] = 1;          /* TotalPageCount: every page is its own stream */
    oh.cupsInteger[7] = 0xffffff;   /* AlternatePrimary: white */
    oh.cupsInteger[14] = 0;
    oh.cupsInteger[15] = 0;
    cups_raster_t *r = cupsRasterOpenIO(membuf_write, b, CUPS_RASTER_WRITE_PWG);
    if (r && !cupsRasterWriteHeader2(r, &oh)) {
        cupsRasterClose(r);
        r = NULL;
    }
    return r;
}

/* Render one page into a colour and/or a gray PWG stream.  *colorful is set
 * when any printed pixel is not neutral. */
static int render_page(cups_raster_t *in, const cups_page_header2_t *h, const size_entry_t *size,
                       int base_res, int out_res, int cover, int rotate, membuf_t *color, membuf_t *gray,
                       int *colorful) {
    if (h->cupsBitsPerColor != 8 || h->cupsColorOrder != CUPS_ORDER_CHUNKED ||
        (h->cupsNumColors != 3 && h->cupsNumColors != 1)) {
        fprintf(stderr, "ERROR: Unsupported raster format (%u bpc, %u colors)\n",
                h->cupsBitsPerColor, h->cupsNumColors);
        return -1;
    }

    long in_w = h->cupsWidth, in_h = h->cupsHeight;
    /* printable areas are listed at the model's base resolution */
    long out_w = (long)size->print_w * out_res / base_res, out_h = (long)size->print_h * out_res / base_res;
    long dst_w, dst_h, ofs_w, ofs_h;
    cups_page_header2_t hh = *h;
    hh.HWResolution[0] = hh.HWResolution[1] = out_res;
    h = &hh;

    if (cover) {
        /* Borderless: fill the whole print area (cropping the slight
         * overflow) so no white sliver is left at its edges.  Canon's
         * driver fits instead, which leaves ~0.5 mm unprinted at two edges;
         * on a sheet sitting slightly off-centre that shows up as a strip. */
        double k = (double)out_w / in_w > (double)out_h / in_h ? (double)out_w / in_w : (double)out_h / in_h;
        dst_w = (long)(in_w * k + 0.5);
        dst_h = (long)(in_h * k + 0.5);
        ofs_w = (out_w - dst_w) / 2;
        ofs_h = (out_h - dst_h) / 2;
    } else
    /* fit inside the printable area, keep aspect, centre */
    if ((double)out_w / in_w < (double)out_h / in_h) {
        dst_w = out_w;
        dst_h = (long)((double)in_h * out_w / in_w + 0.5);
        ofs_w = 0;
        ofs_h = (out_h - dst_h) / 2;
    } else {
        dst_w = (long)((double)in_w * out_h / in_h + 0.5);
        dst_h = out_h;
        ofs_w = (out_w - dst_w) / 2;
        ofs_h = 0;
    }

    cups_raster_t *cr = color ? open_pwg(color, h, out_w, out_h, 0) : NULL;
    cups_raster_t *gr = gray ? open_pwg(gray, h, out_w, out_h, 1) : NULL;
    size_t obpl = (size_t)out_w * 3;
    unsigned char *inl = malloc(h->cupsBytesPerLine);
    unsigned char *rgb = malloc((size_t)in_w * 3);
    unsigned char *g = malloc(out_w);
    unsigned char *rows = malloc(obpl * (rotate ? (size_t)out_h : 1));
    int rc = 0;
    if ((color && !cr) || (gray && !gr) || !inl || !rgb || !g || !rows) rc = -1;

    long have = -1;   /* last source row read */
    for (long y = 0; y < out_h && rc == 0 && !canceled; y++) {
        unsigned char *o = rows + (rotate ? (size_t)y * obpl : 0);
        memset(o, 255, obpl);
        if (y >= ofs_h && y < ofs_h + dst_h) {
            long want = src_index(y - ofs_h, in_h, dst_h);
            while (have < want) {
                if (cupsRasterReadPixels(in, inl, h->cupsBytesPerLine) == 0) { rc = -1; break; }
                have++;
            }
            to_rgb(inl, rgb, in_w, h);
            long x0 = ofs_w > 0 ? ofs_w : 0, x1 = ofs_w + dst_w < out_w ? ofs_w + dst_w : out_w;
            for (long x = x0; x < x1; x++) {
                const unsigned char *s = rgb + src_index(x - ofs_w, in_w, dst_w) * 3;
                o[3 * x] = s[0]; o[3 * x + 1] = s[1]; o[3 * x + 2] = s[2];
            }
            if (colorful && !*colorful) *colorful = has_color(o + x0 * 3, x1 - x0);
        }
        if (rotate) continue;
        if (cr && cupsRasterWritePixels(cr, o, obpl) == 0) rc = -1;
        if (gr) { to_gray(o, g, out_w); if (cupsRasterWritePixels(gr, g, out_w) == 0) rc = -1; }
    }

    /* drain unread input rows so the next page header lines up */
    while (rc == 0 && ++have < in_h)
        if (cupsRasterReadPixels(in, inl, h->cupsBytesPerLine) == 0) rc = -1;

    /* 180 degrees: last row first, each row mirrored */
    for (long y = out_h - 1; rotate && rc == 0 && y >= 0; y--) {
        unsigned char *r = rows + (size_t)y * obpl;
        for (long a = 0, b = out_w - 1; a < b; a++, b--)
            for (int c = 0; c < 3; c++) {
                unsigned char t = r[3 * a + c];
                r[3 * a + c] = r[3 * b + c];
                r[3 * b + c] = t;
            }
        if (cr && cupsRasterWritePixels(cr, r, obpl) == 0) rc = -1;
        if (gr) { to_gray(r, g, out_w); if (cupsRasterWritePixels(gr, g, out_w) == 0) rc = -1; }
    }

    free(inl); free(rgb); free(g); free(rows);
    if (cr) cupsRasterClose(cr);
    if (gr) cupsRasterClose(gr);
    if (rc == 0) {
        if (color) patch_image_box(color, h);
        if (gray) patch_image_box(gray, h);
    }
    return rc;
}

/* Send pages first, first+step, ... as one printer job. */
static int send_job(ivec_job_t *job, const ivec_page_config_t *cfg, membuf_t *pages, int npages,
                    int first, int step) {
    if (ivec_start_job(job) || ivec_set_configuration(job, cfg)) return -1;
    for (int i = first; i < npages; i += step) {
        if (ivec_send_page(job, i + step < npages, pages[i].data, pages[i].len)) return -1;
        fprintf(stderr, "PAGE: %d 1\n", i + 1);
    }
    return ivec_end_job(job);
}

/* Manual 2-sided: after the fronts, wait for the user to reload the stack
 * and confirm (canon-ivec-notify's Continue button or `canonctl continue`
 * create the flag file).  Returns 0 to go on, -1 when cancelled/timed out. */
#define FLIP_DIR "/run/canon-ivec"
static int wait_for_flip(const char *job_id, int tumble) {
    char flag[256];
    const char *dir = getenv("CANON_IVEC_RUNDIR") ? getenv("CANON_IVEC_RUNDIR") : FLIP_DIR;
    snprintf(flag, sizeof(flag), "%s/continue-%s", dir, job_id);
    unlink(flag);
    fflush(stdout);
    fprintf(stderr, "STATE: +media-needed-warning\n");
    /* Only two things matter for the reload: blank side facing the user,
     * BOTTOM edge in first.  The backs are rotated here as needed, so the
     * instruction is the same for long and short edge. */
    (void)tumble;
    fprintf(stderr, "WARNING: Job %s: front sides sent. When they have finished printing, put the stack back "
                    "in the rear tray with the blank side facing you and the BOTTOM edge going in first. "
                    "Then press Continue.\n", job_id);
    int rc = -1;
    for (int waited = 0; waited < 3600 && !canceled; waited++) {
        if (access(flag, F_OK) == 0) { rc = 0; break; }
        sleep(1);
    }
    unlink(flag);
    fprintf(stderr, "STATE: -media-needed-warning\n");
    if (rc) fprintf(stderr, "INFO: Back sides not printed (%s)\n", canceled ? "cancelled" : "timed out");
    else fprintf(stderr, "INFO: Printing the back sides\n");
    return rc;
}

static uint32_t be32(const unsigned char *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Downsample a 600 dpi PWG Raster page buffer into a ~900 px wide binary PPM
 * file so canon-print-preview can display it instantly. */
static int write_preview_ppm(const char *path, const membuf_t *pwg) {
    if (!pwg || !pwg->data || pwg->len < 4 + 1796 || memcmp(pwg->data, "RaS2", 4) != 0)
        return -1;
    const unsigned char *h = pwg->data + 4;
    uint32_t w = be32(h + 372), ht = be32(h + 376), bpp = be32(h + 388) / 8;
    if (w == 0 || ht == 0 || w > 30000 || ht > 40000 || (bpp != 1 && bpp != 3))
        return -1;
    uint32_t step = w > 1200 ? w / 900 : 1;
    uint32_t ow = (w + step - 1) / step;
    uint32_t oh = (ht + step - 1) / step;

    unsigned char *line = malloc((size_t)w * bpp);
    unsigned char *out_row = malloc((size_t)ow * 3);
    if (!line || !out_row) { free(line); free(out_row); return -1; }

    FILE *f = fopen(path, "wb");
    if (!f) { free(line); free(out_row); return -1; }
    chmod(path, 0644);
    fprintf(f, "P6\n%u %u\n255\n", ow, oh);

    size_t pos = 4 + 1796, end = pwg->len;
    const unsigned char *d = pwg->data;
    uint32_t y = 0;
    while (y < ht && pos < end) {
        uint32_t rep = (uint32_t)d[pos++] + 1;
        size_t lpos = 0, need = (size_t)w * bpp;
        while (lpos < need && pos < end) {
            unsigned char n = d[pos++];
            if (n == 128) {
                memset(line + lpos, 0xff, need - lpos);
                lpos = need;
            } else if (n < 128) {
                size_t run = (size_t)n + 1;
                if (pos + bpp > end) break;
                for (size_t k = 0; k < run && lpos + bpp <= need; k++, lpos += bpp)
                    memcpy(line + lpos, d + pos, bpp);
                pos += bpp;
            } else {
                size_t cnt = (size_t)(257 - n) * bpp;
                if (pos + cnt > end) cnt = end - pos;
                size_t cp = lpos + cnt <= need ? cnt : need - lpos;
                memcpy(line + lpos, d + pos, cp);
                lpos += cp;
                pos += cnt;
            }
        }
        int row_built = 0;
        for (uint32_t r = 0; r < rep && y < ht; r++, y++) {
            if (y % step != 0) continue;
            if (!row_built) {
                if (bpp == 3) {
                    for (uint32_t x = 0, ox = 0; x < w && ox < ow; x += step, ox++) {
                        out_row[3 * ox]     = line[3 * x];
                        out_row[3 * ox + 1] = line[3 * x + 1];
                        out_row[3 * ox + 2] = line[3 * x + 2];
                    }
                } else {
                    for (uint32_t x = 0, ox = 0; x < w && ox < ow; x += step, ox++) {
                        unsigned char v = line[x];
                        out_row[3 * ox] = out_row[3 * ox + 1] = out_row[3 * ox + 2] = v;
                    }
                }
                row_built = 1;
            }
            fwrite(out_row, 1, (size_t)ow * 3, f);
        }
    }
    fclose(f);
    free(line);
    free(out_row);
    return 0;
}

static const size_entry_t *find_size_by_name(const model_t *m, const char *name) {
    if (!name || !*name) return NULL;
    for (int i = 0; i < m->nsizes; i++)
        if (!strcasecmp(m->sizes[i].name, name)) return &m->sizes[i];
    return NULL;
}

/* Re-scale an already-rendered PWG Raster page to a new paper size chosen
 * interactively inside canon-print-preview. */
static int rescale_pwg_page(membuf_t *pwg, const size_entry_t *size, int base_res, int cover) {
    if (!pwg || !pwg->data || pwg->len < 4 + 1796 || memcmp(pwg->data, "RaS2", 4) != 0)
        return -1;
    const unsigned char *hdr = pwg->data + 4;
    uint32_t in_w = be32(hdr + 372), in_h = be32(hdr + 376), bpp = be32(hdr + 388) / 8;
    if (in_w == 0 || in_h == 0 || in_w > 20000 || in_h > 30000 || (bpp != 1 && bpp != 3))
        return -1;

    unsigned char *src = malloc((size_t)in_w * in_h * 3);
    unsigned char *line = malloc((size_t)in_w * bpp);
    if (!src || !line) { free(src); free(line); return -1; }

    size_t pos = 4 + 1796, end = pwg->len, need = (size_t)in_w * bpp;
    const unsigned char *d = pwg->data;
    uint32_t y = 0;
    while (y < in_h && pos < end) {
        uint32_t rep = (uint32_t)d[pos++] + 1;
        size_t lpos = 0;
        while (lpos < need && pos < end) {
            unsigned char n = d[pos++];
            if (n == 128) {
                memset(line + lpos, 0xff, need - lpos);
                lpos = need;
            } else if (n < 128) {
                size_t run = (size_t)n + 1;
                if (pos + bpp > end) break;
                for (size_t k = 0; k < run && lpos + bpp <= need; k++, lpos += bpp)
                    memcpy(line + lpos, d + pos, bpp);
                pos += bpp;
            } else {
                size_t cnt = (size_t)(257 - n) * bpp;
                if (pos + cnt > end) cnt = end - pos;
                size_t cp = lpos + cnt <= need ? cnt : need - lpos;
                memcpy(line + lpos, d + pos, cp);
                lpos += cp;
                pos += cnt;
            }
        }
        for (uint32_t r = 0; r < rep && y < in_h; r++, y++) {
            unsigned char *dst_row = src + (size_t)y * in_w * 3;
            if (bpp == 3) {
                memcpy(dst_row, line, (size_t)in_w * 3);
            } else {
                for (uint32_t x = 0; x < in_w; x++)
                    dst_row[3 * x] = dst_row[3 * x + 1] = dst_row[3 * x + 2] = line[x];
            }
        }
    }
    free(line);

    long out_w = size->print_w, out_h = size->print_h;
    long dst_w, dst_h, ofs_w, ofs_h;
    if (cover) {
        double k = (double)out_w / in_w > (double)out_h / in_h ? (double)out_w / in_w : (double)out_h / in_h;
        dst_w = (long)(in_w * k + 0.5);
        dst_h = (long)(in_h * k + 0.5);
        ofs_w = (out_w - dst_w) / 2;
        ofs_h = (out_h - dst_h) / 2;
    } else if ((double)out_w / in_w < (double)out_h / in_h) {
        dst_w = out_w;
        dst_h = (long)((double)in_h * out_w / in_w + 0.5);
        ofs_w = 0;
        ofs_h = (out_h - dst_h) / 2;
    } else {
        dst_w = (long)((double)in_w * out_h / in_h + 0.5);
        dst_h = out_h;
        ofs_w = (out_w - dst_w) / 2;
        ofs_h = 0;
    }

    cups_page_header2_t hh;
    memset(&hh, 0, sizeof(hh));
    hh.HWResolution[0] = hh.HWResolution[1] = (unsigned)base_res;
    hh.PageSize[0] = (unsigned)(size->width + 0.5f);
    hh.PageSize[1] = (unsigned)(size->length + 0.5f);
    hh.cupsImagingBBox[0] = 0;
    hh.cupsImagingBBox[1] = 0;
    hh.cupsImagingBBox[2] = size->width;
    hh.cupsImagingBBox[3] = size->length;

    membuf_t out_buf = { 0 };
    cups_raster_t *cr = open_pwg(&out_buf, &hh, out_w, out_h, bpp == 1);
    unsigned char *orow = malloc((size_t)out_w * 3);
    unsigned char *grow = malloc((size_t)out_w);
    int rc = (!cr || !orow || !grow) ? -1 : 0;

    for (long oy = 0; oy < out_h && rc == 0; oy++) {
        memset(orow, 255, (size_t)out_w * 3);
        if (oy >= ofs_h && oy < ofs_h + dst_h) {
            long sy = src_index(oy - ofs_h, in_h, dst_h);
            const unsigned char *srow = src + (size_t)sy * in_w * 3;
            long x0 = ofs_w > 0 ? ofs_w : 0, x1 = ofs_w + dst_w < out_w ? ofs_w + dst_w : out_w;
            for (long ox = x0; ox < x1; ox++) {
                const unsigned char *sp = srow + src_index(ox - ofs_w, in_w, dst_w) * 3;
                orow[3 * ox] = sp[0]; orow[3 * ox + 1] = sp[1]; orow[3 * ox + 2] = sp[2];
            }
        }
        if (bpp == 1) {
            to_gray(orow, grow, out_w);
            if (cupsRasterWritePixels(cr, grow, (unsigned)out_w) == 0) rc = -1;
        } else {
            if (cupsRasterWritePixels(cr, orow, (unsigned)(out_w * 3)) == 0) rc = -1;
        }
    }
    if (cr) cupsRasterClose(cr);
    free(src); free(orow); free(grow);
    if (rc == 0) {
        patch_image_box(&out_buf, &hh);
        free(pwg->data);
        *pwg = out_buf;
    } else {
        free(out_buf.data);
    }
    return rc;
}

static int clamp_int(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void build_tone_lut(int brightness, int shadows, int contrast,
                           unsigned char lut[256], double lut_f[256]) {
    brightness = clamp_int(brightness, -50, 80);
    shadows = clamp_int(shadows, 0, 50);
    contrast = clamp_int(contrast, -50, 50);
    double inv_gamma = pow(2.0, -brightness / 55.0);
    double s_toe = shadows / 100.0;
    double k = contrast / 350.0;
    lut[0] = 0;
    lut_f[0] = 0.0;
    lut[255] = 255;
    lut_f[255] = 255.0;
    for (int i = 1; i < 255; i++) {
        double u = i / 255.0;
        if (s_toe > 0.0) {
            double om = 1.0 - u;
            u += s_toe * om * om * om * sqrt(u);
            if (u > 1.0) u = 1.0;
        }
        double y = pow(u, inv_gamma);
        double v = y - k * sin(6.28318530717958647692 * y);
        if (v < 0.0) v = 0.0;
        if (v > 1.0) v = 1.0;
        lut_f[i] = v * 255.0;
        lut[i] = (unsigned char)clamp_int((int)(lut_f[i] + 0.5), 0, 255);
    }
}

static inline void map_rgb_pixel(unsigned char *p, const unsigned char lut[256], const double lut_f[256]) {
    unsigned char r = p[0], g = p[1], b = p[2];
    if (r == g && g == b) {
        p[0] = p[1] = p[2] = lut[r];
        return;
    }
    int lum = (54 * r + 183 * g + 18 * b + 128) >> 8;
    if (lum <= 0) {
        p[0] = lut[r]; p[1] = lut[g]; p[2] = lut[b];
        return;
    }
    double ratio = lut_f[lum] / (double)lum;
    double sr = r * ratio; if (sr > 255.0) sr = 255.0;
    double sg = g * ratio; if (sg > 255.0) sg = 255.0;
    double sb = b * ratio; if (sb > 255.0) sb = 255.0;
    p[0] = (unsigned char)clamp_int((int)(0.5 * lut[r] + 0.5 * sr + 0.5), 0, 255);
    p[1] = (unsigned char)clamp_int((int)(0.5 * lut[g] + 0.5 * sg + 0.5), 0, 255);
    p[2] = (unsigned char)clamp_int((int)(0.5 * lut[b] + 0.5 * sb + 0.5), 0, 255);
}

/* Lightroom-style Print Adjustment: in-place pinned-endpoint tone curve
 * (0 -> 0 pure black, 255 -> 255 paper white) on PWG Raster PackBits runs. */
static int apply_pwg_tone_curve(membuf_t *pwg, int brightness, int shadows, int contrast) {
    brightness = clamp_int(brightness, -50, 80);
    shadows = clamp_int(shadows, 0, 50);
    contrast = clamp_int(contrast, -50, 50);
    if (brightness == 0 && shadows == 0 && contrast == 0) return 0;
    if (!pwg || !pwg->data || pwg->len < 4 + 1796 || memcmp(pwg->data, "RaS2", 4) != 0)
        return -1;
    const unsigned char *hdr = pwg->data + 4;
    uint32_t in_w = be32(hdr + 372), in_h = be32(hdr + 376), bpp = be32(hdr + 388) / 8;
    if (in_w == 0 || in_h == 0 || (bpp != 1 && bpp != 3))
        return -1;

    unsigned char lut[256];
    double lut_f[256];
    build_tone_lut(brightness, shadows, contrast, lut, lut_f);

    size_t pos = 4 + 1796, end = pwg->len, need = (size_t)in_w * bpp;
    unsigned char *d = pwg->data;
    uint32_t y = 0;
    while (y < in_h && pos < end) {
        uint32_t rep = (uint32_t)d[pos++] + 1;
        size_t lpos = 0;
        while (lpos < need && pos < end) {
            unsigned char n = d[pos++];
            if (n == 128) {
                lpos = need;
            } else if (n < 128) {
                size_t run = (size_t)n + 1;
                if (pos + bpp > end) break;
                if (bpp == 3) map_rgb_pixel(d + pos, lut, lut_f);
                else d[pos] = lut[d[pos]];
                pos += bpp;
                lpos += run * bpp;
            } else {
                size_t npx = (size_t)(257 - n);
                size_t cnt = npx * bpp;
                if (pos + cnt > end) {
                    cnt = end - pos;
                    npx = cnt / bpp;
                }
                if (bpp == 3) {
                    for (size_t k = 0; k < npx; k++)
                        map_rgb_pixel(d + pos + k * 3, lut, lut_f);
                } else {
                    for (size_t k = 0; k < npx; k++)
                        d[pos + k] = lut[d[pos + k]];
                }
                pos += cnt;
                lpos += cnt;
            }
        }
        y += rep;
    }
    return 0;
}

static void write_json_str(FILE *f, const char *s) {
    fputc('"', f);
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\') fputc('\\', f);
        if ((unsigned char)*s >= 32) fputc(*s, f);
    }
    fputc('"', f);
}

/* Windows-style Print Preview: write downsampled page PPMs + job metadata to
 * /run/canon-ivec and wait for the desktop preview window to create
 * approve-<job_id> (with optional size/media/quality/monochrome overrides) or
 * cancel-<job_id>.  Returns 0 to print, -1 to abort without printing. */
static int wait_for_preview(const char *job_id, const char *user, const char *title,
                            const model_t *m, ivec_page_config_t *cfg, int cover_ok,
                            const char *size_name, const char *media_name, const char *quality_name,
                            int *boost_bright, int *boost_shadows, int *boost_contrast, int *out_copies,
                            membuf_t *pages, int npages) {
    const char *dir = getenv("CANON_IVEC_RUNDIR") ? getenv("CANON_IVEC_RUNDIR") : FLIP_DIR;
    char meta[256], approve[256], cancel_f[256], ppm[256];
    snprintf(meta, sizeof(meta), "%s/preview-%s.json", dir, job_id);
    snprintf(approve, sizeof(approve), "%s/approve-%s", dir, job_id);
    snprintf(cancel_f, sizeof(cancel_f), "%s/cancel-%s", dir, job_id);
    unlink(approve);
    unlink(cancel_f);

    for (int i = 0; i < npages; i++) {
        snprintf(ppm, sizeof(ppm), "%s/preview-%s-%d.ppm", dir, job_id, i + 1);
        write_preview_ppm(ppm, &pages[i]);
    }
    FILE *mf = fopen(meta, "w");
    if (mf) {
        chmod(meta, 0644);
        fprintf(mf, "{\n  \"job_id\": "); write_json_str(mf, job_id);
        fprintf(mf, ",\n  \"user\": "); write_json_str(mf, user ? user : "");
        fprintf(mf, ",\n  \"title\": "); write_json_str(mf, title ? title : "");
        fprintf(mf, ",\n  \"pages\": %d", npages);
        fprintf(mf, ",\n  \"copies\": %d", out_copies ? *out_copies : 1);
        fprintf(mf, ",\n  \"page_size\": "); write_json_str(mf, size_name ? size_name : "");
        fprintf(mf, ",\n  \"pwg_size\": "); write_json_str(mf, cfg->papersize ? cfg->papersize : "");
        fprintf(mf, ",\n  \"media_type\": "); write_json_str(mf, media_name ? media_name : "");
        fprintf(mf, ",\n  \"papertype\": "); write_json_str(mf, cfg->papertype ? cfg->papertype : "");
        fprintf(mf, ",\n  \"quality\": "); write_json_str(mf, quality_name ? quality_name : "Normal");
        fprintf(mf, ",\n  \"brightness\": %d", boost_bright ? *boost_bright : 0);
        fprintf(mf, ",\n  \"shadows\": %d", boost_shadows ? *boost_shadows : 0);
        fprintf(mf, ",\n  \"contrast\": %d", boost_contrast ? *boost_contrast : 0);
        fprintf(mf, ",\n  \"borderless\": %s", cfg->borderless ? "true" : "false");
        fprintf(mf, ",\n  \"monochrome\": %s", cfg->monochrome ? "true" : "false");
        fprintf(mf, ",\n  \"duplex\": %s\n}\n", cfg->duplex ? "true" : "false");
        fclose(mf);
    }

    fflush(stdout);
    fprintf(stderr, "STATE: +media-needed-warning\n");
    fprintf(stderr, "WARNING: Job %s: print preview ready (%d page%s). Review the preview window and press Print or Cancel.\n",
            job_id, npages, npages == 1 ? "" : "s");

    int rc = -1;
    for (int ticks = 0; ticks < 18000 && !canceled; ticks++) {
        if (access(cancel_f, F_OK) == 0) {
            canceled = 1;
            rc = -1;
            break;
        }
        if (access(approve, F_OK) == 0) {
            FILE *af = fopen(approve, "r");
            if (af) {
                char line[128], k[64], v[64];
                while (fgets(line, sizeof(line), af)) {
                    line[strcspn(line, "\r\n")] = 0;
                    if (sscanf(line, "%63[^=]=%63s", k, v) == 2) {
                        if (!strcmp(k, "monochrome")) cfg->monochrome = atoi(v) != 0;
                        else if (!strcmp(k, "brightness") && boost_bright) *boost_bright = clamp_int(atoi(v), -50, 80);
                        else if (!strcmp(k, "shadows") && boost_shadows) *boost_shadows = clamp_int(atoi(v), 0, 50);
                        else if (!strcmp(k, "contrast") && boost_contrast) *boost_contrast = clamp_int(atoi(v), -50, 50);
                        else if (!strcmp(k, "copies") && out_copies) *out_copies = clamp_int(atoi(v), 1, 99);
                        else if (!strcmp(k, "media")) cfg->papertype = media_for(m, v);
                        else if (!strcmp(k, "quality")) {
                            if (!strcasecmp(v, "High") && m->quality_high[0]) cfg->printquality = m->quality_high;
                            else if (!strcasecmp(v, "Normal")) cfg->printquality = NULL;
                        } else if (!strcmp(k, "size") && (!size_name || strcasecmp(v, size_name) != 0)) {
                            const size_entry_t *ns = find_size_by_name(m, v);
                            if (ns) {
                                cfg->papersize = ns->pwg;
                                cfg->borderless = ns->borderless;
                                for (int i = 0; i < npages; i++)
                                    rescale_pwg_page(&pages[i], ns, m->base_res, cover_ok && ns->borderless);
                            }
                        }
                    }
                }
                fclose(af);
            }
            rc = 0;
            break;
        }
        usleep(200000);
    }

    unlink(approve);
    unlink(cancel_f);
    unlink(meta);
    for (int i = 0; i < npages; i++) {
        snprintf(ppm, sizeof(ppm), "%s/preview-%s-%d.ppm", dir, job_id, i + 1);
        unlink(ppm);
    }
    fprintf(stderr, "STATE: -media-needed-warning\n");
    if (rc) fprintf(stderr, "INFO: Print job %s cancelled in preview\n", job_id);
    else fprintf(stderr, "INFO: Print job %s approved in preview\n", job_id);
    return rc;
}

int main(int argc, char *argv[]) {
    if (argc < 6 || argc > 7) {
        fprintf(stderr, "Usage: %s job-id user title copies options [file]\n", argv[0]);
        return 1;
    }

    struct sigaction sa = { 0 };
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);

    const char *ppd = getenv("PPD");
    model_t *m = calloc(1, sizeof(model_t));
    if (!ppd || !m || load_model(ppd, m) != 0) {
        fprintf(stderr, "ERROR: Unable to read IVEC model data from PPD %s\n", ppd ? ppd : "(none)");
        return 1;
    }

    cups_option_t *opts = NULL;
    int nopts = cupsParseOptions(argv[5], 0, &opts);

    int fd = 0;
    if (argc == 7 && (fd = open(argv[6], O_RDONLY)) < 0) {
        fprintf(stderr, "ERROR: Unable to open %s: %s\n", argv[6], strerror(errno));
        return 1;
    }
    cups_raster_t *in = cupsRasterOpen(fd, CUPS_RASTER_READ);
    if (!in) {
        fprintf(stderr, "ERROR: Unable to read raster data\n");
        return 1;
    }

    ivec_job_t job;
    ivec_job_init(&job, stdout, m->protocol, m->datetime,
                  cupsGetOption("job-uuid", nopts, opts), "linux");
    int gray_req = want_gray(m, nopts, opts);
    ivec_monitor_start();
    /* "Optimization" models get 1-channel pages for grayscale jobs, and in
     * colour mode the whole job is held back until we know whether any page
     * actually contains colour. */
    int hold = m->optimization && !gray_req;   /* may also be set for manual 2-sided */

    membuf_t *color = NULL, *gray = NULL;   /* one per page */
    int npages = 0, cap = 0, colorful = 0, job_gray = 1, rc = 0, started = 0, draft = 0;
    int manual = 0, tumble = 0;
    const char *mb = cupsGetOption("CNManualBack", nopts, opts);
    /* CNBorderlessCover=False restores Canon's fit (used by the comparison tests) */
    const char *bc = cupsGetOption("CNBorderlessCover", nopts, opts);
    const char *pv = cupsGetOption("CNPrintPreview", nopts, opts);
    const char *spv = cupsGetOption("CNSkipPreview", nopts, opts);
    const char *pb = cupsGetOption("CNPrintBrightness", nopts, opts);
    const char *pshad = cupsGetOption("CNPrintShadows", nopts, opts);
    const char *pc = cupsGetOption("CNPrintContrast", nopts, opts);
    int boost_bright = pb ? clamp_int(atoi(pb), -50, 80) : 0;
    int boost_shadows = pshad ? clamp_int(atoi(pshad), 0, 50) : 0;
    int boost_contrast = pc ? clamp_int(atoi(pc), -50, 50) : 0;
    int preview_copies = 1;
    int preview = (spv && !strcasecmp(spv, "True")) ? 0 : (pv ? !strcasecmp(pv, "True") : m->default_preview);
    if (preview || boost_bright != 0 || boost_shadows != 0 || boost_contrast != 0) hold = 1;
    int cover_ok = bc ? !strcasecmp(bc, "True") : m->borderless_cover;
    int back_turned = mb ? !strcasecmp(mb, "Turned") : m->manual_back_turned;
    char first_size_name[48] = "", first_media_name[48] = "", first_quality_name[24] = "Normal";
    ivec_page_config_t cfg = { 0 };
    cups_page_header2_t h;

    while (!canceled && cupsRasterReadHeader2(in, &h)) {
        const size_entry_t *size = match_size(m, &h);
        if (!size) {
            fprintf(stderr, "ERROR: Page size %ux%u is not supported by this printer\n",
                    h.PageSize[0], h.PageSize[1]);
            rc = 1;
            break;
        }
        if (npages == 0) {
            snprintf(first_size_name, sizeof(first_size_name), "%s", size->name);
            snprintf(first_media_name, sizeof(first_media_name), "%s", h.MediaType[0] ? h.MediaType : m->default_media);
            cfg.papersize = size->pwg;
            cfg.papertype = media_for(m, h.MediaType);
            cfg.borderless = size->borderless;
            cfg.monochrome = gray_req;
            cfg.duplex = h.Duplex != 0;
            if (m->manual_duplex && h.Duplex) {
                /* fronts and backs go as two printer jobs; hold everything */
                manual = 1;
                tumble = h.Tumble != 0;
                cfg.duplex = 0;
                hold = 1;
            }
            const char *qc = quality_choice(m, nopts, opts);
            snprintf(first_quality_name, sizeof(first_quality_name), "%s", qc);
            if (!strcasecmp(qc, "High") && m->quality_high[0]) {
                cfg.printquality = m->quality_high;
            } else if (!strcasecmp(qc, "Draft") && m->quality_draft[0]) {
                char want[72];
                snprintf(want, sizeof(want), " %s ", cfg.papertype);
                if (strstr(m->draft_media, want)) {
                    cfg.printquality = m->quality_draft;
                    draft = 1;
                }
            }
        }
        if (npages == cap) {
            cap = cap ? cap * 2 : 8;
            color = realloc(color, cap * sizeof(*color));
            gray = realloc(gray, cap * sizeof(*gray));
            if (!color || !gray) { rc = 1; break; }
        }
        membuf_t *c = &color[npages], *g = &gray[npages];
        memset(c, 0, sizeof(*c));
        memset(g, 0, sizeof(*g));
        npages++;

        fprintf(stderr, "INFO: Processing page %d\n", npages);
        int rotate = m->rotate_back && h.Duplex && !h.Tumble && npages % 2 == 1;
        /* Manual 2-sided: with the stack reloaded blank side facing the user,
         * BOTTOM edge in first, long-edge backs must be turned 180 degrees and
         * short-edge backs not (long edge verified on a G3010).  CNManualBack=Turned
         * swaps this for printers whose paper path differs. */
        if (manual) rotate = npages % 2 == 0 && ((!tumble) != back_turned);
        int want_color = !(m->optimization && gray_req);
        int want_gray = m->optimization && (gray_req || (hold && job_gray));
        colorful = 0;
        /* draft pages go at the rendered (lower) resolution, everything else
         * at the base resolution even if the dialog asked for draft */
        int out_res = draft ? (int)h.HWResolution[0] : m->base_res;
        if (render_page(in, &h, size, m->base_res, out_res, cover_ok && size->borderless, rotate,
                        want_color ? c : NULL, want_gray ? g : NULL,
                        hold ? &colorful : NULL) != 0) {
            fprintf(stderr, "ERROR: Failed to convert page %d\n", npages);
            rc = 1;
            break;
        }
        if (colorful) job_gray = 0;

        if (hold) continue;
        /* streaming: send the previous page now that we know another follows */
        if (!started) {
            if (ivec_start_job(&job) || ivec_set_configuration(&job, &cfg)) { rc = 1; break; }
            started = 1;
        }
        if (npages > 1) {
            membuf_t *p = want_color ? &color[npages - 2] : &gray[npages - 2];
            if (ivec_send_page(&job, 1, p->data, p->len)) { rc = 1; break; }
            free(color[npages - 2].data); free(gray[npages - 2].data);
            color[npages - 2].data = gray[npages - 2].data = NULL;
        }
        fprintf(stderr, "PAGE: %d 1\n", npages);
    }

    if (rc == 0 && npages > 0 && preview) {
        if (m->optimization && !gray_req) cfg.monochrome = job_gray;
        membuf_t *pv_pages = (m->optimization && (gray_req || job_gray)) ? gray : color;
        if (wait_for_preview(argv[1], argv[2], argv[3], m, &cfg, cover_ok,
                             first_size_name, first_media_name, first_quality_name,
                             &boost_bright, &boost_shadows, &boost_contrast, &preview_copies,
                             pv_pages, npages) != 0) {
            canceled = 1;
        }
    }

    if (rc == 0 && !canceled && npages > 0 &&
        (boost_bright != 0 || boost_shadows != 0 || boost_contrast != 0)) {
        membuf_t *adj_pages = (m->optimization && (gray_req || job_gray)) ? gray : color;
        fprintf(stderr, "INFO: Applying print tone compensation (brightness=%+d, shadows=%+d, contrast=%+d)\n",
                boost_bright, boost_shadows, boost_contrast);
        for (int i = 0; i < npages; i++)
            apply_pwg_tone_curve(&adj_pages[i], boost_bright, boost_shadows, boost_contrast);
    }

    if (rc == 0 && npages == 0) {
        fprintf(stderr, "ERROR: No pages found\n");
        rc = 1;
    } else if (canceled) {
        /* preview cancelled or SIGTERM received before sending */
    } else if (rc == 0 && manual) {
        if (m->optimization && !gray_req) cfg.monochrome = job_gray;
        membuf_t *pages = (m->optimization && (gray_req || job_gray)) ? gray : color;
        fprintf(stderr, "INFO: Manual 2-sided: printing the front sides\n");
        if (send_job(&job, &cfg, pages, npages, 0, 2)) rc = 1;
        if (rc == 0 && npages > 1 && wait_for_flip(argv[1], tumble) == 0) {
            ivec_job_init(&job, stdout, m->protocol, m->datetime, cupsGetOption("job-uuid", nopts, opts), "linux");
            if (send_job(&job, &cfg, pages, npages, 1, 2)) rc = 1;
        }
    } else if (rc == 0 && hold) {
        if (m->optimization && !gray_req) cfg.monochrome = job_gray;
        int use_gray_buf = m->optimization && (gray_req || job_gray);
        fprintf(stderr, "INFO: Job is %s\n", cfg.monochrome ? "grayscale only" : "colour");
        if (ivec_start_job(&job) || ivec_set_configuration(&job, &cfg)) rc = 1;
        started = 1;
        int sent = 0, total = npages * preview_copies;
        for (int cp = 0; cp < preview_copies && rc == 0; cp++) {
            for (int i = 0; i < npages && rc == 0; i++) {
                sent++;
                membuf_t *p = use_gray_buf ? &gray[i] : &color[i];
                if (ivec_send_page(&job, sent < total, p->data, p->len)) rc = 1;
                else fprintf(stderr, "PAGE: %d 1\n", sent);
            }
        }
    } else if (rc == 0) {
        membuf_t *p = (m->optimization && gray_req) ? &gray[npages - 1] : &color[npages - 1];
        if (ivec_send_page(&job, 0, p->data, p->len)) rc = 1;
    }
    fprintf(stderr, "DEBUG: IVEC v%d %s %s%s %s%s quality=%s, %d page(s)\n", m->protocol,
            cfg.papersize ? cfg.papersize : "-", cfg.papertype ? cfg.papertype : "-",
            cfg.borderless ? " borderless" : "", cfg.monochrome ? "mono" : "color", cfg.duplex ? " duplex" : "",
            cfg.printquality ? cfg.printquality : "printer-default", npages);
    /* always close a started job so the printer does not wait forever */
    if (started && !manual && ivec_end_job(&job)) rc = 1;
    /* stay around while the printer works through the job, so paper-out and
     * similar conditions reach the desktop */
    ivec_monitor_finish(canceled ? 0 : 3600);

    for (int i = 0; i < npages; i++) { free(color[i].data); free(gray[i].data); }
    free(color);
    free(gray);
    cupsRasterClose(in);
    cupsFreeOptions(nopts, opts);
    free(m);
    return canceled ? 0 : rc;
}
