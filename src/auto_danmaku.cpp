#include "auto_danmaku.h"
#include "store.h"

qsizetype danmakuLength(QStringView text) {
    // The live web composer charges one unit for printable ASCII and two per other UTF-16 unit.
    qsizetype units = 0;
    for (const auto ch : text)
        units += ch.unicode() >= 0x20 && ch.unicode() <= 0x7e ? 1 : 2;
    return units;
}

QStringList DanmakuItem::messages(QString &error) const {
    error.clear();
    if (chars < 1 || chars > maxDanmakuLimit || seconds < 1 || seconds > 3600) {
        error = "请检查字数和发送间隔";
        return {};
    }
    auto text = body;
    text.replace("\r\n", "\n").replace('\r', '\n');
    text.replace(QChar::LineSeparator, '\n').replace(QChar::ParagraphSeparator, '\n');
    QStringList result;
    if (mode == Repeat || mode == Lines) {
        if (mode == Repeat && text.contains('\n')) {
            error = "独轮车只能输入一条弹幕";
            return {};
        }
        int number = 0;
        for (auto line : QStringTokenizer{text, QChar('\n')}) {
            ++number;
            line = line.trimmed();
            if (line.isEmpty())
                continue;
            const auto size = danmakuLength(line);
            if (size > chars) {
                error = QString("第 %1 行长度为 %2，上限为 %3").arg(number).arg(size).arg(chars);
                return {};
            }
            result.append(line.toString());
        }
    } else if (mode == Split || mode == LegacySplit) {
        text.remove('\n');
        // Preserve combining marks and joined emoji even when they cost several units.
        QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, text);
        qsizetype start = 0, previous = 0;
        int used = 0;
        auto append = [&](qsizetype end) {
            const auto part = QStringView(text).sliced(start, end - start).trimmed();
            if (!part.isEmpty())
                result.append(part.toString());
            start = end;
            used = 0;
        };
        for (auto end = finder.toNextBoundary(); end >= 0; end = finder.toNextBoundary()) {
            const auto cluster = QStringView(text).sliced(previous, end - previous);
            const auto n = mode == LegacySplit
                ? cluster.size() - std::count_if(cluster.begin(), cluster.end(), [](QChar c) { return c.isLowSurrogate(); })
                : danmakuLength(cluster);
            if (n > chars) {
                error = QString("有字符组合长度为 %1，请调高上限或修改正文").arg(n);
                return {};
            }
            if (used + n > chars)
                append(previous);
            used += int(n);
            previous = end;
        }
        append(text.size());
    }
    if (result.isEmpty())
        error = story() ? QStringLiteral("请输入正文") : QStringLiteral("请输入弹幕");
    return result;
}

QList<DanmakuItem> DanmakuItem::library(Store &store, bool stories) {
    QList<DanmakuItem> items;
    for (auto value : store.rows("SELECT * FROM auto_danmaku WHERE (mode<>0)=? ORDER BY id DESC", {int(stories)})) {
        const auto row = value.toMap();
        items.append({row["id"].toLongLong(), Mode(row["mode"].toInt()), row["title"].toString(),
                      row["body"].toString(), row["chars"].toInt(), row["seconds"].toInt(), row["sent"].toInt()});
    }
    return items;
}
bool DanmakuItem::save(Store &store) {
    if (chars < 1 || chars > maxDanmakuLimit || mode == LegacySplit)
        return false;
    QSqlQuery query(store.db);
    query.prepare(id ? "UPDATE auto_danmaku SET mode=?,title=?,body=?,chars=?,seconds=?,sent=? WHERE id=?"
                     : "INSERT INTO auto_danmaku(mode,title,body,chars,seconds,sent) VALUES(?,?,?,?,?,?)");
    query.addBindValue(int(mode));
    query.addBindValue(title);
    query.addBindValue(body);
    query.addBindValue(chars);
    query.addBindValue(seconds);
    query.addBindValue(sent);
    if (id)
        query.addBindValue(id);
    if (!query.exec() || query.numRowsAffected() != 1)
        return false;
    if (!id)
        id = query.lastInsertId().toLongLong();
    return id > 0;
}
bool DanmakuItem::setProgress(Store &store, int count) {
    QSqlQuery query(store.db);
    query.prepare("UPDATE auto_danmaku SET sent=? WHERE id=? AND sent=?");
    query.addBindValue(count);
    query.addBindValue(id);
    query.addBindValue(sent);
    if (!query.exec() || query.numRowsAffected() != 1)
        return false;
    sent = count;
    return true;
}
bool DanmakuItem::remove(Store &store) const {
    return store.exec("DELETE FROM auto_danmaku WHERE id=?", {id});
}
