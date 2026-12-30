#include "PdfMerger.h"

#include "app/I18n.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QList>
#include <QRandomGenerator>
#include <QSaveFile>
#include <QVector>

#include <algorithm>
#include <cstring>
#include <memory>
#include <utility>
#include <vector>

namespace LiteMark {
namespace {

inline bool isWs(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\0';
}

inline bool isDelim(char c)
{
    return isWs(c) || c == '(' || c == ')' || c == '<' || c == '>' || c == '[' || c == ']'
            || c == '{' || c == '}' || c == '/' || c == '%';
}

inline bool isDigit(char c)
{
    return c >= '0' && c <= '9';
}

// 一份输入 PDF。对象区间靠 xref 偏移推出（Qt 按顺序写对象，偏移递增），
// 这样所有关键字查找都被限制在对象自己的字节里，不用扫整篇二进制流。
struct Source {
    QFile file;
    QByteArray blob;             // map 失败时的整读兜底
    const uchar *map = nullptr;
    qint64 size = 0;
    QHash<int, qint64> offsets;  // 对象号 -> "N G obj" 头偏移
    QHash<int, qint64> ends;     // 对象号 -> 下一对象头偏移（末对象 = 文件尾）
    QVector<int> copyOrder;      // 升序、已排除 catalog / pages / info
    QVector<int> pageNums;       // 按 /Kids 顺序
    QVector<QByteArray> pagesKeys;
    QByteArray pagesDict;
    QHash<int, int> remap;       // 原对象号 -> 新对象号
    int catalogNum = 0;
    int pagesNum = 0;
    int infoNum = 0;
};

struct ObjSpan {
    qint64 dictBegin = 0;
    qint64 dictEnd = 0;
    bool hasStream = false;
    qint64 streamBegin = 0;
    qint64 streamLen = 0;
};

qint64 findBytes(const uchar *map, qint64 size, const char *needle, qint64 from, qint64 end)
{
    const qint64 nlen = qint64(std::strlen(needle));
    if (nlen <= 0 || from < 0) return -1;
    const qint64 last = qMin(end, size) - nlen;
    const uchar first = uchar(needle[0]);
    for (qint64 i = from; i <= last; ++i) {
        if (map[i] != first) continue;
        if (std::memcmp(map + i, needle, size_t(nlen)) == 0) return i;
    }
    return -1;
}

qint64 skipWsAt(const uchar *map, qint64 size, qint64 i)
{
    while (i < size && isWs(char(map[i]))) ++i;
    return i;
}

bool readIntAt(const uchar *map, qint64 size, qint64 i, qint64 *value, qint64 *next)
{
    if (i < 0 || i >= size || !isDigit(char(map[i]))) return false;
    qint64 v = 0;
    qint64 j = i;
    while (j < size && isDigit(char(map[j]))) {
        v = v * 10 + (map[j] - '0');
        ++j;
    }
    *value = v;
    *next = j;
    return true;
}

bool readRefAt(const uchar *map, qint64 size, qint64 i, int *num, qint64 *next)
{
    qint64 a = 0, j = 0;
    if (!readIntAt(map, size, skipWsAt(map, size, i), &a, &j)) return false;
    qint64 g = 0, k = 0;
    if (!readIntAt(map, size, skipWsAt(map, size, j), &g, &k)) return false;
    const qint64 m = skipWsAt(map, size, k);
    if (m >= size || map[m] != 'R') return false;
    *num = int(a);
    *next = m + 1;
    return true;
}

qint64 skipLiteral(const uchar *map, qint64 size, qint64 i)
{
    int depth = 0;
    while (i < size) {
        const char c = char(map[i]);
        if (c == '\\') { i += 2; continue; }
        if (c == '(') ++depth;
        else if (c == ')') { --depth; if (depth == 0) return i + 1; }
        ++i;
    }
    return size;
}

qint64 skipHex(const uchar *map, qint64 size, qint64 i)
{
    while (i < size && map[i] != '>') ++i;
    return i < size ? i + 1 : size;
}

// 在字典里找 /Key 的位置（跳过字符串、十六进制串与注释）。
int findKey(const QByteArray &dict, const char *key)
{
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    const qint64 klen = qint64(std::strlen(key));
    qint64 i = 0;
    while (i < n) {
        const char c = char(p[i]);
        if (c == '%') {
            while (i < n && p[i] != '\n' && p[i] != '\r') ++i;
            continue;
        }
        if (c == '(') { i = skipLiteral(p, n, i); continue; }
        if (c == '<') {
            if (i + 1 < n && p[i + 1] == '<') { i += 2; continue; }
            i = skipHex(p, n, i);
            continue;
        }
        if (c == '/') {
            if (i + klen <= n && std::memcmp(p + i, key, size_t(klen)) == 0) {
                const qint64 after = i + klen;
                if (after >= n || isDelim(char(p[after]))) return int(i);
            }
            ++i;
            while (i < n && !isDelim(char(p[i]))) ++i;
            continue;
        }
        ++i;
    }
    return -1;
}

int refValue(const QByteArray &dict, const char *key)
{
    const int k = findKey(dict, key);
    if (k < 0) return 0;
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    int num = 0;
    qint64 next = 0;
    if (!readRefAt(p, dict.size(), k + int(std::strlen(key)), &num, &next)) return 0;
    return num;
}

QVector<int> refArray(const QByteArray &dict, const char *key)
{
    QVector<int> out;
    const int k = findKey(dict, key);
    if (k < 0) return out;
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    qint64 i = skipWsAt(p, n, k + qint64(std::strlen(key)));
    if (i >= n || p[i] != '[') return out;
    ++i;
    while (true) {
        i = skipWsAt(p, n, i);
        if (i >= n || p[i] == ']') break;
        int num = 0;
        qint64 next = 0;
        if (!readRefAt(p, n, i, &num, &next)) break;
        out.append(num);
        i = next;
    }
    return out;
}

// 字典第 1 层的 /Key 列表（数组 / 子字典里的不算）。
QVector<QByteArray> dictKeys(const QByteArray &dict)
{
    QVector<QByteArray> keys;
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    int depth = 0;
    qint64 i = 0;
    while (i < n) {
        const char c = char(p[i]);
        if (c == '%') {
            while (i < n && p[i] != '\n' && p[i] != '\r') ++i;
            continue;
        }
        if (c == '(') { i = skipLiteral(p, n, i); continue; }
        if (c == '<') {
            if (i + 1 < n && p[i + 1] == '<') { ++depth; i += 2; continue; }
            i = skipHex(p, n, i);
            continue;
        }
        if (c == '>') {
            if (i + 1 < n && p[i + 1] == '>') { --depth; i += 2; continue; }
            ++i;
            continue;
        }
        if (c == '[') { ++depth; ++i; continue; }
        if (c == ']') { --depth; ++i; continue; }
        if (c == '/' && depth == 1) {
            qint64 j = i + 1;
            while (j < n && !isDelim(char(p[j]))) ++j;
            keys.append(QByteArray(reinterpret_cast<const char *>(p + i), int(j - i)));
            i = j;
            continue;
        }
        ++i;
    }
    return keys;
}

// 找 /Key 的值区间。数组值（[...]）按括号配对找结尾，其余值读到下一个分隔符。
bool valueSpan(const QByteArray &dict, const char *key, int *begin, int *end, bool *isArray)
{
    const int k = findKey(dict, key);
    if (k < 0) return false;
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    qint64 i = skipWsAt(p, n, k + qint64(std::strlen(key)));
    if (i >= n) return false;
    if (p[i] == '[') {
        int depth = 0;
        qint64 j = i;
        while (j < n) {
            const char c = char(p[j]);
            if (c == '%') {
                while (j < n && p[j] != '\n' && p[j] != '\r') ++j;
                continue;
            }
            if (c == '(') { j = skipLiteral(p, n, j); continue; }
            if (c == '<') {
                if (j + 1 < n && p[j + 1] == '<') { ++depth; j += 2; continue; }
                j = skipHex(p, n, j);
                continue;
            }
            if (c == '>') {
                if (j + 1 < n && p[j + 1] == '>') { --depth; j += 2; continue; }
                ++j;
                continue;
            }
            if (c == '[') { ++depth; ++j; continue; }
            if (c == ']') {
                --depth;
                ++j;
                if (depth == 0) break;
                continue;
            }
            ++j;
        }
        *begin = int(i);
        *end = int(j);
        *isArray = true;
        return true;
    }
    qint64 j = i;
    while (j < n && !isDelim(char(p[j]))) ++j;
    // "N G R" 形式的引用要整段算进去
    qint64 num = 0, next = 0;
    if (readIntAt(p, n, i, &num, &next)) {
        qint64 gen = 0, gEnd = 0;
        if (readIntAt(p, n, skipWsAt(p, n, next), &gen, &gEnd)
            && skipWsAt(p, n, gEnd) < n && p[skipWsAt(p, n, gEnd)] == 'R') {
            j = skipWsAt(p, n, gEnd) + 1;
        }
    }
    *begin = int(i);
    *end = int(j);
    *isArray = false;
    return true;
}

// 重写字典文本里的所有 "N G R" 间接引用（字符串、十六进制串、注释原样保留）。
QByteArray rewriteRefs(const QByteArray &dict, const QHash<int, int> &remap)
{
    QByteArray out;
    out.reserve(dict.size() + 64);
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    qint64 i = 0;
    while (i < n) {
        const char c = char(p[i]);
        if (c == '%') {
            qint64 j = i;
            while (j < n && p[j] != '\n' && p[j] != '\r') ++j;
            out.append(reinterpret_cast<const char *>(p + i), int(j - i));
            i = j;
            continue;
        }
        if (c == '(') {
            const qint64 j = skipLiteral(p, n, i);
            out.append(reinterpret_cast<const char *>(p + i), int(j - i));
            i = j;
            continue;
        }
        if (c == '<') {
            if (i + 1 < n && p[i + 1] == '<') {
                out.append("<<", 2);
                i += 2;
                continue;
            }
            const qint64 j = skipHex(p, n, i);
            out.append(reinterpret_cast<const char *>(p + i), int(j - i));
            i = j;
            continue;
        }
        if (isDigit(c)) {
            qint64 j = i;
            while (j < n && isDigit(char(p[j]))) ++j;
            const qint64 num = QByteArray(reinterpret_cast<const char *>(p + i), int(j - i)).toLongLong();
            const qint64 k = skipWsAt(p, n, j);
            qint64 g = 0, gEnd = 0;
            if (readIntAt(p, n, k, &g, &gEnd)) {
                const qint64 m = skipWsAt(p, n, gEnd);
                if (m < n && p[m] == 'R') {
                    out.append(QByteArray::number(remap.value(int(num), int(num))));
                    out.append(" 0 R");
                    i = m + 1;
                    continue;
                }
            }
            out.append(reinterpret_cast<const char *>(p + i), int(j - i));
            i = j;
            continue;
        }
        out.append(c);
        ++i;
    }
    return out;
}

QByteArray sliceAt(const Source &s, qint64 begin, qint64 len)
{
    if (len <= 0) return QByteArray();
    return QByteArray(reinterpret_cast<const char *>(s.map + begin), int(len));
}

// 读 "N G obj" 里的整数值（/Length 的间接对象就是这种纯整数对象）。
bool readObjectIntBody(const Source &s, int objNum, qint64 *value)
{
    const auto it = s.offsets.constFind(objNum);
    if (it == s.offsets.constEnd()) return false;
    qint64 i = skipWsAt(s.map, s.size, it.value());
    qint64 num = 0, next = 0;
    if (!readIntAt(s.map, s.size, i, &num, &next)) return false;
    if (int(num) != objNum) return false;
    i = skipWsAt(s.map, s.size, next);
    qint64 gen = 0;
    if (!readIntAt(s.map, s.size, i, &gen, &next)) return false;
    i = skipWsAt(s.map, s.size, next);
    if (i + 3 > s.size || std::memcmp(s.map + i, "obj", 3) != 0) return false;
    i = skipWsAt(s.map, s.size, i + 3);
    return readIntAt(s.map, s.size, i, value, &next);
}

qint64 resolveLength(const Source &s, const QByteArray &dict)
{
    const int k = findKey(dict, "/Length");
    if (k < 0) return -1;
    const uchar *p = reinterpret_cast<const uchar *>(dict.constData());
    const qint64 n = dict.size();
    qint64 i = skipWsAt(p, n, k + 7);
    qint64 value = 0, next = 0;
    if (!readIntAt(p, n, i, &value, &next)) return -1;
    const qint64 j = skipWsAt(p, n, next);
    qint64 gen = 0, gEnd = 0;
    if (readIntAt(p, n, j, &gen, &gEnd) && skipWsAt(p, n, gEnd) < n
        && p[skipWsAt(p, n, gEnd)] == 'R') {
        qint64 indirect = 0;
        if (!readObjectIntBody(s, int(value), &indirect)) return -1;
        return indirect;
    }
    return value;
}

bool readObjectSpan(const Source &s, int objNum, ObjSpan *span)
{
    const auto it = s.offsets.constFind(objNum);
    if (it == s.offsets.constEnd()) return false;
    const qint64 off = it.value();
    const qint64 objEnd = s.ends.value(objNum, s.size);
    if (off < 0 || off >= s.size || objEnd <= off) return false;

    qint64 i = skipWsAt(s.map, s.size, off);
    qint64 num = 0, next = 0;
    if (!readIntAt(s.map, s.size, i, &num, &next)) return false;
    if (int(num) != objNum) return false;
    i = skipWsAt(s.map, s.size, next);
    qint64 gen = 0;
    if (!readIntAt(s.map, s.size, i, &gen, &next)) return false;
    i = skipWsAt(s.map, s.size, next);
    if (i + 3 > s.size || std::memcmp(s.map + i, "obj", 3) != 0) return false;
    span->dictBegin = i + 3;

    // 字典结束（">>"）后紧跟 "stream" 才算流对象；查找限制在本对象区间内。
    qint64 q = span->dictBegin;
    bool found = false;
    while (true) {
        const qint64 idx = findBytes(s.map, s.size, ">>", q, objEnd);
        if (idx < 0) break;
        const qint64 j = skipWsAt(s.map, s.size, idx + 2);
        if (j + 6 <= objEnd && std::memcmp(s.map + j, "stream", 6) == 0) {
            qint64 k = j + 6;
            if (k < objEnd && s.map[k] == '\r') ++k;
            if (k < objEnd && s.map[k] == '\n') {
                ++k;
                span->dictEnd = idx + 2;
                span->hasStream = true;
                span->streamBegin = k;
                found = true;
                break;
            }
        }
        q = idx + 2;
    }

    if (!found) {
        const qint64 idx = findBytes(s.map, s.size, "endobj", span->dictBegin, objEnd);
        if (idx < 0) return false;
        span->dictEnd = idx;
        span->hasStream = false;
        return true;
    }

    const QByteArray dict = sliceAt(s, span->dictBegin, span->dictEnd - span->dictBegin);
    const qint64 len = resolveLength(s, dict);
    if (len >= 0 && span->streamBegin + len <= objEnd) {
        const qint64 j = skipWsAt(s.map, s.size, span->streamBegin + len);
        if (j + 9 <= objEnd && std::memcmp(s.map + j, "endstream", 9) == 0) {
            span->streamLen = len;
            return true;
        }
    }
    const qint64 idx = findBytes(s.map, s.size, "endstream", span->streamBegin, objEnd);
    if (idx < 0) return false;
    qint64 end = idx;
    if (end > span->streamBegin && s.map[end - 1] == '\n') --end;
    if (end > span->streamBegin && s.map[end - 1] == '\r') --end;
    span->streamLen = end - span->streamBegin;
    return true;
}

QByteArray objectDict(const Source &s, int objNum, bool *ok)
{
    ObjSpan span;
    if (!readObjectSpan(s, objNum, &span)) {
        if (ok) *ok = false;
        return QByteArray();
    }
    if (ok) *ok = true;
    return sliceAt(s, span.dictBegin, span.dictEnd - span.dictBegin);
}

// 经典 xref 表 + trailer；xref 流（PDF 1.5+ 的 /Type /XRef）不支持。
bool parseXref(Source &s, QString *error)
{
    const qint64 tailStart = qMax<qint64>(0, s.size - 4096);
    const qint64 sx = findBytes(s.map, s.size, "startxref", tailStart, s.size);
    if (sx < 0) return false;
    qint64 next = 0;
    qint64 xrefOff = 0;
    if (!readIntAt(s.map, s.size, skipWsAt(s.map, s.size, sx + 9), &xrefOff, &next)) return false;
    if (xrefOff <= 0 || xrefOff >= s.size) return false;
    if (xrefOff + 4 > s.size || std::memcmp(s.map + xrefOff, "xref", 4) != 0) {
        if (error) *error = I18n::translate(QStringLiteral("不支持 xref 流式 PDF"));
        return false;
    }

    qint64 p = xrefOff + 4;
    while (true) {
        p = skipWsAt(s.map, s.size, p);
        if (p + 7 <= s.size && std::memcmp(s.map + p, "trailer", 7) == 0) break;
        qint64 first = 0, count = 0;
        if (!readIntAt(s.map, s.size, p, &first, &next)) return false;
        p = skipWsAt(s.map, s.size, next);
        if (!readIntAt(s.map, s.size, p, &count, &next)) return false;
        p = next;
        for (qint64 k = 0; k < count; ++k) {
            p = skipWsAt(s.map, s.size, p);
            qint64 off = 0, gen = 0;
            if (!readIntAt(s.map, s.size, p, &off, &next)) return false;
            p = skipWsAt(s.map, s.size, next);
            if (!readIntAt(s.map, s.size, p, &gen, &next)) return false;
            p = skipWsAt(s.map, s.size, next);
            if (p >= s.size) return false;
            const char type = char(s.map[p]);
            ++p;
            if (type == 'n' && off > 0 && off < s.size) s.offsets.insert(int(first + k), off);
        }
    }

    const qint64 dictBegin = skipWsAt(s.map, s.size, p + 7);
    const qint64 dictEnd = findBytes(s.map, s.size, ">>", dictBegin, s.size);
    if (dictEnd < 0) return false;
    const QByteArray trailer = sliceAt(s, dictBegin, dictEnd + 2 - dictBegin);
    s.catalogNum = refValue(trailer, "/Root");
    s.infoNum = refValue(trailer, "/Info");
    return s.catalogNum > 0;
}

// xref 坏了的兜底：整篇扫 "N G obj" 头。
void scanObjects(Source &s)
{
    s.offsets.clear();
    qint64 i = 0;
    while (i < s.size) {
        const qint64 lineBegin = i;
        qint64 next = 0;
        qint64 num = 0;
        if (readIntAt(s.map, s.size, i, &num, &next)) {
            const qint64 j = skipWsAt(s.map, s.size, next);
            qint64 gen = 0, gEnd = 0;
            if (readIntAt(s.map, s.size, j, &gen, &gEnd)) {
                const qint64 k = skipWsAt(s.map, s.size, gEnd);
                if (k + 3 <= s.size && std::memcmp(s.map + k, "obj", 3) == 0) {
                    if (!s.offsets.contains(int(num))) s.offsets.insert(int(num), lineBegin);
                }
            }
        }
        const qint64 eol = findBytes(s.map, s.size, "\n", i, s.size);
        if (eol < 0) break;
        i = eol + 1;
    }
    const qint64 t = findBytes(s.map, s.size, "trailer", 0, s.size);
    if (t >= 0) {
        const qint64 dictBegin = skipWsAt(s.map, s.size, t + 7);
        const qint64 dictEnd = findBytes(s.map, s.size, ">>", dictBegin, s.size);
        if (dictEnd > 0) {
            const QByteArray trailer = sliceAt(s, dictBegin, dictEnd + 2 - dictBegin);
            s.catalogNum = refValue(trailer, "/Root");
            s.infoNum = refValue(trailer, "/Info");
        }
    }
}

bool openSource(const QString &path, Source *s, QString *error)
{
    s->file.setFileName(path);
    if (!s->file.open(QIODevice::ReadOnly)) {
        if (error) *error = I18n::translate(QStringLiteral("无法读取 %1：%2")).arg(path, s->file.errorString());
        return false;
    }
    s->size = s->file.size();
    if (s->size <= 0) {
        if (error) *error = I18n::translate(QStringLiteral("%1 是空文件")).arg(path);
        return false;
    }
    s->map = s->file.map(0, s->size);
    if (!s->map) {
        s->blob = s->file.readAll();
        if (s->blob.size() != s->size) {
            if (error) *error = I18n::translate(QStringLiteral("读取 %1 失败")).arg(path);
            return false;
        }
        s->map = reinterpret_cast<const uchar *>(s->blob.constData());
    }

    QString xrefError;
    if (!parseXref(*s, &xrefError)) {
        if (!xrefError.isEmpty()) {
            if (error) *error = xrefError;
            return false;
        }
        scanObjects(*s);
    }
    if (s->offsets.isEmpty() || s->catalogNum <= 0) {
        if (error) *error = I18n::translate(QStringLiteral("%1 的 PDF 结构无法解析")).arg(path);
        return false;
    }

    // 对象区间：Qt 按顺序写对象，下一个更大的偏移就是本对象的结束。
    QVector<QPair<qint64, int>> sorted;
    sorted.reserve(s->offsets.size());
    for (auto it = s->offsets.constBegin(); it != s->offsets.constEnd(); ++it)
        sorted.append({it.value(), it.key()});
    std::sort(sorted.begin(), sorted.end());
    for (int i = 0; i < sorted.size(); ++i) {
        const qint64 end = (i + 1 < sorted.size()) ? sorted.at(i + 1).first : s->size;
        s->ends.insert(sorted.at(i).second, end);
    }

    bool ok = false;
    const QByteArray catalog = objectDict(*s, s->catalogNum, &ok);
    if (!ok) {
        if (error) *error = I18n::translate(QStringLiteral("%1 的 /Catalog 读不出来")).arg(path);
        return false;
    }
    s->pagesNum = refValue(catalog, "/Pages");
    if (s->pagesNum <= 0) {
        if (error) *error = I18n::translate(QStringLiteral("%1 的 /Catalog 里没有 /Pages")).arg(path);
        return false;
    }
    const QByteArray pages = objectDict(*s, s->pagesNum, &ok);
    if (!ok) {
        if (error) *error = I18n::translate(QStringLiteral("%1 的 /Pages 读不出来")).arg(path);
        return false;
    }
    // 页树节点上除 Kids/Count 之外的键（Qt 会写 /ProcSet 这类可继承属性）原样保留，
    // 这里只把键集合记下来，合并时要求各份输入一致。
    s->pagesKeys = dictKeys(pages);
    s->pagesDict = pages;
    s->pageNums = refArray(pages, "/Kids");
    if (s->pageNums.isEmpty()) {
        if (error) *error = I18n::translate(QStringLiteral("%1 没有页面")).arg(path);
        return false;
    }
    for (int num : std::as_const(s->pageNums)) {
        if (!s->offsets.contains(num)) {
            if (error) *error = I18n::translate(QStringLiteral("%1 的页对象 %2 不在 xref 里")).arg(path).arg(num);
            return false;
        }
    }
    return true;
}

} // namespace

bool mergePdfs(const QStringList &inputs, const QString &outputPath,
               const PdfMergeHooks &hooks, QString *error)
{
    auto fail = [&](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (inputs.isEmpty()) return fail(I18n::translate(QStringLiteral("没有可合并的 PDF")));

    std::vector<std::unique_ptr<Source>> sources;
    sources.reserve(size_t(inputs.size()));
    qint64 totalBytes = 0;
    for (const QString &input : inputs) {
        auto s = std::make_unique<Source>();
        if (!openSource(input, s.get(), error)) return false;
        totalBytes += s->size;
        sources.push_back(std::move(s));
    }

    // 1 = /Pages，2 = /Catalog，3 = /Info，其余对象从 4 起按输入顺序重新编号。
    const int newPages = 1;
    const int newCatalog = 2;
    const int newInfo = 3;
    int nextNum = 4;
    QVector<int> allPages;
    for (const auto &holder : sources) {
        Source &s = *holder;
        s.remap.insert(s.pagesNum, newPages);
        s.remap.insert(s.catalogNum, newCatalog);
        if (s.infoNum > 0) s.remap.insert(s.infoNum, newInfo);
        QList<int> nums = s.offsets.keys();
        std::sort(nums.begin(), nums.end());
        for (int num : std::as_const(nums)) {
            if (num == s.pagesNum || num == s.catalogNum || num == s.infoNum) continue;
            if (s.remap.contains(num)) continue;
            s.remap.insert(num, nextNum++);
            s.copyOrder.append(num);
        }
        for (int pageNum : std::as_const(s.pageNums)) allPages.append(s.remap.value(pageNum, 0));
    }
    for (int num : std::as_const(allPages)) {
        if (num <= 0) return fail(I18n::translate(QStringLiteral("页对象重编号失败")));
    }

    QSaveFile out(outputPath);
    if (!out.open(QIODevice::WriteOnly))
        return fail(I18n::translate(QStringLiteral("无法写入 %1：%2")).arg(outputPath, out.errorString()));

    QVector<qint64> xref(nextNum, -1);
    qint64 pos = 0;
    bool cancelled = false;
    auto writeRaw = [&](const char *data, qint64 len) {
        if (len <= 0) return;
        out.write(data, len);
        pos += len;
    };
    auto writeBytes = [&](const QByteArray &bytes) { writeRaw(bytes.constData(), bytes.size()); };
    auto beginObject = [&](int num) {
        xref[num] = pos;
        writeBytes(QByteArray::number(num) + " 0 obj\n");
    };
    auto endObject = [&]() { writeRaw("\nendobj\n", 8); };

    writeRaw("%PDF-1.4\n%\xE2\xE3\xCF\xD3\n", 15);

    // 各份输入的页树节点键集合必须一致，否则后几份的可继承属性会被丢掉。
    {
        QVector<QByteArray> firstKeys = sources.front()->pagesKeys;
        std::sort(firstKeys.begin(), firstKeys.end());
        for (size_t i = 1; i < sources.size(); ++i) {
            QVector<QByteArray> keys = sources[i]->pagesKeys;
            std::sort(keys.begin(), keys.end());
            if (keys != firstKeys)
                return fail(I18n::translate(QStringLiteral("第 %1 段的 /Pages 属性与第 1 段不一致，无法合并")).arg(i + 1));
        }
    }

    beginObject(newPages);
    {
        // 以第一份的页树节点为底，只换掉 /Kids 与 /Count —— /ProcSet 这类
        // 可继承属性原样留着。
        QByteArray pages = rewriteRefs(sources.front()->pagesDict, sources.front()->remap);
        QByteArray kids = "[";
        for (int num : std::as_const(allPages)) {
            kids += ' ';
            kids += QByteArray::number(num);
            kids += " 0 R";
        }
        kids += " ]";
        int begin = 0, end = 0;
        bool isArray = false;
        if (!valueSpan(pages, "/Kids", &begin, &end, &isArray) || !isArray)
            return fail(I18n::translate(QStringLiteral("/Pages 里的 /Kids 读不出来")));
        pages.replace(begin, end - begin, kids);
        if (!valueSpan(pages, "/Count", &begin, &end, &isArray))
            return fail(I18n::translate(QStringLiteral("/Pages 里的 /Count 读不出来")));
        pages.replace(begin, end - begin, QByteArray::number(allPages.size()));
        writeBytes(pages);
    }
    endObject();

    beginObject(newCatalog);
    {
        const Source &first = *sources.front();
        const QByteArray catalog = objectDict(first, first.catalogNum, nullptr);
        writeBytes(rewriteRefs(catalog, first.remap));
    }
    endObject();

    beginObject(newInfo);
    {
        const Source &first = *sources.front();
        QByteArray info;
        if (first.infoNum > 0) info = objectDict(first, first.infoNum, nullptr);
        if (info.isEmpty()) info = QByteArrayLiteral("<< /Producer (LiteMark) >>");
        writeBytes(rewriteRefs(info, first.remap));
    }
    endObject();

    int sinceCheck = 0;
    for (const auto &holder : sources) {
        const Source &s = *holder;
        for (int num : std::as_const(s.copyOrder)) {
            ObjSpan span;
            if (!readObjectSpan(s, num, &span))
                return fail(I18n::translate(QStringLiteral("对象 %1 读取失败")).arg(num));
            const QByteArray dict = sliceAt(s, span.dictBegin, span.dictEnd - span.dictBegin);
            beginObject(s.remap.value(num));
            writeBytes(rewriteRefs(dict, s.remap));
            if (span.hasStream) {
                writeRaw("\nstream\n", 8);
                writeRaw(reinterpret_cast<const char *>(s.map + span.streamBegin), span.streamLen);
                writeRaw("\nendstream", 10);
            }
            endObject();

            if (++sinceCheck >= 256) {
                sinceCheck = 0;
                if (hooks.cancel && hooks.cancel->load()) {
                    cancelled = true;
                    break;
                }
                if (hooks.progress && totalBytes > 0)
                    hooks.progress(qBound(0.0, double(pos) / double(totalBytes), 1.0));
            }
        }
        if (cancelled) break;
    }
    if (cancelled) {
        out.cancelWriting();
        if (error) *error = I18n::translate(QStringLiteral("已取消"));
        return false;
    }

    const qint64 xrefPos = pos;
    writeBytes("xref\n0 " + QByteArray::number(nextNum) + "\n");
    auto writeEntry = [&](qint64 offset, int gen, char type) {
        QByteArray entry = QByteArray::number(offset).rightJustified(10, '0') + ' '
                + QByteArray::number(gen).rightJustified(5, '0') + ' ' + type + " \n";
        writeBytes(entry);
    };
    writeEntry(0, 65535, 'f');
    for (int num = 1; num < nextNum; ++num) {
        if (xref.at(num) < 0) writeEntry(0, 65535, 'f');
        else writeEntry(xref.at(num), 0, 'n');
    }

    const QByteArray stamp = QByteArray::number(QDateTime::currentMSecsSinceEpoch())
            + QByteArray::number(QRandomGenerator::global()->generate64());
    const QByteArray id = QCryptographicHash::hash(stamp, QCryptographicHash::Md5).toHex();
    QByteArray trailer = "trailer\n<< /Size " + QByteArray::number(nextNum)
            + " /Root " + QByteArray::number(newCatalog) + " 0 R"
            + " /Info " + QByteArray::number(newInfo) + " 0 R"
            + " /ID [ <" + id + "> <" + id + "> ] >>\n"
            + "startxref\n" + QByteArray::number(xrefPos) + "\n%%EOF\n";
    writeBytes(trailer);

    if (!out.commit()) return fail(I18n::translate(QStringLiteral("写入 %1 失败：%2")).arg(outputPath, out.errorString()));
    if (hooks.progress) hooks.progress(1.0);
    return true;
}

} // namespace LiteMark
