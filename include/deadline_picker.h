#pragma once
#include <windows.h>

// The field keeps keyboard focus and owns the committed value. The popup
// only changes that value on a click or Enter.
namespace ddl::picker
{
void Open(HWND field, bool calendar, float scale);
void Close();
bool Active(HWND field = nullptr);
bool Filter(const MSG& msg);
void Refresh();
}
