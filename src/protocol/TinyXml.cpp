/*
This is an ALTERED version of TinyXML 2.6: only its reader, rewritten for
this project to use Qt types and build a plain tree. It
is not the original software. The original's notice:

www.sourceforge.net/projects/tinyxml
Original code by Lee Thomason (www.grinninglizard.com)

This software is provided 'as-is', without any express or implied
warranty. In no event will the authors be held liable for any
damages arising from the use of this software.

Permission is granted to anyone to use this software for any
purpose, including commercial applications, and to alter it and
redistribute it freely, subject to the following restrictions:

1. The origin of this software must not be misrepresented; you must
not claim that you wrote the original software. If you use this
software in a product, an acknowledgment in the product documentation
would be appreciated but is not required.

2. Altered source versions must be plainly marked as such, and
must not be misrepresented as being the original software.

3. This notice may not be removed or altered from any source
distribution.
*/
#include "TinyXml.h"

#include <QList>

#include <cstdlib>
#include <cstring>

namespace rl::tinyxml {

namespace {

enum class Encoding { Unknown, Utf8, Legacy };

enum class Id { None, Declaration, Comment, Cdata, Unknown, Element };

bool isSpace(char c)
{
    return c == ' ' || (c >= 0x09 && c <= 0x0d);
}

// ASCII letters (and digits) below 127, anything from 127 up counts. Written
// out so the process locale (Qt sets one) can't change them.
bool isAlpha(unsigned char c)
{
    return c >= 127 || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

bool isAlphaNum(unsigned char c)
{
    return isAlpha(c) || (c >= '0' && c <= '9');
}

char toLower(char c)
{
    return c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
}

class Reader
{
public:
    explicit Reader(Encoding e)
        : m_enc(e)
    {
    }

    void parseDocument(const char *p, Node &doc)
    {
        if (!p || !*p)
            return;
        // A UTF-8 byte order mark picks UTF-8.
        const auto *u = reinterpret_cast<const unsigned char *>(p);
        if (m_enc == Encoding::Unknown && u[0] == 0xef && u[1] == 0xbb && u[2] == 0xbf)
            m_enc = Encoding::Utf8;
        p = skipWhiteSpace(p);
        while (p && *p) {
            const Id id = identify(p);
            if (id == Id::None)
                break;
            doc.children.push_back(Node{});
            QByteArray declEncoding;
            p = parseNode(id, p, doc.children.back(), &declEncoding);
            // The first declaration's encoding attribute sets the encoding:
            // none or "UTF-8"/"UTF8" (a prefix, any case) UTF-8, else legacy.
            if (m_enc == Encoding::Unknown && id == Id::Declaration) {
                if (declEncoding.isEmpty() || stringEqual(declEncoding.constData(), "UTF-8", true)
                    || stringEqual(declEncoding.constData(), "UTF8", true))
                    m_enc = Encoding::Utf8;
                else
                    m_enc = Encoding::Legacy;
            }
            p = skipWhiteSpace(p);
        }
    }

private:
    Encoding m_enc;

    // in UTF-8 the byte order marks EF BB BF, EF BF BE and EF BF BF are
    // skipped as white space too.
    const char *skipWhiteSpace(const char *p) const
    {
        if (!p || !*p)
            return nullptr;
        for (;;) {
            const auto *u = reinterpret_cast<const unsigned char *>(p);
            if (m_enc == Encoding::Utf8 && u[0] == 0xef
                && ((u[1] == 0xbb && u[2] == 0xbf) || (u[1] == 0xbf && (u[2] == 0xbe || u[2] == 0xbf)))) {
                p += 3;
                continue;
            }
            if (*p && isSpace(*p))
                ++p;
            else
                return p;
        }
    }

    // `tag` is a prefix of p (ASCII case folded when ignoreCase). An empty p
    // never matches.
    static bool stringEqual(const char *p, const char *tag, bool ignoreCase)
    {
        if (!p || !*p)
            return false;
        while (*p && *tag) {
            const bool same = ignoreCase ? toLower(*p) == toLower(*tag) : *p == *tag;
            if (!same)
                break;
            ++p;
            ++tag;
        }
        return *tag == 0;
    }

    // Its tests in this order: "<?xml" (any case) a declaration, "<!--" a
    // comment, "<![CDATA[" CDATA text, any other "<!" an unknown, '<' then a
    // letter or '_' an element, anything else after '<' an unknown. None
    // where there is no '<'.
    Id identify(const char *p) const
    {
        p = skipWhiteSpace(p);
        if (!p || *p != '<')
            return Id::None;
        if (stringEqual(p, "<?xml", true))
            return Id::Declaration;
        if (stringEqual(p, "<!--", false))
            return Id::Comment;
        if (stringEqual(p, "<![CDATA[", false))
            return Id::Cdata;
        if (stringEqual(p, "<!", false))
            return Id::Unknown;
        if (isAlpha(static_cast<unsigned char>(p[1])) || p[1] == '_')
            return Id::Element;
        return Id::Unknown;
    }

    // The node Identify picked, parsed into `n` (linked by the caller
    // whatever the parse returns, as TinyXML links it).
    const char *parseNode(Id id, const char *p, Node &n, QByteArray *declEncoding = nullptr)
    {
        switch (id) {
        case Id::Element:
            n.kind = Node::Kind::Element;
            return parseElement(p, n);
        case Id::Comment:
            n.kind = Node::Kind::Comment;
            return parseComment(p, n);
        case Id::Cdata:
            n.kind = Node::Kind::Text;
            return parseCdata(p, n);
        case Id::Declaration:
            n.kind = Node::Kind::Other;
            return parseDeclaration(p, declEncoding);
        default:
            n.kind = Node::Kind::Other;
            return parseUnknown(p, n);
        }
    }

    // *len is the bytes it yields: &#x...; (lower-case x) and &#...; to UTF-8
    // (one truncated byte when the encoding isn't UTF-8), each digit's term
    // and the running multiplier in 32 bits. A bad digit, or no ';' after the
    // '#', fails (nullptr). The five named entities match case-sensitively;
    // anything else yields nothing at all and moves past the '&' (so the '&'
    // is lost).
    const char *getEntity(const char *p, char *out, int *len) const
    {
        *len = 0;
        if (p[1] == '#' && p[2]) {
            const bool hex = p[2] == 'x';
            if (hex && !p[3])
                return nullptr;
            const char *semi = std::strchr(p + (hex ? 3 : 2), ';');
            if (!semi)
                return nullptr;
            quint64 ucs = 0;
            quint32 mult = 1;
            for (const char *q = semi - 1; *q != (hex ? 'x' : '#'); --q) {
                quint32 digit;
                if (*q >= '0' && *q <= '9')
                    digit = quint32(*q - '0');
                else if (hex && *q >= 'a' && *q <= 'f')
                    digit = quint32(*q - 'a' + 10);
                else if (hex && *q >= 'A' && *q <= 'F')
                    digit = quint32(*q - 'A' + 10);
                else
                    return nullptr;
                ucs += quint32(digit * mult);
                mult *= hex ? 16 : 10;
            }
            if (m_enc == Encoding::Utf8) {
                convertUtf32ToUtf8(ucs, out, len);
            } else {
                out[0] = char(ucs);
                *len = 1;
            }
            return semi + 1;
        }
        static const struct { const char *str; char chr; } entities[] = {
            {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
        for (const auto &e : entities)
            if (std::strncmp(e.str, p, std::strlen(e.str)) == 0) {
                out[0] = e.chr;
                *len = 1;
                return p + std::strlen(e.str);
            }
        return p + 1;
    }

    static void convertUtf32ToUtf8(quint64 ucs, char *out, int *len)
    {
        static const unsigned char firstByteMark[5] = {0x00, 0x00, 0xc0, 0xe0, 0xf0};
        if (ucs < 0x80)
            *len = 1;
        else if (ucs < 0x800)
            *len = 2;
        else if (ucs < 0x10000)
            *len = 3;
        else if (ucs < 0x200000)
            *len = 4;
        else {
            *len = 0;
            return;
        }
        for (int i = *len - 1; i > 0; --i) {
            out[i] = char((ucs | 0x80) & 0xbf);
            ucs >>= 6;
        }
        out[0] = char(ucs | firstByteMark[*len]);
    }

    // in UTF-8 a lead byte takes its whole sequence (E0-EF three, F0-F4 four,
    // all else one), whatever the following bytes are, even a '<'. A sequence
    // cut by the end of the input would read past it there; here it stops at
    // the end.
    const char *getChar(const char *p, char *out, int *len) const
    {
        const auto lead = static_cast<unsigned char>(*p);
        *len = 1;
        if (m_enc == Encoding::Utf8)
            *len = lead >= 0xf0 ? (lead <= 0xf4 ? 4 : 1) : lead >= 0xe0 ? 3 : lead >= 0xc2 ? 2 : 1;
        if (*len == 1) {
            if (*p == '&')
                return getEntity(p, out, len);
            out[0] = *p;
            return p + 1;
        }
        int i = 0;
        for (; i < *len && p[i]; ++i)
            out[i] = p[i];
        *len = i;
        return p + i;
    }

    // Condensing: leading white space skipped, each run inside one ' '
    // (tested on the source bytes, so "&#32;" is a kept space), the trailing
    // run dropped; else every character kept. Entities decoded either way.
    // Returns the byte after the end tag, nullptr when the input ends first
    // or right after it.
    const char *readText(const char *p, QByteArray *text, bool trim, const char *endTag) const
    {
        text->clear();
        char buf[4];
        int len = 0;
        if (!trim) {
            while (p && *p && !stringEqual(p, endTag, false)) {
                p = getChar(p, buf, &len);
                text->append(buf, len);
            }
        } else {
            bool space = false;
            p = skipWhiteSpace(p);
            while (p && *p && !stringEqual(p, endTag, false)) {
                if (isSpace(*p)) {
                    space = true;
                    ++p;
                    continue;
                }
                if (space) {
                    text->append(' ');
                    space = false;
                }
                p = getChar(p, buf, &len);
                text->append(buf, len);
            }
        }
        if (p && *p)
            p += std::strlen(endTag);
        return p && *p ? p : nullptr;
    }

    // A letter or '_', then letters, digits, '_', '-', '.', ':'. Nullptr when
    // it doesn't start like that.
    static const char *readName(const char *p, QByteArray *name)
    {
        name->clear();
        if (!p || !*p || !(isAlpha(static_cast<unsigned char>(*p)) || *p == '_'))
            return nullptr;
        const char *start = p;
        while (*p
               && (isAlphaNum(static_cast<unsigned char>(*p)) || *p == '_' || *p == '-' || *p == '.' || *p == ':'))
            ++p;
        *name = QByteArray(start, p - start);
        return p;
    }

    // name, '=', then a value in ' or " read up to the same quote, or
    // unquoted up to white space, '/' or '>' (a quote in it fails).
    const char *parseAttribute(const char *p, QByteArray *name, QByteArray *value) const
    {
        p = skipWhiteSpace(p);
        if (!p)
            return nullptr;
        p = readName(p, name);
        if (!p || !*p)
            return nullptr;
        p = skipWhiteSpace(p);
        if (!p || *p != '=')
            return nullptr;
        p = skipWhiteSpace(p + 1);
        if (!p)
            return nullptr;
        if (*p == '\'' || *p == '"') {
            const char quote[2] = {*p, 0};
            return readText(p + 1, value, false, quote);
        }
        value->clear();
        while (p && *p && !isSpace(*p) && *p != '/' && *p != '>') {
            if (*p == '\'' || *p == '"')
                return nullptr;
            value->append(*p);
            ++p;
        }
        return p;
    }

    // '<', the name (the node's value, set even when the rest fails),
    // attributes (a repeated name fails), then "/>" or '>' with the content
    // and "</name" + optional white space + '>'.
    const char *parseElement(const char *p, Node &n)
    {
        p = skipWhiteSpace(p);
        if (!p || *p != '<')
            return nullptr;
        p = skipWhiteSpace(p + 1);
        QByteArray name;
        p = readName(p, &name);
        n.value = name;
        if (!p || !*p)
            return nullptr;
        const QByteArray endTag = "</" + name;
        QList<QByteArray> attributes;
        while (p && *p) {
            p = skipWhiteSpace(p);
            if (!p)
                return nullptr;
            if (*p == '/') {
                ++p;
                return *p == '>' ? p + 1 : nullptr;
            }
            if (*p == '>') {
                p = readValue(p + 1, n);
                if (!p || !*p)
                    return nullptr;
                if (!stringEqual(p, endTag.constData(), false))
                    return nullptr;
                p = skipWhiteSpace(p + endTag.size());
                return p && *p == '>' ? p + 1 : nullptr;
            }
            QByteArray attrName, attrValue;
            p = parseAttribute(p, &attrName, &attrValue);
            if (!p || !*p || attributes.contains(attrName))
                return nullptr;
            attributes.append(attrName);
        }
        return p;
    }

    // Text and child nodes up to "</". A text node whose value is blank
    // (after decoding) is deleted; every other node is linked, even one whose
    // parse failed.
    const char *readValue(const char *p, Node &n)
    {
        p = skipWhiteSpace(p);
        while (p && *p) {
            if (*p != '<') {
                QByteArray value;
                p = parseText(p, &value);
                if (!std::all_of(value.cbegin(), value.cend(), isSpace)) {
                    n.children.push_back(Node{});
                    n.children.back().kind = Node::Kind::Text;
                    n.children.back().value = cString(value);
                }
            } else {
                if (stringEqual(p, "</", false))
                    return p;
                const Id id = identify(p);
                if (id == Id::None)
                    return nullptr;
                n.children.push_back(Node{});
                p = parseNode(id, p, n.children.back());
            }
            p = skipWhiteSpace(p);
        }
        return p;
    }

    // Plain text: condensed up to the next '<', which is left for the caller.
    const char *parseText(const char *p, QByteArray *value) const
    {
        p = readText(p, value, true, "<");
        return p && *p ? p - 1 : nullptr;
    }

    // CDATA: the raw bytes between "<![CDATA[" and "]]>", nothing decoded or
    // condensed, CR LF kept
    const char *parseCdata(const char *p, Node &n) const
    {
        if (!stringEqual(p, "<![CDATA[", false))
            return nullptr;
        p += 9;
        const char *start = p;
        while (*p && !stringEqual(p, "]]>", false))
            ++p;
        n.value = cString(QByteArray(start, p - start));
        QByteArray dummy;
        return readText(p, &dummy, false, "]]>");
    }

    // Returns the end of the input (not nullptr) when there is no "-->".
    const char *parseComment(const char *p, Node &n) const
    {
        p = skipWhiteSpace(p);
        if (!stringEqual(p, "<!--", false))
            return nullptr;
        p += 4;
        const char *start = p;
        while (*p && !stringEqual(p, "-->", false))
            ++p;
        n.value = cString(QByteArray(start, p - start));
        return *p ? p + 3 : p;
    }

    // The bytes after '<' up to the first '>', past it when there is one.
    const char *parseUnknown(const char *p, Node &n) const
    {
        p = skipWhiteSpace(p);
        if (!p || *p != '<')
            return nullptr;
        ++p;
        const char *start = p;
        while (*p && *p != '>')
            ++p;
        n.value = cString(QByteArray(start, p - start));
        return *p == '>' ? p + 1 : p;
    }

    // After "<?xml" it ends at the first '>' outside an attribute; version,
    // encoding and standalone (any case, as prefixes) are read as attributes,
    // so a quoted '>' in their value doesn't end it; anything else is skipped
    // up to white space or '>'. nullptr when the input ends first.
    const char *parseDeclaration(const char *p, QByteArray *encoding) const
    {
        p = skipWhiteSpace(p);
        if (!p || !stringEqual(p, "<?xml", true))
            return nullptr;
        p += 5;
        while (p && *p) {
            if (*p == '>')
                return p + 1;
            p = skipWhiteSpace(p);
            QByteArray name, value;
            if (stringEqual(p, "version", true) || stringEqual(p, "standalone", true)) {
                p = parseAttribute(p, &name, &value);
            } else if (stringEqual(p, "encoding", true)) {
                p = parseAttribute(p, &name, &value);
                if (encoding)
                    *encoding = value;
            } else {
                while (p && *p && *p != '>' && !isSpace(*p))
                    ++p;
            }
        }
        return nullptr;
    }

    static QByteArray cString(const QByteArray &bytes)
    {
        const qsizetype nul = bytes.indexOf('\0');
        return nul < 0 ? bytes : bytes.left(nul);
    }
};

// a CDATA's may be "", else nothing.
void fillText(Node &n)
{
    n.hasText = !n.children.empty() && n.children.front().kind == Node::Kind::Text;
    n.text = n.hasText ? n.children.front().value : QByteArray();
    for (Node &c : n.children)
        fillText(c);
}

// The document's first element, read as the

} // namespace

// False when there is none.
bool readDocument(const QByteArray &xml, Node &root)
{
    Node doc;
    Reader(Encoding::Unknown).parseDocument(xml.constData(), doc);
    for (Node &c : doc.children)
        if (c.kind == Node::Kind::Element) {
            root = std::move(c);
            fillText(root);
            return true;
        }
    return false;
}

// strncasecmp(value, tag, strlen(value)) == 0 on the raw bytes: the value
// matches the start of the tag, ASCII case folded (an empty value matches
// every tag).
bool tagIs(const QByteArray &value, const char *tag)
{
    return value.size() <= qsizetype(qstrlen(tag)) && qstrnicmp(value.constData(), tag, value.size()) == 0;
}

// Strncasecmp(decoder, value, 31) == 0.
bool decoderIs(const QByteArray &value, const char *decoder)
{
    return qstrnicmp(decoder, value.constData(), 31) == 0;
}

// Present and 1-12 bytes long, an optional '-' then digits only, read with
// atoi ("-" alone reads 0).
bool sdkInt(const Node &n, int *out)
{
    const QByteArray &t = n.text;
    if (!n.hasText || t.isEmpty() || t.size() > 12)
        return false;
    for (qsizetype i = t.startsWith('-') ? 1 : 0; i < t.size(); ++i)
        if (t.at(i) < '0' || t.at(i) > '9')
            return false;
    *out = std::atoi(t.constData());
    return true;
}

// No text reads as ""; strlen of size or more fails.
bool sdkStrFits(const Node &n, int size)
{
    return n.text.size() < size;
}

// An empty CDATA's "" reads (strtof reads the rest).
bool sdkFloat(const Node &n)
{
    return n.hasText;
}


bool startsWithTag(const QByteArray &value, const char *tag)
{
    const qsizetype n = qsizetype(qstrlen(tag));
    return value.size() >= n && qstrnicmp(value.constData(), tag, n) == 0;
}

} // namespace rl::tinyxml
