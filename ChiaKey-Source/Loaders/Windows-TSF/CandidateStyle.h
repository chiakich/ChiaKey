#pragma once

#include <Windows.h>

namespace ChiaKey::WindowsTsf {

struct CandidatePalette {
    COLORREF background = RGB(0, 0, 0);
    COLORREF pattern = RGB(32, 32, 32);
    COLORREF foreground = RGB(255, 255, 255);
    COLORREF highlight = RGB(140, 91, 156);
    COLORREF highlightEnd = RGB(140, 91, 156);
    bool usePattern = false;
};

// The greys around the candidates: the page indicator, the page arrows, the columns an expanded
// list does not answer to, and the selection-key badges.
struct CandidateChrome {
    COLORREF indicator;
    COLORREF keyBackground;
    COLORREF keyHighlightBackground;
    COLORREF keyForeground;
};

// WCAG 2 contrast ratio, from 1 (same luminance) to 21 (black on white)
double ContrastRatio(COLORREF first, COLORREF second);
bool IsLightBackground(COLORREF background);
// BICandidateForm's greys on a dark background, the KeyKey default; darker ones on a light
// background, so the indicator and the key numbers keep 4.5:1
CandidateChrome ChromeFor(const CandidatePalette& palette);

}  // namespace ChiaKey::WindowsTsf
