#include "CandidateWindow.h"

#include <algorithm>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "GdiText.h"
#include "FrontendBehavior.h"
#include "ModuleState.h"

namespace ChiaKey::WindowsTsf {
namespace {

constexpr wchar_t kCandidateWindowClass[] = L"ChiaKey.TSF.CandidateWindow";

// BICandidateForm's color schema; the greys around the candidates follow the background
// (CandidateStyle) and the rest the user's settings
constexpr COLORREF kBorderColor = RGB(149, 149, 149);
constexpr COLORREF kHighlightForegroundColor = RGB(255, 255, 255);

// BICandidateForm's layout, in 96-DPI pixels
constexpr int kBorderWidth = 2;
constexpr int kHeaderHeight = 20;
// above and below the highlighted candidate's reading
constexpr int kPromptMargin = 5;
constexpr int kKeyLeft = 10;
// the smallest key badge, BICandidateForm's; larger fonts make larger badges
constexpr int kKeySize = 12;
// room around a key's number inside its badge, and between the badge and the text
constexpr int kKeyPadding = 4;
constexpr int kKeyTextGap = 8;
constexpr int kMinimumWidth = 50;
// room right of the longest candidate
constexpr int kTextRightPadding = 20;
constexpr int kArrowTop = 6;
constexpr int kArrowSize = 8;
constexpr int kIndicatorRightMargin = 5;
constexpr int kMessagePadding = 8;
constexpr int kAnchorGap = 2;
// room at the right edge of an expanded list for the more-pages arrow
constexpr int kMorePagesWidth = 10;
constexpr int kHorizontalCellPadding = 5;
constexpr int kHorizontalKeyGap = 5;

std::once_flag g_windowClassOnce;
bool g_windowClassRegistered = false;

HFONT MakeFont(const wchar_t* face, int points, int weight, UINT dpi) {
    return CreateFontW(-MulDiv(points, static_cast<int>(dpi), 72), 0, 0, 0, weight, FALSE,
                       FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                       CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, face);
}

void FillSolid(HDC dc, const RECT& rect, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &rect, brush);
    DeleteObject(brush);
}

void FillPolygon(HDC dc, const POINT* points, int count, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ oldBrush = SelectObject(dc, brush);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    Polygon(dc, points, count);
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    DeleteObject(pen);
    DeleteObject(brush);
}

// BICandidateForm.Show() maps the setting names to these System.Drawing colors
CandidatePalette PaletteFor(const FrontendSettings& settings) {
    CandidatePalette palette;
    if (settings.highlightColor == "Green") {
        palette.highlight = RGB(0, 128, 0);
        palette.highlightEnd = RGB(0, 100, 0);
    } else if (settings.highlightColor == "Yellow") {
        palette.highlight = RGB(255, 255, 0);
        palette.highlightEnd = RGB(255, 140, 0);
    } else if (settings.highlightColor == "Red") {
        palette.highlight = RGB(255, 0, 0);
        palette.highlightEnd = RGB(139, 0, 0);
    }
    if (settings.backgroundColor == "White") {
        palette.background = RGB(255, 255, 255);
        palette.pattern = RGB(211, 211, 211);
    }
    if (settings.textColor == "Black") palette.foreground = RGB(0, 0, 0);
    palette.highlight = CustomColor(settings.highlightColor, palette.highlight);
    palette.highlightEnd = CustomColor(settings.highlightColor, palette.highlightEnd);
    palette.background = CustomColor(settings.backgroundColor, palette.background);
    palette.foreground = CustomColor(settings.textColor, palette.foreground);
    palette.usePattern = settings.backgroundPattern;
    return palette;
}

void FillGradient(HDC dc, const RECT& rect, COLORREF top, COLORREF bottom) {
    TRIVERTEX vertices[2] = {
        {rect.left, rect.top, static_cast<COLOR16>(GetRValue(top) << 8),
         static_cast<COLOR16>(GetGValue(top) << 8), static_cast<COLOR16>(GetBValue(top) << 8), 0},
        {rect.right, rect.bottom, static_cast<COLOR16>(GetRValue(bottom) << 8),
         static_cast<COLOR16>(GetGValue(bottom) << 8), static_cast<COLOR16>(GetBValue(bottom) << 8),
         0},
    };
    GRADIENT_RECT gradient{0, 1};
    GradientFill(dc, vertices, 2, &gradient, 1, GRADIENT_FILL_RECT_V);
}

void DrawTextIn(HDC dc, HFONT font, COLORREF color, const std::wstring& text, RECT rect,
                UINT format) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), static_cast<int>(text.size()), &rect,
              format | DT_SINGLELINE | DT_NOPREFIX | DT_VCENTER);
    SelectObject(dc, old);
}

