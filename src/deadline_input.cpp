#include "deadline_input.h"
#include "deadlines.h"

#include <wincodec.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include <algorithm>
#include <cwctype>
#include <thread>

#pragma comment(lib, "windowscodecs.lib")

namespace ddl
{
bool PrepareImage(const std::wstring& path, HBITMAP clipboard, std::string& jpeg)
try
{
    using namespace winrt;
    auto factory = create_instance<IWICImagingFactory>(CLSID_WICImagingFactory);
    com_ptr<IWICBitmapSource> source;
    if (clipboard)
    {
        com_ptr<IWICBitmap> bitmap;
        check_hresult(factory->CreateBitmapFromHBITMAP(clipboard, nullptr, WICBitmapIgnoreAlpha,
                                                       bitmap.put()));
        source = bitmap;
    }
    else
    {
        com_ptr<IWICBitmapDecoder> decoder;
        check_hresult(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
                      WICDecodeMetadataCacheOnDemand, decoder.put()));
        com_ptr<IWICBitmapFrameDecode> frame;
        check_hresult(decoder->GetFrame(0, frame.put()));
        source = frame;
    }
    UINT w = 0, h = 0;
    check_hresult(source->GetSize(&w, &h));
    if (!w || !h || static_cast<uint64_t>(w) * h > 24000000) return false;
    if (std::max(w, h) > 1600)
    {
        const auto longest = std::max(w, h);
        w = std::max(1u, w * 1600 / longest);
        h = std::max(1u, h * 1600 / longest);
        com_ptr<IWICBitmapScaler> scaler;
        check_hresult(factory->CreateBitmapScaler(scaler.put()));
        check_hresult(scaler->Initialize(source.get(), w, h, WICBitmapInterpolationModeLinear));
        source = scaler;
    }
    // Re-encode only pixels. Do not upload original EXIF/GPS or keep a bitmap.
    com_ptr<IStream> stream;
    check_hresult(CreateStreamOnHGlobal(nullptr, TRUE, stream.put()));
    com_ptr<IWICBitmapEncoder> encoder;
    check_hresult(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, encoder.put()));
    check_hresult(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache));
    com_ptr<IWICBitmapFrameEncode> frame;
    check_hresult(encoder->CreateNewFrame(frame.put(), nullptr));
    check_hresult(frame->Initialize(nullptr));
    check_hresult(frame->SetSize(w, h));
    auto format = GUID_WICPixelFormat24bppBGR;
    check_hresult(frame->SetPixelFormat(&format));
    com_ptr<IWICBitmapSource> converted;
    check_hresult(WICConvertBitmapSource(format, source.get(), converted.put()));
    check_hresult(frame->WriteSource(converted.get(), nullptr));
    check_hresult(frame->Commit());
    check_hresult(encoder->Commit());
    STATSTG stat{};
    check_hresult(stream->Stat(&stat, STATFLAG_NONAME));
    if (!stat.cbSize.QuadPart || stat.cbSize.QuadPart > 4 * 1024 * 1024) return false;
    std::string bytes(stat.cbSize.LowPart, '\0');
    check_hresult(stream->Seek({}, STREAM_SEEK_SET, nullptr));
    ULONG read = 0;
    check_hresult(stream->Read(bytes.data(), stat.cbSize.LowPart, &read));
    if (read != bytes.size()) return false;
    jpeg.swap(bytes);
    return true;
}
catch (...) { return false; }

namespace
{
std::wstring Recognize(const std::string& jpeg)
{
    using namespace winrt::Windows::Media::Ocr;
    using namespace winrt::Windows::Storage::Streams;
    using namespace winrt::Windows::Graphics::Imaging;
    auto engine = OcrEngine::TryCreateFromUserProfileLanguages();
    if (!engine) return {};
    InMemoryRandomAccessStream stream;
    DataWriter writer(stream);
    const auto first = reinterpret_cast<const uint8_t*>(jpeg.data());
    writer.WriteBytes({first, first + jpeg.size()});
    writer.StoreAsync().get();
    writer.DetachStream();
    stream.Seek(0);
    auto decoder = BitmapDecoder::CreateAsync(stream).get();
    auto bitmap = decoder.GetSoftwareBitmapAsync(BitmapPixelFormat::Bgra8,
                                                  BitmapAlphaMode::Premultiplied).get();
    const auto result = engine.RecognizeAsync(bitmap).get();
    std::wstring text;
    for (const auto& line : result.Lines())
    {
        // Windows OCR may insert spaces between Chinese characters and digits.
        std::wstring source(line.Text()), raw;
        for (auto& ch : source) if (ch == L'：') ch = L':';
        for (size_t i = 0; i < source.size(); ++i)
        {
            if (source[i] == L' ' && i && i + 1 < source.size() &&
                (source[i - 1] >= 0x3000 || source[i + 1] >= 0x3000 ||
                 source[i - 1] == L':' || source[i + 1] == L':'))
                continue;
            raw += source[i];
        }
        for (size_t i = 0; i < raw.size(); ++i)
        {
            if (i && i + 1 < raw.size())
            {
                const wchar_t before = raw[i - 1], after = raw[i + 1];
                const bool betweenDigits = iswdigit(before) && iswdigit(after);
                if (betweenDigits && (raw[i] == L'一' || raw[i] == L'—' || raw[i] == L'–'))
                    raw[i] = L'-';
                if (raw[i] == L' ')
                {
                    const bool beforeClock = (i + 2 < raw.size() && raw[i + 2] == L':') ||
                        (i + 3 < raw.size() && raw[i + 3] == L':' && iswdigit(raw[i + 2]));
                    if (betweenDigits && !beforeClock && (i < 2 || !iswdigit(raw[i - 2])))
                        continue;
                }
            }
            text += raw[i];
        }
        text += L"\r\n";
    }
    return text;
}
}

std::shared_ptr<Extraction> ExtractAsync(std::wstring text, std::string jpeg,
                                         bool useAi, AiApiSettings settings)
{
    auto result = std::make_shared<Extraction>();
    const Time now = result->reference;
    try
    {
        std::thread([result, now, text = std::move(text), jpeg = std::move(jpeg),
                     useAi, settings = std::move(settings)]() mutable {
            try
            {
                if (useAi)
                {
                    SYSTEMTIME local{};
                    GetLocalTime(&local);
                    const auto when = LocalTime(now) + L" 星期" + L"日一二三四五六"[local.wDayOfWeek];
                    RequestDeadlineChat(settings, when, text, jpeg, result->rows, result->error);
                }
                else
                {
                    if (!jpeg.empty())
                    {
                        winrt::init_apartment();
                        try { result->recognized = Recognize(jpeg); }
                        catch (...) { result->error = L"本机 OCR 不可用，请安装识别语言或选用视觉 AI"; }
                        winrt::uninit_apartment();
                        if (result->recognized.empty() && result->error.empty())
                            result->error = L"未读到图片文字，可改用支持图片的 AI";
                        text += L"\n" + result->recognized;
                    }
                    if (result->error.empty())
                        result->rows = ExtractLocal(text, now);
                }
                if (result->error.empty() && (result->rows.empty() || result->rows == L"无"))
                    result->error = L"请写明事项和时间，例如「一分钟后交作业」";
                if (result->rows.size() > 30000)
                    result->error = L"结果太长，请分批整理";
            }
            catch (...) { result->error = L"整理失败，请检查输入或分批重试"; }
            result->ready.store(true);
        }).detach();
    }
    catch (...) { result->error = L"无法启动整理，请稍后重试"; result->ready.store(true); }
    return result;
}
}
