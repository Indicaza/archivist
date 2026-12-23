#include "studio_yaml.h"

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QVariantList>
#include <QVariantMap>
#include <algorithm>
#include <cmath>

namespace
{
struct Failure
{
    StudioYaml::Error error;
};

[[noreturn]] void fail(int line, int column, const QString &message)
{
    throw Failure{{line, column, message}};
}

struct Line
{
    int number = 0; // 1-based
    int indent = 0;
    QString raw;    // the whole line, for block text
    QString text;   // after the indentation, comment removed, trimmed right
    bool blank = false;
};

// Where a comment starts in `text`: a # at the start or after a space, and
// not inside quotes. -1 when there is none.
qsizetype commentStart(const QString &text)
{
    QChar quote;
    for (qsizetype index = 0; index < text.size(); ++index) {
        const QChar c = text.at(index);
        if (!quote.isNull()) {
            if (quote == QLatin1Char('"') && c == QLatin1Char('\\')) {
                ++index;
            } else if (c == quote) {
                quote = QChar();
            }
            continue;
        }
        // A quote only opens a quoted scalar where a value can start.
        if ((c == QLatin1Char('"') || c == QLatin1Char('\''))
            && (index == 0 || text.at(index - 1).isSpace() || QStringLiteral("[{,:").contains(text.at(index - 1)))) {
            quote = c;
            continue;
        }
        if (c == QLatin1Char('#') && (index == 0 || text.at(index - 1).isSpace())) {
            return index;
        }
    }
    return -1;
}

QString trimmedRight(QString text)
{
    while (!text.isEmpty() && text.back().isSpace()) {
        text.chop(1);
    }
    return text;
}

class Parser
{
public:
    explicit Parser(const QString &input)
    {
        QString text = input;
        text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
        if (text.startsWith(QChar(0xFEFF))) {
            text.remove(0, 1);
        }
        int number = 0;
        for (const QString &raw : text.split(QLatin1Char('\n'))) {
            Line line;
            line.number = ++number;
            line.raw = raw;
            int indent = 0;
            while (indent < raw.size() && raw.at(indent) == QLatin1Char(' ')) {
                ++indent;
            }
            line.indent = indent;
            QString rest = raw.mid(indent);
            const qsizetype comment = commentStart(rest);
            if (comment >= 0) {
                rest = rest.left(comment);
            }
            line.text = trimmedRight(rest);
            line.blank = line.text.isEmpty();
            if (!line.blank && indent < raw.size() && raw.at(indent) == QLatin1Char('\t')) {
                fail(number, indent + 1, QStringLiteral("Indent with spaces, not tabs."));
            }
            m_lines.append(line);
        }
    }

    QVariant document()
    {
        skipBlank();
        if (atEnd()) {
            return QVariant::fromValue(nullptr);
        }
        if (current().text == QStringLiteral("---")) {
            ++m_index;
            skipBlank();
            if (atEnd()) {
                return QVariant::fromValue(nullptr);
            }
        }
        const QVariant value = node(current().indent);
        skipBlank();
        if (!atEnd()) {
            const Line &line = current();
            if (line.text == QStringLiteral("---") || line.text == QStringLiteral("...")) {
                fail(line.number, 1, QStringLiteral("One document per file: remove this --- and what follows, or put it in its own file."));
            }
            fail(line.number, line.indent + 1, QStringLiteral("This line is indented less than the block above it, but doesn't line up with anything before. Check the indentation."));
        }
        return value;
    }

private:
    [[nodiscard]] bool atEnd() const { return m_index >= m_lines.size(); }
    [[nodiscard]] const Line &current() const { return m_lines.at(m_index); }

    void skipBlank()
    {
        while (!atEnd() && current().blank) {
            ++m_index;
        }
    }

    static bool isSequenceItem(const QString &text)
    {
        return text == QStringLiteral("-") || text.startsWith(QStringLiteral("- "));
    }

