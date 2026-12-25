/* Launcher and pause menu of the SDL front end (see menu.h).
 *
 * The layout is designed at 960x640 "design pixels" and scaled to fit the window. Shapes are drawn with
 * SDL_RenderGeometry (rounded rectangles with vertical gradients), text with glyph atlases that Windows GDI
 * renders from Segoe UI at the current scale. On other platforms stb_truetype renders them from the fonts that
 * build.py embeds (gen/font_data.c: Noto Sans, with DejaVu Sans for the arrows); a build without them has no
 * text, so menu_init() fails and the front end keeps its plain behaviour (no launcher, Esc quits).
 *
 * The launcher's pictures (background, egg, "Egg Island" wordmark) are PNGs that build.py embeds (gen/image_data.c)
 * and stb_image decodes; a build without them draws the plain shapes of scenery() and egg() and a text title.
 *
 * Input is immediate mode: every clickable thing is a "widget" numbered in drawing order. The mouse clicks
 * widgets; the keyboard and gamepad move a focus ring through them (arrows / D-pad, Enter / A to activate,
 * PageUp/PageDown / shoulder buttons to switch tabs, Esc / B to go back). */
#include "menu.h"
#include "update.h"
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
#ifdef EGG_IMAGES
#include <stdlib.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include "stb_image.h"
#pragma GCC diagnostic pop
#endif
#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DW 960.0f
#define DH 640.0f

/* colours, 0xAARRGGBB */
#define C_INK    0xFF1E293Bu
#define C_BODY   0xFF334155u
#define C_MUTED  0xFF5B6B7Fu
#define C_HEAD   0xFF1D6FB8u
#define C_BLUE   0xFF1F78C1u
#define C_SEP    0x0F000000u
#define C_LINE   0x1A0F172Au          /* thin border of buttons and controls */
#define C_OFFTXT 0xFF5B6B7Cu
#define C_RED    0xFF9E2A16u
#define C_GREEN  0xFF16A34Au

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

#define SEG 10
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