int CALLBACK NoteFontFound(const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM found) {
    *reinterpret_cast<bool*>(found) = true;
    return 0;
}

bool FontInstalled(const wchar_t* face) {
    LOGFONTW query{};
    query.lfCharSet = DEFAULT_CHARSET;
    wcsncpy_s(query.lfFaceName, face, _TRUNCATE);
    bool found = false;
    HDC dc = GetDC(nullptr);
    EnumFontFamiliesExW(dc, &query, NoteFontFound, reinterpret_cast<LPARAM>(&found), 0);
    ReleaseDC(nullptr, dc);
    return found;
}

// JhengHei has no Ext-B glyphs and links to no font that has them
const wchar_t* ExtensionFontFace() {
    static const wchar_t* face = [] {
        for (const wchar_t* candidate : {L"MingLiU-ExtB", L"SimSun-ExtB"})
            if (FontInstalled(candidate)) return candidate;
        return static_cast<const wchar_t*>(nullptr);
    }();
    return face;
}

// Plane 2 only: emoji and Plane 3 keep the fallback that already draws them
bool IsPlaneTwoLead(wchar_t c) { return c >= 0xD840 && c <= 0xD87F; }

// runs that alternate between Plane 2 characters and everything else
std::vector<std::pair<std::wstring, bool>> PlaneRuns(const std::wstring& text) {
    std::vector<std::pair<std::wstring, bool>> runs;
    for (size_t index = 0; index < text.size(); ++index) {
        const bool planeTwo = IsPlaneTwoLead(text[index]) && index + 1 < text.size() &&
                              text[index + 1] >= 0xDC00 && text[index + 1] <= 0xDFFF;
        if (runs.empty() || runs.back().second != planeTwo) runs.push_back({{}, planeTwo});
        runs.back().first += text[index];
        if (planeTwo) runs.back().first += text[++index];
    }
    return runs;
}

bool HasSupplementary(const std::wstring& text) {
    return std::any_of(text.begin(), text.end(), IsPlaneTwoLead);
}

int CandidateTextWidth(HDC dc, HFONT font, HFONT extension, const std::wstring& text) {
    if (!extension || !HasSupplementary(text)) return TextWidth(dc, font, text);
    int width = 0;
    for (const auto& run : PlaneRuns(text))
        width += TextWidth(dc, run.second ? extension : font, run.first);
    return width;
}

void DrawCandidateText(HDC dc, HFONT font, HFONT extension, COLORREF color,
                       const std::wstring& text, RECT rect, UINT format) {
    if (!extension || !HasSupplementary(text)) {
        DrawTextIn(dc, font, color, text, rect, format);
        return;
    }
    // every caller draws candidates left-aligned
    LONG left = rect.left;
    for (const auto& run : PlaneRuns(text)) {
        if (left >= rect.right) break;
        RECT runRect{left, rect.top, rect.right, rect.bottom};
        DrawTextIn(dc, run.second ? extension : font, color, run.first, runRect,
                   DT_LEFT | (format & DT_END_ELLIPSIS));
        left += TextWidth(dc, run.second ? extension : font, run.first);
    }
}

}  // namespace

CandidateWindow::~CandidateWindow() {
    if (window_) DestroyWindow(window_);
    releaseFonts();
}

int CandidateWindow::scale(int value) const {
    return MulDiv(value, static_cast<int>(dpi_), USER_DEFAULT_SCREEN_DPI);
}

int CandidateWindow::textLeft() const {
    return scale(kKeyLeft) + keyWidth_ + scale(kKeyTextGap);
}

