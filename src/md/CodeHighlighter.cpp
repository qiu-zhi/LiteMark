#include "CodeHighlighter.h"

#include <QHash>
#include <QSet>
#include <QStringList>
#include <string_view>

namespace LiteMark {

namespace {

struct LangRules {
    QSet<QString> keywords;
    QSet<QString> types;
    QSet<QString> literals;
    QStringList lineComments;
    QString blockStart;
    QString blockEnd;
    QStringList quotes;
    bool hashComment = false;
    bool preproc = false;
    bool htmlTags = false;
};

QSet<QString> setOf(const QStringList &items)
{
    QSet<QString> out;
    for (const QString &s : items)
        out.insert(s);
    return out;
}

const LangRules &rulesFor(const QString &lang)
{
    static const QHash<QString, LangRules> table = [] {
        QHash<QString, LangRules> t;

        LangRules c;
        c.keywords = setOf({
            "alignas", "alignof", "and", "asm", "auto", "bool", "break", "case", "catch",
            "char", "class", "const", "consteval", "constexpr", "const_cast", "continue",
            "co_await", "co_return", "co_yield", "decltype", "default", "delete", "do",
            "double", "dynamic_cast", "else", "enum", "explicit", "export", "extern",
            "false", "float", "for", "friend", "goto", "if", "inline", "int", "long",
            "mutable", "namespace", "new", "noexcept", "not", "nullptr", "operator", "or",
            "override", "private", "protected", "public", "register", "reinterpret_cast",
            "requires", "return", "short", "signed", "sizeof", "static", "static_assert",
            "static_cast", "struct", "switch", "template", "this", "throw", "true", "try",
            "typedef", "typeid", "typename", "union", "unsigned", "using", "virtual",
            "void", "volatile", "while", "xor", "include", "define", "ifdef", "ifndef",
            "endif", "pragma",
        });
        c.types = setOf({ "std", "size_t", "int8_t", "int16_t", "int32_t", "int64_t",
                          "uint8_t", "uint16_t", "uint32_t", "uint64_t", "QString", "QObject" });
        c.literals = setOf({ "true", "false", "nullptr", "NULL" });
        c.lineComments = QStringList{ QStringLiteral("//") };
        c.blockStart = QStringLiteral("/*");
        c.blockEnd = QStringLiteral("*/");
        c.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'") };
        c.preproc = true;
        t.insert(QStringLiteral("c"), c);
        t.insert(QStringLiteral("cpp"), c);
        t.insert(QStringLiteral("c++"), c);
        t.insert(QStringLiteral("cc"), c);
        t.insert(QStringLiteral("cxx"), c);
        t.insert(QStringLiteral("h"), c);
        t.insert(QStringLiteral("hpp"), c);

        LangRules cs = c;
        cs.keywords = setOf({
            "abstract", "as", "base", "bool", "break", "byte", "case", "catch", "char",
            "checked", "class", "const", "continue", "decimal", "default", "delegate", "do",
            "double", "else", "enum", "event", "explicit", "extern", "false", "finally",
            "fixed", "float", "for", "foreach", "goto", "if", "implicit", "in", "int",
            "interface", "internal", "is", "lock", "long", "namespace", "new", "null",
            "object", "operator", "out", "override", "params", "private", "protected",
            "public", "readonly", "ref", "return", "sbyte", "sealed", "short", "sizeof",
            "stackalloc", "static", "string", "struct", "switch", "this", "throw", "true",
            "try", "typeof", "uint", "ulong", "unchecked", "unsafe", "ushort", "using",
            "virtual", "void", "volatile", "while", "var", "async", "await", "record",
            "init", "required", "global", "partial", "where", "yield",
        });
        cs.preproc = false;
        t.insert(QStringLiteral("cs"), cs);
        t.insert(QStringLiteral("csharp"), cs);

        LangRules java = c;
        java.keywords = setOf({
            "abstract", "assert", "boolean", "break", "byte", "case", "catch", "char",
            "class", "const", "continue", "default", "do", "double", "else", "enum",
            "extends", "final", "finally", "float", "for", "goto", "if", "implements",
            "import", "instanceof", "int", "interface", "long", "native", "new", "package",
            "private", "protected", "public", "return", "short", "static", "strictfp",
            "super", "switch", "synchronized", "this", "throw", "throws", "transient",
            "try", "void", "volatile", "while", "true", "false", "null", "var", "record",
            "sealed", "permits", "yield",
        });
        java.preproc = false;
        t.insert(QStringLiteral("java"), java);

        LangRules js;
        js.keywords = setOf({
            "async", "await", "break", "case", "catch", "class", "const", "continue",
            "debugger", "default", "delete", "do", "else", "export", "extends", "false",
            "finally", "for", "from", "function", "get", "if", "import", "in", "instanceof",
            "let", "new", "null", "of", "return", "set", "static", "super", "switch", "this",
            "throw", "true", "try", "typeof", "undefined", "var", "void", "while", "with",
            "yield", "interface", "type", "enum", "implements", "public", "private",
            "protected", "readonly", "as", "declare", "namespace", "abstract",
        });
        js.types = setOf({ "string", "number", "boolean", "any", "unknown", "never", "object",
                           "symbol", "bigint", "Promise", "Array", "Record", "Partial" });
        js.literals = setOf({ "true", "false", "null", "undefined", "NaN", "Infinity" });
        js.lineComments = QStringList{ QStringLiteral("//") };
        js.blockStart = QStringLiteral("/*");
        js.blockEnd = QStringLiteral("*/");
        js.quotes = QStringList{ QStringLiteral("`"), QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("js"), js);
        t.insert(QStringLiteral("javascript"), js);
        t.insert(QStringLiteral("jsx"), js);
        t.insert(QStringLiteral("ts"), js);
        t.insert(QStringLiteral("typescript"), js);
        t.insert(QStringLiteral("tsx"), js);
        t.insert(QStringLiteral("qml"), js);

        LangRules py;
        py.keywords = setOf({
            "and", "as", "assert", "async", "await", "break", "class", "continue", "def",
            "del", "elif", "else", "except", "finally", "for", "from", "global", "if",
            "import", "in", "is", "lambda", "nonlocal", "not", "or", "pass", "raise",
            "return", "try", "while", "with", "yield", "match", "case",
        });
        py.literals = setOf({ "True", "False", "None" });
        py.lineComments = QStringList{ QStringLiteral("#") };
        py.hashComment = true;
        py.quotes = QStringList{ QStringLiteral("\"\"\""), QStringLiteral("'''"),
                      QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("py"), py);
        t.insert(QStringLiteral("python"), py);

        LangRules sh;
        sh.keywords = setOf({
            "if", "then", "else", "elif", "fi", "for", "while", "until", "do", "done",
            "case", "esac", "function", "in", "select", "time", "return", "exit", "break",
            "continue", "local", "export", "readonly", "declare", "unset", "shift", "trap",
            "set", "source", "alias", "echo", "printf", "cd", "pwd", "test",
        });
        sh.lineComments = QStringList{ QStringLiteral("#") };
        sh.hashComment = true;
        sh.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'"), QStringLiteral("`") };
        t.insert(QStringLiteral("sh"), sh);
        t.insert(QStringLiteral("bash"), sh);
        t.insert(QStringLiteral("shell"), sh);
        t.insert(QStringLiteral("zsh"), sh);

        LangRules rs;
        rs.keywords = setOf({
            "as", "async", "await", "break", "const", "continue", "crate", "dyn", "else",
            "enum", "extern", "false", "fn", "for", "if", "impl", "in", "let", "loop",
            "match", "mod", "move", "mut", "pub", "ref", "return", "self", "Self", "static",
            "struct", "super", "trait", "true", "type", "unsafe", "use", "where", "while",
            "union", "macro_rules", "derive",
        });
        rs.types = setOf({ "i8", "i16", "i32", "i64", "i128", "isize", "u8", "u16", "u32",
                           "u64", "u128", "usize", "f32", "f64", "bool", "char", "str",
                           "String", "Vec", "Option", "Result", "Box", "Rc", "Arc" });
        rs.literals = setOf({ "true", "false", "None", "Some", "Ok", "Err" });
        rs.lineComments = QStringList{ QStringLiteral("//") };
        rs.blockStart = QStringLiteral("/*");
        rs.blockEnd = QStringLiteral("*/");
        rs.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("rs"), rs);
        t.insert(QStringLiteral("rust"), rs);

        LangRules go;
        go.keywords = setOf({
            "break", "case", "chan", "const", "continue", "default", "defer", "else",
            "fallthrough", "for", "func", "go", "goto", "if", "import", "interface", "map",
            "package", "range", "return", "select", "struct", "switch", "type", "var",
            "true", "false", "nil", "iota",
        });
        go.types = setOf({ "bool", "byte", "complex64", "complex128", "error", "float32",
                           "float64", "int", "int8", "int16", "int32", "int64", "rune",
                           "string", "uint", "uint8", "uint16", "uint32", "uint64",
                           "uintptr", "any" });
        go.lineComments = QStringList{ QStringLiteral("//") };
        go.blockStart = QStringLiteral("/*");
        go.blockEnd = QStringLiteral("*/");
        go.quotes = QStringList{ QStringLiteral("`"), QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("go"), go);

        LangRules sql;
        sql.keywords = setOf({
            "add", "all", "alter", "and", "any", "as", "asc", "begin", "between", "by",
            "case", "check", "column", "commit", "constraint", "create", "cross", "database",
            "default", "delete", "desc", "distinct", "drop", "else", "end", "except",
            "exists", "foreign", "from", "full", "group", "having", "in", "index", "inner",
            "insert", "into", "is", "join", "key", "left", "like", "limit", "not", "null",
            "offset", "on", "or", "order", "outer", "primary", "references", "right",
            "rollback", "select", "set", "table", "then", "top", "union", "unique", "update",
            "values", "view", "when", "where", "with",
        });
        sql.types = setOf({ "int", "integer", "bigint", "smallint", "text", "varchar",
                            "char", "boolean", "date", "datetime", "timestamp", "decimal",
                            "numeric", "float", "double", "real", "blob", "json" });
        sql.literals = setOf({ "true", "false", "null" });
        sql.lineComments = QStringList{ QStringLiteral("--"), QStringLiteral("#") };
        sql.blockStart = QStringLiteral("/*");
        sql.blockEnd = QStringLiteral("*/");
        sql.quotes = QStringList{ QStringLiteral("'"), QStringLiteral("\"") };
        t.insert(QStringLiteral("sql"), sql);

        LangRules html;
        html.lineComments = QStringList{};
        html.blockStart = QStringLiteral("<!--");
        html.blockEnd = QStringLiteral("-->");
        html.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'") };
        html.htmlTags = true;
        t.insert(QStringLiteral("html"), html);
        t.insert(QStringLiteral("xml"), html);
        t.insert(QStringLiteral("svg"), html);
        t.insert(QStringLiteral("vue"), html);
        t.insert(QStringLiteral("xhtml"), html);

        LangRules css;
        css.keywords = setOf({ "important", "media", "keyframes", "import", "supports",
                               "font-face", "from", "to", "and", "not", "only" });
        css.blockStart = QStringLiteral("/*");
        css.blockEnd = QStringLiteral("*/");
        css.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("css"), css);
        t.insert(QStringLiteral("scss"), css);
        t.insert(QStringLiteral("less"), css);