    // The position of the ":" that ends a map key at the start of `text`,
    // or -1 when the text isn't "key: ..." or "key:".
    static qsizetype keyEnd(const QString &text)
    {
        if (text.isEmpty()) {
            return -1;
        }
        qsizetype index = 0;
        const QChar first = text.at(0);
        if (first == QLatin1Char('"') || first == QLatin1Char('\'')) {
            for (index = 1; index < text.size(); ++index) {
                if (first == QLatin1Char('"') && text.at(index) == QLatin1Char('\\')) {
                    ++index;
                } else if (text.at(index) == first) {
                    break;
                }
            }
            ++index;
            return index < text.size() && text.at(index) == QLatin1Char(':')
                && (index + 1 == text.size() || text.at(index + 1).isSpace()) ? index : -1;
        }
        if (first == QLatin1Char('[') || first == QLatin1Char('{')) {
            return -1;
        }
        for (; index < text.size(); ++index) {
            if (text.at(index) == QLatin1Char(':') && (index + 1 == text.size() || text.at(index + 1).isSpace())) {
                return index;
            }
        }
        return -1;
    }

    QVariant node(int indent)
    {
        const Line &line = current();
        if (line.indent != indent) {
            fail(line.number, line.indent + 1, QStringLiteral("Unexpected indentation."));
        }
        if (isSequenceItem(line.text)) {
            return sequence(indent);
        }
        if (keyEnd(line.text) >= 0) {
            return mapping(indent);
        }
        // A single value on its own.
        const QVariant value = inlineValue(line.text, line.number, line.indent + 1);
        ++m_index;
        return value;
    }

    QVariant mapping(int indent)
    {
        QVariantMap map;
        while (true) {
            skipBlank();
            if (atEnd() || current().indent < indent) {
                break;
            }
            const Line line = current();
            if (line.indent > indent) {
                fail(line.number, line.indent + 1, QStringLiteral("This line is indented further than the keys around it. Line it up with them, or indent it under the key it belongs to."));
            }
            if (isSequenceItem(line.text)) {
                fail(line.number, line.indent + 1, QStringLiteral("A list item can't follow keys at the same level. Indent it under the key it belongs to."));
            }
            if (line.text == QStringLiteral("---") || line.text == QStringLiteral("...")) {
                fail(line.number, 1, QStringLiteral("One document per file: remove this --- and what follows, or put it in its own file."));
            }
            const qsizetype colon = keyEnd(line.text);
            if (colon < 0) {
                fail(line.number, line.indent + 1, QStringLiteral("Expected \"key: value\"."));
            }
            const QString key = keyText(line.text.left(colon), line.number, line.indent + 1);
            if (map.contains(key)) {
                fail(line.number, line.indent + 1, QStringLiteral("\"%1\" is set twice in this block.").arg(key));
            }
            const QString rest = line.text.mid(colon + 1).trimmed();
            const int valueColumn = line.indent + int(colon) + 3;
            ++m_index;
            map.insert(key, valueAfterKey(rest, indent, line.number, valueColumn, false));
        }
        return map;
    }

    QVariant sequence(int indent)
    {
        QVariantList list;
        while (true) {
            skipBlank();
            if (atEnd() || current().indent < indent) {
                break;
            }
            const Line line = current();
            if (line.indent > indent) {
                fail(line.number, line.indent + 1, QStringLiteral("This line is indented further than the list items around it."));
            }
            if (!isSequenceItem(line.text)) {
                break;
            }
            QString rest = line.text.mid(1);
            int offset = 1;
            while (!rest.isEmpty() && rest.at(0) == QLatin1Char(' ')) {
                rest.remove(0, 1);
                ++offset;
            }
            if (rest.isEmpty()) {
                ++m_index;
                list.append(valueAfterKey(QString(), indent, line.number, line.indent + 2, true));
                continue;
            }
            if (isSequenceItem(rest) || keyEnd(rest) >= 0) {
                // "- key: value": the item is a block that starts on this
                // line, as if its first line were indented to here.
                Line &rewritten = m_lines[m_index];
                rewritten.indent = indent + offset;
                rewritten.text = rest;
                list.append(node(indent + offset));
                continue;
            }
            ++m_index;
            list.append(valueAfterKey(rest, indent, line.number, line.indent + offset + 1, true));
        }
        return list;
    }

