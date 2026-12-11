#include "LitePreview.h"

#include <shobjidl.h>
#include <wincodec.h>

#include <algorithm>
#include <cstring>
#include <cwctype>
#include <iterator>
#include <vector>

namespace lpreview {
namespace {

constexpr unsigned long long kMaxTextBytes = 192ull * 1024ull;
constexpr int kMaxTextLines = 6000;

std::wstring lowerExt(const std::wstring& path)
{
    const std::size_t dot = path.find_last_of(L'.');
    const std::size_t slash = path.find_last_of(L"\\/");
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash))
        return {};
    std::wstring ext = path.substr(dot + 1);
    for (wchar_t& c : ext)
        c = static_cast<wchar_t>(::towlower(c));
    return ext;
}

bool inList(const std::wstring& ext, const wchar_t* const* list, std::size_t n)
{
    for (std::size_t i = 0; i < n; ++i)
        if (ext == list[i])
            return true;
    return false;
}

const wchar_t* const kTextExts[] = {
    L"txt", L"md", L"markdown", L"log", L"json", L"jsonc", L"xml", L"yaml", L"yml", L"ini",
    L"cfg", L"conf", L"toml", L"csv", L"tsv", L"c", L"h", L"cc", L"cpp", L"cxx", L"hpp", L"hh",
    L"cs", L"java", L"kt", L"py", L"js", L"mjs", L"ts", L"tsx", L"jsx", L"go", L"rs", L"rb",
    L"php", L"lua", L"pl", L"sh", L"bash", L"zsh", L"ps1", L"bat", L"cmd", L"sql", L"html",
    L"htm", L"css", L"scss", L"less", L"vue", L"svelte", L"cmake", L"gitignore", L"editorconfig",
    L"properties", L"gradle", L"dockerfile", L"makefile", L"srt", L"ass", L"vtt", L"diff", L"patch",
};

const wchar_t* const kImageExts[] = {
    L"png", L"jpg", L"jpeg", L"jpe", L"bmp", L"dib", L"gif", L"webp", L"ico", L"tif", L"tiff",
    L"jfif", L"avif", L"heic", L"heif",
};

const wchar_t* const kThumbExts[] = {
    L"pdf", L"doc", L"docx", L"xls", L"xlsx", L"ppt", L"pptx", L"odt", L"ods", L"odp",
    L"rtf", L"epub", L"mobi", L"azw3", L"mp4", L"mkv", L"mov", L"avi", L"wmv", L"webm", L"m4v",
};

struct ExtLabel {
    const wchar_t* ext;
    const wchar_t* label;
};

const ExtLabel kLabels[] = {
    {L"txt", L"文本文档"}, {L"md", L"Markdown"}, {L"log", L"日志"}, {L"json", L"JSON"},
    {L"xml", L"XML"}, {L"csv", L"表格文本"}, {L"pdf", L"PDF 文档"}, {L"doc", L"Word 文档"},
    {L"docx", L"Word 文档"}, {L"xls", L"Excel 表格"}, {L"xlsx", L"Excel 表格"},
    {L"ppt", L"PPT 演示文稿"}, {L"pptx", L"PPT 演示文稿"}, {L"png", L"PNG 图片"},
    {L"jpg", L"JPEG 图片"}, {L"jpeg", L"JPEG 图片"}, {L"gif", L"GIF 图片"}, {L"bmp", L"BMP 图片"},
    {L"webp", L"WebP 图片"}, {L"svg", L"SVG 矢量图"}, {L"ico", L"图标"}, {L"zip", L"压缩包"},
    {L"rar", L"压缩包"}, {L"7z", L"压缩包"}, {L"epub", L"电子书"}, {L"mp3", L"音频"},
    {L"flac", L"音频"}, {L"wav", L"音频"}, {L"m4a", L"音频"}, {L"mp4", L"视频"}, {L"mkv", L"视频"},
    {L"mov", L"视频"}, {L"avi", L"视频"}, {L"exe", L"程序"}, {L"msi", L"安装包"},
    {L"dll", L"动态库"}, {L"ttf", L"字体"}, {L"otf", L"字体"}, {L"c", L"C 源码"},
    {L"h", L"C 头文件"}, {L"cpp", L"C++ 源码"}, {L"hpp", L"C++ 头文件"}, {L"py", L"Python"},
    {L"js", L"JavaScript"}, {L"ts", L"TypeScript"}, {L"html", L"网页"}, {L"css", L"样式表"},
    {L"rs", L"Rust 源码"}, {L"go", L"Go 源码"}, {L"java", L"Java 源码"},
};

