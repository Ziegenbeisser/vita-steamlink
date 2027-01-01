#include "text.h"

#include <malloc.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <psp2/pvf.h>
#include <vita2d.h>

#include "log.h"

#define ATLAS_WIDTH 1024
#define ATLAS_HEIGHT 512
#define GLYPH_MARGIN 1
/* Must be a power of two */
#define GLYPH_SLOTS 1024
#define GLYPH_LIMIT 800
#define SHELF_COUNT 32

#define FONT_RESOLUTION 128.0f
#define MEASURE_POINTS 40.0f

/* The system fonts tried in this order for each character. The last three are for computer names. */
typedef enum FontIndex {
    FONT_REGULAR,
    FONT_BOLD,
    FONT_JAPANESE,
    FONT_KOREAN,
    FONT_CHINESE,
    FONT_COUNT,
} FontIndex;

typedef struct Glyph {
    uint32_t key; /* 0: free slot */
    int16_t left, top;
    uint16_t x, y, w, h;
    int32_t advance64;
} Glyph;

typedef struct Shelf {
    int x, y, h;
} Shelf;

/* Height of a capital letter in pixels. Sizing by this instead of by the nominal font size keeps
 * the text centred on its rows whatever proportions the system font has. */
static const float CapHeights[TEXT_SIZE_COUNT] = {15.5f, 19.5f, 25.0f, 67.0f};
static const FontIndex SizeFonts[TEXT_SIZE_COUNT] = {FONT_REGULAR, FONT_REGULAR, FONT_BOLD, FONT_BOLD};
/* Only used when the vector fonts cannot be opened */
static const float FallbackScales[TEXT_SIZE_COUNT] = {1.0f, 1.2f, 1.5f, 4.0f};

static ScePvfLibId Library;
static ScePvfFontId Fonts[FONT_COUNT];
static float Points[TEXT_SIZE_COUNT];
static vita2d_texture *Atlas;
static Glyph Glyphs[GLYPH_SLOTS];
static int GlyphCount;
static Shelf Shelves[SHELF_COUNT];
static int ShelfCount, ShelfBottom;
static bool AtlasFull;
static vita2d_pgf *Fallback;

static void *Allocate(void *userdata, unsigned int size) {
    (void) userdata;
    return memalign(8, (size + 7) & ~7u);
}

static void *Reallocate(void *userdata, void *pointer, unsigned int size) {
    (void) userdata;
    return realloc(pointer, (size + 7) & ~7u);
}

static void Free(void *userdata, void *pointer) {
    (void) userdata;
    free(pointer);
}

static ScePvfFontId OpenFont(ScePvfLanguageCode language, ScePvfStyleCode style) {
    ScePvfFontStyleInfo info;
    ScePvfError error = 0;
    memset(&info, 0, sizeof(info));
    info.languageCode = language;
    info.familyCode = language == SCE_PVF_LANGUAGE_LATIN ? SCE_PVF_FAMILY_SANSERIF : SCE_PVF_DEFAULT_FAMILY_CODE;
    info.style = style;
    ScePvfFontIndex index = scePvfFindOptimumFont(Library, &info, &error);
    if (error != 0) return NULL;
    ScePvfFontId font = scePvfOpen(Library, index, 0, &error);
    return error == 0 ? font : NULL;
}

static float PointsForCapHeight(ScePvfFontId font, float pixels) {
    ScePvfCharInfo info;
    memset(&info, 0, sizeof(info));
    scePvfSetCharSize(font, MEASURE_POINTS, MEASURE_POINTS);
    if (scePvfGetCharInfo(font, 'H', &info) < 0 || info.glyphMetrics.horizontalBearingY64 <= 0) return 0.0f;
    return MEASURE_POINTS * pixels * 64.0f / (float) info.glyphMetrics.horizontalBearingY64;
}

static void ClearAtlas(void) {
    memset(vita2d_texture_get_datap(Atlas), 0, vita2d_texture_get_stride(Atlas) * ATLAS_HEIGHT);
    memset(Glyphs, 0, sizeof(Glyphs));
    GlyphCount = 0;
    ShelfCount = 0;
    ShelfBottom = 0;
    AtlasFull = false;
}

static void CloseFonts(void) {
    for (int i = 0; i < FONT_COUNT; i++) {
        if (Fonts[i] != NULL) scePvfClose(Fonts[i]);
        Fonts[i] = NULL;
    }
    if (Library != NULL) scePvfDoneLib(Library);
    Library = NULL;
}

