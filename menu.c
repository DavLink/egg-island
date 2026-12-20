/* Launcher and pause menu of the SDL front end (see menu.h).
 *
 * The layout is designed at 960x640 "design pixels" and scaled to fit the window. Shapes are drawn with
 * SDL_RenderGeometry (rounded rectangles with vertical gradients), text with glyph atlases that Windows GDI
 * renders from Segoe UI at the current scale. On other platforms stb_truetype renders them from the fonts that
 * build.py embeds (gen/font_data.c: Noto Sans, with DejaVu Sans for the arrows); a build without them has no
 * text, so menu_init() fails and the front end keeps its plain behaviour (no launcher, Esc quits).
 *
 * Input is immediate mode: every clickable thing is a "widget" numbered in drawing order. The mouse clicks
 * widgets; the keyboard and gamepad move a focus ring through them (arrows / D-pad, Enter / A to activate,
 * PageUp/PageDown / shoulder buttons to switch tabs, Esc / B to go back). */
#include "menu.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#elif defined(EGG_FONTS)
#include <stdlib.h>
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_truetype.h"
#pragma GCC diagnostic pop
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DW 960.0f
#define DH 640.0f

/* colours, 0xAARRGGBB */
#define C_INK    0xFF0F2740u
#define C_BODY   0xFF2F4862u
#define C_MUTED  0xFF3D5670u
#define C_HEAD   0xFF0B5C9Au
#define C_BLUE   0xFF1D6BB3u
#define C_SEP    0x2A0F2740u
#define C_OFFTXT 0xFF5B6B7Cu
#define C_RED    0xFF9E2A16u
#define C_GREEN  0xFF1E7A34u

static SDL_Renderer *ren;
static float S = 1, OX, OY;          /* design -> output pixels: x' = OX + x * S */
static float MR = 1;                 /* output pixels per window coordinate (mouse) on high-DPI displays */
#define TEXT_SCALE 1.15f             /* all text a bit larger than its nominal size, for legibility */
static int SW, SH;                   /* output size */

typedef struct { float x, y, w, h; } Box;

static float px_x(float x) { return OX + x * S; }
static float px_y(float y) { return OY + y * S; }

/* ---- shapes ------------------------------------------------------------------------------------------- */

static SDL_Color col(uint32_t c) {
    SDL_Color k = { (Uint8)(c >> 16), (Uint8)(c >> 8), (Uint8)c, (Uint8)(c >> 24) };
    return k;
}
static SDL_Color mix(uint32_t a, uint32_t b, float t) {
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    SDL_Color x = col(a), y = col(b), k;
    k.r = (Uint8)(x.r + (y.r - x.r) * t); k.g = (Uint8)(x.g + (y.g - x.g) * t);
    k.b = (Uint8)(x.b + (y.b - x.b) * t); k.a = (Uint8)(x.a + (y.a - x.a) * t);
    return k;
}

#define MAXPTS 96
/* convex polygon in output pixels, vertical gradient from c0 at y0 to c1 at y1 */
static void poly(const SDL_FPoint *p, int n, float y0, float y1, uint32_t c0, uint32_t c1) {
    SDL_Vertex v[MAXPTS + 1];
    int idx[MAXPTS * 3];
    float cx = 0, cy = 0;
    if (n < 3 || n > MAXPTS) return;
    for (int i = 0; i < n; i++) { cx += p[i].x; cy += p[i].y; }
    cx /= n; cy /= n;
    float span = y1 - y0 != 0 ? y1 - y0 : 1;
    for (int i = 0; i <= n; i++) {
        SDL_FPoint q = i < n ? p[i] : (SDL_FPoint){ cx, cy };
        v[i].position = q;
        v[i].color = mix(c0, c1, (q.y - y0) / span);
        v[i].tex_coord = (SDL_FPoint){ 0, 0 };
    }
    for (int i = 0; i < n; i++) { idx[3 * i] = n; idx[3 * i + 1] = i; idx[3 * i + 2] = (i + 1) % n; }
    SDL_RenderGeometry(ren, NULL, v, n + 1, idx, n * 3);
}

#define SEG 6
/* outline of a rounded rectangle in output pixels; radii tl, tr, br, bl; always 4 * (SEG + 1) points */
static int round_path(float x, float y, float w, float h, const float r[4], SDL_FPoint *out) {
    const float cx[4] = { x + r[0], x + w - r[1], x + w - r[2], x + r[3] };
    const float cy[4] = { y + r[0], y + r[1], y + h - r[2], y + h - r[3] };
    int n = 0;
    for (int c = 0; c < 4; c++)
        for (int i = 0; i <= SEG; i++) {
            float a = (float)M_PI * (1.0f + 0.5f * c + 0.5f * i / SEG);
            out[n++] = (SDL_FPoint){ cx[c] + r[c] * cosf(a), cy[c] + r[c] * sinf(a) };
        }
    return n;
}

static void fill_rr4(Box b, const float rad[4], uint32_t c0, uint32_t c1) {
    SDL_FPoint p[4 * (SEG + 1)];
    float r[4];
    for (int i = 0; i < 4; i++) r[i] = rad[i] * S;
    float x = px_x(b.x), y = px_y(b.y), w = b.w * S, h = b.h * S;
    int n = round_path(x, y, w, h, r, p);
    poly(p, n, y, y + h, c0, c1);
}
static void fill_rr(Box b, float r, uint32_t c0, uint32_t c1) {
    float rad[4] = { r, r, r, r };
    fill_rr4(b, rad, c0, c1);
}

static void stroke_rr4(Box b, const float rad[4], float t, uint32_t c) {
    SDL_FPoint o[4 * (SEG + 1)], in[4 * (SEG + 1)];
    float ro[4], ri[4];
    float tt = t * S < 1 ? 1 : t * S;
    for (int i = 0; i < 4; i++) { ro[i] = rad[i] * S; ri[i] = ro[i] > tt ? ro[i] - tt : 0; }
    float x = px_x(b.x), y = px_y(b.y), w = b.w * S, h = b.h * S;
    int n = round_path(x, y, w, h, ro, o);
    round_path(x + tt, y + tt, w - 2 * tt, h - 2 * tt, ri, in);
    SDL_Vertex v[8 * (SEG + 1)];
    int idx[6 * 4 * (SEG + 1)], k = 0;
    SDL_Color cc = col(c);
    for (int i = 0; i < n; i++) {
        v[2 * i].position = o[i]; v[2 * i + 1].position = in[i];
        v[2 * i].color = v[2 * i + 1].color = cc;
        v[2 * i].tex_coord = v[2 * i + 1].tex_coord = (SDL_FPoint){ 0, 0 };
    }
    for (int i = 0; i < n; i++) {
        int j = (i + 1) % n;
        idx[k++] = 2 * i; idx[k++] = 2 * j; idx[k++] = 2 * i + 1;
        idx[k++] = 2 * i + 1; idx[k++] = 2 * j; idx[k++] = 2 * j + 1;
    }
    SDL_RenderGeometry(ren, NULL, v, 2 * n, idx, k);
}
static void stroke_rr(Box b, float r, float t, uint32_t c) {
    float rad[4] = { r, r, r, r };
    stroke_rr4(b, rad, t, c);
}

/* rectangle in output pixels */
static void fill_px(float x, float y, float w, float h, uint32_t c0, uint32_t c1) {
    SDL_FPoint p[4] = { { x, y }, { x + w, y }, { x + w, y + h }, { x, y + h } };
    poly(p, 4, y, y + h, c0, c1);
}
/* ellipse in output pixels */
static void fill_ellipse_px(float cx, float cy, float rx, float ry, uint32_t c) {
    SDL_FPoint p[40];
    for (int i = 0; i < 40; i++) {
        float a = 2 * (float)M_PI * i / 40;
        p[i] = (SDL_FPoint){ cx + rx * cosf(a), cy + ry * sinf(a) };
    }
    poly(p, 40, cy - ry, cy + ry, c, c);
}
static void circle(float cx, float cy, float r, uint32_t c) { fill_ellipse_px(px_x(cx), px_y(cy), r * S, r * S, c); }

