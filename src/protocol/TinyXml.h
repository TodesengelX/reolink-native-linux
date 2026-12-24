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
#pragma once

#include <QByteArray>

#include <vector>

// TinyXML 2.6, ported.
// Whatever was linked before a failure is the tree. Its record parsers walk
// every node kind, so this reader follows TinyXML byte for byte rather than
// going through QXmlStreamReader.
namespace rl::tinyxml {


// A TinyXML node. A byte order mark, an invalid UTF-8 byte or a cut character
// stays as it is, and lengths are strlen's.
struct Node {
    // A non-element has no children.
    enum class Kind { Element, Text, Comment, Other };
    Kind kind = Kind::Element;
    QByteArray value; // The element's name, else the node's value
    QByteArray text;
    bool hasText = false;
    std::vector<Node> children;
};

// The document's first element, read. False when there is none.
bool readDocument(const QByteArray &xml, Node &root);

// strncasecmp(value, tag, strlen(value)) == 0 on the raw bytes: the value
// matches the start of the tag, ASCII case folded (an empty value matches
// every tag).
bool tagIs(const QByteArray &value, const char *tag);

// strncasecmp(value, tag, strlen(tag)) == 0: the value starts with the tag,
// ASCII case folded.
bool startsWithTag(const QByteArray &value, const char *tag);

// Strncasecmp(decoder, value, 31) == 0.
bool decoderIs(const QByteArray &value, const char *decoder);

// Present and 1-12 bytes long, an optional '-' then digits only, read with
// atoi ("-" alone reads 0).
bool sdkInt(const Node &n, int *out);

// No text reads as ""; strlen of size or more fails.
bool sdkStrFits(const Node &n, int size);

bool sdkFloat(const Node &n);

} // namespace rl::tinyxml
