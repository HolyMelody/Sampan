#include "LiteQuery.h"

#include <QRegularExpression>

#include <vector>

using namespace Qt::StringLiterals;

const LiteFileType kLiteFileTypes[] = {
    {L"文档",   "documents", "doc docx docm dot dotx rtf odt wps wpd txt md pdf xls xlsx xlsm xlsb csv ods et ppt pptx pptm pps ppsx odp dps vsd vsdx one pages numbers key"},
    {L"图片",   "pictures",  "jpg jpeg jfif png gif bmp webp heic heif avif tif tiff ico svg psd ai raw cr2 cr3 nef arw dng orf rw2"},
    {L"视频",   "videos",    "mp4 mkv avi mov wmv flv webm m4v mpg mpeg ts m2ts 3gp rm rmvb vob"},
    {L"音频",   "audio",     "mp3 wav flac aac m4a ogg opus wma ape aiff alac mid midi amr"},
    {L"压缩包", "archives",  "zip rar 7z tar gz tgz bz2 xz zst iso cab lzh arj"},
    {L"程序",   "programs",  "exe msi msix appx bat cmd ps1 vbs com lnk"},
    {L"电子书", "ebooks",    "epub mobi azw azw3 fb2 djvu chm cbz cbr"},
    {L"代码",   "code",      "c h cpp hpp cc cxx cs java kt py js mjs ts jsx tsx go rs swift rb php lua html htm css scss json xml yaml yml toml ini sql sh ps1 qml vue"},
};

const QSet<QString>& knownTypeExtensions()
{
    static const QSet<QString> set = [] {
        QSet<QString> out;
        for (const LiteFileType& t : kLiteFileTypes)
            for (const QString& e : QString::fromLatin1(t.extensions).split(u' ', Qt::SkipEmptyParts))
                out.insert(e);
        return out;
    }();
    return set;
}

const LiteFileType* fileTypeAt(int index)
{
    if (index < 0 || index >= fileTypeCount())
        return nullptr;
    return &kLiteFileTypes[index];
}

int fileTypeCount()
{
    return static_cast<int>(sizeof kLiteFileTypes / sizeof kLiteFileTypes[0]);
}

QStringList fileTypeExtensions(int index)
{
    const LiteFileType* type = fileTypeAt(index);
    if (!type)
        return {};
    return QString::fromLatin1(type->extensions).split(u' ', Qt::SkipEmptyParts);
}

bool plausibleExtension(const QString& word)
{
    // Letters and digits only; short ones must be on the list above ("or" in
    // "and/or" is no extension), longer ones are taken as asked ("/foobar").
    if (word.isEmpty() || word.size() > 10)
        return false;
    for (const QChar c : word) {
        // ASCII only: extensions are latin; a CJK word after "/" is a name,
        // not a type ("搜索/文件管理" stays literal).
        if (c.unicode() >= 128 || !c.isLetterOrNumber())
            return false;
    }
    return word.size() >= 3 || knownTypeExtensions().contains(word);
}