/* thick line in design units */
static void line(float x1, float y1, float x2, float y2, float t, uint32_t c) {
    float dx = x2 - x1, dy = y2 - y1, l = sqrtf(dx * dx + dy * dy);
    if (l <= 0) return;
    float nx = -dy / l * t / 2, ny = dx / l * t / 2;
    SDL_FPoint p[4] = { { px_x(x1 + nx), px_y(y1 + ny) }, { px_x(x2 + nx), px_y(y2 + ny) },
                        { px_x(x2 - nx), px_y(y2 - ny) }, { px_x(x1 - nx), px_y(y1 - ny) } };
    poly(p, 4, 0, 1, c, c);
}
static void hline(float x, float y, float w, uint32_t c) { fill_px(px_x(x), px_y(y), w * S, S < 1 ? 1 : S, c, c); }

/* ---- text: glyph atlases (GDI or stb_truetype) --------------------------------------------------------- */

static const unsigned short extra_cp[] = { 0xD7, 0xB7, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x203A, 0x2014 };
#define NASCII 95                                    /* ' ' .. '~' */
#define NGLYPH (NASCII + (int)(sizeof extra_cp / sizeof extra_cp[0]))

typedef struct { short x, y, w, h, adv; } Glyph;
typedef struct { int px, bold, pad, h; SDL_Texture *tex; Glyph g[NGLYPH]; } Font;
static Font fonts[16];
static int nfonts;

static int glyph_cp(int i) { return i < NASCII ? 32 + i : extra_cp[i - NASCII]; }
static int glyph_index(int cp) {
    if (cp >= 32 && cp < 127) return cp - 32;
    for (int i = 0; i < NGLYPH - NASCII; i++) if (extra_cp[i] == cp) return NASCII + i;
    return '?' - 32;
}
static int utf8_next(const char **s) {
    const unsigned char *p = (const unsigned char *)*s;
    int c = p[0];
    if (c < 0x80) { *s += 1; return c; }
    if ((c & 0xE0) == 0xC0 && p[1]) { *s += 2; return ((c & 31) << 6) | (p[1] & 63); }
    if ((c & 0xF0) == 0xE0 && p[1] && p[2]) { *s += 3; return ((c & 15) << 12) | ((p[1] & 63) << 6) | (p[2] & 63); }
    *s += 1;
    return '?';
}

#ifdef _WIN32
static int build_font(Font *f, int px, int bold) {
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) return 0;
    HFONT hf = CreateFontW(-px, 0, 0, 0, bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
                           CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
    HGDIOBJ old_font = SelectObject(dc, hf);
    TEXTMETRICW tm;
    GetTextMetricsW(dc, &tm);
    int lh = tm.tmHeight, pad = 2 + px / 8, aw = 1024, x = 0, y = 0;
    for (int i = 0; i < NGLYPH; i++) {
        wchar_t ch = (wchar_t)glyph_cp(i);
        SIZE sz;
        GetTextExtentPoint32W(dc, &ch, 1, &sz);
        int cw = sz.cx + 2 * pad;
        if (x + cw > aw) { x = 0; y += lh + 2; }
        f->g[i] = (Glyph){ (short)x, (short)y, (short)cw, (short)lh, (short)sz.cx };
        x += cw + 1;
    }
    int ah = y + lh + 2;
    BITMAPINFO bi;
    memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader;
    bi.bmiHeader.biWidth = aw; bi.bmiHeader.biHeight = -ah;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    void *bits = NULL;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    int ok = 0;
    if (bm && bits) {
        HGDIOBJ old_bm = SelectObject(dc, bm);
        memset(bits, 0, (size_t)aw * ah * 4);
        SetTextColor(dc, RGB(255, 255, 255));
        SetBkMode(dc, TRANSPARENT);
        for (int i = 0; i < NGLYPH; i++) {
            wchar_t ch = (wchar_t)glyph_cp(i);
            TextOutW(dc, f->g[i].x + pad, f->g[i].y, &ch, 1);
        }
        GdiFlush();
        uint32_t *p = bits;
        for (int i = 0; i < aw * ah; i++) {          /* white glyphs: coverage becomes alpha */
            uint32_t r = (p[i] >> 16) & 255, g = (p[i] >> 8) & 255, b = p[i] & 255;
            uint32_t a = r > g ? (r > b ? r : b) : (g > b ? g : b);
            p[i] = (a << 24) | 0xFFFFFF;
        }
        f->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, aw, ah);
        if (f->tex) {
            SDL_UpdateTexture(f->tex, NULL, bits, aw * 4);
            SDL_SetTextureBlendMode(f->tex, SDL_BLENDMODE_BLEND);
            f->px = px; f->bold = bold; f->pad = pad; f->h = lh;
            ok = 1;
        }
        SelectObject(dc, old_bm);
    }
    if (bm) DeleteObject(bm);
    SelectObject(dc, old_font);
    DeleteObject(hf);
    DeleteDC(dc);
    return ok;
}
#elif defined(EGG_FONTS)
/* embedded by build.py (gen/font_data.c) */
extern const unsigned char egg_font_regular[], egg_font_bold[], egg_font_fallback[];

static stbtt_fontinfo tt_face[3];                    /* regular, bold, fallback for missing glyphs */
static int tt_state;                                 /* 0 not loaded, 1 ok, -1 failed */

static int tt_load(void) {
    if (!tt_state) {
        const unsigned char *data[3] = { egg_font_regular, egg_font_bold, egg_font_fallback };
        tt_state = 1;
        for (int i = 0; i < 3; i++)
            if (!stbtt_InitFont(&tt_face[i], data[i], stbtt_GetFontOffsetForIndex(data[i], 0))) tt_state = -1;
    }
    return tt_state > 0;
}

/* the face that has the codepoint (the main one, else the fallback) and its glyph index */
static stbtt_fontinfo *tt_glyph(int bold, int cp, int *gi) {
    stbtt_fontinfo *face0 = &tt_face[bold ? 1 : 0];
    *gi = stbtt_FindGlyphIndex(face0, cp);
    if (*gi) return face0;
    *gi = stbtt_FindGlyphIndex(&tt_face[2], cp);
    return &tt_face[2];
}

static int build_font(Font *f, int px, int bold) {
    if (!tt_load()) return 0;
    /* like CreateFontW(-px): px is the em height; the line box is ascent + descent of the main face */
    stbtt_fontinfo *face0 = &tt_face[bold ? 1 : 0];
    float sc = stbtt_ScaleForMappingEmToPixels(face0, (float)px);
    int asc, desc, gap;
    stbtt_GetFontVMetrics(face0, &asc, &desc, &gap);
    int base = (int)ceilf(asc * sc), lh = base + (int)ceilf(-desc * sc);
    int pad = 2 + px / 8, aw = 1024, x = 0, y = 0;
    for (int i = 0; i < NGLYPH; i++) {
        int gi, adv, lsb;
        stbtt_fontinfo *face = tt_glyph(bold, glyph_cp(i), &gi);
        float gs = face == face0 ? sc : stbtt_ScaleForMappingEmToPixels(face, (float)px);
        stbtt_GetGlyphHMetrics(face, gi, &adv, &lsb);
        int a = (int)lroundf(adv * gs), cw = a + 2 * pad;
        if (x + cw > aw) { x = 0; y += lh + 2; }
        f->g[i] = (Glyph){ (short)x, (short)y, (short)cw, (short)lh, (short)a };
        x += cw + 1;
    }
    int ah = y + lh + 2;
    uint32_t *bits = calloc((size_t)aw * ah, 4);
    unsigned char *cov = malloc((size_t)aw * ah);
    int ok = 0;
    if (bits && cov) {
        memset(cov, 0, (size_t)aw * ah);
        for (int i = 0; i < NGLYPH; i++) {
            int gi, x0, y0, x1, y1;
            stbtt_fontinfo *face = tt_glyph(bold, glyph_cp(i), &gi);
            float gs = face == face0 ? sc : stbtt_ScaleForMappingEmToPixels(face, (float)px);
            if (!gi && glyph_cp(i) != ' ') continue;
            stbtt_GetGlyphBitmapBox(face, gi, gs, gs, &x0, &y0, &x1, &y1);
            Glyph *g = &f->g[i];
            int ox = g->x + pad + x0, oy = g->y + base + y0;
            /* keep the bitmap inside the glyph's cell */
            int cx0 = g->x, cy0 = g->y, cx1 = g->x + g->w, cy1 = g->y + g->h;
            int bw = x1 - x0, bh = y1 - y0;
            if (bw <= 0 || bh <= 0) continue;
            unsigned char *tmp = malloc((size_t)bw * bh);
            if (!tmp) continue;
            stbtt_MakeGlyphBitmap(face, tmp, bw, bh, bw, gs, gs, gi);
            for (int r = 0; r < bh; r++) {
                int yy = oy + r;
                if (yy < cy0 || yy >= cy1) continue;
                for (int c = 0; c < bw; c++) {
                    int xx = ox + c;
                    if (xx < cx0 || xx >= cx1) continue;
                    unsigned char v = tmp[r * bw + c];
                    if (v > cov[yy * aw + xx]) cov[yy * aw + xx] = v;
                }
            }
            free(tmp);
        }
        for (int i = 0; i < aw * ah; i++) bits[i] = ((uint32_t)cov[i] << 24) | 0xFFFFFF;  /* white, coverage = alpha */
        f->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, aw, ah);
        if (f->tex) {
            SDL_UpdateTexture(f->tex, NULL, bits, aw * 4);
            SDL_SetTextureBlendMode(f->tex, SDL_BLENDMODE_BLEND);
            f->px = px; f->bold = bold; f->pad = pad; f->h = lh;
            ok = 1;
        }
    }
    free(bits);
    free(cov);
    return ok;
}
#else
static int build_font(Font *f, int px, int bold) { (void)f; (void)px; (void)bold; return 0; }
#endif