    // The value that follows "key:" or "-": on the same line (`rest`), or
    // the indented block below it.
    QVariant valueAfterKey(const QString &rest, int parentIndent, int lineNumber, int column, bool inSequence)
    {
        if (!rest.isEmpty()) {
            const QChar first = rest.at(0);
            if (first == QLatin1Char('|') || first == QLatin1Char('>')) {
                return blockText(rest, parentIndent, lineNumber, column);
            }
            if (first == QLatin1Char('&') || first == QLatin1Char('*')) {
                fail(lineNumber, column, QStringLiteral("Anchors and aliases (& and *) aren't supported. Write the value out, or put it in quotes if it's text."));
            }
            if (first == QLatin1Char('!')) {
                fail(lineNumber, column, QStringLiteral("Tags (!) aren't supported. Put the value in quotes if it's text."));
            }
            return inlineValue(rest, lineNumber, column);
        }
        skipBlank();
        if (atEnd()) {
            return QVariant::fromValue(nullptr);
        }
        const Line &next = current();
        if (next.indent > parentIndent) {
            return node(next.indent);
        }
        // A list may sit at the same level as the key that owns it.
        if (!inSequence && next.indent == parentIndent && isSequenceItem(next.text)) {
            return sequence(parentIndent);
        }
        return QVariant::fromValue(nullptr);
    }

    QVariant blockText(const QString &header, int parentIndent, int lineNumber, int column)
    {
        const bool folded = header.at(0) == QLatin1Char('>');
        QChar chomp;
        for (qsizetype index = 1; index < header.size(); ++index) {
            const QChar c = header.at(index);
            if ((c == QLatin1Char('-') || c == QLatin1Char('+')) && chomp.isNull()) {
                chomp = c;
            } else {
                fail(lineNumber, column + int(index), QStringLiteral("After | or > only - or + may follow (to drop or keep the final line breaks)."));
            }
        }
        // The block is every following line that is blank or indented
        // further than the key.
        QStringList lines;
        int blockIndent = -1;
        while (!atEnd()) {
            const Line &line = current();
            const bool empty = line.raw.trimmed().isEmpty();
            if (!empty && line.indent <= parentIndent) {
                break;
            }
            if (!empty && blockIndent < 0) {
                blockIndent = line.indent;
            }
            if (!empty && line.indent < blockIndent) {
                fail(line.number, line.indent + 1, QStringLiteral("This line of the text block is indented less than its first line."));
            }
            lines.append(empty ? QString() : line.raw.mid(blockIndent));
            ++m_index;
        }
        int trailing = 0;
        while (!lines.isEmpty() && lines.last().isEmpty()) {
            lines.removeLast();
            ++trailing;
        }
        QString text;
        if (folded) {
            // Single line breaks become spaces; a blank line is a break.
            bool pendingBreak = false;
            for (const QString &line : std::as_const(lines)) {
                if (line.isEmpty()) {
                    text.append(QLatin1Char('\n'));
                    pendingBreak = false;
                    continue;
                }
                if (pendingBreak) {
                    text.append(QLatin1Char(' '));
                }
                text.append(line);
                pendingBreak = true;
            }
        } else {
            text = lines.join(QLatin1Char('\n'));
        }
        if (text.isEmpty()) {
            return chomp == QLatin1Char('+') ? QString(trailing, QLatin1Char('\n')) : QString();
        }
        if (chomp == QLatin1Char('+')) {
            text.append(QString(std::max(1, trailing), QLatin1Char('\n')));
        } else if (chomp != QLatin1Char('-')) {
            text.append(QLatin1Char('\n'));
        }
        return text;
    }

    static QString keyText(const QString &raw, int lineNumber, int column)
    {
        const QString key = raw.trimmed();
        if (key.isEmpty()) {
            fail(lineNumber, column, QStringLiteral("A key is missing before the \":\"."));
        }
        const QChar first = key.at(0);
        if (first == QLatin1Char('"') || first == QLatin1Char('\'')) {
            qsizetype position = 0;
            const QVariant value = quoted(key, position, lineNumber, column);
            return value.toString();
        }
        if (first == QLatin1Char('?') || first == QLatin1Char('&') || first == QLatin1Char('*') || first == QLatin1Char('!')) {
            fail(lineNumber, column, QStringLiteral("Keys must be plain text."));
        }
        return key;
    }

