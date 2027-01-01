/* Copyright 2026 the SumatraPDF project authors (see AUTHORS file).
   License: Simplified BSD (see COPYING.BSD) */

inline Color TabBackgroundColor(Color active, Color inactive, Color custom, bool selected, bool hovered,
                                bool multiSelected) {
    bool hasCustom = !IsSpecialColor(custom);
    if (selected) {
        return hasCustom ? custom : active;
    }
    if (multiSelected) {
        return AccentColor(active, 20);
    }
    Color bg = hasCustom ? AccentColor(custom, 25) : inactive;
    if (!hovered) {
        return bg;
    }
    // Keep shading custom colors in the same direction as their inactive tint.
    // Saturated colors can change lightness without much change in luminance.
    Color hover = hasCustom ? AccentColor(custom, 25 + 26) : AccentColor(inactive, 26);
    return EnsureContrastRatio(hover, bg, 1.3f);
}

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

// A shorter, lighter line than the active frame, inside the tab's padding.
constexpr int kTabSeparatorInset = 4;

inline Color TabSeparatorColor(Color text, Color tabBg) {
    return EnsureContrastRatio(BlendOver(text, tabBg, 104), tabBg, 1.8f);
}
