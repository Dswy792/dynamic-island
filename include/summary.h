#pragma once

#include <windows.h>

#include <string>

// OpenAI-compatible AI endpoint configuration (chat + audio transcription).
struct AiApiSettings
{
    std::wstring baseUrl;      // e.g. https://api.openai.com/v1
    std::wstring apiKey;
    std::wstring sttModel;     // e.g. whisper-1
    std::wstring summaryModel; // e.g. gpt-4o-mini
};

// Use the same model ID in the settings, import panel and outgoing request.
std::wstring ResolveDeadlineModel(const std::wstring& baseUrl, const std::wstring& model);

// Optional image is a bounded JPEG, already resized and stripped of metadata.
bool RequestDeadlineChat(const AiApiSettings& ai, const std::wstring& localNow,
                         const std::wstring& input, const std::string& jpeg,
                         std::wstring& output, std::wstring& error);

// Detailed outcome of a transcription / summary run. The transcript is written
// chunk by chunk (flushed to disk after every successful chunk), so a later
// failure never loses already transcribed speech.
struct SummaryResult
{
    bool transcriptWritten = false;  // 转写.md exists (full or partial)
    bool markdownWritten = false;    // 纪要.md exists
    int transcribedChunks = 0;       // chunks successfully transcribed
    int pendingChunks = 0;           // speech chunks kept for a later re-try
    int droppedSilentChunks = 0;     // failed chunks that were pure silence/noise
    std::wstring pendingDirectory;   // %TEMP%\DynamicIslandRec\pending\<session>
    std::wstring failureSummary;     // short human readable list of kept chunks
};

// Quick pre-flight probe for the local transcription service (v5.6.1).
// Only probes loopback endpoints on port 8000 (the Paraformer deployment):
// GET {origin}/health with short timeouts. Returns false when the service is
// down or unhealthy; non-loopback / non-8000 endpoints always return true
// (the app makes no assumption about their /health route).
bool ProbeLocalTranscriptionHealth(const std::wstring& apiBase,
                                   std::wstring* detail = nullptr);

// Transcribe the given (temporary) audio file (m4a/wav) chunk by chunk and,
// when markdownPath is not empty, summarize the transcript into a Markdown
// meeting note. Large recordings are decoded and split into 16 kHz mono WAV
// chunks in memory so every request stays below the common 25 MB STT limit.
//
// transcriptPath (转写.md) is written incrementally and flushed after each
// chunk. failureNotePath (转写失败说明.txt) is written when a speech chunk
// could not be transcribed after retries; that chunk's WAV is kept under
// %TEMP%\DynamicIslandRec\pending\<session>\ for a later manual re-try.
// markdownPath may be empty for transcript-only runs. No input audio is
// modified or deleted here: the caller owns the temporary audio file.
bool SummaryGenerate(const std::wstring& audioPath, const std::wstring& markdownPath,
                     const AiApiSettings& ai, std::wstring* transcriptOut,
                     std::wstring* errorOut,
                     const std::wstring& transcriptPath = std::wstring(),
                     const std::wstring& failureNotePath = std::wstring(),
                     SummaryResult* resultOut = nullptr);