        LangRules json;
        json.literals = setOf({ "true", "false", "null" });
        json.quotes = QStringList{ QStringLiteral("\"") };
        t.insert(QStringLiteral("json"), json);
        t.insert(QStringLiteral("jsonc"), json);

        LangRules yaml;
        yaml.keywords = setOf({ "true", "false", "null", "yes", "no", "on", "off" });
        yaml.lineComments = QStringList{ QStringLiteral("#") };
        yaml.hashComment = true;
        yaml.quotes = QStringList{ QStringLiteral("\""), QStringLiteral("'") };
        t.insert(QStringLiteral("yaml"), yaml);
        t.insert(QStringLiteral("yml"), yaml);

        LangRules toml = yaml;
        toml.hashComment = true;
        toml.lineComments = QStringList{ QStringLiteral("#") };
        t.insert(QStringLiteral("toml"), toml);
        t.insert(QStringLiteral("ini"), toml);

        LangRules md;
        md.lineComments = QStringList{};
        md.quotes = QStringList{};
        t.insert(QStringLiteral("md"), md);
        t.insert(QStringLiteral("markdown"), md);

        return t;
    }();
    static const LangRules plain;
    const auto it = table.constFind(lang);
    return it == table.constEnd() ? plain : it.value();
}

QString normalizedLang(QString lang)
{
    lang = lang.trimmed().toLower();
    const int space = lang.indexOf(QLatin1Char(' '));
    if (space > 0)
        lang = lang.left(space);
    if (lang.startsWith(QLatin1Char('{')))
        return {};
    return lang;
}