// A NUL byte, or a run of other control bytes, means "not prose": showing the
// first kilobyte of a .exe as mojibake is worse than saying so.
bool looksBinary(const char* data, std::size_t n)
{
    if (n == 0)
        return false;
    std::size_t control = 0;
    const std::size_t probe = std::min<std::size_t>(n, 4096);
    for (std::size_t i = 0; i < probe; ++i) {
        const unsigned char c = static_cast<unsigned char>(data[i]);
        if (c == 0)
            return true;
        if (c < 0x09 || (c > 0x0D && c < 0x20))
            ++control;
    }
    return control * 100 / probe > 3;
}

std::wstring widen(const char* data, std::size_t n, UINT cp)
{
    if (n == 0)
        return {};
    const int len = static_cast<int>(std::min<std::size_t>(n, 0x7FFFFFFF));
    const int need = ::MultiByteToWideChar(cp, 0, data, len, nullptr, 0);
    if (need <= 0)
        return {};
    std::wstring out(static_cast<std::size_t>(need), L'\0');
    ::MultiByteToWideChar(cp, 0, data, len, out.data(), need);
    return out;
}

// Decode, then make it drawable: CRLF to LF, tabs to four spaces, and no other
// control bytes (they render as boxes in GDI and mean nothing here).
std::wstring tidyText(const std::wstring& raw)
{
    std::wstring out;
    out.reserve(raw.size() + raw.size() / 16);
    int lines = 0;
    for (std::size_t i = 0; i < raw.size(); ++i) {
        const wchar_t c = raw[i];
        if (c == L'\r') {
            if (i + 1 < raw.size() && raw[i + 1] == L'\n')
                continue;
            out.push_back(L'\n');
            if (++lines >= kMaxTextLines)
                break;
        } else if (c == L'\n') {
            out.push_back(L'\n');
            if (++lines >= kMaxTextLines)
                break;
        } else if (c == L'\t') {
            out.append(L"    ");
        } else if (c < 0x20) {
            continue;
        } else {
            out.push_back(c);
        }
    }
    return out;
}

bool readAll(const std::wstring& path, unsigned long long cap, std::vector<char>& out,
    unsigned long long& size)
{
    HANDLE f = ::CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER li {};
    if (!::GetFileSizeEx(f, &li)) {
        ::CloseHandle(f);
        return false;
    }
    size = static_cast<unsigned long long>(li.QuadPart);
    const DWORD want = static_cast<DWORD>(std::min<unsigned long long>(size, cap));
    out.resize(want);
    DWORD got = 0;
    const bool ok = want == 0 || ::ReadFile(f, out.data(), want, &got, nullptr) != 0;
    out.resize(ok ? got : 0);
    ::CloseHandle(f);
    return ok;
}

} // namespace

bool isTextPath(const std::wstring& path)
{
    return inList(lowerExt(path), kTextExts, std::size(kTextExts));
}

bool isImagePath(const std::wstring& path)
{
    return inList(lowerExt(path), kImageExts, std::size(kImageExts));
}

bool wantsThumb(const std::wstring& path)
{
    return inList(lowerExt(path), kThumbExts, std::size(kThumbExts));
}

std::wstring typeLabel(const std::wstring& path)
{
    const std::wstring ext = lowerExt(path);
    for (const auto& l : kLabels)
        if (ext == l.ext)
            return l.label;
    if (isTextPath(path))
        return L"文本";
    if (isImagePath(path))
        return L"图片";
    if (ext.empty())
        return L"文件";
    std::wstring upper = ext;
    for (wchar_t& c : upper)
        c = static_cast<wchar_t>(::towupper(c));
    return upper + L" 文件";
}

Loader::~Loader()
{
    stop();
}

void Loader::attach(HWND notify, UINT message)
{
    m_notify = notify;
    m_message = message;
}

void Loader::stop()
{
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_quit = true;
        m_haveJob = false;
        if (m_done.bitmap) {
            ::DeleteObject(m_done.bitmap);
            m_done.bitmap = nullptr;
        }
    }
    m_wake.notify_all();
    if (m_thread.joinable())
        m_thread.join();
}

int Loader::request(const std::wstring& path, int maxW, int maxH, bool wantThumb)
{
    const int gen = m_gen.fetch_add(1, std::memory_order_relaxed) + 1;
    if (!m_started) {
        m_started = true;
        m_thread = std::thread(&Loader::run, this);
    }
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_job.gen = gen;
        m_job.path = path;
        m_job.maxW = std::max(1, maxW);
        m_job.maxH = std::max(1, maxH);
        m_job.wantThumb = wantThumb;
        m_haveJob = true;
    }
    m_wake.notify_one();
    return gen;
}

bool Loader::take(int gen, Content& out)
{
    std::lock_guard<std::mutex> lock(m_mutex);
    if (gen <= 0 || m_doneGen != gen || m_done.kind == Kind::None)
        return false;
    out = std::move(m_done);
    m_done = Content {};
    m_doneGen = 0;
    return true;
}

