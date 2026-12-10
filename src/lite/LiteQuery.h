#pragma once

// The query text as the box reads it before the engine sees it.
//
// The engine (wscore's parseQuery) takes care of ext:, size:, dm:, !, quotes,
// wildcards, regex:, fz:, " | ", path terms and the folder forms ("book/",
// "/abc", "工作/abc/"). What it has no idea of is this program's own kinds of
// file — the eight groups of the type strip — so a word naming one is taken
// out of the query here and turned into extensions to narrow the search with.

#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

// One group of kinds of file: its name in Chinese, its ASCII keyword, and the
// extensions it stands for, space separated.
struct LiteFileType {
    const wchar_t* name;
    const char* keyword;
    const char* extensions;
};

// Every extension any group holds, folded: what a word has to be to name a
// kind rather than be a name to look for.
const QSet<QString>& knownTypeExtensions();
// The kinds, in the strip's order, for the type chips (文档 图片 …).
const LiteFileType* fileTypeAt(int index);
int fileTypeCount();
// The extensions of one kind, folded and without the dot.
QStringList fileTypeExtensions(int index);
// Whether a word after a slash looks like an extension: 3+ letters or digits,
// or a short one every group knows ("or" in "and/or" is no extension).
bool plausibleExtension(const QString& word);

// Kinds of file named by a word of the query, and what is left to search for.
struct TypeSuffix {
    QString text;
    QStringList extensions; // folded, without the dot
    QString label; // for the badge: "文档", "pdf,docx"
    bool keyword = false; // one of the kinds' names, not an extension
    bool chinese = false; // ... and its Chinese name (文档), never a file's
};

// The kinds a query names, if any, whichever way it names them:
//
//   报告 docx       names for 报告, only .docx
//   报告 文档        ... only the kinds 文档 stands for
//   报告 doc:       WinShun's own: the keyword anywhere, with a colon on
//   报告 :documents  either side; documents,pictures: names several groups
//   文档            every file of that kind (its Chinese name is no file name)
//
// "report final" keeps both words, and "docx" alone stays a name to look for:
// ext:docx is how to ask for every .docx. "dongj/pdf" still works — the slash
// was the older way to say this, and an old habit that suddenly found folders
// instead would be a trap; it applies only with a kind after it and no second
// slash, which is never how a folder is written ("book/", "工作/abc/", "/abc").
std::optional<TypeSuffix> splitTypeWords(const QString& query);

// Whether a word is a kind's keyword, or a comma list of them: typing a space
// after it becomes ": " (WinShun's TypeKeywordSpace), so "documents" needs no
// colon typed by hand.
bool completesTypeKeyword(QStringView word);