int CandidateWindow::arrowLeft() const {
    // centered over the key badges
    return scale(kKeyLeft) + (keyWidth_ - scale(kArrowSize)) / 2;
}

bool CandidateWindow::ensureWindowClass() {
    std::call_once(g_windowClassOnce, [] {
        WNDCLASSEXW windowClass{};
        windowClass.cbSize = sizeof(windowClass);
        windowClass.hInstance = g_module;
        windowClass.lpfnWndProc = CandidateWindow::WindowProc;
        windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        windowClass.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
        windowClass.lpszClassName = kCandidateWindowClass;
        g_windowClassRegistered = RegisterClassExW(&windowClass) != 0 ||
                                  GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    });
    return g_windowClassRegistered;
}

void CandidateWindow::ensureWindow(HWND owner) {
    if (window_ || !ensureWindowClass()) return;
    window_ = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
                              kCandidateWindowClass, L"", WS_POPUP, 0, 0, 1, 1, owner,
                              nullptr, g_module, this);
}

void CandidateWindow::releaseFonts() {
    for (HFONT* font : {&candidateFont_, &extensionFont_, &keyFont_, &indicatorFont_, &hintFont_,
                        &promptFont_}) {
        if (*font) DeleteObject(*font);
        *font = nullptr;
    }
}

void CandidateWindow::updateFonts(UINT dpi) {
    if (candidateFont_ && dpi_ == dpi && fontPoints_ == candidateFontSize_) return;
    releaseFonts();
    dpi_ = dpi;
    fontPoints_ = candidateFontSize_;
    candidateFont_ = MakeFont(L"Microsoft JhengHei", fontPoints_, FW_BOLD, dpi);
    if (const wchar_t* face = ExtensionFontFace())
        extensionFont_ = MakeFont(face, fontPoints_, FW_BOLD, dpi);
    // the key numbers are as large as the candidates; the page indicator follows at two thirds
    keyFont_ = MakeFont(L"Arial", fontPoints_, FW_BOLD, dpi);
    indicatorFont_ = MakeFont(L"Arial", std::max(9, fontPoints_ * 2 / 3), FW_BOLD, dpi);
    hintFont_ = MakeFont(L"Microsoft JhengHei", 9, FW_NORMAL, dpi);
    // tone marks are hard to tell apart any smaller
    promptFont_ = MakeFont(L"Microsoft JhengHei", std::max(11, fontPoints_ * 2 / 3), FW_NORMAL, dpi);

    HDC dc = GetDC(window_);
    HGDIOBJ old = SelectObject(dc, candidateFont_);
    TEXTMETRICW metrics{};
    GetTextMetricsW(dc, &metrics);
    SelectObject(dc, keyFont_);
    TEXTMETRICW keyMetrics{};
    GetTextMetricsW(dc, &keyMetrics);
    SelectObject(dc, promptFont_);
    TEXTMETRICW promptMetrics{};
    GetTextMetricsW(dc, &promptMetrics);
    SelectObject(dc, old);
    ReleaseDC(window_, dc);
    rowHeight_ = metrics.tmHeight + scale(4);
    promptHeaderHeight_ = promptMetrics.tmHeight + scale(kBorderWidth + kPromptMargin * 2);
    // a badge around the digits' height; at BICandidateForm's 8-point keys that is its 12 pixels
    const int digitHeight = keyMetrics.tmAscent - keyMetrics.tmInternalLeading;
    keyHeight_ = std::clamp(digitHeight + scale(kKeyPadding), scale(kKeySize),
                            std::max(scale(kKeySize), rowHeight_ - scale(2)));
    keyWidth_ = keyHeight_;
}

