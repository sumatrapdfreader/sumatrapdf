/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

inline Color TabTextColorForBackground(Color text, Color tabBg, Color activeText = kColorUnset) {
    if (!IsSpecialColor(activeText)) {
        return activeText;
    }
    constexpr int kMinLightnessDifference = 80;
    if (abs((int)GetLightness(text) - (int)GetLightness(tabBg)) >= kMinLightnessDifference) {
        return text;
    }
    return IsLightColor(tabBg) ? kColBlack : kColWhite;
}

// Keep the frame quieter than the title, even when the theme gives active
// and inactive tabs the same background. Account for per-file tab colors.
inline Color ActiveTabOutlineColor(Color text, Color tabBg) {
    return EnsureContrastRatio(BlendOver(text, tabBg, 160), tabBg, 3.f);
}