static void free_fonts(void) {
    for (int i = 0; i < nfonts; i++) SDL_DestroyTexture(fonts[i].tex);
    nfonts = 0;
}
static Font *font(float size, int bold) {
    int px = (int)lroundf(size * TEXT_SCALE * S);
    if (px < 6) px = 6;
    for (int i = 0; i < nfonts; i++) if (fonts[i].px == px && fonts[i].bold == bold) return &fonts[i];
    if (nfonts == (int)(sizeof fonts / sizeof fonts[0])) free_fonts();
    if (!build_font(&fonts[nfonts], px, bold)) return NULL;
    return &fonts[nfonts++];
}

static float text_w(float size, int bold, const char *s) {
    Font *f = font(size, bold);
    float w = 0;
    if (!f) return 0;
    while (*s) w += f->g[glyph_index(utf8_next(&s))].adv;
    return w / S;
}
static float text_h(float size, int bold) {
    Font *f = font(size, bold);
    return f ? f->h / S : size;
}
/* text with its line box's top-left at (x, y), design units */
static void text(float x, float y, float size, int bold, uint32_t c, const char *s) {
    Font *f = font(size, bold);
    if (!f) return;
    SDL_Color k = col(c);
    SDL_SetTextureColorMod(f->tex, k.r, k.g, k.b);
    SDL_SetTextureAlphaMod(f->tex, k.a);
    int pen = (int)lroundf(px_x(x)), top = (int)lroundf(px_y(y));
    while (*s) {
        Glyph *g = &f->g[glyph_index(utf8_next(&s))];
        SDL_Rect src = { g->x, g->y, g->w, g->h }, dst = { pen - f->pad, top, g->w, g->h };
        SDL_RenderCopy(ren, f->tex, &src, &dst);
        pen += g->adv;
    }
}
/* vertically centred on cy; align: 0 left from x, 1 centred on x, 2 right-aligned at x */
static void label(float x, float cy, float size, int bold, uint32_t c, const char *s, int align) {
    float w = align ? text_w(size, bold, s) : 0;
    text(x - (align == 1 ? w / 2 : align == 2 ? w : 0), cy - text_h(size, bold) / 2, size, bold, c, s);
}
/* word-wrapped paragraph; returns its height */
static float paragraph(float x, float y, float w, float size, uint32_t c, const char *s, float lh) {
    char line_buf[256];
    float yy = y;
    while (*s) {
        int n = 0, fit = 0;
        for (;;) {                                   /* extend the line word by word while it fits */
            int e = n;
            while (s[e] == ' ') e++;
            while (s[e] && s[e] != ' ') e++;
            if (e >= (int)sizeof line_buf) break;
            memcpy(line_buf, s, (size_t)e); line_buf[e] = 0;
            if (fit && text_w(size, 0, line_buf) > w) break;
            n = e; fit = 1;
            if (!s[e]) break;
        }
        memcpy(line_buf, s, (size_t)n); line_buf[n] = 0;
        text(x, yy, size, 0, c, line_buf);
        yy += lh;
        s += n;
        while (*s == ' ') s++;
    }
    return yy - y;
}
/* "…" + the end of s, as much as fits in w */
static void ellipsize(char *out, int size, const char *s, float px, int bold, float w) {
    snprintf(out, (size_t)size, "%s", s);
    if (text_w(px, bold, out) <= w) return;
    for (const char *t = s; *t; t++) {             /* a path: cut at a folder if the file name fits */
        if (*t != '\\' && *t != '/') continue;
        snprintf(out, (size_t)size, "\xE2\x80\xA6%s", t);
        if (text_w(px, bold, out) <= w) return;
    }
    for (const char *t = s; *t; t++) {
        if ((*t & 0xC0) == 0x80) continue;
        snprintf(out, (size_t)size, "\xE2\x80\xA6%s", t);
        if (text_w(px, bold, out) <= w) return;
    }
    snprintf(out, (size_t)size, "\xE2\x80\xA6");
}

/* ---- input and widgets -------------------------------------------------------------------------------- */

static struct {
    float mx, my;                    /* mouse, design units */
    int pressed, released, held;     /* left button this frame */
    int nav, adj, adj_used;          /* focus step; left/right for a focused slider */
    int activate, tabstep, show_focus;
} in;
static struct { int focus, count, active, drag, tab, listen; } ui = { 0, 0, -1, -1, 0, -1 };

typedef struct { int id, hot, focus, hit; } W;

static W widget(Box b) {
    W w = { ui.count++, 0, 0, 0 };
    w.hot = in.mx >= b.x && in.mx < b.x + b.w && in.my >= b.y && in.my < b.y + b.h;
    w.focus = in.show_focus && ui.focus == w.id;
    if (w.hot && in.pressed) { ui.active = w.id; ui.focus = w.id; }
    if (w.hot && in.released && ui.active == w.id) w.hit = 1;
    if (w.focus && in.activate) w.hit = 1;
    return w;
}
static void focus_ring(Box b, float r) {
    Box o = { b.x - 3, b.y - 3, b.w + 6, b.h + 6 };
    stroke_rr(o, r + 3, 2, C_BLUE);
}

enum { ST_GLOSS, ST_PLAIN, ST_OFF, ST_DANGER };
enum { IC_NONE, IC_PLAY };

static void face(Box b, int style, int hot, float r) {
    Box top = { b.x, b.y, b.w, b.h / 2 }, bot = { b.x, b.y + b.h / 2, b.w, b.h / 2 };
    float rt[4] = { r, r, 0, 0 }, rb[4] = { 0, 0, r, r };
    uint32_t c[4], border;
    if (style == ST_GLOSS) {
        uint32_t n[4] = { 0xFFFFE58A, 0xFFFFCB45, 0xFFF5A800, 0xFFFFC23A };
        uint32_t h[4] = { 0xFFFFEDA8, 0xFFFFD465, 0xFFFFB41F, 0xFFFFCD55 };
        memcpy(c, hot ? h : n, sizeof c);
        border = 0xFFB97A00;
    } else if (style == ST_OFF) {
        uint32_t n[4] = { 0xFFF2F5F8, 0xFFE1E7ED, 0xFFD4DCE4, 0xFFDEE5EC };
        memcpy(c, n, sizeof c);
        border = 0xFFA9B6C3;
    } else {
        uint32_t n[4] = { 0xFFFFFFFF, 0xFFEEF5FB, 0xFFDCE8F3, 0xFFEAF3FB };
        memcpy(c, n, sizeof c);
        border = hot ? 0xFF3C8DD0 : 0xFF8FA9C2;
    }
    fill_rr4(top, rt, c[0], c[1]);
    fill_rr4(bot, rb, c[2], c[3]);
    stroke_rr(b, r, 1, border);
    if (style != ST_OFF) hline(b.x + r, b.y + 1, b.w - 2 * r, 0xCCFFFFFF);
}
static void seg_on_face(Box b, float r) {
    Box top = { b.x, b.y, b.w, b.h / 2 }, bot = { b.x, b.y + b.h / 2, b.w, b.h / 2 };
    float rt[4] = { r, r, 0, 0 }, rb[4] = { 0, 0, r, r };
    fill_rr4(top, rt, 0xFF3A8ED4, 0xFF1D6BB3);
    fill_rr4(bot, rb, 0xFF175FA3, 0xFF1F68AE);
}

