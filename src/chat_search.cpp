#include "chat_search.h"
#include <icu.h>
#include <QtEndian>

QString foldChatText(QStringView text) {
    auto normalized = text.toString().normalized(QString::NormalizationForm_KC);
    if (normalized.isEmpty())
        return {};
    // Qt's simple case folding cannot expand e.g. sharp s to "ss".
    QString folded(normalized.size() + 8, Qt::Uninitialized);
    UErrorCode error = U_ZERO_ERROR;
    auto fold = [&] {
        return u_strFoldCase(reinterpret_cast<UChar *>(folded.data()), int(folded.size()),
                             reinterpret_cast<const UChar *>(normalized.utf16()), int(normalized.size()),
                             U_FOLD_CASE_DEFAULT, &error);
    };
    int size = fold();
    if (error == U_BUFFER_OVERFLOW_ERROR) {
        folded.resize(size);
        error = U_ZERO_ERROR;
        size = fold();
    }
    folded.resize(size);
    return folded;
}
QString chatMatchHtml(const QString &text, const QString &word, bool highlight, int length) {
    QTextBoundaryFinder grapheme(QTextBoundaryFinder::Grapheme, text);
    QList<int> original{0}, folded{0};
    QString haystack;
    UErrorCode error = U_ZERO_ERROR;
    const auto nfkc = unorm2_getNFKCInstance(&error);
    int end;
    while ((end = grapheme.toNextBoundary()) >= 0) {
        // Compatibility Jamo, for example, can compose across original grapheme boundaries.
        if (nfkc && end < text.size()) {
            auto c = text[end];
            UChar32 next = c.isHighSurrogate() && end + 1 < text.size() && text[end + 1].isLowSurrogate()
                ? QChar::surrogateToUcs4(c, text[end + 1]) : c.unicode();
            if (!unorm2_hasBoundaryBefore(nfkc, next))
                continue;
        }
        if (!highlight && original.size() > length) {
            original.append(end);
            break;
        }
        if (highlight)
            haystack += foldChatText(QStringView(text).sliced(original.last(), end - original.last()));
        original.append(end);
        folded.append(int(haystack.size()));
    }
    QList<QPair<int, int>> ranges;
    if (highlight && !word.isEmpty()) {
        qsizetype from = 0, at;
        while ((at = haystack.indexOf(word, from)) >= 0) {
            int first = int(std::upper_bound(folded.cbegin(), folded.cend(), at) - folded.cbegin()) - 1;
            int last = int(std::lower_bound(folded.cbegin(), folded.cend(), at + word.size()) - folded.cbegin());
            if (!ranges.isEmpty() && first <= ranges.last().second)
                ranges.last().second = last;
            else
                ranges.append({first, last});
            from = at + word.size();
        }
    }
    const int start = ranges.isEmpty() ? 0 : std::max(0, ranges.first().first - std::min(8, length / 4));
    const int stop = std::min(int(original.size()) - 1, start + length);
    QString html = start ? QStringLiteral("…") : QString();
    auto append = [&](int a, int b) {
        html += text.mid(original[a], original[b] - original[a]).toHtmlEscaped().replace(u' ', QChar(0xa0));
    };
    int cursor = start;
    for (auto [a,b] : ranges) {
        if (a >= stop)
            break;
        append(cursor, a);
        html += "<span class='match'>";
        cursor = std::min(b, stop);
        append(a, cursor);
        html += "</span>";
    }
    append(cursor, stop);
    if (stop + 1 < original.size())
        html += "…";
    return html;
}
static int flags(const QJsonObject &m, qint64 viewerUid) {
    return (m["type"] == "sc" ? 1 : 0) | (isFilterableSticker(m, viewerUid) ? 2 : 0);
}
bool ChatQuery::matches(QByteArrayView name, QByteArrayView body, int bits) const {
    if (word.isEmpty() || (mode == 2 && !(bits & 1)) || (mode == 1 && (bits & 1)) ||
        (hideStickers && !(bits & 1) && (bits & 2)))
        return false;
    return (field != SearchField::Body && name.contains(word)) || (field != SearchField::Name && body.contains(word));
}
bool ChatQuery::matches(const QJsonObject &m, qint64 viewerUid) const {
    return matches(foldChatText(m["name"].toString()).toUtf8(), foldChatText(m["text"].toString()).toUtf8(),
                   flags(m, viewerUid));
}
static QByteArray rawPage(const ChatModel::Source &s, QFile &file, int page) {
    if (!file.isOpen() && !file.open(QIODevice::ReadOnly))
        return {};
    qint64 start = page ? s.sealed.ends[page - 1] : 0;
    qint64 bytes = s.sealed.ends[page] - start;
    if (!file.seek(start))
        return {};
    auto data = file.read(bytes);
    return data.size() == bytes ? data : QByteArray{};
}
QByteArray ChatSearchIndex::normalizedPage(const ChatModel::Source &s, QFile &raw, int page, bool &ok, int token) {
    auto it = blocks.constFind(page);
    if (it != blocks.cend() && indexFile->seek(it->start)) {
        auto data = indexFile->read(it->bytes);
        if (data.size() == it->bytes)
            return data;
        blocks.remove(page);
        indexError = true;
    }
    const auto json = rawPage(s, raw, page);
    QByteArray result;
    qsizetype pos = 0;
    for (int i = 0; i < ChatPages::pageSize; ++i) {
        if (i % 16 == 0 && generation != token)
            return {};
        const auto end = json.indexOf('\n', pos);
        if (end < 0) {
            ok = false;
            return {};
        }
        const auto m = QJsonDocument::fromJson(QByteArray::fromRawData(json.constData() + pos, end - pos)).object();
        if (m.isEmpty())
            ok = false;
        result.append(char(flags(m, s.viewerUid)));
        for (const auto key : {"name", "text"}) {
            const auto value = foldChatText(m[key].toString()).toUtf8();
            const auto length = qToLittleEndian<quint32>(quint32(value.size()));
            result.append(reinterpret_cast<const char *>(&length), sizeof(length));
            result.append(value);
        }
        pos = end + 1;
    }
    if (!indexFile && !indexError) {
        indexFile = std::make_unique<QTemporaryFile>(QFileInfo(raw.fileName()).absolutePath() + "/search-XXXXXX.idx");
        indexError = !indexFile->open();
    }
    if (!indexError && ok) {
        qint64 offset = indexFile->size();
        if (indexFile->seek(offset) && indexFile->write(result) == result.size() && indexFile->flush())
            blocks.insert(page, {offset, int(result.size())});
        else
            indexError = true;
    }
    return result;
}
void ChatSearchIndex::warm(int token, const ChatModel::Source &s) {
    if (!s.sealed.file)
        return;
    QFile raw(s.sealed.file->path);
    for (int p = int(s.sealed.ends.size()) - 1; p >= s.first / ChatPages::pageSize && generation == token; --p) {
        bool ok = true;
        if (!blocks.contains(p) && !indexError)
            normalizedPage(s, raw, p, ok, token);
    }
}
void ChatSearchIndex::clear() {
    source = {};
    blocks.clear();
    matches.clear();
    prefixHits.clear();
    indexFile.reset();
    indexError = false;
}
void ChatSearchIndex::scan(int token, ChatModel::Source snapshot, ChatQuery query) {
    if (generation != token)
        return;
    source = std::move(snapshot);
    current = query;
    matches.clear();
    prefixHits.clear();
    total = 0;
    QFile raw(source.sealed.file ? source.sealed.file->path : QString());
    bool ok = !source.storageFailed;
    int sent = 0;
    QElapsedTimer clock;
    clock.start();
    auto publish = [&] {
        if (total > sent && sent < 50) {
            fetch(token, 0);
            sent = total;
        }
        if (clock.elapsed() >= 35) {
            emit progress(token, total, false, !ok);
            clock.restart();
        }
    };
    auto mark = [&](int key) {
        auto &page = matches[key / ChatPages::pageSize];
        if (page.bits.isEmpty())
            page.bits.resize(ChatPages::pageSize);
        page.bits.setBit(key % ChatPages::pageSize);
        ++page.count;
        ++total;
    };
    for (int i = int(source.tail.size()) - 1; i >= 0; --i) {
        if (generation != token)
            return;
        if (query.matches(source.tail[i], source.viewerUid))
            mark(source.tailStart + i);
    }
    publish();
    for (int p = int(source.sealed.ends.size()) - 1; p >= source.first / ChatPages::pageSize; --p) {
        if (generation != token)
            return;
        bool readable = true;
        const auto page = normalizedPage(source, raw, p, readable, token);
        ok &= readable;
        QByteArrayView bytes(page);
        int key = p * ChatPages::pageSize;
        while (!bytes.isEmpty()) {
            if (key % 32 == 0 && generation != token)
                return;
            int bits = bytes.front();
            bytes.slice(1);
            auto field = [&] {
                auto size = qFromLittleEndian<quint32>(bytes.data());
                auto value = bytes.sliced(4, size);
                bytes.slice(4 + size);
                return value;
            };
            auto name = field(), body = field();
            if (key >= source.first && key < source.tailStart && query.matches(name, body, bits))
                mark(key);
            ++key;
        }
        publish();
    }
    for (auto it = source.prefix.crbegin(); it != source.prefix.crend(); ++it)
        if (query.matches(it->second, source.viewerUid)) {
            prefixHits.append(it->first);
            ++total;
        }
    if (generation == token) {
        if (sent < std::min(50, total) || !total)
            fetch(token, 0);
        emit progress(token, total, !source.incomplete || source.storageFailed, !ok || indexError);
    }
}
void ChatSearchIndex::fetch(int token, int offset) {
    if (generation != token)
        return;
    int skip = offset;
    ChatHits hits;
    QFile raw(source.sealed.file ? source.sealed.file->path : QString());
    for (int p = (source.end - 1) / ChatPages::pageSize; p >= source.first / ChatPages::pageSize && hits.size() < 50; --p) {
        auto it = matches.constFind(p);
        if (it == matches.cend())
            continue;
        if (skip >= it->count) {
            skip -= it->count;
            continue;
        }
        QList<QByteArray> lines;
        if (p < source.sealed.ends.size())
            lines = rawPage(source, raw, p).split('\n');
        for (int i = ChatPages::pageSize - 1; i >= 0 && hits.size() < 50; --i) {
            if (!it->bits.testBit(i))
                continue;
            if (skip) {
                --skip;
                continue;
            }
            const int key = p * ChatPages::pageSize + i;
            hits.append({key, key >= source.tailStart ? source.tail.value(key - source.tailStart)
                                                      : QJsonDocument::fromJson(lines.value(i)).object()});
        }
    }
    for (int key : prefixHits) {
        if (hits.size() == 50)
            break;
        if (skip) {
            --skip;
            continue;
        }
        for (const auto &item : source.prefix)
            if (item.first == key)
                hits.append(item);
    }
    const auto word = QString::fromUtf8(current.word);
    for (auto &[key, m] : hits) {
        if (generation != token)
            return;
        const auto ms = m["timestamp_ms"].toInteger();
        const auto time = ms > 0 ? QDateTime::fromMSecsSinceEpoch(ms).toString("HH:mm:ss") :
                          key < 0 ? QStringLiteral("近期") : QString();
        m["result_html"] = "<span class='author'>" +
            chatMatchHtml(m["name"].toString(), word, current.field != SearchField::Body, 22) + " " + time +
            "</span><br><span class='message'>" +
            chatMatchHtml(m["text"].toString(), word, current.field != SearchField::Name, 72) + "</span>";
    }
    emit results(token, offset, hits);
}