void Loader::run()
{
    // Apartments, not STAs: nothing here needs a message pump, and a shell
    // thumbnail provider is happier off the UI queue.
    const HRESULT com = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    IWICImagingFactory* wic = nullptr;
    ::CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(&wic));
    m_wic = wic;
    for (;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(m_mutex);
            m_wake.wait(lock, [this] { return m_quit || m_haveJob; });
            if (m_quit)
                break;
            job = m_job;
            m_haveJob = false;
        }
        // Superseded before it even started: the user is already two rows down.
        if (job.gen != m_gen.load(std::memory_order_relaxed))
            continue;
        Content c = load(job);
        HWND notify = nullptr;
        UINT message = 0;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            if (job.gen == m_gen.load(std::memory_order_relaxed)) {
                if (m_done.bitmap)
                    ::DeleteObject(m_done.bitmap);
                m_done = std::move(c);
                m_doneGen = job.gen;
                notify = m_notify;
                message = m_message;
            } else if (c.bitmap) {
                ::DeleteObject(c.bitmap); // nobody will draw this one
            }
        }
        if (notify && message)
            ::PostMessageW(notify, message, static_cast<WPARAM>(job.gen), 0);
    }
    if (wic)
        wic->Release();
    m_wic = nullptr;
    if (SUCCEEDED(com))
        ::CoUninitialize();
}

Content Loader::load(const Job& job)
{
    if (isImagePath(job.path))
        return loadImage(job);
    if (isTextPath(job.path))
        return loadText(job);
    if (job.wantThumb)
        return loadThumb(job);
    Content c;
    c.kind = Kind::Meta;
    c.note = L"这类文件不在这里预览";
    return c;
}

Content Loader::loadText(const Job& job)
{
    Content c;
    c.kind = Kind::Meta;
    std::vector<char> bytes;
    unsigned long long size = 0;
    if (!readAll(job.path, kMaxTextBytes, bytes, size)) {
        c.note = L"文件打不开";
        return c;
    }
    if (bytes.empty()) {
        c.note = L"空文件";
        return c;
    }
    if (looksBinary(bytes.data(), bytes.size())) {
        c.note = L"看起来是二进制文件";
        return c;
    }
    std::wstring raw;
    const auto* b = reinterpret_cast<const unsigned char*>(bytes.data());
    if (bytes.size() >= 3 && b[0] == 0xEF && b[1] == 0xBB && b[2] == 0xBF) {
        raw = widen(bytes.data() + 3, bytes.size() - 3, CP_UTF8);
    } else if (bytes.size() >= 2 && b[0] == 0xFF && b[1] == 0xFE) {
        raw.assign(reinterpret_cast<const wchar_t*>(bytes.data() + 2), (bytes.size() - 2) / 2);
    } else {
        // Valid UTF-8, or the ANSI code page: the strict pass decides, and a
        // GBK file (the common case here) lands on the fallback.
        raw = widen(bytes.data(), bytes.size(), CP_UTF8);
        if (raw.empty())
            raw = widen(bytes.data(), bytes.size(), CP_ACP);
    }
    c.text = tidyText(raw);
    c.kind = c.text.empty() ? Kind::Meta : Kind::Text;
    if (c.kind == Kind::Meta)
        c.note = L"没有可显示的文字";
    else if (size > kMaxTextBytes)
        c.note = L"只显示前 192 KB";
    return c;
}

Content Loader::loadImage(const Job& job)
{
    Content c;
    c.kind = Kind::Meta;
    auto* factory = static_cast<IWICImagingFactory*>(m_wic);
    if (!factory) {
        c.note = L"图像解码器不可用";
        return c;
    }
    IWICBitmapDecoder* decoder = nullptr;
    if (FAILED(factory->CreateDecoderFromFilename(job.path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, &decoder))) {
        c.note = L"这个图片解不开";
        return c;
    }
    IWICBitmapFrameDecode* frame = nullptr;
    UINT sw = 0, sh = 0;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* converter = nullptr;
    HBITMAP bmp = nullptr;
    do {
        if (FAILED(decoder->GetFrame(0, &frame)) || !frame
            || FAILED(frame->GetSize(&sw, &sh)) || !sw || !sh)
            break;
        // Decode at the size the panel can actually show: a 6000 px photo has
        // no business being a 144 MB surface.
        double scale = 1.0;
        if (sw > static_cast<UINT>(job.maxW) || sh > static_cast<UINT>(job.maxH))
            scale = std::min(static_cast<double>(job.maxW) / sw, static_cast<double>(job.maxH) / sh);
        const UINT nw = std::max<UINT>(1, static_cast<UINT>(sw * scale + 0.5));
        const UINT nh = std::max<UINT>(1, static_cast<UINT>(sh * scale + 0.5));
        if (FAILED(factory->CreateBitmapScaler(&scaler)) || !scaler
            || FAILED(scaler->Initialize(frame, nw, nh, WICBitmapInterpolationModeFant)))
            break;
        if (FAILED(factory->CreateFormatConverter(&converter)) || !converter
            || FAILED(converter->Initialize(scaler, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom)))
            break;
        BITMAPINFO bi {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = static_cast<LONG>(nw);
        bi.bmiHeader.biHeight = -static_cast<LONG>(nh); // top-down, as GDI draws it
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        bmp = ::CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!bmp || !bits)
            break;
        if (FAILED(converter->CopyPixels(nullptr, nw * 4, nw * 4 * nh,
                static_cast<BYTE*>(bits)))) {
            ::DeleteObject(bmp);
            bmp = nullptr;
            break;
        }
        c.kind = Kind::Image;
        c.bitmap = bmp;
        c.imageW = static_cast<int>(nw);
        c.imageH = static_cast<int>(nh);
        c.alpha = true;
    } while (false);
    if (converter)
        converter->Release();
    if (scaler)
        scaler->Release();
    if (frame)
        frame->Release();
    decoder->Release();
    if (c.kind != Kind::Image && c.note.empty())
        c.note = L"这个图片解不开";
    return c;
}