    // A value written on one line: a one-line list or map, or a scalar.
    static QVariant inlineValue(const QString &text, int lineNumber, int column)
    {
        qsizetype position = 0;
        const QChar first = text.at(0);
        if (first == QLatin1Char('[') || first == QLatin1Char('{')) {
            const QVariant value = flow(text, position, lineNumber, column);
            skipSpaces(text, position);
            if (position < text.size()) {
                fail(lineNumber, column + int(position), QStringLiteral("Unexpected text after the closing bracket."));
            }
            return value;
        }
        if (first == QLatin1Char('"') || first == QLatin1Char('\'')) {
            const QVariant value = quoted(text, position, lineNumber, column);
            skipSpaces(text, position);
            if (position < text.size()) {
                fail(lineNumber, column + int(position), QStringLiteral("Unexpected text after the closing quote."));
            }
            return value;
        }
        return plain(text);
    }

    static void skipSpaces(const QString &text, qsizetype &position)
    {
        while (position < text.size() && text.at(position).isSpace()) {
            ++position;
        }
    }

    static QVariant quoted(const QString &text, qsizetype &position, int lineNumber, int column)
    {
        const QChar quote = text.at(position);
        const qsizetype start = position;
        QString value;
        for (++position; position < text.size(); ++position) {
            const QChar c = text.at(position);
            if (quote == QLatin1Char('\'')) {
                if (c == quote) {
                    if (position + 1 < text.size() && text.at(position + 1) == quote) {
                        value.append(quote);
                        ++position;
                        continue;
                    }
                    ++position;
                    return value;
                }
                value.append(c);
                continue;
            }
            if (c == quote) {
                ++position;
                return value;
            }
            if (c != QLatin1Char('\\')) {
                value.append(c);
                continue;
            }
            if (++position >= text.size()) {
                break;
            }
            const QChar escape = text.at(position);
            switch (escape.unicode()) {
            case 'n': value.append(QLatin1Char('\n')); break;
            case 't': value.append(QLatin1Char('\t')); break;
            case 'r': value.append(QLatin1Char('\r')); break;
            case '0': value.append(QChar(0)); break;
            case '"': value.append(QLatin1Char('"')); break;
            case '/': value.append(QLatin1Char('/')); break;
            case '\\': value.append(QLatin1Char('\\')); break;
            case 'u': {
                bool ok = false;
                const uint code = text.mid(position + 1, 4).toUInt(&ok, 16);
                if (!ok || position + 4 >= text.size()) {
                    fail(lineNumber, column + int(position), QStringLiteral("\\u needs four hexadecimal digits."));
                }
                value.append(QChar(code));
                position += 4;
                break;
            }
            default:
                fail(lineNumber, column + int(position), QStringLiteral("Unknown escape \\%1 in quoted text.").arg(escape));
            }
        }
        fail(lineNumber, column + int(start), QStringLiteral("This quoted text is never closed."));
    }

    static QVariant flow(const QString &text, qsizetype &position, int lineNumber, int column)
    {
        const bool isList = text.at(position) == QLatin1Char('[');
        const QChar close = isList ? QLatin1Char(']') : QLatin1Char('}');
        const qsizetype start = position;
        ++position;
        QVariantList list;
        QVariantMap map;
        while (true) {
            skipSpaces(text, position);
            if (position >= text.size()) {
                fail(lineNumber, column + int(start), QStringLiteral("This %1 is never closed. One-line lists and maps must fit on one line; use indented lines for longer ones.").arg(isList ? QStringLiteral("[") : QStringLiteral("{")));
            }
            if (text.at(position) == close) {
                ++position;
                break;
            }
            if (isList) {
                list.append(flowValue(text, position, lineNumber, column, close));
            } else {
                const qsizetype keyStart = position;
                QString key;
                if (text.at(position) == QLatin1Char('"') || text.at(position) == QLatin1Char('\'')) {
                    key = quoted(text, position, lineNumber, column).toString();
                } else {
                    while (position < text.size() && text.at(position) != QLatin1Char(':') && text.at(position) != QLatin1Char(',') && text.at(position) != close) {
                        ++position;
                    }
                    key = text.mid(keyStart, position - keyStart).trimmed();
                }
                skipSpaces(text, position);
                if (key.isEmpty() || position >= text.size() || text.at(position) != QLatin1Char(':')) {
                    fail(lineNumber, column + int(keyStart), QStringLiteral("Expected \"key: value\" inside { }."));
                }
                if (map.contains(key)) {
                    fail(lineNumber, column + int(keyStart), QStringLiteral("\"%1\" is set twice in this block.").arg(key));
                }
                ++position;
                skipSpaces(text, position);
                map.insert(key, position < text.size() && (text.at(position) == QLatin1Char(',') || text.at(position) == close)
                    ? QVariant::fromValue(nullptr)
                    : flowValue(text, position, lineNumber, column, close));
            }
            skipSpaces(text, position);
            if (position < text.size() && text.at(position) == QLatin1Char(',')) {
                ++position;
                continue;
            }
            if (position < text.size() && text.at(position) == close) {
                ++position;
                break;
            }
            if (position >= text.size()) {
                fail(lineNumber, column + int(start), QStringLiteral("This %1 is never closed. One-line lists and maps must fit on one line; use indented lines for longer ones.").arg(isList ? QStringLiteral("[") : QStringLiteral("{")));
            }
            fail(lineNumber, column + int(position), QStringLiteral("Expected \",\" or \"%1\".").arg(close));
        }
        return isList ? QVariant(list) : QVariant(map);
    }