namespace {

// What a word may name a kind by. The colon form ("documents:") is WinShun's
// own and takes keywords; a bare word after a space must be an extension (an
// English keyword there would eat "项目 code" — "code" is a kind's name too);
// the old slash form takes any extension-looking word, as it always did.
struct KindRules {
    bool englishKeywords;
    bool chineseKeywords;
    bool knownExtensions;
    bool anyExtension;
};

// One of the kinds a word names, by its keyword or its name.
const LiteFileType* typeKeyword(QStringView word, bool* chinese = nullptr)
{
    for (const LiteFileType& t : kLiteFileTypes) {
        if (word.compare(QString::fromLatin1(t.keyword), Qt::CaseInsensitive) == 0) {
            if (chinese)
                *chinese = false;
            return &t;
        }
        if (word == QString::fromWCharArray(t.name)) {
            if (chinese)
                *chinese = true;
            return &t;
        }
    }
    return nullptr;
}

// "pdf,docx" -> {pdf, docx}; "文档" -> the extensions it stands for.
std::optional<TypeSuffix> typeKindsOf(const QString& word, KindRules rules)
{
    if (word.isEmpty() || word.size() > 64)
        return std::nullopt;
    if (word.startsWith(u'"') || word.endsWith(u'"'))
        return std::nullopt; // quoted: a name as typed
    if (word.contains(u':') || word.contains(u'\\') || word.contains(u'/'))
        return std::nullopt; // a path or a drive, not a kind
    TypeSuffix out;
    QStringList labels;
    for (const QString& raw : word.split(QRegularExpression(QStringLiteral("[,，、;；]+")), Qt::SkipEmptyParts)) {
        const QString part = raw.trimmed();
        if (part.isEmpty())
            continue;
        bool chinese = false;
        if (const LiteFileType* type = typeKeyword(part, &chinese)) {
            if (!(chinese ? rules.chineseKeywords : rules.englishKeywords))
                return std::nullopt;
            const QStringList exts = QString::fromLatin1(type->extensions).split(u' ', Qt::SkipEmptyParts);
            for (const QString& e : exts) {
                if (!out.extensions.contains(e))
                    out.extensions.append(e);
            }
            labels.append(QString::fromWCharArray(type->name));
            out.keyword = true;
            out.chinese = out.chinese || chinese;
            continue;
        }
        QString ext = part.toLower();
        while (ext.startsWith(u'.'))
            ext.remove(0, 1);
        if (rules.anyExtension ? !plausibleExtension(ext)
                               : !(rules.knownExtensions && knownTypeExtensions().contains(ext)))
            return std::nullopt; // not a kind: the word was a name
        if (!out.extensions.contains(ext))
            out.extensions.append(ext);
        labels.append(ext);
    }
    if (out.extensions.isEmpty())
        return std::nullopt;
    out.label = labels.join(u',');
    return out;
}

constexpr KindRules kColonRules {true, true, true, false};
constexpr KindRules kBareRules {false, true, true, false};
// The old slash form takes an extension the program knows, and only that: with
// any word after the slash counting, "windows/system32" became "names holding
// windows with the extension .system32" — zero hits, while the engine reads the
// same string as a folder path and finds 472 (§7 of 稳定性, B4).
constexpr KindRules kSlashRules {true, true, true, false};

// The text of `trimmed` without the token that spans [from, to), one space
// between what is left (and never two).
QString withoutSpan(const QString& trimmed, int from, int to)
{
    QString out = trimmed.left(from).trimmed();
    const QString tail = trimmed.mid(to).trimmed();
    if (out.isEmpty())
        return tail;
    if (!tail.isEmpty())
        out += u' ';
    return out + tail;
}

struct Span {
    int from = 0;
    int to = 0;
    QString text;
};

// The query's words, with their spans. A token that holds a quote (or begins
// one) is never a keyword: what is quoted is a name as typed.
std::vector<Span> tokensOf(const QString& trimmed)
{
    std::vector<Span> out;
    for (int start = 0; start < trimmed.size();) {
        while (start < trimmed.size() && trimmed[start].isSpace())
            ++start;
        if (start >= trimmed.size())
            break;
        int end = start;
        bool quoted = false;
        while (end < trimmed.size() && (quoted || !trimmed[end].isSpace())) {
            if (trimmed[end] == u'"')
                quoted = !quoted;
            ++end;
        }
        out.push_back({start, end, trimmed.mid(start, end - start)});
        start = end;
    }
    return out;
}

// The word a "keyword:" or ":keyword" token names, without its colon; empty
// for a token that is no such thing ("C:", a word, "ext:pdf" has its colon
// inside and never qualifies).
QString colonKeywordOf(const QString& token)
{
    if (token.size() < 2 || token.contains(u'"'))
        return {};
    if (token.front() == u':' || token.front() == u'\uFF1A')
        return token.mid(1);
    if (token.back() == u':' || token.back() == u'\uFF1A') {
        if (token.size() == 2 && token.front().isLetter())
            return {}; // a drive, "C:"
        return token.chopped(1);
    }
    return {};
}

} // namespace

bool completesTypeKeyword(QStringView word)
{
    if (word.isEmpty() || word.size() > 48)
        return false;
    bool chinese = false;
    for (const QString& part : word.toString().split(QRegularExpression(QStringLiteral("[,，、]")), Qt::SkipEmptyParts)) {
        const QString piece = part.trimmed();
        if (piece.isEmpty() || !typeKeyword(piece, &chinese))
            return false;
    }
    return true;
}

std::optional<TypeSuffix> splitTypeWords(const QString& query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    const std::vector<Span> tokens = tokensOf(trimmed);
    // A kind named with a colon wins wherever it stands: "documents: 报告",
    // "报告 :documents", "documents,pictures: 头像" — WinShun's own syntax.
    for (const Span& token : tokens) {
        const QString word = colonKeywordOf(token.text);
        if (word.isEmpty())
            continue;
        if (auto kinds = typeKindsOf(word, kColonRules)) {
            kinds->text = withoutSpan(trimmed, token.from, token.to);
            return kinds;
        }
    }
    // A bare word after the last space: only an extension this program knows,
    // or a kind's Chinese name — an English keyword here would turn
    // "项目 code" into a type and lose the word.
    if (tokens.size() >= 2) {
        if (auto kinds = typeKindsOf(tokens.back().text, kBareRules)) {
            kinds->text = withoutSpan(trimmed, tokens.back().from, tokens.back().to);
            return kinds;
        }
    }
    // One word alone: a kind's Chinese name is no file name, so it may stand
    // for the whole group ("文档": every document).
    if (tokens.size() == 1) {
        if (auto kinds = typeKindsOf(tokens.front().text, kBareRules); kinds && kinds->chinese) {
            kinds->text.clear();
            return kinds;
        }
    }
    // "dongj/pdf": the older way to name a kind. It applies only with a kind
    // after the slash and no drive before it ("book/" is a folder: nothing
    // after the slash).
    const int slash = trimmed.lastIndexOf(u'/');
    if (slash >= 0) {
        const QString prefix = trimmed.left(slash);
        if (!prefix.contains(u':') && !prefix.contains(u'\\')) {
            if (auto kinds = typeKindsOf(trimmed.mid(slash + 1).trimmed(), kSlashRules)) {
                kinds->text = prefix.trimmed();
                return kinds;
            }
        }
    }
    return std::nullopt;
}