bool startsWithAt(const QString &s, int i, const QString &needle)
{
    if (needle.isEmpty() || i < 0 || i + needle.size() > s.size())
        return false;
    // 用 QStringView 比较，避免每次判断都 mid() 复制一份子串。
    return std::u16string_view(reinterpret_cast<const char16_t *>(s.utf16()) + i,
                               size_t(needle.size()))
            == std::u16string_view(reinterpret_cast<const char16_t *>(needle.utf16()),
                                   size_t(needle.size()));
}

} // namespace

QVector<CodeToken> CodeHighlighter::tokenize(const QString &code, const QString &lang,
                                             const HighlightPalette &palette)
{
    QVector<CodeToken> tokens;
    const LangRules &rules = rulesFor(normalizedLang(lang));
    const int n = int(code.size());
    int i = 0;

    const auto addToken = [&](int start, int length, const QColor &color, bool italic = false) {
        if (length > 0 && color.isValid())
            tokens.append({ start, length, color, italic });
    };

    while (i < n) {
        const QChar c = code.at(i);

        if (c.isSpace()) {
            ++i;
            continue;
        }

        bool handled = false;
        for (const QString &lc : rules.lineComments) {
            if (startsWithAt(code, i, lc)) {
                int end = code.indexOf(QLatin1Char('\n'), i);
                if (end < 0)
                    end = n;
                addToken(i, end - i, palette.comment, true);
                i = end;
                handled = true;
                break;
            }
        }
        if (handled)
            continue;

        if (!rules.blockStart.isEmpty() && startsWithAt(code, i, rules.blockStart)) {
            int end = code.indexOf(rules.blockEnd, i + rules.blockStart.size());
            end = (end < 0) ? n : end + rules.blockEnd.size();
            addToken(i, end - i, palette.comment, true);
            i = end;
            continue;
        }

        if (rules.htmlTags && c == QLatin1Char('<')
            && (i + 1 < n && (code.at(i + 1).isLetter() || code.at(i + 1) == QLatin1Char('/')
                              || code.at(i + 1) == QLatin1Char('!')))) {
            int end = code.indexOf(QLatin1Char('>'), i);
            end = (end < 0) ? n : end + 1;
            addToken(i, end - i, palette.keyword);
            i = end;
            continue;
        }

        if (rules.hashComment && c == QLatin1Char('#')) {
            int end = code.indexOf(QLatin1Char('\n'), i);
            if (end < 0)
                end = n;
            addToken(i, end - i, palette.comment, true);
            i = end;
            continue;
        }

        if (rules.preproc && c == QLatin1Char('#')) {
            int end = code.indexOf(QLatin1Char('\n'), i);
            if (end < 0)
                end = n;
            addToken(i, end - i, palette.preproc);
            i = end;
            continue;
        }

        bool stringHandled = false;
        for (const QString &q : rules.quotes) {
            if (!startsWithAt(code, i, q))
                continue;
            int j = i + q.size();
            const bool multiline = (q == QLatin1String("`") || q.size() >= 3);
            while (j < n) {
                if (code.at(j) == QLatin1Char('\\') && j + 1 < n) {
                    j += 2;
                    continue;
                }
                if (startsWithAt(code, j, q)) {
                    j += q.size();
                    break;
                }
                if (!multiline && code.at(j) == QLatin1Char('\n'))
                    break;
                ++j;
            }
            addToken(i, j - i, palette.string);
            i = j;
            stringHandled = true;
            break;
        }
        if (stringHandled)
            continue;

        if (c.isDigit() || (c == QLatin1Char('.') && i + 1 < n && code.at(i + 1).isDigit())) {
            int j = i + 1;
            while (j < n) {
                const QChar d = code.at(j);
                if (d.isLetterOrNumber() || d == QLatin1Char('.') || d == QLatin1Char('_')
                    || d == QLatin1Char('x') || d == QLatin1Char('X')) {
                    ++j;
                } else if ((d == QLatin1Char('+') || d == QLatin1Char('-'))
                           && (code.at(j - 1) == QLatin1Char('e') || code.at(j - 1) == QLatin1Char('E'))) {
                    ++j;
                } else {
                    break;
                }
            }
            addToken(i, j - i, palette.number);
            i = j;
            continue;
        }

        if (c.isLetter() || c == QLatin1Char('_') || c == QLatin1Char('$')) {
            int j = i + 1;
            while (j < n) {
                const QChar d = code.at(j);
                if (d.isLetterOrNumber() || d == QLatin1Char('_') || d == QLatin1Char('$'))
                    ++j;
                else
                    break;
            }
            const QString word = code.mid(i, j - i);
            if (rules.keywords.contains(word))
                addToken(i, j - i, palette.keyword);
            else if (rules.types.contains(word))
                addToken(i, j - i, palette.type);
            else if (rules.literals.contains(word))
                addToken(i, j - i, palette.literal);
            i = j;
            continue;
        }

        ++i;
    }

    return tokens;
}