    static QVariant flowValue(const QString &text, qsizetype &position, int lineNumber, int column, QChar close)
    {
        const QChar first = text.at(position);
        if (first == QLatin1Char('[') || first == QLatin1Char('{')) {
            return flow(text, position, lineNumber, column);
        }
        if (first == QLatin1Char('"') || first == QLatin1Char('\'')) {
            return quoted(text, position, lineNumber, column);
        }
        const qsizetype start = position;
        while (position < text.size() && text.at(position) != QLatin1Char(',') && text.at(position) != close
               && text.at(position) != QLatin1Char(']') && text.at(position) != QLatin1Char('}')) {
            ++position;
        }
        return plain(text.mid(start, position - start).trimmed());
    }

    static QVariant plain(const QString &text)
    {
        if (text.isEmpty() || text == QStringLiteral("~") || text == QStringLiteral("null") || text == QStringLiteral("Null") || text == QStringLiteral("NULL")) {
            return QVariant::fromValue(nullptr);
        }
        if (text == QStringLiteral("true") || text == QStringLiteral("True") || text == QStringLiteral("TRUE")) {
            return true;
        }
        if (text == QStringLiteral("false") || text == QStringLiteral("False") || text == QStringLiteral("FALSE")) {
            return false;
        }
        static const QRegularExpression whole(QStringLiteral("^[-+]?[0-9]+$"));
        static const QRegularExpression decimal(QStringLiteral("^[-+]?(?:[0-9]+\\.[0-9]*|\\.[0-9]+|[0-9]+)(?:[eE][-+]?[0-9]+)?$"));
        if (whole.match(text).hasMatch()) {
            bool ok = false;
            const qlonglong number = text.toLongLong(&ok);
            if (ok) {
                return number;
            }
        }
        if (decimal.match(text).hasMatch()) {
            bool ok = false;
            const double number = text.toDouble(&ok);
            if (ok) {
                return number;
            }
        }
        return text;
    }

    QList<Line> m_lines;
    qsizetype m_index = 0;
};

// ---- writing -------------------------------------------------------------

class Writer
{
public:
    explicit Writer(const QStringList &keyOrder)
    {
        for (qsizetype index = 0; index < keyOrder.size(); ++index) {
            if (!m_rank.contains(keyOrder.at(index))) {
                m_rank.insert(keyOrder.at(index), int(index));
            }
        }
    }

    QString document(const QVariant &value)
    {
        QString out;
        if (isMap(value) && !value.toMap().isEmpty()) {
            map(out, value.toMap(), 0);
        } else if (isList(value) && !value.toList().isEmpty()) {
            list(out, value.toList(), 0);
        } else {
            out = scalar(value, 0) + QLatin1Char('\n');
        }
        return out;
    }

private:
    static bool isMap(const QVariant &value) { return value.typeId() == QMetaType::QVariantMap; }
    static bool isList(const QVariant &value) { return value.typeId() == QMetaType::QVariantList || value.typeId() == QMetaType::QStringList; }
    static bool isScalar(const QVariant &value) { return !isMap(value) && !isList(value); }

