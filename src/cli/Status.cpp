// status, --version, and ws alone on a console: what is there, never
// starting Win顺 and never waiting for it.

#include "Commands.h"
#include "Encoding.h"
#include "Format.h"
#include "Messages.h"

#include <cmath>

namespace ws::cli {

namespace {

constexpr Text kRunning {L"Win顺 {}：在运行", L"WinShun {}: running"};
constexpr Text kIndexReady {L"索引：就绪，{} 项", L"Index: ready, {} items"};
constexpr Text kIndexLoading {L"索引：正在加载", L"Index: loading"};
constexpr Text kIndexLoadingPercent {L"索引：正在加载，{}%", L"Index: loading, {}%"};
constexpr Text kIndexRefreshing {L"（正在追最近的改动）", L" (catching up with recent changes)"};
constexpr Text kContentOn {L"内容索引：开，{} 个文件", L"Content index: on, {} files"};
constexpr Text kContentPending {L"（还有 {} 个待读）", L" ({} waiting)"};
constexpr Text kContentOff {L"内容索引：关", L"Content index: off"};
constexpr Text kClipboardAllowed {L"剪贴板历史：命令行和 AI 可以读", L"Clipboard history: the command line and AI may read it"};
constexpr Text kClipboardKept {L"剪贴板历史：不给命令行和 AI 读", L"Clipboard history: kept from the command line and AI"};
constexpr Text kClipboardNotKept {L"剪贴板历史：Win顺 没有记录（设置 → 剪贴板 → “记录剪贴板历史”）",
    L"Clipboard history: WinShun is not keeping one (Settings > Clipboard > \"Keep a clipboard history\")"};
constexpr Text kNotRunning {L"Win顺 没在运行（用 ws 搜索时会启动它）", L"WinShun is not running (ws starts it when you search)"};
constexpr Text kWinShunVersion {L"Win顺 {}", L"WinShun {}"};
constexpr Text kBareReady {L"Win顺 {} 在运行，索引就绪（{} 项）。", L"WinShun {} is running; its index is ready ({} items)."};
constexpr Text kBareLoading {L"Win顺 {} 在运行，索引还在加载。", L"WinShun {} is running; its index is loading."};
// B7: a volume the watcher was asked for and does not hold. It is the one
// state where "索引就绪" is true and a file just made still cannot be found.
constexpr Text kVolumeRescan {L"监听：{} 这一卷没挂上，靠定时重扫", L"Watcher: {} is not watched; only the periodic rescan keeps it current"};
constexpr Text kVolumeFolders {L"监听：{} 这一卷没挂上，只挂了 {} 个文件夹", L"Watcher: {} is not watched; only {} of its folders are"};
constexpr Text kVolumeSuspended {L"监听：{} 暂时不跟（正在弹出或锁定）", L"Watcher: {} is held out (being ejected or locked)"};
// B8: a volume the journal no longer reaches back to: read whole on every start.
constexpr Text kJournalFar {
    L"启动：{} 的 journal 位置够不着（pos={} / first={} / next={}），这一卷整盘重读",
    L"Start: the journal of {} no longer reaches back to pos={} (first={} next={}); read whole"};
// B8: the volume's journal could not even be asked (the process may lack the right).
constexpr Text kJournalDenied {
    L"启动：读不到 {} 的变更日志（错误 {}），这一卷只能整盘重读",
    L"Start: the change journal of {} cannot be read (error {}); it is read whole every start"};
// B8: read whole a moment after start, waiting for login to settle.
constexpr Text kJournalLater {
    L"启动：{} 稍后再整盘重读（等开机这一阵过去）",
    L"Start: {} is read whole a moment later (login is still settling)"};

int loadingPercent(const json::Value& index)
{
    double sum = 0;
    int counted = 0;
    for (const json::Value& volume : index["volumes"].toArray()) {
        if (volume["reading"].toBool() && volume["percent"].isNumber()) {
            sum += volume["percent"].toNumber();
            ++counted;
        }
    }
    return counted > 0 ? static_cast<int>(std::lround(sum / counted)) : -1;
}

// Why the pipe is not there (it was tried): the switch, or Win顺 not running.
Failure whyNoPipe(const Context& context)
{
    if (!context.config.connectionOn)
        return {Exit::Off, std::wstring(tr(msg::kSwitchOff))};
    if (context.launcher.running())
        return {Exit::Off, std::wstring(tr(msg::kRunningNoPipe))};
    return {Exit::NotRunning, std::wstring(tr(kNotRunning))};
}

void line(Stream& out, std::wstring_view text)
{
    out.write(text);
    out.newline();
}

} // namespace

Result<Exit> runStatus(Context& context)
{
    const bool json = context.args.has(Opt::Json);
    pipe::LineClient client;
    // Waits for a Win顺 that is on its way up (another ws or the logon autostart
    // has just started it), never starts one: ws status only says what is there.
    const Result<bool> there = connectIfThere(client, connectOptions(context), context.launcher);
    if (!there)
        return there.failure();
    if (!*there) {
        const Failure why = whyNoPipe(context);
        if (json) {
            const bool running = context.launcher.running();
            context.out.writeUtf8(json::write(json::Value::Object {{"running", running}, {"connected", false}}));
            context.out.newline();
        }
        return why;
    }
    Session session(client);
    session.setIdleLimit(Session::kShortIdleMs);
    Result<CallResult> status = session.call("index_status", json::Value::Object {});
    if (!status)
        return std::move(status).failure();
    if (status->isError)
        return toolFailure("index_status", status->errorCode, status->errorSetting, status->errorText, {});
    const json::Value& s = status->structured;
    const json::Value& index = s["index"];
    const bool ready = index["state"].toString() == "ready";
    Stream& out = context.out;
    if (json) {
        out.setJsonEscapes(true);
        out.writeUtf8(json::write(s));
        out.newline();
        out.setJsonEscapes(false);
        return ready ? Exit::Found : Exit::NotReady;
    }
    line(out, fmt(kRunning, wide(s["version"].toString())));
    std::wstring indexLine;
    if (ready) {
        indexLine = fmt(kIndexReady, thousands(index["items"].toInt()));
    } else {
        const int percent = loadingPercent(index);
        indexLine = percent >= 0 ? fmt(kIndexLoadingPercent, percent) : std::wstring(tr(kIndexLoading));
    }
    if (index["refreshing"].toBool())
        indexLine += tr(kIndexRefreshing);
    line(out, indexLine);
    // An older Win顺 has no fallback or suspended here: nothing is said then.
    for (const json::Value& replaced : index["fallback"].toArray()) {
        const std::wstring root = wide(replaced["root"].toString());
        if (replaced["held"].toInt() == 0)
            line(out, fmt(kVolumeRescan, root));
        else
            line(out, fmt(kVolumeFolders, root, std::to_wstring(replaced["held"].toInt())));
    }
    for (const json::Value& root : index["suspended"].toArray())
        line(out, fmt(kVolumeSuspended, wide(root.toString())));
    // B8: the volumes read whole say why: no journal to be had, a position it
    // no longer reaches, or a walk put off till login settles.
    for (const json::Value& plan : index["journals"].toArray()) {
        const std::wstring root = wide(plan["root"].toString());
        if (plan["error"].toInt() != 0) {
            line(out, fmt(kJournalDenied, root, std::to_wstring(plan["error"].toInt())));
            continue;
        }
        if (plan["walk"].toBool() && !plan["current"].toBool()) {
            line(out, fmt(kJournalFar, root, std::to_wstring(plan["position"].toInt()),
                std::to_wstring(plan["first"].toInt()), std::to_wstring(plan["next"].toInt())));
        } else if (plan["later"].toBool()) {
            line(out, fmt(kJournalLater, root));
        }
    }
    const json::Value& content = s["content_index"];
    if (content["enabled"].toBool()) {
        std::wstring contentLine = fmt(kContentOn, thousands(content["files"].toInt()));
        if (content["pending"].toInt() > 0)
            contentLine += fmt(kContentPending, thousands(content["pending"].toInt()));
        line(out, contentLine);
    } else {
        line(out, tr(kContentOff));
    }
    // clipboard_allowed is false without a history too: that one is the history's own switch to
    // name (an older Win顺 has no clipboard_history here; it is not told off for that).
    if (!s["ai"]["clipboard_history"].toBool(true))
        line(out, tr(kClipboardNotKept));
    else
        line(out, tr(s["ai"]["clipboard_allowed"].toBool() ? kClipboardAllowed : kClipboardKept));
    return ready ? Exit::Found : Exit::NotReady;
}

Result<Exit> runVersion(Context& context)
{
    Stream& out = context.out;
    out.write(L"ws " WINSHUN_VERSION);
    out.newline();
    pipe::LineClient client;
    if (connectIfThere(client, context.pipe)) {
        Session session(client);
        session.setIdleLimit(Session::kShortIdleMs); // a Win顺 that does not answer is not worth waiting for here
        if (Result<std::wstring> version = session.serverVersion(); version && !version->empty()) {
            out.write(fmt(kWinShunVersion, *version));
            out.newline();
        }
    }
    return Exit::Found;
}

Result<Exit> runBare(Context& context)
{
    Stream& out = context.out;
    out.write(shortHelp());
    out.newline();
    pipe::LineClient client;
    if (!connectIfThere(client, context.pipe)) {
        const Failure why = whyNoPipe(context);
        out.write(why.message, Style::Dim);
        out.newline();
        return Exit::Found;
    }
    Session session(client);
    session.setIdleLimit(Session::kShortIdleMs);
    Result<CallResult> status = session.call("index_status", json::Value::Object {});
    if (status && !status->isError) {
        const json::Value& s = status->structured;
        const std::wstring version = wide(s["version"].toString());
        const bool ready = s["index"]["state"].toString() == "ready";
        out.write(ready ? fmt(kBareReady, version, thousands(s["index"]["items"].toInt())) : fmt(kBareLoading, version), Style::Dim);
        out.newline();
    }
    return Exit::Found;
}

} // namespace ws::cli