static void play_icon(float x, float cy, float size, uint32_t c) {
    SDL_FPoint p[3] = { { px_x(x), px_y(cy - size / 2) }, { px_x(x + size * 0.85f), px_y(cy) },
                        { px_x(x), px_y(cy + size / 2) } };
    poly(p, 3, 0, 1, c, c);
}

static int button(Box b, int style, const char *lbl, float size, int bold, const char *sub, int icon) {
    W w = { -1, 0, 0, 0 };
    if (style != ST_OFF) w = widget(b);
    face(b, style, w.hot, 6);
    uint32_t tc = style == ST_GLOSS ? 0xFF2A1A00 : style == ST_OFF ? C_OFFTXT : style == ST_DANGER ? C_RED : C_INK;
    float h1 = text_h(size, bold), h2 = sub ? text_h(12, 0) : 0, y = b.y + (b.h - h1 - h2) / 2;
    float cx = b.x + b.w / 2;
    if (icon == IC_PLAY) {
        float tw = text_w(size, bold, lbl), iw = size * 0.6f, gap = 10, x0 = cx - (iw + gap + tw) / 2;
        play_icon(x0, y + h1 / 2, size * 0.7f, tc);
        text(x0 + iw + gap, y, size, bold, tc, lbl);
    } else text(cx - text_w(size, bold, lbl) / 2, y, size, bold, tc, lbl);
    if (sub) text(cx - text_w(12, 0, sub) / 2, y + h1, 12, 0, style == ST_OFF ? C_OFFTXT : C_MUTED, sub);
    if (w.focus) focus_ring(b, 6);
    return w.hit;
}

static void switch_face(float x, float cy, int on, int enabled) {
    Box s = { x, cy - 12, 46, 24 };
    if (on && enabled) { fill_rr(s, 12, 0xFF6FD88A, 0xFF25943F); stroke_rr(s, 12, 1, 0xFF1E7A34); }
    else { fill_rr(s, 12, enabled ? 0xFFC9D3DD : 0xFFDCE3EA, enabled ? 0xFFAEBBC8 : 0xFFCBD4DD);
           stroke_rr(s, 12, 1, enabled ? 0xFF7D8C9C : 0xFFB3BFCB); }
    float kx = on && enabled ? x + 46 - 12 : x + 12;
    circle(kx, cy + 1, 10, 0x40000000);
    Box k = { kx - 10, cy - 10, 20, 20 };
    fill_rr(k, 10, 0xFFFFFFFF, 0xFFE3ECF4);
}

static float CX, CW;                 /* content column of the right panel */

static void section(float *y, const char *title) {
    label(CX, *y + 12, 13, 1, C_HEAD, title, 0);
    *y += 26;
}
static void row_label(float y, const char *lbl, const char *hint, uint32_t c) {
    label(CX, y + 19, 15, 0, c, lbl, 0);
    if (hint) label(CX + text_w(15, 0, lbl) + 8, y + 20, 13, 0, C_MUTED, hint, 0);
}
static int toggle_row(float *y, const char *lbl, const char *hint, int *val, int enabled, int sep) {
    Box row = { CX - 6, *y, CW + 12, 38 };
    int changed = 0;
    W w = { -1, 0, 0, 0 };
    if (enabled) w = widget(row);
    if (w.hot) fill_rr(row, 6, 0x33FFFFFF, 0x33FFFFFF);
    row_label(*y, lbl, hint, enabled ? C_INK : C_OFFTXT);
    switch_face(CX + CW - 46, *y + 19, *val, enabled);
    if (w.hit) { *val = !*val; changed = 1; }
    if (w.focus) focus_ring(row, 6);
    if (sep) hline(CX, *y + 37, CW, C_SEP);
    *y += 38;
    return changed;
}
/* segmented control, right-aligned; returns the clicked index or -1 */
static int segmented(float right, float cy, const char *const *lbl, int n, int sel) {
    float w[9], total = 4;
    for (int i = 0; i < n; i++) { w[i] = text_w(13, 1, lbl[i]) + 24; total += w[i] + (i ? 2 : 0); }
    Box box = { right - total, cy - 15, total, 30 };
    fill_rr(box, 6, 0x99FFFFFF, 0x99FFFFFF);
    stroke_rr(box, 6, 1, 0xFFA9BED2);
    float x = box.x + 2;
    int res = -1;
    for (int i = 0; i < n; i++) {
        Box s = { x, cy - 13, w[i], 26 };
        W ww = widget(s);
        if (i == sel) seg_on_face(s, 4);
        else if (ww.hot) fill_rr(s, 4, 0x80FFFFFF, 0x80FFFFFF);
        label(x + w[i] / 2, cy, 13, i == sel, i == sel ? 0xFFFFFFFF : C_INK, lbl[i], 1);
        if (ww.focus) focus_ring(s, 4);
        if (ww.hit && i != sel) res = i;
        x += w[i] + 2;
    }
    return res;
}
static int slider(float x, float cy, float w, int *val) {
    Box hit = { x - 8, cy - 12, w + 16, 24 };
    W ww = widget(hit);
    int v = *val;
    if (ww.hot && in.pressed) ui.drag = ww.id;
    if (ui.drag == ww.id && in.held) v = (int)lroundf((in.mx - x) / w * 100);
    if (ww.focus && in.adj) { v += in.adj * 5; in.adj_used = 1; }
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    Box track = { x, cy - 3, w, 6 }, done = { x, cy - 3, w * v / 100, 6 };
    fill_rr(track, 3, 0xFFC9D6E3, 0xFFC9D6E3);
    if (v) fill_rr(done, 3, 0xFF3A8ED4, C_BLUE);
    float kx = x + w * v / 100;
    circle(kx, cy + 1, 9, 0x40000000);
    Box k = { kx - 8, cy - 8, 16, 16 };
    fill_rr(k, 8, 0xFFFFFFFF, 0xFFE3ECF4);
    stroke_rr(k, 8, 1, 0xFF8FA9C2);
    if (ww.focus) focus_ring(hit, 8);
    int changed = v != *val;
    *val = v;
    return changed;
}
static void key_chip(Box b, const char *name, int style, int hot) {   /* style 0 key, 1 listening, 2 static */
    if (style == 1) {
        Box glow = { b.x - 3, b.y - 3, b.w + 6, b.h + 6 };
        fill_rr(glow, 8, 0x73FFC83A, 0x73FFC83A);
        fill_rr(b, 5, 0xFFFFF4C9, 0xFFFFE389);
        stroke_rr(b, 5, 1, 0xFFD69A00);
    } else {
        fill_rr(b, 5, 0xFFFFFFFF, 0xFFE6EEF5);
        stroke_rr(b, 5, 1, hot ? 0xFF3C8DD0 : 0xFFA9BED2);
    }
    label(b.x + b.w / 2, b.y + b.h / 2, 12, style != 2, style == 1 ? 0xFF5A3B00 : style == 2 ? C_BODY : C_INK, name, 1);
}

/* ---- pictures ----------------------------------------------------------------------------------------- */

/* the egg mark, lying on its side (narrow end left) */
static void egg(float cx, float cy, float rx, float ry) {
    SDL_FPoint p[48];
    for (int i = 0; i < 48; i++) {
        float a = 2 * (float)M_PI * i / 48, c = cosf(a);
        p[i] = (SDL_FPoint){ px_x(cx + rx * c), px_y(cy + ry * sinf(a) * (1 + 0.16f * c)) };
    }
    poly(p, 48, px_y(cy - ry), px_y(cy + ry), 0xFFFFFDF5, 0xFFF4EBD9);
    for (int i = 0; i < 48; i++) {
        SDL_FPoint a = p[i], b = p[(i + 1) % 48];
        line((a.x - OX) / S, (a.y - OY) / S, (b.x - OX) / S, (b.y - OY) / S, rx / 20, 0xFFC9B28A);
    }
    circle(cx + rx * 0.06f, cy + ry * 0.29f, ry * 0.21f, 0xFF2FA84F);
    circle(cx - rx * 0.29f, cy - ry * 0.29f, ry * 0.14f, 0xFF2FA84F);
    circle(cx + rx * 0.47f, cy - ry * 0.25f, ry * 0.18f, 0xFFE8452C);
    circle(cx + rx * 0.56f, cy + ry * 0.46f, ry * 0.11f, 0xFFF5A800);
}

