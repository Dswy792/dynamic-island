#pragma once
#include <windows.h>
#include <string>

namespace panelui
{
struct Palette
{
    COLORREF bg, surface, hover, text, muted, mint, onMint, active, lilac, purple, peach, red;
};
Palette Colors();
void ApplyFrame(HWND window);

enum class Icon { Calendar, Clock, Bell, Screen, Sparkle, Picture, Plus, Back, Close,
                  Check, Down, Next, Trash, Circle, Undo, Power, Info, Maximize, Restore };
void Fill(HDC dc, RECT r, COLORREF color, int radius = 0);
void Glyph(HDC dc, RECT r, Icon icon, COLORREF color);
void Label(HDC dc, RECT r, const std::wstring& text, int pixels, COLORREF color,
           bool bold = false, UINT align = DT_LEFT);

// A destructive prompt always offers Cancel first, including on Enter.
bool Prompt(HWND owner, const std::wstring& title, const std::wstring& body,
            const wchar_t* action, Icon icon, bool destructive = false);
void RefreshPrompts();
}
