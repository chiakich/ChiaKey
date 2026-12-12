#include "CandidateStyle.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ChiaKey::WindowsTsf {
namespace {

// BICandidateForm's color schema, drawn for its black background
constexpr COLORREF kIndicatorColor = RGB(183, 183, 183);
constexpr COLORREF kKeyBackgroundColor = RGB(154, 154, 154);
constexpr COLORREF kKeyHighlightBackgroundColor = RGB(234, 209, 239);
constexpr COLORREF kKeyForegroundColor = RGB(80, 80, 80);
// on a light background that badge reads as a grey smudge; a pale key with a dark number reads
constexpr COLORREF kLightKeyBackgroundColor = RGB(228, 228, 228);
constexpr COLORREF kLightKeyForegroundColor = RGB(40, 40, 40);
constexpr double kMinimumContrast = 4.5;

double Channel(BYTE value) {
    const double channel = value / 255.0;
    return channel <= 0.03928 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
}

double Luminance(COLORREF color) {
    return 0.2126 * Channel(GetRValue(color)) + 0.7152 * Channel(GetGValue(color)) +
           0.0722 * Channel(GetBValue(color));
}

// the first grey from BICandidateForm's indicator grey toward white (dark backgrounds) or black
// (light ones) that reads against everything behind it
std::optional<COLORREF> IndicatorFor(const CandidatePalette& palette, bool light, bool withPattern) {
    const int step = light ? -1 : 1;
    for (int grey = GetRValue(kIndicatorColor); grey >= 0 && grey <= 255; grey += step) {
        const COLORREF color = RGB(grey, grey, grey);
        double contrast = ContrastRatio(color, palette.background);
        if (withPattern) contrast = std::min(contrast, ContrastRatio(color, palette.pattern));
        if (contrast >= kMinimumContrast) return color;
    }
    return std::nullopt;
}

}  // namespace

double ContrastRatio(COLORREF first, COLORREF second) {
    const double a = Luminance(first);
    const double b = Luminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

bool IsLightBackground(COLORREF background) {
    // past this luminance black text stands out more than white
    return ContrastRatio(background, RGB(0, 0, 0)) > ContrastRatio(background, RGB(255, 255, 255));
}

CandidateChrome ChromeFor(const CandidatePalette& palette) {
    const bool light = IsLightBackground(palette.background);
    std::optional<COLORREF> found = IndicatorFor(palette, light, palette.usePattern);
    // a pattern the other way round from its background (dark lines on a light custom color)
    // leaves no grey that reads on both; the lines are one pixel, so go by the background
    if (!found && palette.usePattern) found = IndicatorFor(palette, light, false);
    const COLORREF indicator = found.value_or(light ? RGB(0, 0, 0) : RGB(255, 255, 255));
    if (light)
        return {indicator, kLightKeyBackgroundColor, kKeyHighlightBackgroundColor,
                kLightKeyForegroundColor};
    return {indicator, kKeyBackgroundColor, kKeyHighlightBackgroundColor, kKeyForegroundColor};
}

}  // namespace ChiaKey::WindowsTsf