/* sky, sun, clouds, sea and an island behind the launcher (output pixels, fills the window) */
static void scenery(void) {
    float W = (float)SW, H = (float)SH, hz = H * 0.62f;
    fill_px(0, 0, W, hz, 0xFF2E9EE8, 0xFF9EDCFA);
    fill_px(0, hz, W, H - hz, 0xFF1E8FD4, 0xFF0A5A9C);
    float sx = W * 0.86f, sy = H * 0.17f, r = H * 0.065f;
    fill_ellipse_px(sx, sy, r * 3.0f, r * 3.0f, 0x1AFFE27A);
    fill_ellipse_px(sx, sy, r * 2.1f, r * 2.1f, 0x33FFE27A);
    fill_ellipse_px(sx, sy, r * 1.5f, r * 1.5f, 0x59FFF0A0);
    fill_ellipse_px(sx, sy, r, r, 0xFFFFF3B0);
    fill_ellipse_px(W * 0.14f, H * 0.19f, W * 0.09f, H * 0.035f, 0xCCFFFFFF);
    fill_ellipse_px(W * 0.19f, H * 0.165f, W * 0.055f, H * 0.042f, 0xCCFFFFFF);
    fill_ellipse_px(W * 0.62f, H * 0.11f, W * 0.07f, H * 0.026f, 0xCCFFFFFF);
    fill_ellipse_px(W * 0.66f, H * 0.095f, W * 0.04f, H * 0.03f, 0xCCFFFFFF);
    for (int i = 0; i < 4; i++) {                    /* a few waves */
        float wx = W * (0.55f + 0.1f * i), wy = hz + H * (0.07f + 0.06f * (i % 2));
        fill_px(wx, wy, W * 0.04f, H * 0.003f + 1, 0x59FFFFFF, 0x59FFFFFF);
    }
    SDL_FPoint p[26];                                /* sand: a quadratic hill in the corner */
    for (int i = 0; i < 25; i++) {
        float t = i / 24.0f, u = 1 - t;
        p[i] = (SDL_FPoint){ u * u * (-0.04f * W) + 2 * u * t * (0.2f * W) + t * t * (0.56f * W),
                             u * u * H + 2 * u * t * (0.78f * H) + t * t * H };
    }
    poly(p, 25, H * 0.85f, H, 0xFFF2D28A, 0xFFE8C676);
    float bx = W * 0.135f, by = H * 0.9f, tx = W * 0.163f, ty = H * 0.647f, tw = W * 0.011f;
    SDL_FPoint trunk[4] = { { bx - tw / 2, by }, { tx - tw / 3, ty }, { tx + tw / 3, ty }, { bx + tw / 2, by } };
    poly(trunk, 4, ty, by, 0xFF9A6A38, 0xFF7A4E24);
    const float leaves[4][4] = { { -0.09f, 0.03f, -0.05f, -0.018f }, { -0.085f, -0.07f, -0.04f, -0.04f },
                                 { 0.07f, -0.1f, 0.03f, -0.045f }, { 0.09f, 0.035f, 0.05f, -0.012f } };
    for (int i = 0; i < 4; i++) {                    /* each leaf: tip and a bend, as a thin quad */
        SDL_FPoint q[4] = { { tx, ty - H * 0.006f }, { tx + leaves[i][2] * W, ty + leaves[i][3] * H - H * 0.012f },
                            { tx + leaves[i][0] * W, ty + leaves[i][1] * H },
                            { tx + leaves[i][2] * W, ty + leaves[i][3] * H + H * 0.012f } };
        poly(q, 4, ty - H * 0.1f, ty + H * 0.04f, 0xFF3FBF5F, 0xFF248A3E);
    }
}

/* SDL can't blur what is behind the glass, so the panels are nearly opaque over the game picture */
static int over_game;

static void glass(Box b) {
    for (int i = 3; i >= 1; i--) {
        Box sh = { b.x - i * 2, b.y + 3 + i * 2, b.w + i * 4, b.h + i * 2 };
        fill_rr(sh, 10 + i * 2, 0x1006305C, 0x1806305C);
    }
    if (over_game) fill_rr(b, 10, 0xF5F4F8FC, 0xEDEAF2F9);
    else fill_rr(b, 10, 0xE0FFFFFF, 0xCCFFFFFF);
    stroke_rr(b, 10, 1, 0xE6FFFFFF);
}

static void check_icon(float cx, float cy, uint32_t c) {
    Box o = { cx - 9, cy - 9, 18, 18 };
    stroke_rr(o, 9, 2, c);
    line(cx - 4.5f, cy + 0.5f, cx - 1.5f, cy + 3.5f, 2.2f, c);
    line(cx - 1.5f, cy + 3.5f, cx + 4.5f, cy - 3, 2.2f, c);
}
static void warn_icon(float cx, float cy, uint32_t c) {
    Box o = { cx - 9, cy - 9, 18, 18 };
    stroke_rr(o, 9, 2, c);
    line(cx, cy - 4.5f, cx, cy + 1.5f, 2.2f, c);
    circle(cx, cy + 4.5f, 1.3f, c);
}
static void tab_icon(int i, float x, float cy, uint32_t c) {
    if (i == 0) {                                    /* screen */
        Box s = { x, cy - 7, 16, 11 };
        stroke_rr(s, 2, 1.6f, c);
        line(x + 5, cy + 7, x + 11, cy + 7, 1.6f, c);
        line(x + 8, cy + 4, x + 8, cy + 7, 1.6f, c);
    } else if (i == 1) {                             /* flag */
        line(x + 3, cy - 8, x + 3, cy + 8, 1.6f, c);
        line(x + 3, cy - 7, x + 14, cy - 7, 1.6f, c);
        line(x + 14, cy - 7, x + 11, cy - 3, 1.6f, c);
        line(x + 11, cy - 3, x + 14, cy + 1, 1.6f, c);
        line(x + 14, cy + 1, x + 3, cy + 1, 1.6f, c);
    } else if (i == 3) {                             /* flask */
        line(x + 6, cy - 8, x + 11, cy - 8, 1.6f, c);
        line(x + 7, cy - 8, x + 7, cy - 3, 1.6f, c);
        line(x + 10, cy - 8, x + 10, cy - 3, 1.6f, c);
        line(x + 7, cy - 3, x + 2, cy + 7, 1.6f, c);
        line(x + 10, cy - 3, x + 15, cy + 7, 1.6f, c);
        line(x + 2, cy + 7, x + 15, cy + 7, 1.6f, c);
        line(x + 5, cy + 2, x + 12, cy + 2, 1.6f, c);
    } else if (i == 4) {                             /* "i" in a circle */
        Box o = { x, cy - 8, 16, 16 };
        stroke_rr(o, 8, 1.6f, c);
        circle(x + 8, cy - 3.5f, 1.1f, c);
        line(x + 8, cy - 1, x + 8, cy + 4.5f, 1.8f, c);
    } else {                                         /* keyboard */
        Box k = { x, cy - 6, 17, 12 };
        stroke_rr(k, 2, 1.6f, c);
        for (int j = 0; j < 4; j++) circle(x + 3.5f + j * 3.4f, cy - 1.5f, 0.9f, c);
        line(x + 4, cy + 2.5f, x + 13, cy + 2.5f, 1.6f, c);
    }
}

/* ---- the menu ----------------------------------------------------------------------------------------- */

static const Box LEFT = { 18, 74, 290, 548 }, RIGHT = { 326, 74, 616, 548 };

static MenuAction header(MenuModel *m) {
    MenuAction act = MA_NONE;
    if (over_game) fill_px(0, px_y(0), (float)SW, 56 * S, 0xF5F4F8FC, 0xE6EAF2F9);
    else fill_px(0, px_y(0), (float)SW, 56 * S, 0xC7FFFFFF, 0x80FFFFFF);
    fill_px(0, px_y(56) - 1, (float)SW, 1, 0x3306305C, 0x3306305C);
    egg(36, 28, 17, 14);
    label(62, 28, 19, 1, C_INK, "Egg Island", 0);
    float vx = 62 + text_w(19, 1, "Egg Island") + 10, vw = text_w(12, 0, m->version) + 16;
    Box pill = { vx, 18, vw, 20 };
    fill_rr(pill, 10, 0xB3FFFFFF, 0xB3FFFFFF);
    stroke_rr(pill, 10, 1, 0xFFB8CBDD);
    label(vx + vw / 2, 28, 12, 0, C_MUTED, m->version, 1);
    if (m->paused) label(942, 28, 13, 0, C_BODY, "Changes apply immediately", 2);
    else {
        float w = text_w(13, 0, "Reset settings") + 28;
        Box b = { 942 - w, 13, w, 30 };
        if (button(b, ST_PLAIN, "Reset settings", 13, 0, NULL, IC_NONE)) act = MA_RESET_SETTINGS;
    }
    return act;
}

