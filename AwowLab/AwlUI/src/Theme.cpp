#include "AwlUI/Theme.h"

namespace awlui { namespace theme {

namespace {
FontSet gFonts;
}

const FontSet& fonts() {
    return gFonts;
}

void setFonts(const FontSet& set) {
    gFonts = set;
    gFontMedium = set.medium;
    gFontMono = set.mono;
}

void ShareCjkGlyphs(ImFontAtlas& atlas) {
    if (atlas.Fonts.Size < 2) return;
    constexpr unsigned int kFirstCjk = 0x2E80;
    const ImFont& from = *atlas.Fonts[0];
    for (int i = 1; i < atlas.Fonts.Size; ++i) {
        ImFont& to = *atlas.Fonts[i];
        const float k = to.FontSize / from.FontSize;
        bool added = false;
        for (const ImFontGlyph& glyph : from.Glyphs) {
            if (glyph.Codepoint < kFirstCjk || to.FindGlyphNoFallback(static_cast<ImWchar>(glyph.Codepoint))) continue;
            to.AddGlyph(nullptr, static_cast<ImWchar>(glyph.Codepoint), glyph.X0 * k, glyph.Y0 * k, glyph.X1 * k,
                        glyph.Y1 * k, glyph.U0, glyph.V0, glyph.U1, glyph.V1, glyph.AdvanceX * k);
            added = true;
        }
        if (added) to.BuildLookupTable();
    }
}

void CaptureFonts(ImFont* medium, ImFont* mono) {
    // Null is allowed; PushFont(nullptr) keeps the default font.
    FontSet set = gFonts;
    set.medium = medium;
    set.mono = mono;
    setFonts(set);
}

}}  // namespace awlui::theme