SIZE CandidateWindow::measure() {
    HDC dc = GetDC(window_);
    SIZE size{};
    candidateRects_.clear();
    rectIndexes_.clear();
    // square unless a key is wider than its digits, a letter key such as W say
    keyWidth_ = keyHeight_;
    for (const EngineCandidate& candidate : candidates_)
        keyWidth_ = std::max(keyWidth_, TextWidth(dc, keyFont_, candidate.selectionKey) +
                                            scale(kKeyPadding));
    if (!message_.empty()) {
        size.cx = TextWidth(dc, candidateFont_, message_) + scale(kMessagePadding) * 2;
        size.cy = rowHeight_ + scale(kMessagePadding);
    } else if (completion_) {
        int left = scale(kMessagePadding);
        const int top = scale(22);
        for (const auto& candidate : candidates_) {
            const int width =
                CandidateTextWidth(dc, candidateFont_, extensionFont_, candidate.text) + scale(20);
            rectIndexes_.push_back(firstIndex_ + candidateRects_.size());
            candidateRects_.push_back({left, top, left + width, top + rowHeight_});
            left += width;
        }
        size.cx = std::max(left + scale(kMessagePadding),
            TextWidth(dc, hintFont_, L"TAB選取，shift+TAB切換") + scale(16));
        size.cy = top + rowHeight_ + scale(kMessagePadding);
    } else if (horizontal_) {
        // one row of keyed candidates, the page indicator at its end
        const int margin = scale(kBorderWidth + 2);
        const int prompt = promptWidth(dc);
        const int top = prompt ? headerHeight() : margin;
        int left = scale(kBorderWidth + 2);
        for (const auto& candidate : candidates_) {
            const int width = keyWidth_ + scale(kHorizontalKeyGap + kHorizontalCellPadding * 2) +
                              CandidateTextWidth(dc, candidateFont_, extensionFont_, candidate.text);
            rectIndexes_.push_back(firstIndex_ + candidateRects_.size());
            candidateRects_.push_back({left, top, left + width, top + rowHeight_});
            left += width;
        }
        size.cx = left + TextWidth(dc, indicatorFont_, pageIndicator()) +
                  scale(kHorizontalCellPadding + kIndicatorRightMargin);
        if (prompt) size.cx = std::max<LONG>(size.cx, prompt + scale(kKeyLeft) * 2);
        size.cy = top + rowHeight_ + margin;
    } else if (expanded_) {
        // every column fits its own text
        const size_t first = expandedFirstPage_ * candidatesPerPage_;
        const size_t last = std::min(allCandidates_.size(),
                                     first + expandedPageCount_ * candidatesPerPage_);
        const int top = headerHeight();
        int left = 0;
        for (size_t columnStart = first; columnStart < last; columnStart += candidatesPerPage_) {
            const size_t columnEnd = std::min(last, columnStart + candidatesPerPage_);
            int width = 0;
            for (size_t index = columnStart; index < columnEnd; ++index)
                width = std::max(width, CandidateTextWidth(dc, candidateFont_, extensionFont_,
                                                           allCandidates_[index]) +
                                            textLeft() + scale(6));
            // the right-aligned page indicator ends under the last column, and when that column
            // is the current page the down arrow is under it too
            if (columnStart + candidatesPerPage_ >= last)
                width = std::max(width, arrowLeft() + scale(kArrowSize + kKeyTextGap) +
                                            TextWidth(dc, indicatorFont_, pageIndicator()));
            for (size_t index = columnStart; index < columnEnd; ++index) {
                const int y = top + static_cast<int>(index - columnStart) * rowHeight_;
                rectIndexes_.push_back(index);
                candidateRects_.push_back({left, y, left + width, y + rowHeight_});
            }
            left += width;
        }
        size.cx = left + scale(kBorderWidth) + (hasMorePages() ? scale(kMorePagesWidth) : 0);
        size.cx = std::max<LONG>(size.cx, textLeft() + promptWidth(dc));
        size.cy = headerHeight() + rowHeight_ * static_cast<int>(candidatesPerPage_ + 1);
    } else {
        int width = scale(kMinimumWidth);
        for (const EngineCandidate& candidate : candidates_) {
            width = std::max(width, CandidateTextWidth(dc, candidateFont_, extensionFont_,
                                                       candidate.text) +
                                        textLeft() + scale(kTextRightPadding));
        }
        width = std::max(width, TextWidth(dc, indicatorFont_, pageIndicator()) + textLeft());
        if (const int prompt = promptWidth(dc))
            width = std::max(width, textLeft() + prompt);
        size.cx = width;
        // sized for a full page plus the indicator row, so paging never resizes it
        size.cy = headerHeight() + rowHeight_ * static_cast<int>(candidatesPerPage_ + 1);
        const int top = headerHeight();
        for (size_t index = 0; index < candidates_.size(); ++index) {
            const int y = top + static_cast<int>(index) * rowHeight_;
            rectIndexes_.push_back(firstIndex_ + index);
            candidateRects_.push_back({0, y, width, y + rowHeight_});
        }
    }
    ReleaseDC(window_, dc);
    return size;
}