static MenuAction left_launcher(MenuModel *m) {
    MenuAction act = MA_NONE;
    float x = LEFT.x + 18, w = LEFT.w - 36, y = LEFT.y + 18;
    char buf[300], sub[64];
    Box art = { x, y, w, 120 };
    fill_rr(art, 8, 0xBFFFFFFF, 0x99D6ECFA);
    stroke_rr(art, 8, 1, 0xE6FFFFFF);
    egg(x + w / 2, y + 52, 50, 41);
    label(x + w / 2, y + 104, 13, 0, C_MUTED, "by DavLink", 1);
    y += 134;

    Box card = { x, y, w, 56 };
    fill_rr(card, 8, 0x99FFFFFF, 0x99FFFFFF);
    stroke_rr(card, 8, 1, 0xFFB8CBDD);
    const char *bl = m->rom_ok ? "Change" : "Choose\xE2\x80\xA6";
    float bw = text_w(13, 0, bl) + 24;
    Box cb = { card.x + card.w - bw - 10, card.y + 13, bw, 30 };
    if (button(cb, ST_PLAIN, bl, 13, 0, NULL, IC_NONE)) act = MA_CHOOSE_ROM;
    const char *title, *line2;
    if (m->rom_error) { warn_icon(card.x + 20, card.y + 28, C_RED); title = "Not the right file"; line2 = m->rom_error; }
    else if (m->rom_ok) { check_icon(card.x + 20, card.y + 28, C_GREEN); title = "ROM verified"; line2 = m->rom_path; }
    else { warn_icon(card.x + 20, card.y + 28, C_MUTED); title = "No ROM selected"; line2 = "or drop the .nes file here"; }
    float tw = cb.x - (card.x + 38) - 8;
    ellipsize(buf, sizeof buf, title, 14, 1, tw);
    label(card.x + 38, card.y + 19, 14, 1, C_INK, buf, 0);
    ellipsize(buf, sizeof buf, line2, 12, 0, tw);
    label(card.x + 38, card.y + 38, 12, 0, m->rom_error ? C_RED : C_MUTED, buf, 0);
    y += 70;

    Box play = { x, y, w, 54 };
    if (button(play, m->rom_ok ? ST_GLOSS : ST_OFF, "Play", 20, 1, NULL, IC_PLAY)) act = MA_PLAY;
    y += 66;
    if (m->has_state) snprintf(sub, sizeof sub, "Saved %s", m->state_time);
    else snprintf(sub, sizeof sub, "No save state yet");
    Box cont = { x, y, w, 48 };
    if (button(cont, m->rom_ok && m->has_state ? ST_PLAIN : ST_OFF, "Continue from save state", 14, 1, sub, IC_NONE))
        act = MA_CONTINUE;

    Box ex = { x, LEFT.y + LEFT.h - 18 - 38, w, 38 };
    if (button(ex, ST_PLAIN, "Exit", 14, 0, NULL, IC_NONE)) act = MA_EXIT;
    return act;
}

static MenuAction left_pause(MenuModel *m) {
    MenuAction act = MA_NONE;
    float x = LEFT.x + 18, w = LEFT.w - 36, y = LEFT.y + 18, half = (w - 10) / 2;
    char sub[64];
    Box b1 = { x + 3, y + 8, 5, 16 }, b2 = { x + 12, y + 8, 5, 16 };
    fill_rr(b1, 1, C_BLUE, C_BLUE);
    fill_rr(b2, 1, C_BLUE, C_BLUE);
    label(x + 28, y + 16, 20, 1, C_INK, "Paused", 0);
    label(x + w, y + 17, 12, 0, C_MUTED, "Esc to resume", 2);
    y += 44;
    Box res = { x, y, w, 54 };
    if (button(res, ST_GLOSS, "Resume", 20, 1, NULL, IC_PLAY)) act = MA_RESUME;
    y += 66;
    Box sv = { x, y, half, 48 }, ld = { x + half + 10, y, half, 48 };
    if (button(sv, ST_PLAIN, "Save state", 14, 1, "F5", IC_NONE)) act = MA_SAVE_STATE;
    if (m->has_state) snprintf(sub, sizeof sub, "F9 \xC2\xB7 %s", m->state_time);
    else snprintf(sub, sizeof sub, "No save yet");
    if (button(ld, m->has_state ? ST_PLAIN : ST_OFF, "Load state", 14, 1, sub, IC_NONE)) act = MA_LOAD_STATE;
    y += 60;
    Box rs = { x, y, w, 40 };
    if (button(rs, ST_PLAIN, "Reset game", 14, 1, NULL, IC_NONE)) act = MA_RESET_GAME;

    float by = LEFT.y + LEFT.h - 18 - 38;
    Box ex = { x, by, w, 38 }, ql = { x, by - 48, w, 38 };
    hline(x, by - 60, w, C_SEP);
    if (button(ql, ST_PLAIN, "Quit to launcher", 14, 0, NULL, IC_NONE)) act = MA_QUIT_TO_LAUNCHER;
    if (button(ex, ST_DANGER, "Exit game", 14, 0, NULL, IC_NONE)) act = MA_EXIT;
    return act;
}

static void tabs(void) {
    static const char *names[5] = { "General", "Gameplay", "Controls", "Experimental", "About" };
    float rad[4] = { 10, 10, 0, 0 }, trad[4] = { 8, 8, 0, 0 };
    Box bar = { RIGHT.x, RIGHT.y, RIGHT.w, 46 };
    fill_rr4(bar, rad, 0x59D6ECFA, 0x59D6ECFA);
    hline(RIGHT.x, RIGHT.y + 46, RIGHT.w, 0xFFA9BED2);
    if (in.tabstep) ui.tab = (ui.tab + in.tabstep + 5) % 5;
    float x = RIGHT.x + 14;
    for (int i = 0; i < 5; i++) {
        int sel = ui.tab == i;
        float w = text_w(14, 1, names[i]) + 16 + 8 + 22;
        Box t = { x, RIGHT.y + 8, w, 39 };
        W ww = widget(t);
        if (sel) {
            fill_rr4(t, trad, 0xFFFFFFFF, 0xF2FFFFFF);
            stroke_rr4(t, trad, 1, 0xFFA9BED2);
            fill_px(px_x(t.x + 1), px_y(t.y + t.h) - 2 * (S < 1 ? 1 : S), (t.w - 2) * S, 2 * (S < 1 ? 1 : S),
                    0xF2FFFFFF, 0xF2FFFFFF);
        } else fill_rr4(t, trad, ww.hot ? 0x80FFFFFF : 0x47FFFFFF, ww.hot ? 0x80FFFFFF : 0x47FFFFFF);
        uint32_t c = sel ? C_HEAD : C_BODY;
        tab_icon(i, x + 18, t.y + 20, c);
        label(x + 18 + 16 + 8, t.y + 20, 14, sel, c, names[i], 0);
        if (ww.hit) ui.tab = i;
        if (ww.focus) focus_ring(t, 8);
        x += w + 4;
    }
}

static MenuAction tab_qol(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0, r;
    float y = RIGHT.y + 58;
    static const char *const sizes[4] = { "2\xC3\x97", "3\xC3\x97", "4\xC3\x97", "Fullscreen" };
    static const char *const filters[3] = { "Sharp (integer)", "Stretch", "Smooth" };

    section(&y, "Display");
    ch |= toggle_row(&y, "Widescreen", "384\xC3\x97" "240 \xC2\xB7 F8", &s->widescreen, 1, 1);
    row_label(y, "Window size", NULL, C_INK);
    r = segmented(CX + CW, y + 19, sizes, 4, s->fullscreen ? 3 : s->scale - 2);
    if (r == 3) { s->fullscreen = 1; ch = 1; }
    else if (r >= 0) { s->fullscreen = 0; s->scale = r + 2; ch = 1; }
    hline(CX, y + 37, CW, C_SEP);
    y += 38;
    row_label(y, "Pixel scaling", NULL, C_INK);
    r = segmented(CX + CW, y + 19, filters, 3, s->filter);
    if (r >= 0) { s->filter = r; ch = 1; }
    hline(CX, y + 37, CW, C_SEP);
    y += 38;
    ch |= toggle_row(&y, "VSync", NULL, &s->vsync, 1, 0);
    y += 10;

    section(&y, "Audio");
    ch |= toggle_row(&y, "Sound", NULL, &s->sound, 1, 1);
    row_label(y, "Volume", NULL, s->sound ? C_INK : C_OFFTXT);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", s->volume);
    ch |= slider(CX + CW - 200 - 52, y + 19, 200, &s->volume);
    label(CX + CW, y + 19, 13, 0, C_MUTED, pct, 2);
    y += 38 + 10;

    section(&y, "Visual");
    if (s->widescreen) {
        int shown = 0;
        toggle_row(&y, "Original sprite flicker", "always off in widescreen", &shown, 0, 0);
    } else ch |= toggle_row(&y, "Original sprite flicker", "F7 \xC2\xB7 8 sprites per line, as on the NES", &s->flicker, 1, 0);
    ch |= toggle_row(&y, "FPS counter", "F6 \xC2\xB7 picture and game frames per second", &s->show_fps, 1, 0);
    y += 10;
    section(&y, "Play");
    ch |= toggle_row(&y, "Rewind", "hold Backspace or LB \xC2\xB7 up to 20 s", &s->rewind, 1, 0);
    return ch ? MA_SETTINGS : MA_NONE;
}