    QStringList ordered(const QVariantMap &map) const
    {
        QStringList keys = map.keys();
        std::stable_sort(keys.begin(), keys.end(), [this](const QString &a, const QString &b) {
            const int rankA = m_rank.value(a, INT_MAX);
            const int rankB = m_rank.value(b, INT_MAX);
            return rankA != rankB ? rankA < rankB : a < b;
        });
        return keys;
    }

    static QString key(const QString &text)
    {
        static const QRegularExpression safe(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.-]*$"));
        return safe.match(text).hasMatch() ? text : doubleQuoted(text);
    }

    static QString doubleQuoted(const QString &text)
    {
        QString out = QStringLiteral("\"");
        for (const QChar c : text) {
            switch (c.unicode()) {
            case '"': out.append(QStringLiteral("\\\"")); break;
            case '\\': out.append(QStringLiteral("\\\\")); break;
            case '\n': out.append(QStringLiteral("\\n")); break;
            case '\t': out.append(QStringLiteral("\\t")); break;
            case '\r': out.append(QStringLiteral("\\r")); break;
            default:
                if (c.unicode() < 0x20) {
                    out.append(QStringLiteral("\\u%1").arg(int(c.unicode()), 4, 16, QLatin1Char('0')));
                } else {
                    out.append(c);
                }
            }
        }
        out.append(QLatin1Char('"'));
        return out;
    }

    // Text that reads back as the same text without quotes.
    static bool plainSafe(const QString &text)
    {
        if (text.isEmpty() || text != text.trimmed()) {
            return false;
        }
        static const QRegularExpression looksOther(
            QStringLiteral("^(?:~|null|Null|NULL|true|True|TRUE|false|False|FALSE|[-+]?(?:[0-9]+\\.?[0-9]*|\\.[0-9]+)(?:[eE][-+]?[0-9]+)?)$"));
        if (looksOther.match(text).hasMatch()) {
            return false;
        }
        static const QString badStart = QStringLiteral("-?:,[]{}#&*!|>'\"%@`");
        if (badStart.contains(text.at(0))) {
            return false;
        }
        for (qsizetype index = 0; index < text.size(); ++index) {
            const QChar c = text.at(index);
            if (c.unicode() < 0x20 || c == QChar(0x7F)) {
                return false;
            }
            if (c == QLatin1Char(':') && (index + 1 == text.size() || text.at(index + 1).isSpace())) {
                return false;
            }
            if (c == QLatin1Char('#') && text.at(index - 1).isSpace()) {
                return false;
            }
        }
        return true;
    }

    // Text a one-line list can hold without quotes.
    static bool flowSafe(const QString &text)
    {
        static const QRegularExpression unsafe(QStringLiteral("[,\\[\\]{}]"));
        return plainSafe(text) && !unsafe.match(text).hasMatch();
    }

    // Line breaks a | block reproduces exactly.
    static bool blockSafe(const QString &text)
    {
        if (!text.contains(QLatin1Char('\n')) || text.contains(QLatin1Char('\r')) || text.contains(QLatin1Char('\t'))) {
            return false;
        }
        const QStringList lines = text.split(QLatin1Char('\n'));
        // The first line sets the block's indentation, so it can't start
        // with a space; trailing spaces on a line would be lost to editors.
        if (lines.first().isEmpty() || lines.first().at(0).isSpace()) {
            return false;
        }
        for (const QString &line : lines) {
            if (!line.isEmpty() && line.back().isSpace()) {
                return false;
            }
            for (const QChar c : line) {
                if (c.unicode() < 0x20) {
                    return false;
                }
            }
        }
        // More than one trailing line break needs |+, which is rarely what
        // a person wants to maintain: quote it instead.
        return !text.endsWith(QStringLiteral("\n\n"));
    }

    static QString number(double value)
    {
        if (std::isfinite(value) && value == std::floor(value) && std::fabs(value) < 1e15) {
            return QString::number(qlonglong(value));
        }
        return QString::number(value, 'g', 15);
    }