void CandidateWindow::place(HWND owner, const RECT& textRect) {
    SetWindowLongPtrW(window_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(owner));
    UINT dpi = owner ? GetDpiForWindow(owner) : 0;
    if (!dpi) dpi = GetDpiForWindow(window_);
    updateFonts(dpi ? dpi : USER_DEFAULT_SCREEN_DPI);
    const SIZE size = measure();

    int x = textRect.left;
    // phrase suggestions sit above the text, selection lists below it
    int y = completion_ ? textRect.top - size.cy - scale(kAnchorGap)
                        : textRect.bottom + scale(kAnchorGap);
    HMONITOR monitor = MonitorFromRect(&textRect, MONITOR_DEFAULTTONEAREST);
    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    if (GetMonitorInfoW(monitor, &monitorInfo)) {
        const RECT& work = monitorInfo.rcWork;
        if (x + size.cx > work.right) x = work.right - size.cx;
        if (completion_ && y < work.top)
            y = textRect.bottom + scale(kAnchorGap);
        else if (!completion_ && y + size.cy > work.bottom)
            y = textRect.top - size.cy - scale(kAnchorGap);
        y = std::min(y, static_cast<int>(work.bottom - size.cy));
        x = std::max(x, static_cast<int>(work.left));
        y = std::max(y, static_cast<int>(work.top));
    }
    SetWindowPos(window_, HWND_TOPMOST, x, y, size.cx, size.cy,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(window_, nullptr, FALSE);
    NotifyWinEvent(EVENT_OBJECT_IME_SHOW, window_, OBJID_CLIENT, CHILDID_SELF);
}

void CandidateWindow::applySettings() {
    const FrontendSettings settings = CurrentFrontendSettings();
    palette_ = PaletteFor(settings);
    chrome_ = ChromeFor(palette_);
    candidateFontSize_ = settings.candidateFontSize;
}

void CandidateWindow::show(HWND owner, const RECT& textRect, const EngineResult& result) {
    horizontal_ = result.horizontalCandidates;
    completion_ = horizontal_ && result.phraseCompletion;
    candidates_ = result.candidates;
    highlightedIndex_ = result.highlightedCandidate;
    candidatesPerPage_ = std::max(result.candidatesPerPage, candidates_.size());
    page_ = result.candidatePage;
    pageCount_ = result.candidatePageCount;
    firstIndex_ = page_ ? (page_ - 1) * result.candidatesPerPage : 0;
    expanded_ = result.candidatesExpanded && !horizontal_ && candidatesPerPage_ > 0;
    expandedFirstPage_ = result.expandedFirstPage;
    expandedPageCount_ = result.expandedPageCount;
    allCandidates_ = expanded_ ? result.allCandidates : std::vector<std::wstring>();
    applySettings();
    message_.clear();
    ensureWindow(owner);
    if (!window_ || candidates_.empty()) {
        hide();
        return;
    }
    place(owner, textRect);
}

void CandidateWindow::showMessage(HWND owner, const RECT& textRect, const std::wstring& message) {
    horizontal_ = false;
    completion_ = false;
    expanded_ = false;
    candidates_.clear();
    message_ = message;
    applySettings();
    ensureWindow(owner);
    if (!window_ || message_.empty()) {
        hide();
        return;
    }
    place(owner, textRect);
}

void CandidateWindow::hide() {
    if (window_ && IsWindowVisible(window_)) {
        ShowWindow(window_, SW_HIDE);
        NotifyWinEvent(EVENT_OBJECT_IME_HIDE, window_, OBJID_CLIENT, CHILDID_SELF);
    }
    candidates_.clear();
    allCandidates_.clear();
    message_.clear();
    candidateRects_.clear();
    rectIndexes_.clear();
    select_ = {};
}

LRESULT CALLBACK CandidateWindow::WindowProc(HWND window, UINT message, WPARAM wparam,
                                             LPARAM lparam) {
    auto* self = reinterpret_cast<CandidateWindow*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lparam);
        self = static_cast<CandidateWindow*>(create->lpCreateParams);
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (self) return self->handleMessage(message, wparam, lparam);
    return DefWindowProcW(window, message, wparam, lparam);
}

