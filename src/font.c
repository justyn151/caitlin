/* font.c - glyph lookup for the baked fonts in font_data.c. */
#include "font.h"

int font_glyph_index(const Font *f, uint32_t cp)
{
    int lo = 0, hi = f->count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        uint32_t v = f->codepoints[mid];
        if (v == cp)
            return mid;
        if (v < cp)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}
