#pragma once
#include <windows.h>
#include <string>
#include <memory>
#include <atomic>
#include "summary.h"
#include "deadlines.h"

namespace ddl
{
bool PrepareImage(const std::wstring& path, HBITMAP clipboard, std::string& jpeg);

struct Extraction
{
    const Time reference = Now(); // Click time, before OCR or a network round trip.
    std::atomic<bool> ready{false};
    std::wstring rows, error, recognized;
};

// The worker owns the request and its result. No callbacks into closed windows.
std::shared_ptr<Extraction> ExtractAsync(std::wstring text, std::string jpeg,
                                         bool useAi, AiApiSettings settings);
}
