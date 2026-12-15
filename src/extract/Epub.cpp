// EPUB 2/3: container -> package spine -> XHTML body. No scripts or URLs
// are evaluated; pagination is deliberately not guessed.
#include "Formats.h"
#include "Xml.h"
#include "Zip.h"

#include <unordered_map>
#include <unordered_set>

namespace ws::extract {
namespace {
using Token = XmlReader::Token;
constexpr std::size_t kMaxItems = 10000;

template <typename F> bool readXml(Zip& zip, std::string_view path, F&& read)
{
    const auto index = zip.find(path);
    if (!index) return false;
    const auto entry = zip.open(*index);
    if (!entry) return false;
    XmlReader xml([&](char* buffer, std::size_t n) { return entry->read(buffer, n); });
    read(xml);
    if (xml.failed()) zip.markIncomplete();
    return !xml.failed();
}

// Package references are URL paths. Decode local members, never fetch URLs.
std::string localPath(std::string_view base, std::string_view href)
{
    href = href.substr(0, href.find_first_of("?#"));
    if (href.empty() || href.find(':') != std::string_view::npos || href.starts_with("//")) return {};
    std::string decoded;
    const auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (std::size_t i = 0; i < href.size(); ++i) {
        if (href[i] == '%') {
            if (i + 2 >= href.size() || hex(href[i + 1]) < 0 || hex(href[i + 2]) < 0) return {};
            const char c = static_cast<char>(hex(href[i + 1]) * 16 + hex(href[i + 2]));
            if (c == 0 || c == '/' || c == 0x5C) return {};
            decoded.push_back(c);
            i += 2;
        } else {
            decoded.push_back(href[i]);
        }
    }
    return resolvePartPath(base, decoded);
}

bool block(std::string_view name)
{
    return name == "p" || name == "div" || name == "section" || name == "article" || name == "li"
        || name == "h1" || name == "h2" || name == "h3" || name == "h4" || name == "h5" || name == "h6"
        || name == "blockquote" || name == "pre" || name == "tr" || name == "br" || name == "hr";
}

bool chapter(Zip& zip, std::string_view path, Writer& out)
{
    bool body = false;
    bool sawBody = false;
    int skipped = 0;
    const bool ok = readXml(zip, path, [&](XmlReader& xml) {
        for (Token t = xml.next(); t != Token::Done && !out.full(); t = xml.next()) {
            const auto name = xml.name();
            if (t == Token::Start) {
                if (name == "body") { body = true; sawBody = true; }
                if (!body) continue;
                if (skipped > 0 || name == "script" || name == "style") { ++skipped; continue; }
                if (block(name)) out.newline();
                if (name == "img") out.putUtf8(xml.attribute("alt"));
            } else if (t == Token::End && body) {
                if (skipped > 0) { --skipped; continue; }
                if (block(name)) out.newline();
                if (name == "td" || name == "th") out.tab();
                if (name == "body") body = false;
            } else if (t == Token::Text && body && skipped == 0) {
                out.putUtf8(xml.text());
            }
        }
    });
    out.newline();
    return ok && sawBody;
}
} // namespace

Status extractEpub(Zip& zip, Writer& out)
{
    std::string package;
    if (!readXml(zip, "META-INF/container.xml", [&](XmlReader& xml) {
            for (Token t = xml.next(); t != Token::Done; t = xml.next()) {
                if (t == Token::Start && xml.name() == "rootfile" && package.empty()
                    && xml.attribute("media-type") == "application/oebps-package+xml")
                    package = localPath("", xml.attribute("full-path"));
            }
        }) || package.empty()) return Status::Broken;
    struct Item { std::string path; std::string media; std::string fallback; };
    std::unordered_map<std::string, Item> manifest;
    std::vector<std::string> spine;
    bool overflow = false;
    if (!readXml(zip, package, [&](XmlReader& xml) {
            bool inManifest = false;
            bool inSpine = false;
            for (Token t = xml.next(); t != Token::Done; t = xml.next()) {
                if (t == Token::End) {
                    if (xml.name() == "manifest") inManifest = false;
                    if (xml.name() == "spine") inSpine = false;
                    continue;
                }
                if (t != Token::Start) continue;
                if (xml.name() == "manifest") inManifest = true;
                if (xml.name() == "spine") inSpine = true;
                if (inManifest && xml.name() == "item") {
                    if (manifest.size() == kMaxItems) { overflow = true; continue; }
                    manifest.emplace(xml.attribute("id"), Item {localPath(package, xml.attribute("href")),
                        xml.attribute("media-type"), xml.attribute("fallback")});
                }
                if (inSpine && xml.name() == "itemref") {
                    if (spine.size() == kMaxItems) { overflow = true; continue; }
                    spine.push_back(xml.attribute("idref"));
                }
            }
        }) || spine.empty()) return Status::Broken;
    if (overflow) zip.markIncomplete();
    bool anySupported = false;
    bool broken = false;
    for (const auto& ref : spine) {
        if (out.full()) break;
        std::string id = ref;
        std::unordered_set<std::string> visited;
        const Item* selected = nullptr;
        while (!id.empty() && visited.insert(id).second) {
            const auto it = manifest.find(id);
            if (it == manifest.end()) break;
            if (it->second.media == "application/xhtml+xml") { selected = &it->second; break; }
            id = it->second.fallback;
        }
        if (!selected || selected->path.empty()) { zip.markIncomplete(); continue; }
        anySupported = true;
        if (!chapter(zip, selected->path, out)) { zip.markIncomplete(); broken = true; }
    }
    if (broken) return Status::Broken;
    return anySupported ? Status::Ok : Status::Unsupported;
}
} // namespace ws::extract