/* yellow "Changes the original game" tag, right-aligned just before a row's switch */
static void changes_badge(float y) {
    static const char *t = "Changes the original game";
    float w = text_w(11, 1, t) + 14, x = CX + CW - 46 - 14 - w;
    Box b = { x, y + 19 - 10, w, 20 };
    fill_rr(b, 5, 0xFFFFF1CC, 0xFFFFE8B0);
    stroke_rr(b, 5, 1, 0xFFD69A00);
    label(x + w / 2, y + 19, 11, 1, 0xFF5A3B00, t, 1);
}
static int option_row(float *y, const char *lbl, const char *hint, int *val, int sep) {
    float row_y = *y;
    int ch = toggle_row(y, lbl, hint, val, 1, sep);
    changes_badge(row_y);
    return ch;
}

static MenuAction tab_gameplay(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0;
    float y = RIGHT.y + 58;
    y += paragraph(CX, y, CW, 13, C_BODY, "Optional changes to the original game. Each one is off by default and "
                   "marked, so you always know when you are not playing the original.", 21) + 12;
    section(&y, "Difficulty");
    ch |= option_row(&y, "Infinite energy", "time bars don't drain", &s->inf_energy, 1);
    ch |= option_row(&y, "Infinite lives", NULL, &s->inf_lives, 0);
    y += 10;
    section(&y, "Items");
    ch |= option_row(&y, "Large inventory", "items and lives up to 99", &s->big_inventory, 1);
    ch |= option_row(&y, "Start with 9 of each item", NULL, &s->start_items, 0);
    y += 10;
    section(&y, "Speed");
    if (s->widescreen) {                               /* widescreen already runs the extra CPU time */
        int shown = 1;
        toggle_row(&y, "No slowdown", "always on in widescreen", &shown, 0, 0);
    } else ch |= option_row(&y, "No slowdown", "busy scenes keep full speed", &s->no_slowdown, 0);
    return ch ? MA_SETTINGS : MA_NONE;
}

static MenuAction tab_about(MenuModel *m) {
    float y = RIGHT.y + 58;
    char buf[160];
    section(&y, "Egg Island");
    snprintf(buf, sizeof buf, "A PC port of Adventure Island II by DavLink. Version %s.", m->version);
    y += paragraph(CX, y, CW, 13, C_BODY, buf, 21) + 14;
    section(&y, "Original game");
    y += paragraph(CX, y, CW, 13, C_BODY, "Adventure Island II was made by Hudson Soft in 1991. Egg Island contains no game "
                   "code or data: it plays your own copy of the ROM.", 21) + 14;
    section(&y, "Software");
    y += paragraph(CX, y, CW, 13, C_BODY, "Egg Island is free software under the GPL-3.0 license. It uses SDL2 "
                   "(zlib license) and the DejaVu Sans font.", 21) + 14;
    section(&y, "Support");
    y += paragraph(CX, y, CW, 13, C_BODY, "If you enjoy it, you can support DavLink on Ko-fi:", 21) + 6;
    const char *url = "https://ko-fi.com/davlink";
    float bw = text_w(13, 0, "ko-fi.com/davlink") + 28;
    Box b = { CX, y, bw, 30 };
    if (button(b, ST_PLAIN, "ko-fi.com/davlink", 13, 0, NULL, IC_NONE)) SDL_OpenURL(url);
    return MA_NONE;
}

static MenuAction tab_experimental(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0;
    float y = RIGHT.y + 58;
    y += paragraph(CX, y, CW, 13, C_BODY, "Experimental changes: they work, but haven't been played through as much as "
                   "the rest. Off by default.", 21) + 12;
    section(&y, "Route");
    ch |= option_row(&y, "Visit every stage", "the boss runs until last", &s->all_stages, 0);
    y += 4;
    y += paragraph(CX, y, CW, 13, C_MUTED, "When the island map heads for the boss's stage while other stages are left, "
                   "the boss runs to another one, so a run plays all 80 stages. Keys that would warp you to another "
                   "island give a 1-up instead.", 20) + 12;
    section(&y, "Egg room");
    ch |= option_row(&y, "Skip the egg room", "straight to the map", &s->skip_eggs, s->skip_eggs);
    if (s->skip_eggs) {
        static const char *const eggs[] = { "1", "2", "3", "4", "5", "6", "7", "8", "Random" };
        row_label(y, "Egg to take", NULL, C_INK);
        int r = segmented(CX + CW, y + 19, eggs, 9, s->egg_choice);
        if (r >= 0) { s->egg_choice = r; ch = 1; }
        y += 42;
        paragraph(CX, y, CW, 13, C_MUTED, "The eggs come in a new order every time, so a number picks a position, not "
                  "a prize: you get its points or 1-up. The egg also decides which way the island map goes next.", 20);
    }
    return ch ? MA_SETTINGS : MA_NONE;
}

static void key_display_name(SDL_Keycode k, char *out, int size) {
    const char *n = SDL_GetKeyName(k);
    if (k == SDLK_RETURN) n = "Enter";
    snprintf(out, (size_t)size, "%s", n[0] ? n : "?");
}

static MenuAction tab_controls(MenuModel *m) {
    static const int order[MENU_BTN_COUNT] = { 4, 5, 6, 7, 0, 1, 3, 2 };    /* Up Down Left Right A B Start Select */
    static const char *const names[MENU_BTN_COUNT] = { "A \xC2\xB7 jump", "B \xC2\xB7 attack", "Select", "Start",
                                                       "Up", "Down", "Left", "Right" };
    static const char *const pad[MENU_BTN_COUNT] = { "A / B", "X / Y", "Back", "Start",
                                                     "D-pad \xE2\x86\x91", "D-pad \xE2\x86\x93",
                                                     "D-pad \xE2\x86\x90", "D-pad \xE2\x86\x92" };
    static const char *const hot[8][2] = { { "Pause menu", "Esc" }, { "Save state", "F5" }, { "Load state", "F9" },
                                           { "Widescreen", "F8" }, { "Sprite flicker", "F7" },
                                           { "Fullscreen", "F11" }, { "Reset", "F2" },
                                           { "Rewind (hold)", "Bksp" } };
    MenuAction act = MA_NONE;
    float y = RIGHT.y + 58, aside_w = 172, gx = CX;
    y += paragraph(CX, y, CW - aside_w - 20, 13, C_BODY, "Click a slot, then press the key. Esc cancels. "
                   "The arrow keys always work as a second D-pad.", 21) + 6;
    float top = y;
    label(gx, y + 12, 13, 1, C_HEAD, "Button", 0);
    label(gx + 104, y + 12, 13, 1, C_HEAD, "Keyboard", 0);
    label(gx + 244, y + 12, 13, 1, C_HEAD, "Gamepad", 0);
    y += 24;
    for (int r = 0; r < MENU_BTN_COUNT; r++) {
        int b = order[r];
        char kn[48];
        hline(gx, y, 350, C_SEP);
        label(gx, y + 17, 14, 0, C_INK, names[b], 0);
        int listening = ui.listen == b;
        if (listening) snprintf(kn, sizeof kn, "Press a key\xE2\x80\xA6");
        else key_display_name(m->keymap[b], kn, sizeof kn);
        float kw = text_w(12, 1, kn) + 20;
        if (kw < 52) kw = 52;
        Box k = { gx + 104, y + 4, kw, 26 };
        W ww = widget(k);
        key_chip(k, kn, listening ? 1 : 0, ww.hot);
        if (ww.focus) focus_ring(k, 5);
        if (ww.hit) ui.listen = b;
        float pw = text_w(12, 0, pad[b]) + 20;
        Box p = { gx + 244, y + 4, pw < 52 ? 52 : pw, 26 };
        key_chip(p, pad[b], 2, 0);
        y += 34;
    }
    Box rd = { gx, y + 10, text_w(13, 0, "Restore defaults") + 32, 32 };
    if (button(rd, ST_PLAIN, "Restore defaults", 13, 0, NULL, IC_NONE)) { act = MA_RESET_KEYS; ui.listen = -1; }

    Box a = { CX + CW - aside_w, top, aside_w, 32 + 8 * 28 };
    fill_rr(a, 8, 0x8CFFFFFF, 0x8CFFFFFF);
    stroke_rr(a, 8, 1, 0xFFB8CBDD);
    label(a.x + 12, a.y + 16, 13, 1, C_HEAD, "Hotkeys", 0);
    for (int i = 0; i < 8; i++) {
        float ry = a.y + 32 + i * 28 + 13;
        label(a.x + 12, ry, 13, 0, C_BODY, hot[i][0], 0);
        float kw = text_w(11, 1, hot[i][1]) + 12;
        Box k = { a.x + a.w - 12 - kw, ry - 9, kw, 18 };
        fill_rr(k, 4, 0xFFFFFFFF, 0xFFE6EEF5);
        stroke_rr(k, 4, 1, 0xFFA9BED2);
        label(k.x + kw / 2, ry, 11, 1, C_INK, hot[i][1], 1);
    }
    float gy = a.y + a.h + 18;
    circle(a.x + 8, gy, 4.5f, m->gamepad ? 0xFF2FA84F : 0xFFAEBBC8);
    label(a.x + 20, gy, 13, m->gamepad, m->gamepad ? C_GREEN : C_MUTED,
          m->gamepad ? "Controller connected" : "No controller", 0);
    return act;
}