    // A scalar on one line, or a | block (which starts with "|" and
    // continues on indented lines).
    QString scalar(const QVariant &value, int indent) const
    {
        switch (value.typeId()) {
        case QMetaType::UnknownType:
        case QMetaType::Nullptr:
            return QStringLiteral("null");
        case QMetaType::Bool:
            return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        case QMetaType::Int:
        case QMetaType::UInt:
        case QMetaType::LongLong:
        case QMetaType::ULongLong:
            return QString::number(value.toLongLong());
        case QMetaType::Double:
        case QMetaType::Float:
            return number(value.toDouble());
        default:
            break;
        }
        if (isMap(value)) {
            return QStringLiteral("{}");
        }
        if (isList(value)) {
            return QStringLiteral("[]");
        }
        const QString text = value.toString();
        if (blockSafe(text)) {
            const bool keepsBreak = text.endsWith(QLatin1Char('\n'));
            QString body = keepsBreak ? text.chopped(1) : text;
            QString out = keepsBreak ? QStringLiteral("|") : QStringLiteral("|-");
            const QString pad(indent + 2, QLatin1Char(' '));
            for (const QString &line : body.split(QLatin1Char('\n'))) {
                out.append(QLatin1Char('\n'));
                if (!line.isEmpty()) {
                    out.append(pad + line);
                }
            }
            return out;
        }
        return plainSafe(text) ? text : doubleQuoted(text);
    }

    // A short list of plain values, written as [a, b]; empty when it isn't one.
    QString flowList(const QVariantList &items) const
    {
        QStringList parts;
        int length = 0;
        for (const QVariant &item : items) {
            if (!isScalar(item)) {
                return {};
            }
            QString part;
            if (item.typeId() == QMetaType::QString) {
                const QString text = item.toString();
                if (text.contains(QLatin1Char('\n'))) {
                    return {};
                }
                part = flowSafe(text) ? text : doubleQuoted(text);
            } else {
                part = scalar(item, 0);
            }
            length += part.size() + 2;
            parts.append(part);
        }
        return length <= 72 ? QStringLiteral("[%1]").arg(parts.join(QStringLiteral(", "))) : QString();
    }

    void map(QString &out, const QVariantMap &values, int indent, bool firstInline = false) const
    {
        const QString pad(indent, QLatin1Char(' '));
        bool first = true;
        for (const QString &name : ordered(values)) {
            out.append(first && firstInline ? QString() : pad);
            first = false;
            entry(out, key(name), values.value(name), indent);
        }
    }

    void entry(QString &out, const QString &label, const QVariant &value, int indent) const
    {
        if (isMap(value) && !value.toMap().isEmpty()) {
            out.append(label + QStringLiteral(":\n"));
            map(out, value.toMap(), indent + 2);
            return;
        }
        if (isList(value) && !value.toList().isEmpty()) {
            const QString flowed = flowList(value.toList());
            if (!flowed.isEmpty()) {
                out.append(label + QStringLiteral(": ") + flowed + QLatin1Char('\n'));
                return;
            }
            out.append(label + QStringLiteral(":\n"));
            list(out, value.toList(), indent + 2);
            return;
        }
        out.append(label + QStringLiteral(": ") + scalar(value, indent) + QLatin1Char('\n'));
    }

    void list(QString &out, const QVariantList &items, int indent) const
    {
        const QString pad(indent, QLatin1Char(' '));
        for (const QVariant &item : items) {
            out.append(pad + QStringLiteral("- "));
            if (isMap(item) && !item.toMap().isEmpty()) {
                map(out, item.toMap(), indent + 2, true);
            } else if (isList(item) && !item.toList().isEmpty()) {
                const QString flowed = flowList(item.toList());
                if (!flowed.isEmpty()) {
                    out.append(flowed + QLatin1Char('\n'));
                } else {
                    // A list inside a list: start it on the next line.
                    out.chop(1);
                    out.append(QLatin1Char('\n'));
                    list(out, item.toList(), indent + 2);
                }
            } else {
                out.append(scalar(item, indent) + QLatin1Char('\n'));
            }
        }
    }

    QHash<QString, int> m_rank;
};
}

namespace StudioYaml
{
std::optional<QVariant> parse(const QString &text, Error *error)
{
    try {
        Parser parser(text);
        return parser.document();
    } catch (const Failure &failure) {
        if (error) {
            *error = failure.error;
        }
        return std::nullopt;
    }
}

QString write(const QVariant &value, const QStringList &keyOrder)
{
    return Writer(keyOrder).document(value);
}
}