static const unsigned short extra_cp[] = { 0xD7, 0xB7, 0x2026, 0x2190, 0x2191, 0x2192, 0x2193, 0x203A, 0x2014,
                                           0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xF1, 0xFC, 0xC1, 0xC9, 0xCD, 0xD3, 0xDA,
                                           0xD1, 0xDC, 0xBF, 0xA1 };   /* Spanish */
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
    HFONT hf = CreateFontW(-px, 0, 0, 0, bold == 2 ? FW_SEMIBOLD : bold ? FW_BOLD : FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_PRECIS,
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

/* ---- languages: English text in the code, looked up in this table when Spanish is chosen ---------------- */

static int cur_lang;                 /* 0 English, 1 Spanish (Settings.lang) */
static const char *const tr_es[][2] = {
    { "General", "General" },
    { "Enhancements", "Mejoras" },
    { "Controls", "Controles" },
    { "Fixes", "Correcciones" },
    { "About", "Acerca de" },
    { "Reset settings", "Restablecer ajustes" },
    { "Changes apply immediately", "Los cambios se aplican al instante" },
    { "Change", "Cambiar" },
    { "Choose\xE2\x80\xA6" "", "Elegir\xE2\x80\xA6" "" },
    { "Not the right file", "No es el archivo correcto" },
    { "No ROM", "Sin ROM" },
    { "or drop the .nes here", "o suelta aqu\xC3\xAD" " el .nes" },
    { "ROM verified", "ROM verificada" },
    { "Play Game", "Jugar" },
    { "Saved %s", "Guardado %s" },
    { "No save state yet", "A\xC3\xBAn no hay estado guardado" },
    { "Continue from save state", "Cargar estado guardado" },
    { "Exit", "Salir" },
    { "Paused", "En pausa" },
    { "Esc to resume", "Esc para continuar" },
    { "Resume", "Continuar" },
    { "Save state", "Guardar estado" },
    { "Load state", "Cargar estado" },
    { "No save yet", "Sin guardado" },
    { "Reset game", "Reiniciar juego" },
    { "Exit game", "Salir del juego" },
    { "Display", "Pantalla" },
    { "Widescreen", "Widescreen" },
    { "Off", "No" },
    { "How wide the picture is. 16:10 shows 128 more pixels of the level (384x240). Auto follows the shape of the window, so that it fills it, also while you resize it. Enemies appear a little earlier than on the NES. Boss arenas keep the original width.", "El ancho de la imagen. 16:10 muestra 128 p\xC3\xAD" "xeles m\xC3\xA1" "s de nivel (384x240). Auto sigue la forma de la ventana para llenarla, tambi\xC3\xA9" "n mientras cambias su tama\xC3\xB1" "o. Los enemigos aparecen un poco antes que en la NES. Las arenas de los jefes conservan el ancho original." },
    { "Window size", "Tama\xC3\xB1" "o de ventana" },
    { "Fullscreen", "Pantalla completa" },
    { "Pixel scaling", "Escalado" },
    { "Sharp (integer)", "N\xC3\xAD" "tido (entero)" },
    { "Stretch", "Estirar" },
    { "Smooth", "Suave" },
    { "Sound", "Sonido" },
    { "Volume", "Volumen" },
    { "FPS counter", "Contador de FPS" },
    { "F6 \xC2\xB7" " picture and game frames per second", "F6 \xC2\xB7" " fotogramas de imagen y de juego por segundo" },
    { "Play", "Juego" },
    { "Rewind", "Rebobinar" },
    { "hold Backspace or LB \xC2\xB7" " up to 20 s", "mant\xC3\xA9" "n Retroceso o LB \xC2\xB7" " hasta 20 s" },
    { "Optional changes to the original game, each off by default.", "Cambios opcionales al juego original, todos desactivados por defecto." },
    { "Difficulty", "Dificultad" },
    { "Infinite energy", "Energ\xC3\xAD" "a infinita" },
    { "time bars don't drain", "la barra de tiempo no baja" },
    { "Start with max lives", "Empezar con vidas al m\xC3\xA1" "ximo" },
    { "9, or 99 with large inventory", "9, o 99 con inventario grande" },
    { "On a new game and after a game over. Lives are lost as usual.", "Al empezar una partida y tras un game over. Las vidas se pierden como siempre." },
    { "Fast forward (hold)", "Acelerar (mant\xC3\xA9" "n)" },
    { "Items", "Objetos" },
    { "Large inventory", "Inventario grande" },
    { "up to 99", "hasta 99" },
    { "Up to 99 of each item and of lives, shown with two digits on the HUD and the island map.", "Hasta 99 de cada objeto y de vidas, con dos cifras en el marcador y en el mapa de la isla." },
    { "Start with 9 of each item", "Empezar con 9 de cada objeto" },
    { "On a new game and after a game over.", "Al empezar una partida y tras un game over." },
    { "Route", "Ruta" },
    { "Visit every stage", "Visitar todas las fases" },
    { "When the island map heads for the boss's stage while other stages are left, the boss runs to another one, so a run plays all 80 stages. Keys that would warp you to another island give a 1-up instead.", "Cuando el mapa de la isla va hacia la fase del jefe y a\xC3\xBA" "n quedan otras, el jefe huye a otra fase, as\xC3\xAD" " una partida recorre las 80. Las llaves que te llevar\xC3\xAD" "an a otra isla dan una vida extra." },
    { "Egg room", "Sala de huevos" },
    { "Skip the egg room", "Saltar la sala de huevos" },
    { "After each stage, go straight to the island map with the egg chosen below.", "Tras cada fase vas directo al mapa de la isla con el huevo elegido abajo." },
    { "Egg to take", "Huevo a escoger" },
    { "Random", "Aleatorio" },
    { "The eggs come in a new order every time, so a number picks a position, not a prize: you get its points or 1-up. The egg also decides which way the island map goes next.", "Los huevos salen en otro orden cada vez, as\xC3\xAD" " que el n\xC3\xBA" "mero elige una posici\xC3\xB3" "n, no un premio: te llevas sus puntos o su vida extra. El huevo tambi\xC3\xA9" "n decide hacia d\xC3\xB3" "nde sigue el mapa." },
    { "Fixes for the NES's limits. They don't change how the game plays.", "Correcciones de los l\xC3\xAD" "mites de la NES. No cambian c\xC3\xB3" "mo se juega." },
    { "Performance", "Rendimiento" },
    { "No slowdown", "Sin ralentizaci\xC3\xB3" "n" },
    { "busy scenes keep full speed", "las escenas cargadas van a toda velocidad" },
    { "always on in widescreen", "siempre activo en widescreen" },
    { "The NES slows down when many objects are on screen. This gives it extra CPU time each frame, so busy scenes keep full speed. Widescreen always uses it.", "La NES se ralentiza cuando hay muchos objetos en pantalla. Esto le da tiempo de CPU extra en cada fotograma, as\xC3\xAD" " las escenas cargadas van a toda velocidad. El modo widescreen siempre lo usa." },
    { "Picture", "Imagen" },
    { "No sprite flicker", "Sin parpadeo de sprites" },
    { "No scroll glitches", "Sin fallos de scroll" },
    { "clean picture edges", "bordes de imagen limpios" },
    { "While scrolling, the NES shows half-drawn tiles at the edges of the picture: rows at the top and bottom, and columns at the sides (a TV's border hid them). This draws them complete. Widescreen always uses it.", "Al hacer scroll, la NES muestra tiles a medio dibujar en los bordes de la imagen: filas arriba y abajo, y columnas a los lados (el borde de la TV las ocultaba). Esto las dibuja completas. El modo widescreen siempre lo usa." },
    { "F7 \xC2\xB7" " all sprites on every line", "F7 \xC2\xB7" " todos los sprites en cada l\xC3\xAD" "nea" },
    { "The NES shows only 8 sprites per line and makes the rest flicker. This draws them all. F7 switches it while playing. Widescreen always uses it.", "La NES solo muestra 8 sprites por l\xC3\xAD" "nea y hace parpadear el resto. Esto los dibuja todos. F7 lo cambia durante el juego. El modo widescreen siempre lo usa." },
    { "A PC port of Adventure Island II by DavLink. Version %s.", "Un port para PC de Adventure Island II, por DavLink. Versi\xC3\xB3" "n %s." },
    { "Original game", "Juego original" },
    { "Adventure Island II was made by Hudson Soft in 1991. Egg Island contains no game code or data: it plays your own copy of the ROM.", "Adventure Island II lo hizo Hudson Soft en 1991. Egg Island no contiene c\xC3\xB3" "digo ni datos del juego: usa tu propia copia de la ROM." },
    { "Egg Island is free software under the GPL-3.0 license. It uses SDL2 (zlib license) and the DejaVu Sans font.", "Egg Island es software libre bajo la licencia GPL-3.0. Usa SDL2 (licencia zlib) y la fuente DejaVu Sans." },
    { "Support", "Apoyo" },
    { "More by DavLink", "M\xC3\xA1" "s de DavLink" },
    { "Egg Island Tri: the same kind of PC port, for Adventure Island 3, with widescreen, rewind and fast forward.", "Egg Island Tri: un port para PC del mismo estilo, de Adventure Island 3, con widescreen, rebobinado y avance r\xC3\xA1" "pido." },
    { "If you enjoy it, you can support DavLink on Ko-fi:", "Si te gusta, puedes apoyar a DavLink en Ko-fi:" },
    { "Click a slot, then press the key. Esc cancels. The arrow keys always work as a second D-pad.", "Haz clic en una casilla y pulsa la tecla. Esc cancela. Las flechas siempre sirven como segunda cruceta." },
    { "Button", "Bot\xC3\xB3" "n" },
    { "Keyboard", "Teclado" },
    { "Gamepad", "Mando" },
    { "A \xC2\xB7" " jump", "A \xC2\xB7" " saltar" },
    { "B \xC2\xB7" " attack", "B \xC2\xB7" " atacar" },
    { "Up", "Arriba" },
    { "Down", "Abajo" },
    { "Left", "Izquierda" },
    { "Right", "Derecha" },
    { "D-pad \xE2\x86\x91" "", "Cruceta \xE2\x86\x91" "" },
    { "D-pad \xE2\x86\x93" "", "Cruceta \xE2\x86\x93" "" },
    { "D-pad \xE2\x86\x90" "", "Cruceta \xE2\x86\x90" "" },
    { "D-pad \xE2\x86\x92" "", "Cruceta \xE2\x86\x92" "" },
    { "Hotkeys", "Atajos" },
    { "Pause menu", "Men\xC3\xBA" " de pausa" },
    { "Sprite flicker", "Parpadeo de sprites" },
    { "Reset", "Reiniciar" },
    { "Rewind (hold)", "Rebobinar (mantener)" },
    { "Controller connected", "Mando conectado" },
    { "No controller", "Sin mando" },
    { "Restore defaults", "Restaurar valores" },
    { "Press a key\xE2\x80\xA6" "", "Pulsa una tecla\xE2\x80\xA6" "" },
};
static const char *const tr_es2[][2] = {
    { "A PC port of Adventure Island II by DavLink.", "Un port para PC de Adventure Island II, por DavLink." },
    { "Version %s", "Versi\xC3\xB3" "n %s" },
    { "Development build", "Versi\xC3\xB3" "n de desarrollo" },
    { "Search updates", "Buscar actualizaciones" },
    { "Searching\xE2\x80\xA6" "", "Buscando\xE2\x80\xA6" "" },
    { "Update to v%s", "Actualizar a v%s" },
    { "Downloading v%s\xE2\x80\xA6" "", "Descargando v%s\xE2\x80\xA6" "" },
    { "Up to date", "Al d\xC3\xAD" "a" },
    { "Restart to update", "Reiniciar para actualizar" },
    { "Update failed", "Error al actualizar" },
    { "Dev build", "Versi\xC3\xB3" "n de desarrollo" },
    { "Updates are for release builds.", "Las actualizaciones son para las versiones publicadas." },
    { "Action", "Acci\xC3\xB3" "n" },
    { "Press a button\xE2\x80\xA6", "Pulsa un bot\xC3\xB3" "n\xE2\x80\xA6" },
    { "Connect a controller", "Conecta un mando" },
    { "none", "ninguno" },
    { "Click a slot, then press the key or button. Esc clears it.", "Haz clic en una casilla y pulsa la tecla o el bot\xC3\xB3" "n. Esc la deja vac\xC3\xAD" "a." },
    { "The arrow keys and the left stick always work as a second D-pad. Esc and the Guide button open the pause menu. On a gamepad, A or B jumps and X or Y attacks; only the shoulder buttons and the stick clicks (LB, RB, L3, R3) can be assigned.", "Las flechas y el stick izquierdo siempre sirven como segunda cruceta. Esc y el bot\xC3\xB3" "n Gu\xC3\xAD" "a abren el men\xC3\xBA" " de pausa. En el mando, A o B salta y X o Y ataca; solo se pueden asignar los gatillos y los clics de los sticks (LB, RB, L3, R3)." },
    { "Hotkeys", "Atajos" },
    { "picture and game frames per second", "fotogramas de imagen y de juego por segundo" },
    { "hold %s", "mant\xC3\xA9" "n %s" },
    { "up to 20 s", "hasta 20 s" },
    { "all sprites on every line", "todos los sprites en cada l\xC3\xAD" "nea" },
    { "The NES shows only 8 sprites per line and makes the rest flicker. This draws them all. Its hotkey switches it while playing. Widescreen always uses it.", "La NES solo muestra 8 sprites por l\xC3\xAD" "nea y hace parpadear el resto. Esto los dibuja todos. Su atajo lo cambia durante el juego. El modo widescreen siempre lo usa." },
    { "Resume last session", "Reanudar \xC3\xBA" "ltima sesi\xC3\xB3" "n" },
    { "Interrupted %s", "Interrumpida %s" },
    { "Update available", "Actualizaci\xC3\xB3" "n disponible" },
    { "Egg Island v%s is available (you have v%s). Download and install it now? Your settings and save states are kept.", "Egg Island v%s est\xC3\xA1" " disponible (tienes la v%s). \xC2\xBF" "Descargarla e instalarla ahora? Se conservan tus ajustes, estados y partidas guardadas." },
    { "Download and install", "Descargar e instalar" },
    { "Not now", "Ahora no" },
    { "Couldn't reach GitHub. Check the internet connection.", "No se pudo conectar con GitHub. Revisa la conexi\xC3\xB3" "n a internet." },
    { "The download failed.", "La descarga fall\xC3\xB3" "." },
    { "Can't replace the program's files (no write access, or a file is in use).", "No se pueden reemplazar los archivos del programa (sin permiso de escritura o un archivo est\xC3\xA1" " en uso)." },
    { "Save files", "Partidas guardadas" },
    { "autosave", "autoguardado" },
    { "autosave after each stage", "autoguardado tras cada nivel" },
    { "Three save files in the launcher, saved by themselves after every stage. After a game over you get back the items and lives you had when you reached the island (at least 3 lives). Save states don't change.", "Tres partidas en el launcher, que se guardan solas tras cada nivel. Tras un game over recuperas los objetos y las vidas que ten\xC3\xAD" "as al llegar a la isla (como m\xC3\xADnimo 3 vidas). Los estados guardados no cambian." },
    { "Island %d \xC2\xB7 %s", "Isla %d \xC2\xB7 %s" },
    { "%d lives \xC2\xB7 %s", "%d vidas \xC2\xB7 %s" },
    { "New game", "Partida nueva" },
    { "Empty file %d", "Archivo %d vac\xC3\xADo" },
    { "Can't be loaded", "No se puede cargar" },
    { "From another version of Egg Island", "De otra versi\xC3\xB3n de Egg Island" },
    { "Undo", "Deshacer" },
    { "Delete", "Borrar" },
    { "Sure?", "\xC2\xBFSeguro?" },
    { "Put back the save before the last one.", "Recupera el guardado anterior al \xC3\xBAltimo." },
    { "Deletes this save file and its backup.", "Borra esta partida y su copia." },
    { "Played %u h %02u min", "Jugado: %u h %02u min" },
    { "Played %u h %02u min \xC2\xB7 experimental options", "Jugado: %u h %02u min \xC2\xB7 opciones experimentales" },
    { "File %d \xC2\xB7 autosave on", "Partida %d \xC2\xB7 autoguardado activo" },
    { "This game has no save file", "Esta partida no tiene archivo" },
    { "File %d saved", "Partida %d guardada" },
    { "Couldn't save file %d", "No se pudo guardar la partida %d" },
    { "Items and lives from the start of the island", "Objetos y vidas del inicio de la isla" },
    { "Fern", "Helechos" },
    { "Lake", "Lago" },
    { "Desert", "Desierto" },
    { "Ice", "Hielo" },
    { "Cave", "Cueva" },
    { "Cloud", "Nubes" },
    { "Volcano", "Volc\xC3\xA1n" },
    { "Dinosaur", "Dinosaurio" },
};
static const char *T(const char *s) {
    if (!cur_lang || !s) return s;
    for (size_t i = 0; i < sizeof tr_es / sizeof tr_es[0]; i++) if (!strcmp(tr_es[i][0], s)) return tr_es[i][1];
    for (size_t i = 0; i < sizeof tr_es2 / sizeof tr_es2[0]; i++) if (!strcmp(tr_es2[i][0], s)) return tr_es2[i][1];
    return s;
}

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
    s = T(s);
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
    s = T(s);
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
    s = T(s);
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

/* an open drop-down list takes the mouse from the widgets under it */
static int lang_open, in_popup, dlg_open;
static Box lang_list;
static W widget(Box b) {
    W w = { ui.count++, 0, 0, 0 };
    w.hot = in.mx >= b.x && in.mx < b.x + b.w && in.my >= b.y && in.my < b.y + b.h;
    if (lang_open && !in_popup && in.mx >= lang_list.x && in.mx < lang_list.x + lang_list.w &&
        in.my >= lang_list.y && in.my < lang_list.y + lang_list.h) w.hot = 0;
    if (dlg_open && !in_popup) { w.hot = 0; w.focus = 0; return w; }   /* the update dialog is modal */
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
enum { IC_NONE, IC_PLAY, IC_REFRESH, IC_FOLDER, IC_SAVE, IC_EXIT, IC_SWAP };

/* soft shadow: a few slightly larger translucent copies, moved down by dy */
static void shadow_rr(Box b, float r, float dy, int layers, uint32_t c) {
    for (int i = layers; i >= 1; i--) {
        Box s = { b.x - i, b.y + dy - i + 1, b.w + 2 * i, b.h + 2 * i - 1 };
        fill_rr(s, r + i, c, c);
    }
}
static void face(Box b, int style, int hot, float r) {
    if (style == ST_GLOSS) {                         /* amber Play button */
        shadow_rr(b, r, 4, 4, 0x14D97706);
        fill_rr(b, r, hot ? 0xFFFFDB6Bu : 0xFFFFD24Du, hot ? 0xFFF8B12Au : 0xFFF5A60Au);
        stroke_rr(b, r, 1, 0xFFD98200);
        hline(b.x + r, b.y + 1, b.w - 2 * r, 0x99FFFFFF);
    } else if (style == ST_OFF) {
        fill_rr(b, r, 0xB3F1F5F9, 0xB3E2E8F0);
        stroke_rr(b, r, 1, C_LINE);
    } else {                                         /* white glass button */
        shadow_rr(b, r, 1, 1, 0x0A0F172A);
        fill_rr(b, r, hot ? 0xFFFFFFFF : 0xF0FFFFFF, hot ? 0xFFFFFFFF : 0xF0FFFFFF);
        stroke_rr(b, r, 1, hot ? 0x330F172A : C_LINE);
    }
}

static void play_icon(float x, float cy, float size, uint32_t c) {
    SDL_FPoint p[3] = { { px_x(x), px_y(cy - size / 2) }, { px_x(x + size * 0.85f), px_y(cy) },
                        { px_x(x), px_y(cy + size / 2) } };
    poly(p, 3, 0, 1, c, c);
}

/* 16x16 line icons for buttons scaled by k, left edge x, centred on cy */
static void btn_icon(int icon, float x, float cy, float k, uint32_t c) {
    float t = 1.6f;
#define L(a, b, a2, b2) line(x + (a) * k, cy + (b) * k, x + (a2) * k, cy + (b2) * k, t, c)
    if (icon == IC_REFRESH) {                        /* circular arrow */
        float r = 6, a0 = 0.7f, a1 = 2 * (float)M_PI - 0.2f;
        for (int i = 0; i < 12; i++) {
            float a = a0 + (a1 - a0) * i / 12, b = a0 + (a1 - a0) * (i + 1) / 12;
            L(8 + r * cosf(a), -r * sinf(a), 8 + r * cosf(b), -r * sinf(b));
        }
        float ex = 8 + r * cosf(a0), ey = -r * sinf(a0);
        L(ex, ey, ex - 4, ey - 0.5f); L(ex, ey, ex + 0.5f, ey - 4);
    } else if (icon == IC_SWAP) {                    /* two arrows, right above left */
        L(2, -3.5f, 14, -3.5f); L(11, -6.5f, 14, -3.5f); L(14, -3.5f, 11, -0.5f);
        L(14, 3.5f, 2, 3.5f); L(5, 0.5f, 2, 3.5f); L(2, 3.5f, 5, 6.5f);
    } else if (icon == IC_FOLDER) {
        L(1, -5, 6, -5); L(6, -5, 8, -3); L(8, -3, 15, -3); L(15, -3, 15, 6); L(15, 6, 1, 6); L(1, 6, 1, -5);
    } else if (icon == IC_SAVE) {                    /* floppy disk */
        L(1, -7, 11, -7); L(11, -7, 15, -3); L(15, -3, 15, 7); L(15, 7, 1, 7); L(1, 7, 1, -7);
        L(4.5f, 7, 4.5f, 1); L(4.5f, 1, 11.5f, 1); L(11.5f, 1, 11.5f, 7);
        L(4.5f, -7, 4.5f, -3.5f); L(4.5f, -3.5f, 10, -3.5f);
    } else if (icon == IC_EXIT) {                    /* door with an arrow out */
        L(7, -7, 2, -7); L(2, -7, 2, 7); L(2, 7, 7, 7);
        L(6, 0, 15, 0); L(11.5f, -3.5f, 15, 0); L(15, 0, 11.5f, 3.5f);
    }
#undef L
}

static int button(Box b, int style, const char *lbl, float size, int bold, const char *sub, int icon) {
    W w = { -1, 0, 0, 0 };
    if (style != ST_OFF) w = widget(b);
    float r = b.h < 30 ? 6 : 9;
    face(b, style, w.hot, r);
    uint32_t tc = style == ST_GLOSS ? 0xFF291A03 : style == ST_OFF ? C_OFFTXT : style == ST_DANGER ? C_RED : C_INK;
    float ss = size * 0.82f;                         /* size of the second line */
    float h1 = text_h(size, bold), h2 = sub ? text_h(ss, 0) - 3 : 0, y = b.y + (b.h - h1 - h2) / 2;
    float cx = b.x + b.w / 2;
    if (icon != IC_NONE) {
        float k = size * 1.05f / 16, tw = text_w(size, bold, lbl);
        float iw = icon == IC_PLAY ? size * 0.75f : 16 * k, gap = lbl[0] ? size * 0.5f : 0, x0 = cx - (iw + gap + tw) / 2;
        if (icon == IC_PLAY) play_icon(x0, y + h1 / 2, size * 0.85f, tc);
        else btn_icon(icon, x0, y + h1 / 2, k, tc);
        text(x0 + iw + gap, y, size, bold, tc, lbl);
    } else text(cx - text_w(size, bold, lbl) / 2, y, size, bold, tc, lbl);
    if (sub) text(cx - text_w(ss, 0, sub) / 2, y + h1 - 3, ss, 0, style == ST_OFF ? C_OFFTXT : C_MUTED, sub);
    if (w.focus) focus_ring(b, r);
    return w.hit;
}

/* 40x22 switch */
static void switch_face(float x, float cy, int on, int enabled) {
    Box s = { x, cy - 11, 40, 22 };
    uint32_t c = on ? 0xFF16A34A : 0xFFCBD5E1;
    if (!enabled) c = on ? 0x8016A34A : 0x99CBD5E1;
    fill_rr(s, 11, c, c);
    float kx = on ? x + 40 - 11 : x + 11;
    circle(kx, cy + 1, 8.5f, 0x380F172A);
    circle(kx, cy, 8, 0xFFFFFFFF);
}

static void tab_icon(int i, float x, float cy, uint32_t c);
static float CX, CW;                 /* content column of the right panel */
#define ROW 36                       /* height of a settings row */

static void section(float *y, const char *title) {
    *y += 10;
    label(CX, *y + 8, 12, 2, C_HEAD, title, 0);
    *y += 20;
}
/* the mockup's sections are flat lists; these mark a section's rows */
static void card_begin(float *y, const char *title) { section(y, title); }
static void card_end(float *y) { (void)y; }

/* grey pill badge (384x240, F8, 47%); returns its width */
static float pill_badge(float x, float cy, const char *t) {
    float w = text_w(10.5f, 2, t) + 12;
    Box b = { x, cy - 9, w, 18 };
    fill_rr(b, 5, 0xFFE2E8F0, 0xFFE2E8F0);
    stroke_rr(b, 5, 1, 0x0F0F172A);
    label(x + w / 2, cy, 10.5f, 2, 0xFF475569, t, 1);
    return w;
}
/* a word with a digit and no space (F8, 384x240) is shown as a pill */
static int is_pill_token(const char *t) {
    if (!t[0] || strchr(t, ' ')) return 0;
    for (; *t; t++) if (*t >= '0' && *t <= '9') return 1;
    return 0;
}
static void info_icon(float x, float cy, uint32_t c) {
    Box o = { x, cy - 7, 14, 14 };
    stroke_rr(o, 7, 1.5f, c);
    circle(x + 7, cy - 3, 0.9f, c);
    line(x + 7, cy - 0.5f, x + 7, cy + 3.5f, 1.6f, c);
}
/* hint after a row's label: parts split by " · "; pill words become badges, the other parts stay muted text
 * (joined by " · " again); returns the end x */
static float hint_text(float x, float cy, const char *hint) {
    char tok[128], run[256] = "";
    const float gap = 6;
    for (;;) {
        const char *e = strstr(hint, "\xC2\xB7");
        size_t n = e ? (size_t)(e - hint) : strlen(hint);
        while (n && *hint == ' ') { hint++; n--; }
        while (n && hint[n - 1] == ' ') n--;
        if (n >= sizeof tok) n = sizeof tok - 1;
        memcpy(tok, hint, n); tok[n] = 0;
        if (is_pill_token(tok)) {
            if (run[0]) { label(x, cy, 11.5f, 0, C_MUTED, run, 0); x += text_w(11.5f, 0, run) + gap; run[0] = 0; }
            x += pill_badge(x, cy, tok) + gap;
        } else if (n) {
            if (run[0]) strncat(run, " \xC2\xB7 ", sizeof run - strlen(run) - 1);
            strncat(run, tok, sizeof run - strlen(run) - 1);
        }
        if (!e) break;
        hint = e + 2;
    }
    if (run[0]) { label(x, cy, 11.5f, 0, C_MUTED, run, 0); x += text_w(11.5f, 0, run) + gap; }
    return x;
}
static float row_label(float y, const char *lbl, const char *hint, uint32_t c) {
    label(CX, y + ROW / 2, 13, 2, c, lbl, 0);
    float x = CX + text_w(13, 2, lbl) + 7;
    return hint ? hint_text(x, y + ROW / 2 + 1, T(hint)) : x;
}
/* Tooltips: the explanation of a row is behind an (i) after its hint. tip() names the text for the next row;
 * the row shows it while the mouse is over it or it has the focus, and menu_draw paints it last, on top. */
static const char *next_tip, *tip_text;
static Box tip_anchor;
static void tip(const char *t) { next_tip = t; }
static int mouse_in(Box b) { return in.mx >= b.x && in.mx < b.x + b.w && in.my >= b.y && in.my < b.y + b.h; }
/* the (i) at x on a row's centre line; arms the tooltip when the row is hovered or focused */
static void row_tip(float x, Box row, int focus) {
    const char *t = next_tip;
    next_tip = NULL;
    if (!t) return;
    float cy = row.y + ROW / 2 + 1;
    Box icon = { x, cy - 7, 14, 14 };
    int on = mouse_in(icon);
    (void)row; (void)focus;
    info_icon(x, cy, on ? C_BLUE : 0xFF64748B);
    if (on) { tip_text = t; tip_anchor = icon; }
}
static void draw_tip(void) {
    if (!tip_text) return;
    const float tw = 260, pad = 10, lh = 17;
    float h = paragraph(-1000, -1000, tw, 11.5f, 0x00FFFFFF, tip_text, lh) + 2 * pad - (lh - text_h(11.5f, 0));
    float bw = tw + 2 * pad, x = tip_anchor.x + tip_anchor.w / 2 - bw / 2, y = tip_anchor.y + tip_anchor.h + 8;
    if (y + h > DH - 8) y = tip_anchor.y - 8 - h;     /* no room below: above the (i) */
    if (x + bw > DW - 8) x = DW - 8 - bw;
    if (x < 8) x = 8;
    Box b = { x, y, bw, h };
    shadow_rr(b, 8, 3, 3, 0x140F172A);
    fill_rr(b, 8, 0xF21E293B, 0xF21E293B);
    paragraph(x + pad, y + pad, tw, 11.5f, 0xFFFFFFFF, tip_text, lh);
    tip_text = NULL;
}

static int toggle_row(float *y, const char *lbl, const char *hint, int *val, int enabled, int sep) {
    Box row = { CX - 6, *y, CW + 12, ROW };
    int changed = 0;
    W w = { -1, 0, 0, 0 };
    if (enabled) w = widget(row);
    if (w.hot) fill_rr(row, 6, 0x0A0F172A, 0x0A0F172A);
    float hx = row_label(*y, lbl, hint, C_INK);
    row_tip(hx, row, w.focus);
    switch_face(CX + CW - 40, *y + ROW / 2, *val, enabled);
    if (w.hit) { *val = !*val; changed = 1; }
    if (w.focus) focus_ring(row, 6);
    if (sep) hline(CX, *y + ROW - 1, CW, C_SEP);
    *y += ROW;
    return changed;
}
/* segmented control, right-aligned; returns the clicked index or -1 */
static int segmented(float right, float cy, const char *const *lbl, int n, int sel) {
    float w[9], total = 0;
    for (int i = 0; i < n; i++) { w[i] = text_w(12, 2, lbl[i]) + 20; total += w[i]; }
    Box box = { right - total, cy - 13, total, 26 };
    fill_rr(box, 7, 0xEBFFFFFF, 0xEBFFFFFF);
    float x = box.x;
    int res = -1;
    for (int i = 0; i < n; i++) {
        Box s = { x, box.y, w[i], box.h };
        W ww = widget(s);
        float rr[4] = { i == 0 ? 7.f : 0.f, i == n - 1 ? 7.f : 0.f, i == n - 1 ? 7.f : 0.f, i == 0 ? 7.f : 0.f };
        if (i == sel) fill_rr4(s, rr, C_BLUE, C_BLUE);
        else if (ww.hot) fill_rr4(s, rr, 0xFFF1F5F9, 0xFFF1F5F9);
        if (i) fill_px(px_x(x), px_y(box.y), S < 1 ? 1 : S, box.h * S, 0x140F172A, 0x140F172A);
        label(x + w[i] / 2, cy, 12, 2, i == sel ? 0xFFFFFFFF : C_BODY, lbl[i], 1);
        if (ww.focus) focus_ring(s, 4);
        if (ww.hit && i != sel) res = i;
        x += w[i];
    }
    stroke_rr(box, 7, 1, C_LINE);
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
    Box track = { x, cy - 2, w, 4 }, done = { x, cy - 2, w * v / 100, 4 };
    fill_rr(track, 2, 0xFFCBD5E1, 0xFFCBD5E1);
    if (v) fill_rr(done, 2, C_BLUE, C_BLUE);
    float kx = x + w * v / 100;
    circle(kx, cy + 1, 8, 0x380F172A);
    circle(kx, cy, 7, C_BLUE);                      /* white thumb with a blue ring */
    circle(kx, cy, 5, 0xFFFFFFFF);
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

typedef struct { SDL_Texture *tex; int w, h; } Pic;
enum { PIC_BG, PIC_EGG, PIC_WORD, NPIC };
static Pic pics[NPIC];
static SDL_Renderer *pics_ren;                       /* the renderer the textures belong to */

#ifdef EGG_IMAGES
extern const unsigned char egg_img_bg[], egg_img_bg_end[], egg_img_egg[], egg_img_egg_end[],
                           egg_img_word[], egg_img_word_end[];
static void load_pic(Pic *p, const unsigned char *a, const unsigned char *b) {
    int w, h, n;
    unsigned char *px = stbi_load_from_memory(a, (int)(b - a), &w, &h, &n, 4);
    if (!px) return;
    p->tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    if (p->tex) {
        SDL_UpdateTexture(p->tex, NULL, px, w * 4);
        SDL_SetTextureBlendMode(p->tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(p->tex, SDL_ScaleModeLinear);
        p->w = w; p->h = h;
    }
    stbi_image_free(px);
}
#endif
static void free_pics(void) {
    for (int i = 0; i < NPIC; i++) { if (pics[i].tex) SDL_DestroyTexture(pics[i].tex); pics[i].tex = NULL; }
    pics_ren = NULL;
}
static void load_pics(void) {
    if (pics_ren == ren) return;
    free_pics();
    pics_ren = ren;
#ifdef EGG_IMAGES
    load_pic(&pics[PIC_BG], egg_img_bg, egg_img_bg_end);
    load_pic(&pics[PIC_EGG], egg_img_egg, egg_img_egg_end);
    load_pic(&pics[PIC_WORD], egg_img_word, egg_img_word_end);
#endif
}
void menu_window_icon(SDL_Window *win) {
#ifdef EGG_IMAGES
    int w, h, n;
    unsigned char *px = stbi_load_from_memory(egg_img_egg, (int)(egg_img_egg_end - egg_img_egg), &w, &h, &n, 4);
    if (!px) return;
    SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_ABGR8888);
    if (sf) { SDL_SetWindowIcon(win, sf); SDL_FreeSurface(sf); }
    stbi_image_free(px);
#else
    (void)win;
#endif
}
/* a picture fitted into b (design units), keeping its proportions, centred; returns the drawn width */
static float picture(int i, Box b) {
    Pic *p = &pics[i];
    if (!p->tex) return 0;
    float k = b.w / p->w < b.h / p->h ? b.w / p->w : b.h / p->h, w = p->w * k, h = p->h * k;
    SDL_FRect d = { px_x(b.x + (b.w - w) / 2), px_y(b.y + (b.h - h) / 2), w * S, h * S };
    SDL_RenderCopyF(ren, p->tex, NULL, &d);
    return w;
}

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
    if (pics[PIC_BG].tex) {                          /* the painted beach, covering the window (cropped, not stretched) */
        Pic *p = &pics[PIC_BG];
        float k = W / p->w > H / p->h ? W / p->w : H / p->h;
        SDL_FRect d = { (W - p->w * k) / 2, (H - p->h * k) / 2, p->w * k, p->h * k };
        SDL_RenderCopyF(ren, p->tex, NULL, &d);
        return;
    }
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
    for (int i = 6; i >= 1; i--) {                   /* soft blue shadow */
        Box sh = { b.x - i, b.y + 5 + i, b.w + 2 * i, b.h };
        fill_rr(sh, 16 + i, 0x070E4876, 0x070E4876);
    }
    if (over_game) fill_rr(b, 16, 0xF5F8FAFC, 0xF0F8FAFC);
    else fill_rr(b, 16, 0xD1FFFFFF, 0xD1FFFFFF);
    stroke_rr(b, 16, 1, 0xEBFFFFFF);
}

static void check_icon(float cx, float cy, uint32_t c) {      /* filled circle, white tick */
    circle(cx, cy, 8.5f, c);
    line(cx - 4, cy + 0.5f, cx - 1.2f, cy + 3.3f, 2, 0xFFFFFFFF);
    line(cx - 1.2f, cy + 3.3f, cx + 4, cy - 2.5f, 2, 0xFFFFFFFF);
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
    } else if (i == 3) {                             /* wrench */
        Box ring = { x + 7, cy - 8, 9, 9 };
        stroke_rr(ring, 4.5f, 1.8f, c);
        line(x + 8.5f, cy - 0.5f, x + 2, cy + 7, 2.6f, c);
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

#define TRI_URL "https://github.com/DavLink/egg-island-tri/releases"   /* the Adventure Island 3 port */
static const Box LEFT = { 14, 70, 250, 556 }, RIGHT = { 278, 70, 668, 556 };

/* ---- language drop-down ------------------------------------------------------------------------------- */

static const char *const lang_code[2] = { "EN", "ES" };
static const char *const lang_name[2] = { "English", "Espa\xC3\xB1ol" };
static Box lang_btn;

/* 22x15 flag at (x, y): 0 the United Kingdom, 1 Spain */
static void flag(int l, float x, float y) {
    Box f = { x, y, 22, 15 };
    if (l == 1) {
        Box mid = { x, y + 3.75f, 22, 7.5f };
        fill_rr(f, 2, 0xFFC60B1E, 0xFFC60B1E);
        fill_rr(mid, 0, 0xFFFFC400, 0xFFFFC400);
    } else {
        fill_rr(f, 2, 0xFF012169, 0xFF012169);
        line(x + 1, y + 1, x + 21, y + 14, 3, 0xFFFFFFFF);
        line(x + 21, y + 1, x + 1, y + 14, 3, 0xFFFFFFFF);
        line(x + 1, y + 1, x + 21, y + 14, 1, 0xFFC8102E);
        line(x + 21, y + 1, x + 1, y + 14, 1, 0xFFC8102E);
        Box h = { x, y + 5, 22, 5 }, v = { x + 8.5f, y, 5, 15 }, h2 = { x, y + 6, 22, 3 }, v2 = { x + 9.5f, y, 3, 15 };
        fill_rr(h, 0, 0xFFFFFFFF, 0xFFFFFFFF); fill_rr(v, 0, 0xFFFFFFFF, 0xFFFFFFFF);
        fill_rr(h2, 0, 0xFFC8102E, 0xFFC8102E); fill_rr(v2, 0, 0xFFC8102E, 0xFFC8102E);
    }
    stroke_rr(f, 2, 1, 0x260F172A);
}
static void caret(float cx, float cy, uint32_t c) {
    SDL_FPoint p[3] = { { px_x(cx - 4), px_y(cy - 2) }, { px_x(cx + 4), px_y(cy - 2) }, { px_x(cx), px_y(cy + 3) } };
    poly(p, 3, 0, 1, c, c);
}
/* the closed drop-down: flag, code and a caret; right-aligned at right */
static void lang_dropdown(float right, int lang) {
    Box b = { right - 76, 14, 76, 28 };
    lang_btn = b;
    W w = widget(b);
    face(b, ST_PLAIN, w.hot || lang_open, 6);
    flag(lang, b.x + 9, b.y + 6.5f);
    label(b.x + 38, b.y + 14, 12, 2, C_INK, lang_code[lang], 0);
    caret(b.x + b.w - 13, b.y + 14, C_BODY);
    if (w.focus) focus_ring(b, 6);
    if (w.hit) lang_open = !lang_open;
}
/* the open list, drawn on top of everything; returns 1 if the language changed */
static int lang_popup(int *lang) {
    if (!lang_open) return 0;
    int changed = 0;
    Box l = { lang_btn.x + lang_btn.w - 150, lang_btn.y + lang_btn.h + 4, 150, 2 * 32 + 8 };
    lang_list = l;
    in_popup = 1;
    shadow_rr(l, 9, 4, 4, 0x120F172A);
    fill_rr(l, 9, 0xFFFFFFFF, 0xFFFFFFFF);
    stroke_rr(l, 9, 1, C_LINE);
    for (int i = 0; i < 2; i++) {
        Box r = { l.x + 4, l.y + 4 + i * 32, l.w - 8, 32 };
        W w = widget(r);
        if (i == *lang) fill_rr(r, 6, 0x1A1F78C1, 0x1A1F78C1);
        else if (w.hot) fill_rr(r, 6, 0xFFF1F5F9, 0xFFF1F5F9);
        flag(i, r.x + 10, r.y + 8.5f);
        label(r.x + 42, r.y + 16, 12.5f, i == *lang ? 2 : 0, C_INK, lang_name[i], 0);
        if (w.focus) focus_ring(r, 6);
        if (w.hit) { if (*lang != i) { *lang = i; changed = 1; } lang_open = 0; }
    }
    in_popup = 0;
    /* a click anywhere else closes it */
    if (in.pressed && !(in.mx >= l.x && in.mx < l.x + l.w && in.my >= l.y && in.my < l.y + l.h) &&
        !(in.mx >= lang_btn.x && in.mx < lang_btn.x + lang_btn.w && in.my >= lang_btn.y && in.my < lang_btn.y + lang_btn.h))
        lang_open = 0;
    return changed;
}

/* ---- updates ------------------------------------------------------------------------------------------ */

static UpdateState last_up = UP_IDLE;

/* the header's update button, right-aligned at right; its label follows the updater's state */
static MenuAction update_button(float right) {
    UpdateState st = update_state();
    if (st == UP_AVAILABLE && last_up != UP_AVAILABLE) dlg_open = 1;   /* found one: ask */
    last_up = st;
    char lbl[64];
    int style = ST_PLAIN, icon = IC_REFRESH;
    switch (st) {
    case UP_CHECKING: snprintf(lbl, sizeof lbl, "%s", T("Searching\xE2\x80\xA6")); style = ST_OFF; break;
    case UP_AVAILABLE: snprintf(lbl, sizeof lbl, T("Update to v%s"), update_version()); style = ST_GLOSS; icon = IC_SAVE; break;
    case UP_DOWNLOADING: snprintf(lbl, sizeof lbl, T("Downloading v%s\xE2\x80\xA6"), update_version()); style = ST_OFF; break;
    case UP_LATEST: snprintf(lbl, sizeof lbl, "%s", T("Up to date")); break;
    case UP_READY: snprintf(lbl, sizeof lbl, "%s", T("Restart to update")); style = ST_GLOSS; break;
    case UP_FAILED: snprintf(lbl, sizeof lbl, "%s", T("Update failed")); break;
    case UP_DEV: snprintf(lbl, sizeof lbl, "%s", T("Dev build")); break;
    default: snprintf(lbl, sizeof lbl, "%s", T("Search updates")); break;
    }
    float w = text_w(12.5f, 2, lbl) + 44;
    Box b = { right - w, 14, w, 28 };
    int hit = button(b, style, lbl, 12.5f, 2, NULL, icon);
    if (st == UP_FAILED || st == UP_DEV) {           /* why, in a tooltip over the button */
        if (mouse_in(b)) { tip_text = st == UP_DEV ? "Updates are for release builds." : update_error(); tip_anchor = b; }
    }
    if (!hit) return MA_NONE;
    if (st == UP_AVAILABLE) { dlg_open = 1; return MA_NONE; }
    if (st == UP_READY) return MA_RESTART;
    return MA_SEARCH_UPDATES;
}

/* "update available" dialog, modal, drawn on top of everything */
static MenuAction update_dialog(const char *cur) {
    if (!dlg_open) return MA_NONE;
    if (update_state() != UP_AVAILABLE) { dlg_open = 0; return MA_NONE; }
    MenuAction act = MA_NONE;
    char msg[400];
    snprintf(msg, sizeof msg, T("Egg Island v%s is available (you have v%s). Download and install it now? Your settings "
                                "and save states are kept."), update_version(), cur);
    fill_px(0, 0, (float)SW, (float)SH, 0x660F172A, 0x660F172A);
    const float w = 420, pad = 22;
    float th = paragraph(-2000, -2000, w - 2 * pad, 13, 0x00FFFFFF, msg, 20);
    float h = pad + 26 + 10 + th + 18 + 36 + pad;
    Box d = { DW / 2 - w / 2, DH / 2 - h / 2, w, h };
    shadow_rr(d, 16, 8, 6, 0x140F172A);
    fill_rr(d, 16, 0xFFFFFFFF, 0xFFFFFFFF);
    stroke_rr(d, 16, 1, 0xEBFFFFFF);
    float y = d.y + pad;
    label(d.x + pad, y + 13, 16, 1, C_INK, "Update available", 0);
    y += 36;
    y += paragraph(d.x + pad, y, w - 2 * pad, 13, C_BODY, msg, 20) + 18;
    in_popup = 1;
    float bw1 = text_w(13, 1, "Download and install") + 34, bw2 = text_w(13, 2, "Not now") + 30;
    Box yes = { d.x + w - pad - bw1, y, bw1, 36 }, no = { yes.x - 10 - bw2, y, bw2, 36 };
    if (button(no, ST_PLAIN, "Not now", 13, 2, NULL, IC_NONE)) dlg_open = 0;
    if (button(yes, ST_GLOSS, "Download and install", 13, 1, NULL, IC_NONE)) { dlg_open = 0; act = MA_INSTALL_UPDATE; }
    in_popup = 0;
    return act;
}

static MenuAction header(MenuModel *m) {
    MenuAction act = MA_NONE;
    if (over_game) fill_px(0, px_y(0), (float)SW, 56 * S, 0xF5F4F8FC, 0xE6EAF2F9);
    else fill_px(0, px_y(0), (float)SW, 56 * S, 0xC7FFFFFF, 0xC7FFFFFF);
    fill_px(0, px_y(56) - 1, (float)SW, 1, 0x1A0F172A, 0x1A0F172A);
    float vx;
    if (pics[PIC_EGG].tex && pics[PIC_WORD].tex) {
        Box e = { 16, 15, 32, 26 }, t = { 60, 16, 200, 24 };
        picture(PIC_EGG, e);
        t.w = 24.0f * pics[PIC_WORD].w / pics[PIC_WORD].h;
        vx = t.x + picture(PIC_WORD, t) + 9;
    } else {
        egg(36, 28, 17, 14);
        label(62, 28, 19, 1, C_INK, "Egg Island", 0);
        vx = 62 + text_w(19, 1, "Egg Island") + 9;
    }
    char ver[40];                                    /* version badge: v1.0.4, or dev */
    snprintf(ver, sizeof ver, strcmp(m->version, "dev") ? "v%s" : "%s", m->version);
    float vw = text_w(10.5f, 2, ver) + 14;
    Box pill = { vx, 19, vw, 18 };
    fill_rr(pill, 9, 0xFFDBEAFE, 0xFFDBEAFE);
    stroke_rr(pill, 9, 1, 0x403B82F6);
    label(vx + vw / 2, 28, 10.5f, 2, 0xFF1E40AF, ver, 1);
    float right = 946;
    if (m->paused) {
        label(right, 28, 12, 0, C_BODY, "Changes apply immediately", 2);
        right -= text_w(12, 0, "Changes apply immediately") + 12;
    } else {
        float w = text_w(12.5f, 2, "Reset settings") + 44;
        Box b = { right - w, 14, w, 28 };
        if (button(b, ST_PLAIN, "Reset settings", 12.5f, 2, NULL, IC_REFRESH)) act = MA_RESET_SETTINGS;
        right -= w + 8;
    }
    lang_dropdown(right, m->set->lang);
    if (!m->paused) {
        MenuAction u = update_button(right - 76 - 8);
        if (u) act = u;
    }
    return act;
}

/* ---- save files ---------------------------------------------------------------------------------------- */

static const char *const island_names[8] = { "Fern", "Lake", "Desert", "Ice", "Cave", "Cloud", "Volcano", "Dinosaur" };
static SDL_Texture *thumb_tex[MENU_FILES];
static unsigned thumb_gen[MENU_FILES];
static SDL_Renderer *thumb_ren;                      /* the renderer the pictures belong to */
static int file_menu = -1, file_confirm;             /* the file whose options are open; 1 undo / 2 delete: click again */
static char file_tip[160];

static void free_thumbs(void) {
    for (int i = 0; i < MENU_FILES; i++) { if (thumb_tex[i]) SDL_DestroyTexture(thumb_tex[i]); thumb_tex[i] = NULL; }
    thumb_ren = NULL;
}
static SDL_Texture *file_thumb(int i, const FileCard *f) {
    if (thumb_ren != ren) free_thumbs();
    thumb_ren = ren;
    if (!f->thumb) return NULL;
    if (!thumb_tex[i]) {
        thumb_tex[i] = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STATIC, 64, 60);
        if (!thumb_tex[i]) return NULL;
        SDL_SetTextureScaleMode(thumb_tex[i], SDL_ScaleModeLinear);
        thumb_gen[i] = 0;
    }
    if (thumb_gen[i] != f->gen) { SDL_UpdateTexture(thumb_tex[i], NULL, f->thumb, 64 * 4); thumb_gen[i] = f->gen; }
    return thumb_tex[i];
}

/* One save file: a click plays it (an empty one starts a new game); "..." opens Undo and Delete, which ask for a
 * second click. */
static MenuAction file_card(MenuModel *m, int i, Box b) {
    const FileCard *f = &m->files[i];
    MenuAction act = MA_NONE;
    char l1[96], l2[96], buf[96];
    int open = file_menu == i && f->state != 0 && m->rom_ok;
    int usable = m->rom_ok && f->state != 2;
    Box opt = { b.x + b.w - 30, b.y + (b.h - 24) / 2, 24, 24 };
    int has_opt = m->rom_ok && f->state != 0 && !open, over_opt = has_opt && mouse_in(opt);
    W w = { -1, 0, 0, 0 };
    if (usable && !open) w = widget(b);
    face(b, usable || open ? ST_PLAIN : ST_OFF, w.hot && !over_opt, 9);
    if (m->last_file == i + 1 && f->state == 1) stroke_rr(b, 9, 2, C_BLUE);

    float th = b.h - 10, tw = th * 64 / 60;          /* the island map when it was saved */
    Box t = { b.x + 5, b.y + 5, tw, th };
    SDL_Texture *tx = f->state == 1 ? file_thumb(i, f) : NULL;
    if (tx) {
        SDL_FRect d = { px_x(t.x), px_y(t.y), t.w * S, t.h * S };
        SDL_RenderCopyF(ren, tx, NULL, &d);
        stroke_rr(t, 2, 1, 0x330F172A);
    } else {
        fill_rr(t, 5, 0xFFF1F5F9, 0xFFE2E8F0);
        stroke_rr(t, 5, 1, C_LINE);
        label(t.x + t.w / 2, t.y + t.h / 2, 17, 0, C_MUTED, f->state == 2 ? "!" : "+", 1);
    }
    char num[4];
    snprintf(num, sizeof num, "%d", i + 1);
    circle(b.x + 3, b.y + 3, 7.5f, m->last_file == i + 1 && f->state == 1 ? C_BLUE : C_INK);
    label(b.x + 3, b.y + 3, 9.5f, 1, 0xFFFFFFFF, num, 1);

    float x0 = t.x + t.w + 9;
    if (open) {                                      /* Undo / Delete / x */
        const char *ul = file_confirm == 1 ? "Sure?" : "Undo", *dl = file_confirm == 2 ? "Sure?" : "Delete";
        float avail = b.x + b.w - 6 - x0, size = 11;
        float uw = f->has_backup ? text_w(size, 2, ul) + 14 : 0, dw = text_w(size, 2, dl) + 14;
        if (uw + dw + 24 + 12 > avail) { size = 10; uw = f->has_backup ? text_w(size, 2, ul) + 12 : 0; dw = text_w(size, 2, dl) + 12; }
        float by = b.y + (b.h - 24) / 2, bx = x0;
        if (f->has_backup) {
            Box ub = { bx, by, uw, 24 };
            if (mouse_in(ub)) { tip_text = "Put back the save before the last one."; tip_anchor = ub; }
            if (button(ub, file_confirm == 1 ? ST_DANGER : ST_PLAIN, ul, size, 2, NULL, IC_NONE)) {
                if (file_confirm == 1) { *m->file_sel = i; act = MA_FILE_UNDO; file_menu = -1; }
                else file_confirm = 1;
            }
            bx += uw + 6;
        }
        Box db = { bx, by, dw, 24 };
        if (mouse_in(db)) { tip_text = "Deletes this save file and its backup."; tip_anchor = db; }
        if (button(db, ST_DANGER, dl, size, 2, NULL, IC_NONE)) {
            if (file_confirm == 2) { *m->file_sel = i; act = MA_FILE_DELETE; file_menu = -1; }
            else file_confirm = 2;
        }
        Box cb = { b.x + b.w - 6 - 24, by, 24, 24 };
        if (button(cb, ST_PLAIN, "\xC3\x97", 13, 1, NULL, IC_NONE)) file_menu = -1;
        return act;
    }

    float tw0 = (has_opt ? opt.x : b.x + b.w) - x0 - 6;
    if (f->state == 1) {
        int is = f->island >= 1 && f->island <= 8;
        snprintf(l1, sizeof l1, T("Island %d \xC2\xB7 %s"), f->island, is ? T(island_names[f->island - 1]) : "?");
        snprintf(l2, sizeof l2, T("%d lives \xC2\xB7 %s"), f->lives, f->when);
    } else if (f->state == 0) {
        snprintf(l1, sizeof l1, "%s", T("New game"));
        snprintf(l2, sizeof l2, T("Empty file %d"), i + 1);
    } else {
        snprintf(l1, sizeof l1, "%s", T("Can't be loaded"));
        snprintf(l2, sizeof l2, "%s", T("From another version of Egg Island"));
    }
    uint32_t ink = usable ? C_INK : C_OFFTXT;
    float bar = f->state == 1 ? 6 : 0;
    ellipsize(buf, sizeof buf, l1, 12.5f, 1, tw0);
    label(x0, b.y + (b.h - bar) * 0.32f + 1, 12.5f, 1, ink, buf, 0);
    ellipsize(buf, sizeof buf, l2, 10.5f, 0, tw0);
    label(x0, b.y + (b.h - bar) * 0.66f + 1, 10.5f, 0, usable ? C_MUTED : C_OFFTXT, buf, 0);
    if (f->state == 1) {                             /* how far: islands done plus this island's cleared nodes */
        float k = ((f->island - 1) + (f->nodes ? (float)f->cleared / f->nodes : 0)) / 8;
        if (k < 0) k = 0;
        if (k > 1) k = 1;
        Box track = { x0, b.y + b.h - 8, tw0, 3 }, done = { x0, b.y + b.h - 8, tw0 * k, 3 };
        fill_rr(track, 1.5f, 0xFFE2E8F0, 0xFFE2E8F0);
        if (done.w > 0.5f) fill_rr(done, 1.5f, C_GREEN, C_GREEN);
        if (w.hot && !over_opt) {
            snprintf(file_tip, sizeof file_tip, T(f->experimental ? "Played %u h %02u min \xC2\xB7 experimental options"
                                                                  : "Played %u h %02u min"),
                     f->play_minutes / 60, f->play_minutes % 60);
            tip_text = file_tip; tip_anchor = b;
        }
    }
    if (has_opt && button(opt, ST_PLAIN, "\xE2\x80\xA6", 12, 1, NULL, IC_NONE)) { file_menu = i; file_confirm = 0; }
    else if (w.hit && !over_opt) { *m->file_sel = i; act = MA_FILE_PLAY; }
    if (w.focus) focus_ring(b, 9);
    return act;
}

static MenuAction left_launcher(MenuModel *m) {
    MenuAction act = MA_NONE;
    float x = LEFT.x + 14, w = LEFT.w - 28, y = LEFT.y + 16;
    char buf[300], sub[64];
    Box show = { x, y, w, 132 };                     /* logo showcase */
    fill_rr(show, 13, 0x8FFFFFFF, 0x8FFFFFFF);
    stroke_rr(show, 13, 1, 0xCCFFFFFF);
    Box logo = { x + w / 2 - 46, y + 28, 92, 76 };
    if (!picture(PIC_EGG, logo)) egg(x + w / 2, y + 66, 38, 31);
    y += 142;

    Box card = { x, y, w, 50 };                      /* ROM */
    shadow_rr(card, 9, 1, 1, 0x0A0F172A);
    fill_rr(card, 9, 0xF0FFFFFF, 0xF0FFFFFF);
    stroke_rr(card, 9, 1, C_LINE);
    /* with a ROM, only a small icon button (tooltip "Change"), so "ROM verified" has room in every language */
    const char *bl = m->rom_ok ? "" : "Choose\xE2\x80\xA6";
    float bw = m->rom_ok ? 26 : text_w(11, 2, bl) + 30;
    Box cb = { card.x + card.w - bw - 9, card.y + 12, bw, m->rom_ok ? 26 : 24 };
    if (button(cb, ST_PLAIN, bl, 11, 2, NULL, IC_SWAP)) act = MA_CHOOSE_ROM;
    if (m->rom_ok && mouse_in(cb)) { tip_text = "Change"; tip_anchor = cb; }
    const char *title, *line2;
    if (m->rom_error) { warn_icon(card.x + 18, card.y + 25, C_RED); title = "Not the right file"; line2 = m->rom_error; }
    else if (m->rom_ok) { check_icon(card.x + 18, card.y + 25, C_GREEN); title = "ROM verified"; line2 = m->rom_path; }
    else { warn_icon(card.x + 18, card.y + 25, C_MUTED); title = "No ROM"; line2 = "or drop the .nes here"; }
    float tx = card.x + 34, tw = cb.x - tx - 6;
    title = T(title); line2 = T(line2);
    ellipsize(buf, sizeof buf, title, 12.5f, 1, tw);
    label(tx, card.y + 18, 12.5f, 1, C_INK, buf, 0);
    ellipsize(buf, sizeof buf, line2, 10.5f, 0, tw);
    label(tx, card.y + 34, 10.5f, 0, m->rom_error ? C_RED : C_MUTED, buf, 0);
    y += 60;

    int sess = m->rom_ok && m->has_session;          /* an interrupted game: resuming it is the main button */
    if (sess) {
        snprintf(sub, sizeof sub, T("Interrupted %s"), m->session_time);
        Box rs = { x, y, w, 52 };
        if (button(rs, ST_GLOSS, "Resume last session", 14, 1, sub, IC_PLAY)) act = MA_RESUME_SESSION;
        y += 62;
    }
    if (m->set->save_files && m->files) {           /* the save files take the place of Play Game */
        float ch = sess ? 42 : 48, gap = sess ? 6 : 8;
        label(x + 2, y + 7, 11.5f, 2, C_HEAD, "Save files", 0);
        label(x + w - 2, y + 7, 10.5f, 0, C_MUTED, "autosave", 2);
        y += 18;
        for (int i = 0; i < MENU_FILES; i++) {
            Box fb = { x, y, w, ch };
            MenuAction a = file_card(m, i, fb);
            if (a) act = a;
            y += ch + gap;
        }
        y += 2;
    } else {
        Box play = { x, y, w, sess ? 40 : 46 };
        if (button(play, !m->rom_ok ? ST_OFF : sess ? ST_PLAIN : ST_GLOSS, "Play Game", sess ? 13 : 16, 1, NULL, IC_PLAY))
            act = MA_PLAY;
        y += sess ? 50 : 56;
    }
    if (m->has_state) snprintf(sub, sizeof sub, T("Saved %s"), m->state_time);
    else snprintf(sub, sizeof sub, "%s", T("No save state yet"));
    Box cont = { x, y, w, m->set->save_files ? (sess ? 36 : 42) : 50 };
    if (button(cont, m->rom_ok && m->has_state ? ST_PLAIN : ST_OFF, "Continue from save state", 12.5f, 1, sub, IC_SAVE))
        act = MA_CONTINUE;

    Box ex = { x, LEFT.y + LEFT.h - 14 - 34, w, 34 };
    if (button(ex, ST_PLAIN, "Exit", 12.5f, 2, NULL, IC_EXIT)) act = MA_EXIT;
    return act;
}

static void key_display_name(SDL_Keycode k, char *out, int size);

static MenuAction left_pause(MenuModel *m) {
    MenuAction act = MA_NONE;
    float x = LEFT.x + 14, w = LEFT.w - 28, y = LEFT.y + 16;
    char sub[64];
    Box b1 = { x + 2, y + 4, 4, 14 }, b2 = { x + 9, y + 4, 4, 14 };   /* pause sign, title, hint below */
    fill_rr(b1, 1, C_BLUE, C_BLUE);
    fill_rr(b2, 1, C_BLUE, C_BLUE);
    label(x + 22, y + 11, 16, 1, C_INK, "Paused", 0);
    label(x + 22, y + 31, 11, 0, C_MUTED, "Esc to resume", 0);
    y += 50;
    Box res = { x, y, w, 46 };
    if (button(res, ST_GLOSS, "Resume", 16, 1, NULL, IC_PLAY)) act = MA_RESUME;
    y += 56;
    Box sv = { x, y, w, 50 };
    char kn[48];
    key_display_name(m->hotkeys[HK_SAVE], kn, sizeof kn);
    if (button(sv, ST_PLAIN, "Save state", 12.5f, 1, kn, IC_SAVE)) act = MA_SAVE_STATE;
    y += 60;
    key_display_name(m->hotkeys[HK_LOAD], kn, sizeof kn);
    if (m->has_state) snprintf(sub, sizeof sub, "%s \xC2\xB7 %s", kn, m->state_time);
    else snprintf(sub, sizeof sub, "%s", T("No save yet"));
    Box ld = { x, y, w, 50 };
    if (button(ld, m->has_state ? ST_PLAIN : ST_OFF, "Load state", 12.5f, 1, sub, IC_SAVE)) act = MA_LOAD_STATE;
    y += 60;
    Box rs = { x, y, w, 36 };
    if (button(rs, ST_PLAIN, "Reset game", 12.5f, 2, NULL, IC_REFRESH)) act = MA_RESET_GAME;
    if (m->set->save_files) {
        char t[96];
        y += 36 + 16;
        if (m->linked_file) snprintf(t, sizeof t, T("File %d \xC2\xB7 autosave on"), m->linked_file);
        else snprintf(t, sizeof t, "%s", T("This game has no save file"));
        circle(x + 6, y, 4, m->linked_file ? C_GREEN : 0xFF94A3B8);
        ellipsize(sub, sizeof sub, t, 11, 0, w - 16);
        label(x + 16, y, 11, 0, C_BODY, sub, 0);
    }

    Box ex = { x, LEFT.y + LEFT.h - 14 - 34, w, 34 };     /* ends the game: back to the launcher */
    if (button(ex, ST_PLAIN, "Exit game", 12.5f, 2, NULL, IC_EXIT)) act = MA_QUIT_TO_LAUNCHER;
    return act;
}

static void tabs(void) {
    static const char *names[5] = { "General", "Enhancements", "Controls", "Fixes", "About" };
    if (in.tabstep) ui.tab = (ui.tab + in.tabstep + 5) % 5;
    float x = RIGHT.x + 16;
    for (int i = 0; i < 5; i++) {
        int sel = ui.tab == i;
        float w = text_w(12.5f, 2, names[i]) + 42;
        Box t = { x, RIGHT.y + 12, w, 28 };
        W ww = widget(t);
        if (sel) { shadow_rr(t, 7, 2, 2, 0x161F78C1); fill_rr(t, 7, C_BLUE, C_BLUE); }
        else if (ww.hot) fill_rr(t, 7, 0xB3FFFFFF, 0xB3FFFFFF);
        uint32_t c = sel ? 0xFFFFFFFF : C_BODY;
        tab_icon(i, x + 10, t.y + 14, c);
        label(x + 10 + 16 + 6, t.y + 14, 12.5f, 2, c, names[i], 0);
        if (ww.hit) ui.tab = i;
        if (ww.focus) focus_ring(t, 7);
        x += w + 4;
    }
    hline(RIGHT.x + 16, RIGHT.y + 49, RIGHT.w - 32, C_SEP);
}

/* ---- key and gamepad names, and hints that show the current bindings --------------------------------- */

static void key_display_name(SDL_Keycode k, char *out, int size) {
    const char *n = k == SDLK_UNKNOWN ? "\xE2\x80\x94" : SDL_GetKeyName(k);
    if (k == SDLK_RETURN) n = "Enter";
    else if (k == SDLK_ESCAPE) n = "Esc";
    else if (k == SDLK_BACKSPACE) n = "Bksp";
    snprintf(out, (size_t)size, "%s", n[0] ? n : "?");
}
static const char *pad_name(int b) {
    switch (b) {
    case SDL_CONTROLLER_BUTTON_A: return "A";
    case SDL_CONTROLLER_BUTTON_B: return "B";
    case SDL_CONTROLLER_BUTTON_X: return "X";
    case SDL_CONTROLLER_BUTTON_Y: return "Y";
    case SDL_CONTROLLER_BUTTON_BACK: return "Back";
    case SDL_CONTROLLER_BUTTON_GUIDE: return "Guide";
    case SDL_CONTROLLER_BUTTON_START: return "Start";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return "L3";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return "R3";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return "D-pad \xE2\x86\x91";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "D-pad \xE2\x86\x93";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "D-pad \xE2\x86\x90";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "D-pad \xE2\x86\x92";
    case -1: return "\xE2\x80\x94";
    default: return "Btn";
    }
}
/* "<first> · <key> · <text>", leaving out the parts that are missing; text is translated */
static void hint_keys(char *out, int size, const char *first, SDL_Keycode key, const char *text, int unused) {
    char kn[48];
    (void)unused;
    out[0] = 0;
    if (first) snprintf(out, (size_t)size, "%s", first);
    if (key != SDLK_UNKNOWN) {
        key_display_name(key, kn, sizeof kn);
        size_t l = strlen(out);
        snprintf(out + l, (size_t)size - l, "%s%s", l ? " \xC2\xB7 " : "", kn);
    }
    if (text) {
        size_t l = strlen(out);
        snprintf(out + l, (size_t)size - l, "%s%s", l ? " \xC2\xB7 " : "", T(text));
    }
}
/* rewind: "hold <key> · <pad> · up to 20 s" */
static void hint_hold(char *out, int size, SDL_Keycode key, int pad) {
    char kn[48], held[96];
    key_display_name(key, kn, sizeof kn);
    snprintf(held, sizeof held, T("hold %s"), key != SDLK_UNKNOWN ? kn : pad_name(pad));
    if (key != SDLK_UNKNOWN && pad >= 0)
        snprintf(out, (size_t)size, "%s \xC2\xB7 %s \xC2\xB7 %s", held, pad_name(pad), T("up to 20 s"));
    else snprintf(out, (size_t)size, "%s \xC2\xB7 %s", held, T("up to 20 s"));
}

static MenuAction tab_qol(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0, r;
    float y = RIGHT.y + 50;
    static const char *const sizes[4] = { "2\xC3\x97", "3\xC3\x97", "4\xC3\x97", "Fullscreen" };
    static const char *const filters[3] = { "Sharp (integer)", "Stretch", "Smooth" };

    card_begin(&y, "Display");
    char h[160];
    static const char *const formats[3] = { "Off", "16:10", "Auto" };
    hint_keys(h, sizeof h, NULL, m->hotkeys[HK_WIDESCREEN], NULL, 0);
    tip("How wide the picture is. 16:10 shows 128 more pixels of the level (384x240). Auto follows the shape of the window, so that it fills it, also while you resize it. Enemies appear a little earlier than on the NES. Boss arenas keep the original width.");
    Box wide_row = { CX - 6, y, CW + 12, ROW };
    row_tip(row_label(y, "Widescreen", h, C_INK), wide_row, 0);
    r = segmented(CX + CW, y + ROW / 2, formats, 3, s->widescreen);
    if (r >= 0) { s->widescreen = r; if (r) s->last_wide = r; ch = 1; }
    hline(CX, y + ROW - 1, CW, C_SEP);
    y += ROW;
    row_label(y, "Window size", NULL, C_INK);
    r = segmented(CX + CW, y + ROW / 2, sizes, 4, s->fullscreen ? 3 : s->scale - 2);
    if (r == 3) { s->fullscreen = 1; ch = 1; }
    else if (r >= 0) { s->fullscreen = 0; s->scale = r + 2; ch = 1; }
    hline(CX, y + ROW - 1, CW, C_SEP);
    y += ROW;
    row_label(y, "Pixel scaling", NULL, C_INK);
    r = segmented(CX + CW, y + ROW / 2, filters, 3, s->filter);
    if (r >= 0) { s->filter = r; ch = 1; }
    hline(CX, y + ROW - 1, CW, C_SEP);
    y += ROW;
    ch |= toggle_row(&y, "VSync", NULL, &s->vsync, 1, 0);
    card_end(&y);

    card_begin(&y, "Audio");
    ch |= toggle_row(&y, "Sound", NULL, &s->sound, 1, 1);
    row_label(y, "Volume", NULL, s->sound ? C_INK : C_OFFTXT);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", s->volume);
    ch |= slider(CX + CW - 46 - 10 - 170, y + ROW / 2, 170, &s->volume);
    Box pb = { CX + CW - 46, y + ROW / 2 - 9, 46, 18 };
    fill_rr(pb, 5, 0xFFE2E8F0, 0xFFE2E8F0);
    stroke_rr(pb, 5, 1, 0x0F0F172A);
    label(pb.x + pb.w / 2, y + ROW / 2, 10.5f, 2, 0xFF475569, pct, 1);
    y += ROW;
    card_end(&y);

    card_begin(&y, "Visual");
    hint_keys(h, sizeof h, NULL, m->hotkeys[HK_FPS], "picture and game frames per second", 0);
    ch |= toggle_row(&y, "FPS counter", h, &s->show_fps, 1, 0);
    card_end(&y);
    card_begin(&y, "Play");
    hint_hold(h, sizeof h, m->hotkeys[HK_REWIND], m->hotpad[HK_REWIND]);
    ch |= toggle_row(&y, "Rewind", h, &s->rewind, 1, 0);
    card_end(&y);
    return ch ? MA_SETTINGS : MA_NONE;
}

static int option_row(float *y, const char *lbl, const char *hint, int *val, int sep) {
    return toggle_row(y, lbl, hint, val, 1, sep);
}

static MenuAction tab_enhancements(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0;
    float y = RIGHT.y + 58;
    y += paragraph(CX, y, CW, 12.5f, C_MUTED, "Optional changes to the original game, each off by default.", 20) + 4;
    card_begin(&y, "Difficulty");
    tip("Three save files in the launcher, saved by themselves after every stage. After a game over you get back the "
        "items and lives you had when you reached the island (at least 3 lives). Save states don't change.");
    ch |= option_row(&y, "Save files", "autosave after each stage", &s->save_files, 1);
    ch |= option_row(&y, "Infinite energy", "time bars don't drain", &s->inf_energy, 1);
    tip("On a new game and after a game over. Lives are lost as usual.");
    ch |= option_row(&y, "Start with max lives", "9, or 99 with large inventory", &s->inf_lives, 0);
    card_end(&y);
    card_begin(&y, "Items");
    tip("Up to 99 of each item and of lives, shown with two digits on the HUD and the island map.");
    ch |= option_row(&y, "Large inventory", "up to 99", &s->big_inventory, 1);
    tip("On a new game and after a game over.");
    ch |= option_row(&y, "Start with 9 of each item", NULL, &s->start_items, 0);
    card_end(&y);
    card_begin(&y, "Route");
    tip("When the island map heads for the boss's stage while other stages are left, the boss runs to another "
        "one, so a run plays all 80 stages. Keys that would warp you to another island give a 1-up instead.");
    ch |= option_row(&y, "Visit every stage", NULL, &s->all_stages, 0);
    card_end(&y);
    card_begin(&y, "Egg room");
    tip("After each stage, go straight to the island map with the egg chosen below.");
    ch |= option_row(&y, "Skip the egg room", NULL, &s->skip_eggs, s->skip_eggs);
    if (s->skip_eggs) {
        static const char *const eggs[] = { "1", "2", "3", "4", "5", "6", "7", "8", "Random" };
        Box row = { CX - 6, y, CW + 12, ROW };
        float hx = row_label(y, "Egg to take", NULL, C_INK);
        tip("The eggs come in a new order every time, so a number picks a position, not a prize: you get its "
            "points or 1-up. The egg also decides which way the island map goes next.");
        row_tip(hx, row, 0);
        int r = segmented(CX + CW, y + ROW / 2, eggs, 9, s->egg_choice);
        if (r >= 0) { s->egg_choice = r; ch = 1; }
        y += ROW;
    }
    card_end(&y);
    return ch ? MA_SETTINGS : MA_NONE;
}

static MenuAction tab_about(MenuModel *m) {
    float y = RIGHT.y + 58;
    char buf[160];
    section(&y, "Egg Island");
    if (strcmp(m->version, "dev")) snprintf(buf, sizeof buf, T("Version %s"), m->version);
    else snprintf(buf, sizeof buf, "%s", T("Development build"));
    label(CX, y + 10, 14, 2, C_INK, buf, 0);
    y += 24;
    y += paragraph(CX, y, CW, 13, C_BODY, "A PC port of Adventure Island II by DavLink.", 21) + 14;
    section(&y, "Original game");
    y += paragraph(CX, y, CW, 13, C_BODY, "Adventure Island II was made by Hudson Soft in 1991. Egg Island contains no game "
                   "code or data: it plays your own copy of the ROM.", 21) + 14;
    section(&y, "Software");
    y += paragraph(CX, y, CW, 13, C_BODY, "Egg Island is free software under the GPL-3.0 license. It uses SDL2 "
                   "(zlib license) and the DejaVu Sans font.", 21) + 14;
    section(&y, "More by DavLink");
    y += paragraph(CX, y, CW, 13, C_BODY, "Egg Island Tri: the same kind of PC port, for Adventure Island 3, with "
                   "widescreen, rewind and fast forward.", 21) + 6;
    float tw = text_w(13, 0, "github.com/DavLink/egg-island-tri") + 28;
    Box tb = { CX, y, tw, 30 };
    if (button(tb, ST_PLAIN, "github.com/DavLink/egg-island-tri", 13, 0, NULL, IC_NONE)) SDL_OpenURL(TRI_URL);
    y += 30 + 14;
    section(&y, "Support");
    y += paragraph(CX, y, CW, 13, C_BODY, "If you enjoy it, you can support DavLink on Ko-fi:", 21) + 6;
    const char *url = "https://ko-fi.com/davlink";
    float bw = text_w(13, 0, "ko-fi.com/davlink") + 28;
    Box b = { CX, y, bw, 30 };
    if (button(b, ST_PLAIN, "ko-fi.com/davlink", 13, 0, NULL, IC_NONE)) SDL_OpenURL(url);
    return MA_NONE;
}

static MenuAction tab_fixes(MenuModel *m) {
    Settings *s = m->set;
    int ch = 0;
    float y = RIGHT.y + 58;
    y += paragraph(CX, y, CW, 12.5f, C_MUTED, "Fixes for the NES's limits. They don't change how the game plays.", 20) + 4;
    card_begin(&y, "Performance");
    tip("The NES slows down when many objects are on screen. This gives it extra CPU time each frame, so busy "
        "scenes keep full speed. Widescreen always uses it.");
    if (s->widescreen) {
        int shown = 1;
        toggle_row(&y, "No slowdown", "always on in widescreen", &shown, 0, 0);
    } else ch |= toggle_row(&y, "No slowdown", "busy scenes keep full speed", &s->no_slowdown, 1, 0);
    card_end(&y);
    card_begin(&y, "Picture");
    tip("The NES shows only 8 sprites per line and makes the rest flicker. This draws them all. Its hotkey switches "
        "it while playing. Widescreen always uses it.");
    if (s->widescreen) {
        int shown = 1;
        toggle_row(&y, "No sprite flicker", "always on in widescreen", &shown, 0, 0);
    } else {
        int nf = !s->flicker;
        char h[160];
        hint_keys(h, sizeof h, NULL, m->hotkeys[HK_FLICKER], "all sprites on every line", 0);
        if (toggle_row(&y, "No sprite flicker", h, &nf, 1, 0)) {
            s->flicker = !nf;
            ch = 1;
        }
    }
    tip("While scrolling, the NES shows half-drawn tiles at the edges of the picture: rows at the top and bottom, "
        "and columns at the sides (a TV's border hid them). This draws them complete. Widescreen always uses it.");
    if (s->widescreen) {
        int shown = 1;
        toggle_row(&y, "No scroll glitches", "always on in widescreen", &shown, 0, 0);
    } else ch |= toggle_row(&y, "No scroll glitches", "clean picture edges", &s->fix_vscroll, 1, 0);
    card_end(&y);
    return ch ? MA_SETTINGS : MA_NONE;
}


/* Controls: two tables (NES buttons, hotkeys), each cell a key or gamepad button to rebind.
 * ui.listen = kind * 32 + index while waiting for a key or button: 0 button key, 1 button pad, 2 hotkey key,
 * 3 hotkey pad. A key or button does one thing only: binding a used one swaps it with its old slot. */
enum { LK_KEY, LK_PAD, LK_HKEY, LK_HPAD };
static int bind_chip(Box k, const char *name, int listening, int enabled) {
    W w = { -1, 0, 0, 0 };
    if (enabled) w = widget(k);
    key_chip(k, name, listening ? 1 : enabled ? 0 : 2, w.hot);
    if (w.focus) focus_ring(k, 5);
    return w.hit;
}
static MenuAction tab_controls(MenuModel *m) {
    static const int order[MENU_BTN_COUNT] = { 4, 5, 6, 7, 0, 1, 3, 2 };    /* Up Down Left Right A B Start Select */
    static const char *const names[MENU_BTN_COUNT] = { "A \xC2\xB7 jump", "B \xC2\xB7 attack", "Select", "Start",
                                                       "Up", "Down", "Left", "Right" };
    static const char *const hk[HK_COUNT] = { "Pause menu", "Save state", "Load state", "Reset", "Widescreen",
                                              "Sprite flicker", "FPS counter", "Fullscreen", "Rewind (hold)",
                                              "Fast forward (hold)" };
    MenuAction act = MA_NONE;
    float y = RIGHT.y + 58;
    Box introw = { CX - 6, y, CW + 12, 22 };
    float hx = text_w(12.5f, 0, "Click a slot, then press the key or button. Esc clears it.");
    label(CX, y + 11, 12.5f, 0, C_MUTED, "Click a slot, then press the key or button. Esc clears it.", 0);
    tip("The arrow keys and the left stick always work as a second D-pad. Esc and the Guide button open the pause "
        "menu. On a gamepad, A or B jumps and X or Y attacks; only the shoulder buttons and the stick clicks (LB, RB, "
        "L3, R3) can be assigned.");
    {   /* the (i) after the intro: reuse row_tip with a row box at this height */
        float save = y;
        Box r = introw;
        r.y = save - (ROW - 22) / 2;
        row_tip(CX + hx + 6, r, 0);
    }
    y += 30;
    const float rh = 30, cw = 84;
    const float bx = CX, kx1 = CX + 112, px1 = kx1 + cw + 8;                 /* buttons table */
    const float hx0 = CX + 300, kx2 = hx0 + 148, px2 = kx2 + cw + 8;       /* hotkeys table */
    label(bx, y + 9, 12, 2, C_HEAD, "Button", 0);
    label(kx1, y + 9, 12, 2, C_HEAD, "Keyboard", 0);
    label(px1, y + 9, 12, 2, C_HEAD, "Gamepad", 0);
    label(hx0, y + 9, 12, 2, C_HEAD, "Action", 0);
    label(kx2, y + 9, 12, 2, C_HEAD, "Keyboard", 0);
    label(px2, y + 9, 12, 2, C_HEAD, "Gamepad", 0);
    y += 22;
    char kn[48], buf[300];
    int pad_ok = m->gamepad;
    for (int r = 0; r < HK_COUNT; r++) {
        float ry = y + r * rh;
        if (r < MENU_BTN_COUNT) {                                         /* NES button row */
            int b = order[r];
            hline(bx, ry, px1 + cw - bx, C_SEP);
            ellipsize(buf, sizeof buf, T(names[b]), 12.5f, 0, kx1 - bx - 6);
            label(bx, ry + rh / 2, 12.5f, 0, C_INK, buf, 0);
            int lk = ui.listen == LK_KEY * 32 + b, lp = ui.listen == LK_PAD * 32 + b;
            if (lk) snprintf(kn, sizeof kn, "%s", T("Press a key\xE2\x80\xA6")); else key_display_name(m->keymap[b], kn, sizeof kn);
            ellipsize(buf, sizeof buf, kn, 11, 1, cw - 10);
            Box k = { kx1, ry + 3, cw, rh - 6 };
            if (bind_chip(k, buf, lk, 1)) ui.listen = LK_KEY * 32 + b;
            snprintf(kn, sizeof kn, "%s", lp ? T("Press a button\xE2\x80\xA6") : pad_name(m->padmap[b]));
            ellipsize(buf, sizeof buf, kn, 11, 1, cw - 10);
            Box p = { px1, ry + 3, cw, rh - 6 };
            (void)lp;                                                     /* gamepad: fixed */
            key_chip(p, b == 0 ? "A / B" : b == 1 ? "X / Y" : pad_name(m->padmap[b]), 2, 0);
        }
        hline(hx0, ry, px2 + cw - hx0, C_SEP);                             /* hotkey row */
        ellipsize(buf, sizeof buf, T(hk[r]), 12.5f, 0, kx2 - hx0 - 6);
        label(hx0, ry + rh / 2, 12.5f, 0, C_INK, buf, 0);
        int lk = ui.listen == LK_HKEY * 32 + r, lp = ui.listen == LK_HPAD * 32 + r;
        if (lk) snprintf(kn, sizeof kn, "%s", T("Press a key\xE2\x80\xA6")); else key_display_name(m->hotkeys[r], kn, sizeof kn);
        ellipsize(buf, sizeof buf, kn, 11, 1, cw - 10);
        Box k = { kx2, ry + 3, cw, rh - 6 };
        if (r == HK_PAUSE) key_chip(k, "Esc", 2, 0);                      /* pause: fixed */
        else if (bind_chip(k, buf, lk, 1)) ui.listen = LK_HKEY * 32 + r;
        snprintf(kn, sizeof kn, "%s", lp ? T("Press a button\xE2\x80\xA6") : pad_name(m->hotpad[r]));
        ellipsize(buf, sizeof buf, kn, 11, 1, cw - 10);
        Box p = { px2, ry + 3, cw, rh - 6 };
        if (!HK_HAS_PAD(r)) key_chip(p, r == HK_PAUSE ? "Guide" : "\xE2\x80\x94", 2, 0);   /* fixed / keyboard-only */
        else if (bind_chip(p, buf, lp, pad_ok)) ui.listen = LK_HPAD * 32 + r;
        if (HK_HAS_PAD(r) && !pad_ok && mouse_in(p)) { tip_text = "Connect a controller"; tip_anchor = p; }
    }
    y += HK_COUNT * rh + 14;
    Box rd = { CX, y, text_w(12.5f, 2, "Restore defaults") + 46, 32 };
    if (button(rd, ST_PLAIN, "Restore defaults", 12.5f, 2, NULL, IC_REFRESH)) { act = MA_RESET_KEYS; ui.listen = -1; }
    float gy = y + 16, gx = hx0;
    circle(gx + 5, gy, 4.5f, m->gamepad ? 0xFF16A34A : 0xFFAEBBC8);
    label(gx + 16, gy, 12.5f, m->gamepad ? 2 : 0, m->gamepad ? C_GREEN : C_MUTED,
          m->gamepad ? "Controller connected" : "No controller", 0);
    return act;
}

/* binds key k (or pad button b) to the listened slot; a binding used elsewhere on the same device swaps */
static MenuAction bind_key(MenuModel *m, SDL_Keycode k) {
    int kind = ui.listen / 32, idx = ui.listen % 32;
    ui.listen = -1;
    SDL_Keycode *slot = kind == LK_KEY ? &m->keymap[idx] : &m->hotkeys[idx], old = *slot;
    if (old == SDLK_ESCAPE) old = SDLK_UNKNOWN;      /* Esc always pauses anyway: don't hand it to another slot */
    for (int i = 0; i < MENU_BTN_COUNT; i++) if (&m->keymap[i] != slot && m->keymap[i] == k) m->keymap[i] = old;
    for (int i = 0; i < HK_COUNT; i++) if (&m->hotkeys[i] != slot && m->hotkeys[i] == k) m->hotkeys[i] = old;
    *slot = k;
    return MA_KEYS;
}
static MenuAction bind_pad(MenuModel *m, int b) {
    if (!PAD_FREE(b)) return MA_NONE;                /* only LB RB L3 R3: keep waiting */
    int kind = ui.listen / 32, idx = ui.listen % 32;
    ui.listen = -1;
    int *slot = kind == LK_PAD ? &m->padmap[idx] : &m->hotpad[idx], old = *slot;
    for (int i = 0; i < MENU_BTN_COUNT; i++) if (&m->padmap[i] != slot && m->padmap[i] == b) m->padmap[i] = old;
    for (int i = 0; i < HK_COUNT; i++) if (&m->hotpad[i] != slot && m->hotpad[i] == b) m->hotpad[i] = old;
    *slot = b;
    return MA_KEYS;
}

/* ---- public ------------------------------------------------------------------------------------------- */

int menu_init(SDL_Renderer *r) {
    ren = r;
    S = 1;
    load_pics();
    return font(14, 0) != NULL;
}

void menu_open(int paused) {
    ui.focus = paused ? 0 : 2;                   /* Resume / Play (the tab stays as it was) */
    ui.listen = -1; ui.active = -1; ui.drag = -1;
    in.pressed = in.released = in.held = 0;
    in.nav = in.adj = in.activate = in.tabstep = 0;
    file_menu = -1;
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
        if (ui.listen >= 0) {                        /* waiting for a key or button */
            if (e->key.repeat) break;
            int kind = ui.listen / 32, idx = ui.listen % 32;
            if (k == SDLK_ESCAPE) {                  /* Esc clears the slot */
                ui.listen = -1;
                if (kind == LK_KEY) m->keymap[idx] = SDLK_UNKNOWN;
                else if (kind == LK_HKEY) m->hotkeys[idx] = SDLK_UNKNOWN;
                else if (kind == LK_HPAD) m->hotpad[idx] = -1;
                return MA_KEYS;
            }
            if (kind == LK_KEY || kind == LK_HKEY) return bind_key(m, k);
            break;                                   /* a gamepad slot: keys other than Esc are ignored */
        }
        switch (k) {
        case SDLK_ESCAPE:
            if (dlg_open || lang_open) { dlg_open = lang_open = 0; break; }
            if (!e->key.repeat && m->paused) return MA_RESUME;
            break;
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
        if (ui.listen >= 0) {
            int kind = ui.listen / 32;
            if (kind == LK_PAD || kind == LK_HPAD) return bind_pad(m, e->cbutton.button);
            if (e->cbutton.button == SDL_CONTROLLER_BUTTON_B) ui.listen = -1;   /* waiting for a key: B cancels */
            break;
        }
        switch (e->cbutton.button) {
        case SDL_CONTROLLER_BUTTON_DPAD_UP: nav(-1, 0); break;
        case SDL_CONTROLLER_BUTTON_DPAD_DOWN: nav(1, 0); break;
        case SDL_CONTROLLER_BUTTON_DPAD_LEFT: nav(-1, 1); break;
        case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: nav(1, 1); break;
        case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: in.tabstep = -1; break;
        case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: in.tabstep = 1; break;
        case SDL_CONTROLLER_BUTTON_A: if (in.show_focus) in.activate = 1; else in.show_focus = 1; break;
        case SDL_CONTROLLER_BUTTON_B:
            if (dlg_open || lang_open) { dlg_open = lang_open = 0; break; }
            if (m->paused) return MA_RESUME;
            break;
        case SDL_CONTROLLER_BUTTON_START:
            if (m->paused) return MA_RESUME;
            if (!m->rom_ok) break;
            if (m->has_session) return MA_RESUME_SESSION;
            if (m->set->save_files && m->files) {    /* the file played last (or the first) */
                int f = m->last_file >= 1 && m->last_file <= MENU_FILES ? m->last_file - 1 : 0;
                if (m->files[f].state == 2) break;
                *m->file_sel = f;
                return MA_FILE_PLAY;
            }
            return MA_PLAY;
            break;
        }
        break;
    }
    return MA_NONE;
}

/* The menu is drawn into a texture SSAA times the window size and scaled down with linear filtering:
 * SDL_RenderGeometry has no antialiasing, so this smooths the edges of switches, rounded corners and text. */
#define SSAA 2
static SDL_Texture *ss_tex;
static int ss_w, ss_h;
static float ss_k = 1;                /* supersampling factor of the last menu frame (1 when drawn directly) */

static int ss_begin(int ow, int oh) {
    int w = ow * SSAA, h = oh * SSAA;
    SDL_RendererInfo ri;
    if (!SDL_RenderTargetSupported(ren) || SDL_GetRendererInfo(ren, &ri) != 0) return 0;
    if ((ri.max_texture_width && w > ri.max_texture_width) || (ri.max_texture_height && h > ri.max_texture_height))
        return 0;
    if (!ss_tex || w != ss_w || h != ss_h) {
        if (ss_tex) SDL_DestroyTexture(ss_tex);
        ss_tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, w, h);
        if (!ss_tex) return 0;
        SDL_SetTextureScaleMode(ss_tex, SDL_ScaleModeLinear);
        SDL_SetTextureBlendMode(ss_tex, SDL_BLENDMODE_NONE);
        ss_w = w; ss_h = h;
    }
    return SDL_SetRenderTarget(ren, ss_tex) == 0;
}

/* The FPS counter: the menu's font at the current UI scale, placed in output pixels. */
void menu_draw_osd(SDL_Renderer *r, int x, int y, const char *s) {
    ren = r;
    float s0 = S, ox0 = OX, oy0 = OY;              /* the menu's scale is in supersampled pixels */
    S /= ss_k; OX /= ss_k; OY /= ss_k;
    float size = 13, pad = 4, w = text_w(size, 1, s), h = text_h(size, 1);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    fill_px((float)x, (float)y, (w + 2 * pad) * S, (h + pad) * S, 0xB0000000u, 0xB0000000u);
    text((x - OX) / S + pad, (y - OY) / S + pad / 2, size, 1, 0xFFFFFFFFu, s);
    S = s0; OX = ox0; OY = oy0;
}

MenuAction menu_draw(MenuModel *m, SDL_Renderer *r, SDL_Texture *frame, const SDL_Rect *src, const SDL_Rect *dst) {
    ren = r;
    cur_lang = m->set->lang == 1;
    load_pics();
    int ow, oh;
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    int ss = ss_begin(ow, oh);
    ss_k = ss ? SSAA : 1;
    SW = (int)(ow * ss_k); SH = (int)(oh * ss_k);
    int ww = 0, wh = 0;
    SDL_Window *win = SDL_RenderGetWindow(ren);
    if (win) SDL_GetWindowSize(win, &ww, &wh);
    MR = ww > 0 ? (float)SW / ww : 1;
    float s = SW / DW < SH / DH ? SW / DW : SH / DH;
    if (s != S) { S = s; free_fonts(); }
    OX = (SW - DW * S) / 2; OY = (SH - DH * S) / 2;
    CX = RIGHT.x + 16; CW = RIGHT.w - 32;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderClear(ren);
    ui.count = 0;
    in.adj_used = 0;

    over_game = m->paused && frame;
    if (over_game) {
        SDL_Rect d = *dst;
        d.x = (int)(d.x * ss_k); d.y = (int)(d.y * ss_k); d.w = (int)(d.w * ss_k); d.h = (int)(d.h * ss_k);
        SDL_RenderCopy(ren, frame, src, &d);
        fill_px(0, 0, (float)SW, (float)SH, 0x8C06162C, 0x9906162C);
    } else scenery();

    MenuAction act = header(m), a;
    glass(LEFT);
    a = m->paused ? left_pause(m) : left_launcher(m);
    if (a) act = a;
    glass(RIGHT);
    tabs();
    a = ui.tab == 0 ? tab_qol(m) : ui.tab == 1 ? tab_enhancements(m) : ui.tab == 2 ? tab_controls(m) : ui.tab == 3 ? tab_fixes(m) : tab_about(m);
    if (a) act = a;
    draw_tip();
    if (lang_popup(&m->set->lang)) act = MA_SETTINGS;
    a = update_dialog(m->version);
    if (a) act = a;

    /* after the frame: move the focus, forget this frame's clicks */
    if (!in.adj_used) in.nav += in.adj;
    if (ui.count) {
        ui.focus = ((ui.focus + in.nav) % ui.count + ui.count) % ui.count;
    }
    in.pressed = in.released = in.activate = in.nav = in.adj = in.tabstep = 0;
    if (!in.held) { ui.active = -1; ui.drag = -1; }
    if (ss) {
        SDL_SetRenderTarget(ren, NULL);
        SDL_RenderCopy(ren, ss_tex, NULL, NULL);
    }
    return act;
}

const char *menu_tr(const char *s) { return T(s); }

void menu_quit(void) {
    free_fonts(); free_pics(); free_thumbs();
    if (ss_tex) SDL_DestroyTexture(ss_tex);
    ss_tex = NULL;
}