static bool OpenFonts(void) {
    ScePvfError error = 0;
    ScePvfInitRec init = {NULL, FONT_COUNT, NULL, NULL, Allocate, Reallocate, Free};
    Library = scePvfNewLib(&init, &error);
    if (error != 0 || Library == NULL) {
        AppLog("Text: scePvfNewLib failed (0x%08X)", (unsigned) error);
        Library = NULL;
        return false;
    }
    scePvfSetEM(Library, 72.0f / (MEASURE_POINTS * FONT_RESOLUTION));
    scePvfSetResolution(Library, FONT_RESOLUTION, FONT_RESOLUTION);

    Fonts[FONT_REGULAR] = OpenFont(SCE_PVF_LANGUAGE_LATIN, SCE_PVF_STYLE_REGULAR);
    Fonts[FONT_BOLD] = OpenFont(SCE_PVF_LANGUAGE_LATIN, SCE_PVF_STYLE_BOLD);
    Fonts[FONT_JAPANESE] = OpenFont(SCE_PVF_LANGUAGE_J, SCE_PVF_DEFAULT_STYLE_CODE);
    Fonts[FONT_KOREAN] = OpenFont(SCE_PVF_LANGUAGE_K, SCE_PVF_DEFAULT_STYLE_CODE);
    Fonts[FONT_CHINESE] = OpenFont(SCE_PVF_LANGUAGE_C, SCE_PVF_DEFAULT_STYLE_CODE);
    if (Fonts[FONT_REGULAR] == NULL) {
        AppLog("Text: no system font could be opened");
        return false;
    }
    for (int i = 0; i < TEXT_SIZE_COUNT; i++) {
        ScePvfFontId font = Fonts[SizeFonts[i]] != NULL ? Fonts[SizeFonts[i]] : Fonts[FONT_REGULAR];
        Points[i] = PointsForCapHeight(font, CapHeights[i]);
        if (Points[i] <= 0.0f) {
            AppLog("Text: the system font has no usable metrics");
            return false;
        }
    }
    return true;
}

bool TextInit(void) {
    if (OpenFonts()) {
        Atlas = vita2d_create_empty_texture_format(ATLAS_WIDTH, ATLAS_HEIGHT, SCE_GXM_TEXTURE_FORMAT_U8_R111);
        if (Atlas != NULL) {
            ClearAtlas();
            const char *sample = "Resolution 960\xc3\x97" "544";
            AppLog("Text: vector fonts ready, sample widths %d %d %d, digit %d", TextWidth(TEXT_S, sample),
                   TextWidth(TEXT_M, sample), TextWidth(TEXT_L, sample), TextWidth(TEXT_XL, "0"));
            return true;
        }
        AppLog("Text: failed to allocate the glyph texture");
    }
    CloseFonts();
    Fallback = vita2d_load_default_pgf();
    AppLog("Text: using the bitmap font instead");
    return Fallback != NULL;
}

void TextQuit(void) {
    if (Atlas != NULL) vita2d_free_texture(Atlas);
    Atlas = NULL;
    CloseFonts();
    if (Fallback != NULL) vita2d_free_pgf(Fallback);
    Fallback = NULL;
}

void TextBeginFrame(void) {
    if (Atlas != NULL && AtlasFull) {
        /* Start over with only what is on screen now. The GPU may still read the old glyphs. */
        vita2d_wait_rendering_done();
        ClearAtlas();
    }
}

/* Reads one character and returns the number of bytes it took; malformed bytes become '?' */
static int DecodeUtf8(const char *text, uint32_t *character) {
    const uint8_t *s = (const uint8_t *) text;
    const int length = s[0] < 0x80 ? 1 : (s[0] & 0xe0) == 0xc0 ? 2 : (s[0] & 0xf0) == 0xe0 ? 3
                                                                  : (s[0] & 0xf8) == 0xf0 ? 4 : 0;
    if (length == 1) {
        *character = s[0];
        return 1;
    }
    *character = '?';
    if (length == 0) return 1;
    uint32_t value = s[0] & (0x7f >> length);
    for (int i = 1; i < length; i++) {
        if ((s[i] & 0xc0) != 0x80) return i;
        value = (value << 6) | (s[i] & 0x3f);
    }
    /* The font library takes 16 bit character codes */
    if (value < 0x10000) *character = value;
    return length;
}

static bool AtlasPlace(int w, int h, int *x, int *y) {
    for (int i = 0; i < ShelfCount; i++) {
        Shelf *shelf = &Shelves[i];
        if (h <= shelf->h && shelf->h <= h + h / 2 + 4 && shelf->x + w <= ATLAS_WIDTH) {
            *x = shelf->x;
            *y = shelf->y;
            shelf->x += w;
            return true;
        }
    }
    const int height = (h + 5) & ~3;
    if (ShelfCount >= SHELF_COUNT || w > ATLAS_WIDTH || ShelfBottom + height > ATLAS_HEIGHT) return false;
    Shelf *shelf = &Shelves[ShelfCount++];
    shelf->x = w;
    shelf->y = ShelfBottom;
    shelf->h = height;
    ShelfBottom += height;
    *x = 0;
    *y = shelf->y;
    return true;
}