Content Loader::loadThumb(const Job& job)
{
    Content c;
    c.kind = Kind::Meta;
    IShellItemImageFactory* factory = nullptr;
    if (FAILED(::SHCreateItemFromParsingName(job.path.c_str(), nullptr,
            IID_PPV_ARGS(&factory))) || !factory) {
        c.note = L"这类文件不在这里预览";
        return c;
    }
    SIZE want {job.maxW, job.maxH};
    HBITMAP bmp = nullptr;
    // THUMBNAILONLY fails fast when the machine has no provider for this type,
    // which is the whole point: never sit in a render we cannot show.
    const HRESULT hr = factory->GetImage(want, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &bmp);
    factory->Release();
    if (FAILED(hr) || !bmp) {
        // Say which failure it is: "no provider" and "the file is only in the
        // cloud" look identical on screen but need different answers.
        if (hr == static_cast<HRESULT>(0x80070005u))
            c.note = L"文件还在云端，本机读不到";
        else if (hr == static_cast<HRESULT>(0x8004B200u))
            c.note = L"这台机器没有它的预览组件";
        else
            c.note = L"预览组件没打开它";
        // WINSHUNLITE_PREVIEW_DEBUG: put the code on screen instead of guessing.
        wchar_t dbg[8] {};
        if (::GetEnvironmentVariableW(L"WINSHUNLITE_PREVIEW_DEBUG", dbg, 8) > 0) {
            wchar_t buf[96] {};
            ::swprintf_s(buf, L"缩略图失败 0x%08X", static_cast<unsigned>(hr));
            c.note = buf;
        }
        return c;
    }
    BITMAP bm {};
    if (!::GetObjectW(bmp, sizeof bm, &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        ::DeleteObject(bmp);
        c.note = L"缩略图读不出来";
        return c;
    }
    c.kind = Kind::Image;
    c.bitmap = bmp;
    c.imageW = static_cast<int>(bm.bmWidth);
    c.imageH = static_cast<int>(bm.bmHeight);
    c.alpha = bm.bmBitsPixel == 32;
    // Two things a shell thumbnail can be that GDI cannot show as-is:
    // an all-zero alpha channel (draws nothing at all) and a page that came
    // back blank (Word's handler on a machine without Office does this).
    if (c.alpha) {
        BITMAPINFO bi {};
        bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
        bi.bmiHeader.biWidth = bm.bmWidth;
        bi.bmiHeader.biHeight = -bm.bmHeight;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        std::vector<BYTE> px(static_cast<size_t>(bm.bmWidth) * bm.bmHeight * 4);
        HDC mem = ::CreateCompatibleDC(nullptr);
        const int got = ::GetDIBits(mem, bmp, 0, static_cast<UINT>(bm.bmHeight),
            px.data(), &bi, DIB_RGB_COLORS);
        ::DeleteDC(mem);
        if (got > 0) {
            size_t opaque = 0;
            size_t whiteish = 0;
            const size_t total = px.size() / 4;
            for (size_t i = 0; i < total; ++i) {
                const BYTE* p = &px[i * 4];
                if (p[3])
                    ++opaque;
                if (p[0] > 240 && p[1] > 240 && p[2] > 240)
                    ++whiteish;
            }
            if (opaque == 0)
                c.alpha = false; // nothing would be drawn: treat the sheet as opaque
            else if (whiteish * 100 >= total * 99)
                c.note = L"预览组件给了一张空白页"; // no ink anywhere: the handler gave up
        }
    }
    if (c.note.empty())
        c.note = L"缩略图";
    return c;
}

} // namespace lpreview