/* ---- public ------------------------------------------------------------------------------------------- */

int menu_init(SDL_Renderer *r) {
    ren = r;
    S = 1;
    return font(14, 0) != NULL;
}

void menu_open(int paused) {
    ui.focus = paused ? 0 : 2;                   /* Resume / Play (the tab stays as it was) */
    ui.listen = -1; ui.active = -1; ui.drag = -1;
    in.pressed = in.released = in.held = 0;
    in.nav = in.adj = in.activate = in.tabstep = 0;
}

static void nav(int d, int horizontal) {
    if (!in.show_focus) { in.show_focus = 1; return; }
    if (horizontal) in.adj += d; else in.nav += d;
}

MenuAction menu_event(MenuModel *m, const SDL_Event *e) {
    switch (e->type) {
    case SDL_MOUSEMOTION:
        in.mx = (e->motion.x * MR - OX) / S; in.my = (e->motion.y * MR - OY) / S;
        break;
    case SDL_MOUSEBUTTONDOWN:
        if (e->button.button != SDL_BUTTON_LEFT) break;
        in.mx = (e->button.x * MR - OX) / S; in.my = (e->button.y * MR - OY) / S;
        in.pressed = in.held = 1;
        in.show_focus = 0;
        ui.listen = -1;                              /* a click anywhere cancels waiting for a key */
        break;
    case SDL_MOUSEBUTTONUP:
        if (e->button.button == SDL_BUTTON_LEFT) { in.released = 1; in.held = 0; }
        break;
    case SDL_KEYDOWN: {
        SDL_Keycode k = e->key.keysym.sym;
        if (ui.listen >= 0) {                        /* binding a key */
            if (e->key.repeat) break;
            int b = ui.listen;
            ui.listen = -1;
            if (k == SDLK_ESCAPE) break;
            SDL_Keycode old = m->keymap[b];
            for (int i = 0; i < MENU_BTN_COUNT; i++)
                if (i != b && m->keymap[i] == k) m->keymap[i] = old;   /* swap instead of a duplicate */
            m->keymap[b] = k;
            return MA_KEYS;
        }
        switch (k) {
        case SDLK_ESCAPE: if (!e->key.repeat && m->paused) return MA_RESUME; break;
        case SDLK_UP: nav(-1, 0); break;
        case SDLK_DOWN: nav(1, 0); break;
        case SDLK_LEFT: nav(-1, 1); break;
        case SDLK_RIGHT: nav(1, 1); break;
        case SDLK_TAB:
            if (e->key.keysym.mod & KMOD_CTRL) in.tabstep = e->key.keysym.mod & KMOD_SHIFT ? -1 : 1;
            else nav(e->key.keysym.mod & KMOD_SHIFT ? -1 : 1, 0);
            break;
        case SDLK_PAGEUP: in.tabstep = -1; break;
        case SDLK_PAGEDOWN: in.tabstep = 1; break;
        case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_SPACE:
            if (e->key.repeat) break;
            if (in.show_focus) in.activate = 1; else in.show_focus = 1;
            break;
        }
        break;
    }
    case SDL_CONTROLLERBUTTONDOWN:
        if (ui.listen >= 0) { if (e->cbutton.button == SDL_CONTROLLER_BUTTON_B) ui.listen = -1; break; }
        switch (e->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: nav(-1, 0); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: nav(1, 0); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: nav(-1, 1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: nav(1, 1); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: in.tabstep = -1; break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: in.tabstep = 1; break;
        case SDL_CONTROLLER_BUTTON_A: if (in.show_focus) in.activate = 1; else in.show_focus = 1; break;
        case SDL_CONTROLLER_BUTTON_B: if (m->paused) return MA_RESUME; break;
        case SDL_CONTROLLER_BUTTON_START:
            if (m->paused) return MA_RESUME;
            if (m->rom_ok) return MA_PLAY;
            break;
        }
        break;
    }
    return MA_NONE;
}

/* The FPS counter: the menu's font at the current UI scale, placed in output pixels. */
void menu_draw_osd(SDL_Renderer *r, int x, int y, const char *s) {
    ren = r;
    float size = 13, pad = 4, w = text_w(size, 1, s), h = text_h(size, 1);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    fill_px((float)x, (float)y, (w + 2 * pad) * S, (h + pad) * S, 0xB0000000u, 0xB0000000u);
    text((x - OX) / S + pad, (y - OY) / S + pad / 2, size, 1, 0xFFFFFFFFu, s);
}

MenuAction menu_draw(MenuModel *m, SDL_Renderer *r, SDL_Texture *frame, const SDL_Rect *src, const SDL_Rect *dst) {
    ren = r;
    SDL_GetRendererOutputSize(ren, &SW, &SH);
    int ww = 0, wh = 0;
    SDL_Window *win = SDL_RenderGetWindow(ren);
    if (win) SDL_GetWindowSize(win, &ww, &wh);
    MR = ww > 0 ? (float)SW / ww : 1;
    float s = SW / DW < SH / DH ? SW / DW : SH / DH;
    if (s != S) { S = s; free_fonts(); }
    OX = (SW - DW * S) / 2; OY = (SH - DH * S) / 2;
    CX = RIGHT.x + 24; CW = RIGHT.w - 48;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    ui.count = 0;
    in.adj_used = 0;

    over_game = m->paused && frame;
    if (over_game) {
        SDL_RenderCopy(ren, frame, src, dst);
        fill_px(0, 0, (float)SW, (float)SH, 0x8C06162C, 0x9906162C);
    } else scenery();

    MenuAction act = header(m), a;
    glass(LEFT);
    a = m->paused ? left_pause(m) : left_launcher(m);
    if (a) act = a;
    glass(RIGHT);
    tabs();
    a = ui.tab == 0 ? tab_qol(m) : ui.tab == 1 ? tab_gameplay(m) : ui.tab == 2 ? tab_controls(m) : ui.tab == 3 ? tab_experimental(m) : tab_about(m);
    if (a) act = a;

    /* after the frame: move the focus, forget this frame's clicks */
    if (!in.adj_used) in.nav += in.adj;
    if (ui.count) {
        ui.focus = ((ui.focus + in.nav) % ui.count + ui.count) % ui.count;
    }
    in.pressed = in.released = in.activate = in.nav = in.adj = in.tabstep = 0;
    if (!in.held) { ui.active = -1; ui.drag = -1; }
    return act;
}

void menu_quit(void) { free_fonts(); }