QString CodeHighlighter::escapeHtml(const QString &text)
{
    QString out;
    out.reserve(text.size() + 16);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&':
            out += QLatin1String("&amp;");
            break;
        case '<':
            out += QLatin1String("&lt;");
            break;
        case '>':
            out += QLatin1String("&gt;");
            break;
        case '"':
            out += QLatin1String("&quot;");
            break;
        default:
            out += c;
            break;
        }
    }
    return out;
}

QString CodeHighlighter::toHtml(const QString &code, const QString &lang,
                                const HighlightPalette &palette)
{
    const QVector<CodeToken> tokens = tokenize(code, lang, palette);
    if (tokens.isEmpty())
        return escapeHtml(code);

    QString out;
    out.reserve(code.size() + tokens.size() * 32);
    int pos = 0;
    for (const CodeToken &t : tokens) {
        if (t.start > pos)
            out += escapeHtml(code.mid(pos, t.start - pos));
        out += QStringLiteral("<span style=\"color:%1;%2\">")
                       .arg(t.color.name(QColor::HexRgb),
                            t.italic ? QStringLiteral("font-style:italic;") : QString())
                + escapeHtml(code.mid(t.start, t.length)) + QLatin1String("</span>");
        pos = t.start + t.length;
    }
    if (pos < code.size())
        out += escapeHtml(code.mid(pos));
    return out;
}

} // namespace LiteMark