LRESULT CandidateWindow::handleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case WM_ERASEBKGND:
            return 1;
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONUP: {
            const POINT point{static_cast<short>(LOWORD(lparam)), static_cast<short>(HIWORD(lparam))};
            for (size_t index = 0; index < candidateRects_.size(); ++index) {
                if (PtInRect(&candidateRects_[index], point) && select_) {
                    auto callback = select_;
                    callback(rectIndexes_[index]);
                    break;
                }
            }
            return 0;
        }
        case WM_PAINT:
            paint();
            return 0;
        case WM_DPICHANGED: {
            const auto* suggested = reinterpret_cast<const RECT*>(lparam);
            updateFonts(HIWORD(wparam));
            const SIZE size = measure();
            SetWindowPos(window_, nullptr, suggested->left, suggested->top, size.cx, size.cy,
                         SWP_NOACTIVATE | SWP_NOZORDER);
            InvalidateRect(window_, nullptr, FALSE);
            return 0;
        }
        case WM_NCDESTROY: {
            HWND destroyedWindow = window_;
            window_ = nullptr;
            return DefWindowProcW(destroyedWindow, message, wparam, lparam);
        }
        default:
            return DefWindowProcW(window_, message, wparam, lparam);
    }
}

void CandidateWindow::paint() {
    PAINTSTRUCT paintStruct{};
    HDC target = BeginPaint(window_, &paintStruct);
    RECT client{};
    GetClientRect(window_, &client);

    // drawn off screen first, or every key press flickers the panel
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    SetBkMode(dc, TRANSPARENT);

    FillSolid(dc, client, palette_.background);
    if (palette_.usePattern) {
        // HatchStyle.NarrowHorizontal: a line on every other row
        for (LONG row = 0; row < client.bottom; row += 2) {
            const RECT line{0, row, client.right, row + 1};
            FillSolid(dc, line, palette_.pattern);
        }
    }
    if (!message_.empty()) {
        paintMessage(dc, client);
    } else if (expanded_) {
        paintExpanded(dc, client);
    } else {
        paintCandidates(dc, client);
    }
    HBRUSH border = CreateSolidBrush(kBorderColor);
    FrameRect(dc, &client, border);
    DeleteObject(border);

    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    EndPaint(window_, &paintStruct);
}

void CandidateWindow::paintMessage(HDC dc, const RECT& client) {
    RECT text = client;
    InflateRect(&text, -scale(kMessagePadding), 0);
    DrawTextIn(dc, candidateFont_, palette_.foreground, message_, text, DT_LEFT);
}