static ScePvfFontId FontFor(TextSize size, uint32_t character) {
    ScePvfFontId first = Fonts[SizeFonts[size]];
    if (first != NULL && scePvfIsElement(first, (ScePvfCharCode) character)) return first;
    for (int i = 0; i < FONT_COUNT; i++) {
        if (Fonts[i] != NULL && scePvfIsElement(Fonts[i], (ScePvfCharCode) character)) return Fonts[i];
    }
    return NULL;
}

/* Renders a glyph into the atlas with its origin on a whole pixel */
static bool RenderGlyph(Glyph *glyph, TextSize size, uint32_t character) {
    ScePvfFontId font = FontFor(size, character);
    if (font == NULL) {
        character = '?';
        font = Fonts[FONT_REGULAR];
    }
    ScePvfCharInfo info;
    memset(&info, 0, sizeof(info));
    scePvfSetCharSize(font, Points[size], Points[size]);
    if (scePvfGetCharInfo(font, (ScePvfCharCode) character, &info) < 0) return false;
    const ScePvfIGlyphMetricsInfo *metrics = &info.glyphMetrics;
    glyph->advance64 = metrics->horizontalAdvance64;
    ScePvfIrect rect = {0, 0};
    if (scePvfGetCharImageRect(font, (ScePvfCharCode) character, &rect) < 0 || rect.width == 0 || rect.height == 0) {
        return true; /* a space */
    }
    const int left = metrics->horizontalBearingX64 >> 6, top = (metrics->horizontalBearingY64 + 63) >> 6;
    /* One pixel more each way, as the origin is moved off the bitmap's own pixel grid */
    const int w = rect.width + 1 + 2 * GLYPH_MARGIN, h = rect.height + 1 + 2 * GLYPH_MARGIN;
    int x, y;
    if (!AtlasPlace(w, h, &x, &y)) {
        AtlasFull = true;
        return false;
    }
    glyph->left = (int16_t) (left - GLYPH_MARGIN);
    glyph->top = (int16_t) (top + GLYPH_MARGIN);
    glyph->x = (uint16_t) x;
    glyph->y = (uint16_t) y;
    glyph->w = (uint16_t) w;
    glyph->h = (uint16_t) h;

    ScePvfUserImageBufferRec image;
    memset(&image, 0, sizeof(image));
    image.pixelFormat = SCE_PVF_USERIMAGE_DIRECT8;
    image.xPos64 = (x + GLYPH_MARGIN - left) * 64;
    image.yPos64 = (y + GLYPH_MARGIN + top) * 64;
    image.rect.width = ATLAS_WIDTH;
    image.rect.height = ATLAS_HEIGHT;
    image.bytesPerLine = (ScePvfU16) vita2d_texture_get_stride(Atlas);
    image.buffer = vita2d_texture_get_datap(Atlas);
    if (scePvfGetCharGlyphImage(font, (ScePvfCharCode) character, &image) < 0) glyph->w = 0;
    return true;
}

static const Glyph *FindGlyph(TextSize size, uint32_t character) {
    const uint32_t key = (character | ((uint32_t) size << 16)) + 1;
    uint32_t slot = (key * 2654435761u) >> 16;
    for (;; slot++) {
        Glyph *glyph = &Glyphs[slot & (GLYPH_SLOTS - 1)];
        if (glyph->key == key) return glyph;
        if (glyph->key != 0) continue;
        if (GlyphCount >= GLYPH_LIMIT) {
            AtlasFull = true;
            return NULL;
        }
        memset(glyph, 0, sizeof(Glyph));
        if (!RenderGlyph(glyph, size, character)) return NULL;
        glyph->key = key;
        GlyphCount++;
        return glyph;
    }
}

static int Run(TextSize size, int x, int y, unsigned int color, const char *text, bool draw) {
    int pen = 0; /* in 1/64 pixels */
    while (*text != '\0') {
        uint32_t character;
        text += DecodeUtf8(text, &character);
        const Glyph *glyph = FindGlyph(size, character);
        if (glyph == NULL) continue;
        if (draw && glyph->w > 0) {
            vita2d_draw_texture_tint_part(Atlas, (float) (x + ((pen + 32) >> 6) + glyph->left),
                                          (float) (y - glyph->top), glyph->x, glyph->y, glyph->w, glyph->h, color);
        }
        pen += glyph->advance64;
    }
    return (pen + 63) >> 6;
}

int TextWidth(TextSize size, const char *text) {
    if (Atlas != NULL) return Run(size, 0, 0, 0, text, false);
    return Fallback != NULL ? vita2d_pgf_text_width(Fallback, FallbackScales[size], text) : 0;
}

void TextDraw(TextSize size, int x, int y, unsigned int color, const char *text) {
    if (Atlas != NULL) {
        Run(size, x, y, color, text, true);
    } else if (Fallback != NULL) {
        vita2d_pgf_draw_text(Fallback, x, y, color, FallbackScales[size], text);
    }
}
