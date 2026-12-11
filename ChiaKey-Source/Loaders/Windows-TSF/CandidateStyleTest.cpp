#include "CandidateStyle.h"

#include <iostream>
#include <stdexcept>
#include <string>

using namespace ChiaKey::WindowsTsf;

namespace {

void Check(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}

std::string Name(COLORREF color) {
    return "RGB(" + std::to_string(GetRValue(color)) + "," + std::to_string(GetGValue(color)) +
           "," + std::to_string(GetBValue(color)) + ")";
}

// what a light background must give: an indicator and key numbers that keep 4.5:1
void CheckReadable(const CandidatePalette& palette, const std::string& what) {
    const CandidateChrome chrome = ChromeFor(palette);
    Check(ContrastRatio(chrome.indicator, palette.background) >= 4.5,
          what + ": indicator " + Name(chrome.indicator) + " fades into " + Name(palette.background));
    if (IsLightBackground(palette.background)) {
        Check(ContrastRatio(chrome.keyForeground, chrome.keyBackground) >= 4.5,
              what + ": key number fades into its badge");
        Check(ContrastRatio(chrome.keyForeground, chrome.keyHighlightBackground) >= 4.5,
              what + ": highlighted key number fades into its badge");
    }
}

void Run() {
    Check(ContrastRatio(RGB(0, 0, 0), RGB(255, 255, 255)) > 20.9, "black on white is 21:1");
    Check(ContrastRatio(RGB(80, 80, 80), RGB(80, 80, 80)) == 1.0, "a color on itself is 1:1");

    // KeyKey's default black panel keeps BICandidateForm's greys exactly
    CandidatePalette dark;
    CandidateChrome chrome = ChromeFor(dark);
    Check(chrome.indicator == RGB(183, 183, 183), "default indicator changed");
    Check(chrome.keyBackground == RGB(154, 154, 154), "default key badge changed");
    Check(chrome.keyHighlightBackground == RGB(234, 209, 239), "default highlighted badge changed");
    Check(chrome.keyForeground == RGB(80, 80, 80), "default key number changed");
    dark.usePattern = true;
    chrome = ChromeFor(dark);
    Check(chrome.indicator == RGB(183, 183, 183), "default patterned indicator changed");

    // the White setting, with and without its hatch
    CandidatePalette white;
    white.background = RGB(255, 255, 255);
    white.pattern = RGB(211, 211, 211);
    CheckReadable(white, "white");
    Check(ChromeFor(white).indicator != RGB(183, 183, 183), "white kept the dark-panel indicator");
    white.usePattern = true;
    chrome = ChromeFor(white);
    CheckReadable(white, "white hatched");
    Check(ContrastRatio(chrome.indicator, white.pattern) >= 4.5, "indicator fades into the hatch");

    // any custom color, grey or not
    for (int grey = 0; grey <= 255; grey += 5) {
        CandidatePalette palette;
        palette.background = RGB(grey, grey, grey);
        CheckReadable(palette, "grey " + std::to_string(grey));
    }
    for (COLORREF color : {RGB(255, 255, 224), RGB(173, 216, 230), RGB(0, 0, 128),
                           RGB(128, 0, 0), RGB(0, 128, 0), RGB(255, 192, 203),
                           RGB(118, 118, 118), RGB(119, 119, 119), RGB(18, 52, 86)}) {
        CandidatePalette palette;
        palette.background = color;
        CheckReadable(palette, "custom " + Name(color));
        // a custom color keeps the default dark hatch; the indicator still reads on the color
        palette.usePattern = true;
        CheckReadable(palette, "custom hatched " + Name(color));
    }
}

}  // namespace

int main() {
    try {
        Run();
        std::cout << "candidate indicator and key colors read on dark, light and custom panels\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
