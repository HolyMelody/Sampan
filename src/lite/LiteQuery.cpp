#include "LiteQuery.h"

#include <QRegularExpression>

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

// One of the kinds a word in the query may name, by its keyword or its name.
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

// "pdf,docx" -> {pdf, docx}; "文档" -> the extensions it stands for. `loose`
// takes any extension-looking word (what a slash used to allow); strictly,
// only the kinds' keywords and the extensions every group knows count, so an
// ordinary word ("final") stays a word to look for.
std::optional<TypeSuffix> typeKindsOf(const QString& word, bool loose)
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
        if (loose ? !plausibleExtension(ext) : !knownTypeExtensions().contains(ext))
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

} // namespace

std::optional<TypeSuffix> splitTypeWords(const QString& query)
{
    const QString trimmed = query.trimmed();
    if (trimmed.isEmpty())
        return std::nullopt;
    int cut = -1; // the last space (a full-width one too) splits off the word
    for (int i = int(trimmed.size()) - 1; i >= 0; --i) {
        const QChar c = trimmed.at(i);
        if (c == u' ' || c == u'\u3000') {
            cut = i;
            break;
        }
    }
    if (cut >= 0) {
        if (auto kinds = typeKindsOf(trimmed.mid(cut + 1).trimmed(), false)) {
            kinds->text = trimmed.left(cut).trimmed();
            return kinds;
        }
    } else if (auto kinds = typeKindsOf(trimmed, false); kinds && kinds->chinese) {
        kinds->text.clear(); // "文档" alone: every file of that kind
        return kinds;
    }
    const int slash = trimmed.lastIndexOf(u'/');
    if (slash >= 0) {
        const QString prefix = trimmed.left(slash);
        if (!prefix.contains(u':') && !prefix.contains(u'\\')) {
            if (auto kinds = typeKindsOf(trimmed.mid(slash + 1).trimmed(), true)) {
                kinds->text = prefix.trimmed();
                return kinds;
            }
        }
    }
    return std::nullopt;
}
