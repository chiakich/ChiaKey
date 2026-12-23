#pragma once

#include <Windows.h>

#include <string>
#include <functional>
#include <vector>

#include "CandidateStyle.h"
#include "ChiaKeyEngine.h"

namespace ChiaKey::WindowsTsf {

// after Yahoo! KeyKey's BICandidateForm (Loaders/Windows-IMM/BaseIMEUI)
class CandidateWindow final {
public:
    CandidateWindow() = default;
    ~CandidateWindow();

    CandidateWindow(const CandidateWindow&) = delete;
    CandidateWindow& operator=(const CandidateWindow&) = delete;

    void show(HWND owner, const RECT& textRect, const EngineResult& result);
    void showMessage(HWND owner, const RECT& textRect, const std::wstring& message);
    void hide();
    bool isVisible() const { return window_ && IsWindowVisible(window_); }
    // receives an absolute index into EngineResult::allCandidates
    void setSelectionCallback(std::function<void(size_t)> callback) { select_ = std::move(callback); }

private:
    friend struct TextServiceFocusTest;
    static bool ensureWindowClass();
    static LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT handleMessage(UINT message, WPARAM wparam, LPARAM lparam);
    void place(HWND owner, const RECT& textRect);
    void paint();
    void paintCandidates(HDC dc, const RECT& client);
    void paintMessage(HDC dc, const RECT& client);
    void paintExpanded(HDC dc, const RECT& client);
    void paintKey(HDC dc, int left, int rowTop, const std::wstring& key, bool highlighted);
    void paintPrompt(HDC dc, const RECT& client, int left);
    int promptWidth(HDC dc) const;
    int headerHeight() const;
    void paintIndicator(HDC dc, const RECT& client, int footerTop, int arrowsLeft);
    void ensureWindow(HWND owner);
    void updateFonts(UINT dpi);
    void applySettings();
    void releaseFonts();
    SIZE measure();
    bool hasMorePages() const { return expanded_ && expandedFirstPage_ + expandedPageCount_ < pageCount_; }
    std::wstring pageIndicator() const;
    int scale(int value) const;
    // where a row's candidate text starts, past its key
    int textLeft() const;
    // where the page arrows start, over the key column
    int arrowLeft() const;

    HWND window_ = nullptr;
    HFONT candidateFont_ = nullptr;
    // Ext-B candidates, when a font with those glyphs is installed
    HFONT extensionFont_ = nullptr;
    HFONT keyFont_ = nullptr;
    HFONT indicatorFont_ = nullptr;
    UINT dpi_ = USER_DEFAULT_SCREEN_DPI;
    int rowHeight_ = 0;
    int promptHeaderHeight_ = 0;
    // the selection-key badge, sized from keyFont_: its height, and its width for the keys shown
    int keyHeight_ = 0;
    int keyWidth_ = 0;
    int candidateFontSize_ = 12;
    // the size the current fonts were made at
    int fontPoints_ = 0;
    CandidatePalette palette_;
    CandidateChrome chrome_ = ChromeFor(CandidatePalette());

    std::vector<EngineCandidate> candidates_;
    size_t highlightedIndex_ = 0;
    size_t candidatesPerPage_ = 0;
    size_t page_ = 0;
    size_t pageCount_ = 0;
    std::wstring message_;
    bool horizontal_ = false;
    bool completion_ = false;
    bool expanded_ = false;
    size_t firstIndex_ = 0;
    size_t expandedFirstPage_ = 0;
    size_t expandedPageCount_ = 0;
    std::vector<std::wstring> allCandidates_;
    HFONT hintFont_ = nullptr;
    HFONT promptFont_ = nullptr;
    std::vector<RECT> candidateRects_;
    // absolute candidate index of each rect
    std::vector<size_t> rectIndexes_;
    std::function<void(size_t)> select_;
};

}  // namespace ChiaKey::WindowsTsf