void CandidateWindow::paintCandidates(HDC dc, const RECT& client) {
    if (completion_) {
        const RECT hint{scale(8), 0, client.right - scale(8), scale(22)};
        DrawTextIn(dc, hintFont_, palette_.foreground, L"TAB選取，shift+TAB切換", hint, DT_LEFT);
        for (size_t index = 0; index < candidateRects_.size(); ++index) {
            RECT rect = candidateRects_[index];
            const bool highlighted = index == highlightedIndex_;
            if (highlighted) FillGradient(dc, rect, palette_.highlight, palette_.highlightEnd);
            InflateRect(&rect, -scale(10), 0);
            DrawCandidateText(dc, candidateFont_, extensionFont_,
                              highlighted ? kHighlightForegroundColor : palette_.foreground,
                              candidates_[index].text, rect, DT_LEFT);
        }
        return;
    }
    if (horizontal_) {
        for (size_t index = 0; index < candidateRects_.size(); ++index) {
            const RECT& cell = candidateRects_[index];
            const bool highlighted = index == highlightedIndex_;
            if (highlighted) FillGradient(dc, cell, palette_.highlight, palette_.highlightEnd);
            const int keyLeft = cell.left + scale(kHorizontalCellPadding);
            paintKey(dc, keyLeft, cell.top, candidates_[index].selectionKey, highlighted);
            const RECT textRect{keyLeft + keyWidth_ + scale(kHorizontalKeyGap), cell.top,
                                cell.right, cell.bottom};
            DrawCandidateText(dc, candidateFont_, extensionFont_,
                              highlighted ? kHighlightForegroundColor : palette_.foreground,
                              candidates_[index].text, textRect, DT_LEFT);
        }
        const LONG indicatorLeft = candidateRects_.empty() ? 0 : candidateRects_.back().right;
        const LONG rowTop = candidateRects_.empty() ? 0 : candidateRects_.back().top;
        const RECT indicatorRect{indicatorLeft, rowTop, client.right - scale(kIndicatorRightMargin),
                                 rowTop + rowHeight_};
        DrawTextIn(dc, indicatorFont_, chrome_.indicator, pageIndicator(), indicatorRect, DT_RIGHT);
        paintPrompt(dc, client, scale(kKeyLeft));
        return;
    }
    const int top = headerHeight();

    for (size_t index = 0; index < candidates_.size(); ++index) {
        const int rowTop = top + static_cast<int>(index) * rowHeight_;
        const bool highlighted = index == highlightedIndex_;
        if (highlighted) {
            const RECT bar{scale(kBorderWidth + 3), rowTop,
                           client.right - scale(kBorderWidth + 7), rowTop + rowHeight_};
            FillGradient(dc, bar, palette_.highlight, palette_.highlightEnd);
        }

        paintKey(dc, scale(kKeyLeft), rowTop, candidates_[index].selectionKey, highlighted);

        const RECT textRect{textLeft(), rowTop, client.right, rowTop + rowHeight_};
        DrawCandidateText(dc, candidateFont_, extensionFont_,
                          highlighted ? kHighlightForegroundColor : palette_.foreground,
                          candidates_[index].text, textRect, DT_LEFT);
    }

    paintPrompt(dc, client, textLeft());
    paintIndicator(dc, client, top + static_cast<int>(candidatesPerPage_) * rowHeight_,
                   arrowLeft());
}

void CandidateWindow::paintKey(HDC dc, int left, int rowTop, const std::wstring& key,
                               bool highlighted) {
    // a square with its corners notched, as Utilities.DrawBezelPath draws it
    const int width = keyWidth_;
    const int height = keyHeight_;
    const int notch = std::max(1, scale(1));
    const int keyTop = rowTop + (rowHeight_ - height) / 2;
    const POINT bezel[] = {
        {left + notch, keyTop},         {left + width - notch, keyTop},
        {left + width, keyTop + notch}, {left + width, keyTop + height - notch},
        {left + width - notch, keyTop + height},
        {left + notch, keyTop + height}, {left, keyTop + height - notch},
        {left, keyTop + notch},
    };
    FillPolygon(dc, bezel, static_cast<int>(std::size(bezel)),
                highlighted ? chrome_.keyHighlightBackground : chrome_.keyBackground);
    const RECT keyRect{left, keyTop, left + width + 1, keyTop + height + 1};
    DrawTextIn(dc, keyFont_, chrome_.keyForeground, key, keyRect, DT_CENTER);
}

