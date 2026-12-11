#pragma once

// The preview panel's content, loaded off the UI thread.
//
// One worker, newest request wins: holding the down arrow over the list must
// not queue a decode per row. Text and images are decoded here; everything
// else asks the shell for a thumbnail (whatever handler the machine has) and
// falls back to a note, so a machine without Office still gets a card instead
// of a blank panel.

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace lpreview {

enum class Kind {
    None,    // nothing requested
    Loading, // asked for, not back yet
    Text,
    Image,
    Meta,    // header only: the note says why there is no content
};

struct Content {
    Kind kind = Kind::None;
    std::wstring path;
    // Text: decoded, '\n' separated, tabs already expanded, capped.
    std::wstring text;
    // Image: a HBITMAP the receiver owns (DeleteObject when replaced).
    HBITMAP bitmap = nullptr;
    int imageW = 0;
    int imageH = 0;
    bool alpha = false; // the bitmap carries premultiplied alpha
    std::wstring note;  // Meta: the reason, in the box's words
};

// What the panel can draw itself, by extension. Everything else goes to the
// shell (or stays a note).
bool isTextPath(const std::wstring& path);
bool isImagePath(const std::wstring& path);
// A shell thumbnail is worth a round trip for these: documents whose handler
// a normal machine has, and video, whose provider is the codec pack's.
bool wantsThumb(const std::wstring& path);
// "文本文档", "PNG 图片", "PDF 文档", ... for the header's second line.
std::wstring typeLabel(const std::wstring& path);

class Loader {
public:
    Loader() = default;
    ~Loader();
    Loader(const Loader&) = delete;
    Loader& operator=(const Loader&) = delete;

    void attach(HWND notify, UINT message);
    // Cancels what is in flight and queues this one; returns its generation.
    // `wantThumb`: the caller decided this type deserves a shell round trip.
    int request(const std::wstring& path, int maxW, int maxH, bool wantThumb);
    int generation() const { return m_gen.load(std::memory_order_relaxed); }
    // True when a result for `gen` was waiting; `out` takes ownership of it.
    bool take(int gen, Content& out);
    void stop();

private:
    struct Job {
        int gen = 0;
        std::wstring path;
        int maxW = 0;
        int maxH = 0;
        bool wantThumb = false;
    };

    void run();
    Content load(const Job& job);
    Content loadText(const Job& job);
    Content loadImage(const Job& job);
    Content loadThumb(const Job& job);

    HWND m_notify = nullptr;
    UINT m_message = 0;
    std::atomic<int> m_gen {0};
    std::mutex m_mutex;
    std::condition_variable m_wake;
    Job m_job;
    bool m_haveJob = false;
    bool m_quit = false;
    Content m_done;
    int m_doneGen = 0;
    std::thread m_thread;
    bool m_started = false;
    void* m_wic = nullptr; // IWICImagingFactory, made once on the worker
};

} // namespace lpreview