void CandidateWindow::paintExpanded(HDC dc, const RECT& client) {
    const size_t currentColumn = page_ - 1 - expandedFirstPage_;
    int arrowsLeft = arrowLeft();
    for (size_t rect = 0; rect < candidateRects_.size(); ++rect) {
        const RECT& cell = candidateRects_[rect];
        const size_t column = rect / candidatesPerPage_;
        const size_t row = rect % candidatesPerPage_;
        const bool active = column == currentColumn;
        // the page arrows sit over the key column of the current page
        if (active && row == 0) arrowsLeft = cell.left + arrowLeft();
        const bool highlighted = active && row == highlightedIndex_;
        if (highlighted) {
            const RECT bar{cell.left + scale(kBorderWidth + 3), cell.top,
                           cell.right - scale(2), cell.bottom};
            FillGradient(dc, bar, palette_.highlight, palette_.highlightEnd);
        }
        // only the current column answers to the selection keys
        if (active && row < candidates_.size())
            paintKey(dc, cell.left + scale(kKeyLeft), cell.top, candidates_[row].selectionKey,
                     highlighted);
        const RECT textRect{cell.left + textLeft(), cell.top, cell.right, cell.bottom};
        DrawCandidateText(dc, candidateFont_, extensionFont_,
                          highlighted ? kHighlightForegroundColor
                                      : active ? palette_.foreground : chrome_.indicator,
                          allCandidates_[rectIndexes_[rect]], textRect, DT_LEFT | DT_END_ELLIPSIS);
    }
    if (hasMorePages() && !candidateRects_.empty()) {
        const int size = scale(kArrowSize);
        const int left = candidateRects_.back().right + scale(2);
        const int middle = headerHeight() +
                           static_cast<int>(candidatesPerPage_) * rowHeight_ / 2;
        const POINT more[] = {{left, middle - size / 2}, {left + size / 2, middle},
                              {left, middle + size / 2}};
        FillPolygon(dc, more, 3, chrome_.indicator);
    }
    paintPrompt(dc, client, textLeft());
    paintIndicator(dc, client,
                   headerHeight() + static_cast<int>(candidatesPerPage_) * rowHeight_,
                   arrowsLeft);
}

int CandidateWindow::headerHeight() const {
    const bool prompted =
        std::any_of(candidates_.begin(), candidates_.end(),
                    [](const EngineCandidate& candidate) { return !candidate.prompt.empty(); });
    return prompted ? promptHeaderHeight_ : scale(kHeaderHeight);
}

// the page's widest, so moving the highlight never resizes the window
int CandidateWindow::promptWidth(HDC dc) const {
    int width = 0;
    for (const EngineCandidate& candidate : candidates_)
        if (!candidate.prompt.empty())
            width = std::max(width, TextWidth(dc, promptFont_, candidate.prompt) + scale(kKeyTextGap));
    return width;
}

void CandidateWindow::paintPrompt(HDC dc, const RECT& client, int left) {
    if (highlightedIndex_ >= candidates_.size() || candidates_[highlightedIndex_].prompt.empty())
        return;
    const RECT rect{left, scale(kBorderWidth), client.right, headerHeight()};
    DrawTextIn(dc, promptFont_, palette_.foreground, candidates_[highlightedIndex_].prompt, rect,
               DT_LEFT);
}

std::wstring CandidateWindow::pageIndicator() const {
    return L"(" + std::to_wstring(page_) + L"/" + std::to_wstring(pageCount_) + L")";
}

void CandidateWindow::paintIndicator(HDC dc, const RECT& client, int footerTop, int arrowsLeft) {
    const std::wstring indicator = pageIndicator();
    const RECT indicatorRect{0, footerTop, client.right - scale(kIndicatorRightMargin),
                             footerTop + rowHeight_};
    DrawTextIn(dc, indicatorFont_, chrome_.indicator, indicator, indicatorRect, DT_RIGHT);

    if (pageCount_ > 1) {
        const int left = arrowsLeft;
        const int size = scale(kArrowSize);
        const int upTop = scale(kArrowTop);
        // over a later column it would cover the reading
        const int upLeft = promptWidth(dc) ? arrowLeft() : left;
        const POINT up[] = {{upLeft, upTop + size}, {upLeft + size, upTop + size},
                            {upLeft + size / 2, upTop}};
        FillPolygon(dc, up, 3, chrome_.indicator);
        const int downTop = footerTop + (rowHeight_ - size) / 2;
        const POINT down[] = {{left, downTop}, {left + size, downTop},
                              {left + size / 2, downTop + size}};
        FillPolygon(dc, down, 3, chrome_.indicator);
    }
}

}  // namespace ChiaKey::WindowsTsf
