#include "../src/ui.h"
#include "qt_wait.h"
#include <QtEndian>
#include <stdexcept>

namespace {
void check(bool ok, const char *why) {
    if (!ok)
        throw std::runtime_error(why);
}
QJsonObject history(QString name, QString body, QString id, QString timeline = {}) {
    return {{"nickname", name}, {"text", body}, {"uid", 21}, {"id_str", id}, {"timeline", timeline}};
}
QJsonObject message(QString name, QString body, QString id, qint64 ms) {
    return {{"name", name}, {"text", body}, {"uid", 21}, {"type", "normal"}, {"id_str", id},
            {"timestamp_ms", ms}, {"stream_ms", 0}, {"fine_time", true}};
}
QJsonObject superChat(qint64 id, qint64 start) {
    return {{"id", id}, {"start_time", start}, {"end_time", start + 300}, {"time", 200},
            {"uid", 21}, {"price", 100}, {"message", "点歌"}, {"user_info", QJsonObject{{"uname", "听众"}}}};
}
void checkHistory(Store &store) {
    ChatSocket socket;
    QJsonObject parsed;
    QObject::connect(&socket, &ChatSocket::messages, [&](const auto &items) { parsed = items.value(0); });
    QJsonArray meta;
    while (meta.size() < 15)
        meta.append(0);
    meta[4] = 1795996000123LL;
    meta.append(QJsonObject{{"extra", R"({"id_str":"opaque-live-id"})"}});
    auto json = QJsonDocument(QJsonObject{{"cmd", "DANMU_MSG"}, {"info", QJsonArray{meta, "正文", QJsonArray{21,"昵称"}}}})
                    .toJson(QJsonDocument::Compact);
    QByteArray packet(16, 0);
    qToBigEndian<quint32>(16 + json.size(), packet.data());
    qToBigEndian<quint16>(16, packet.data() + 4);
    qToBigEndian<quint32>(5, packet.data() + 8);
    socket.receive(packet + json);
    check(parsed["id_str"] == "opaque-live-id" && parsed["fine_time"].toBool(), "WebSocket keeps platform ID and millisecond precision");
    const QString stamp = "2026-11-29 12:00:30";
    auto older = history("昵称", "旧", "early", stamp);
    auto same = history("昵称", "同秒", "", stamp);
    auto fine = history("昵称", "细粒度", "", stamp + ".125");
    auto records = recentChatMessages({{"room", QJsonArray{fine, older, same}},
                                       {"admin", QJsonArray{older, history("管理员", "无时间", "", "未知")}}});
    check(records.size() == 4 && records[0]["name"] == "管理员" && !records[0].contains("timestamp_ms"),
          "history merges two groups, preserves public name and unknown time");
    auto ms = QDateTime(QDate(2026,11,29), QTime(4,0,30), QTimeZone::UTC).toMSecsSinceEpoch();
    check(records[1]["timestamp_ms"].toInteger() == ms && records[3]["timestamp_ms"].toInteger() == ms + 125,
          "Beijing seconds and milliseconds");
    auto m = message("昵称", "细粒度", "", ms + 125);
    ChatModel model(store.cache, store.disk, nullptr);
    model.addHistory(records);
    check(model.rowCount() == 5 && model.index(4).data(Qt::UserRole).toJsonObject()["divider"].toBool(),
          "initial prefix and divider");
    model.add({m, message("昵称", "同秒", "", ms), message("昵称", "旧", "early", ms)});
    check(model.rowCount() == 6 && model.searchSource().prefix.size() == 2, "exact ID and unique millisecond overlap");
    model.add({m});
    check(model.searchSource().prefix.size() == 3, "ambiguous millisecond overlap preserves both originals");
    model.filter(2, false);
    check(model.rowCount() == 0, "SC filter removes prefix and divider");
    model.beginSession();
    model.filter(0);
    model.add(QList<QJsonObject>(2501, message("观众", "刷屏", "", ms)));
    auto cold = history("观众", "带标识的旧页弹幕", "cold");
    model.beginSession();
    model.add({message("观众", "旧页弹幕", "cold", ms)});
    model.add(QList<QJsonObject>(2505, message("观众", "刷屏", "", ms)));
    model.addHistory(recentChatMessages({{"room", QJsonArray{cold, older}}}));
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto active = superChat(9876543210LL, now - 100);
    auto duplicate = active;
    duplicate["id"] = "9876543210";
    const auto scRows = activeSuperChatMessages({{"list", QJsonArray{active, duplicate, superChat(2, now - 301),
                                                                      superChat(3, now + 300)}}});
    check(scRows.size() == 1 && scRows[0]["id_str"] == "9876543210" && scRows[0]["type"] == "sc" &&
          scRows[0]["name"] == "听众" && scRows[0]["price"] == 100 && scRows[0]["duration"] == 300 &&
          scRows[0]["timestamp_ms"].toInteger() == (now - 100) * 1000 && scRows[0]["history"].toBool(),
          "active SC snapshot keeps card metadata and skips duplicate, expired and future entries");
    model.addHistory(scRows);
    check(waitFor([&] { return model.searchSource().prefix.size() == 2; }), "both snapshots survive overlapping cold-page scans");
    check(model.rowForKey(model.liveCount() - 1) == model.rowCount() - 1, "stable key after session transition");
    json = QJsonDocument(QJsonObject{{"cmd", "SUPER_CHAT_MESSAGE"}, {"data", duplicate}}).toJson(QJsonDocument::Compact);
    qToBigEndian<quint32>(16 + json.size(), packet.data());
    socket.receive(packet + json);
    check(parsed["id_str"] == scRows[0]["id_str"], "live SC preserves the same platform ID as the snapshot");
    model.add({message("观众", "普通", "9876543210", now * 1000)});
    model.filter(2, true);
    check(model.rowCount() == 2 && model.keyAtRow(0) < -1, "SC filter includes snapshot even on normal ID collision");
    model.add({parsed});
    check(model.rowCount() == 1 && model.keyAtRow(0) >= 0, "live SC replaces its historical copy and divider");
    model.beginSession();
    model.add({parsed});
    model.add(QList<QJsonObject>(2100, message("昵称", "其他", "", now * 1000)));
    model.addHistory(activeSuperChatMessages({{"list", QJsonArray{active, superChat(9, now - 60)}}}));
    model.addHistory(recentChatMessages({{"room", QJsonArray{cold}}}));
    check(waitFor([&] { return model.searchSource().prefix.size() == 2; }) && model.rowCount() == 3 &&
          model.index(0).data(Qt::UserRole).toJsonObject()["id_str"] == "9" && model.keyAtRow(2) >= 0,
          "snapshot arriving after a live SC on disk keeps only the live copy");
    ChatModel empty(store.cache, store.disk, nullptr);
    empty.addHistory({});
    check(empty.rowCount() == 0, "empty success has no divider");
}
// Measure presentation at the normal widget entry point, including the input debounce.
class PaintProbe : public QObject {
  public:
    QLabel *status;
    QListWidget *list;
    QString expected;
    QElapsedTimer age;
    int first = -1, final = -1, pageSize = 0;
    bool eventFilter(QObject *o, QEvent *event) override {
        if (event->type() == QEvent::Paint && age.isValid()) {
            if (o == list->viewport() && first < 0 && pageSize && list->count() == pageSize) {
                auto item = list->item(0);
                if (item && item->data(Qt::UserRole + 1).toString().contains("background-color")) {
                    QTimer::singleShot(0, this, [this] { if (first < 0) first = int(age.elapsed()); });
                }
            }
            if (o == status && status->text() == expected && final < 0)
                QTimer::singleShot(0, this, [this] { if (final < 0) final = int(age.elapsed()); });
        }
        return false;
    }
};
void benchmarkSearch(ChatModel &model) {
    QWidget host;
    auto layout = new QVBoxLayout(&host);
    auto panel = new ChatSearchPanel(&model, &host);
    layout->addWidget(panel);
    host.resize(320, 600);
    host.show();
    panel->open();
    auto edit = panel->findChild<QLineEdit *>();
    PaintProbe probe;
    probe.list = panel->findChild<QListWidget *>();
    probe.status = panel->findChild<QLabel *>();
    probe.list->viewport()->installEventFilter(&probe);
    probe.status->installEventFilter(&probe);
    struct Case {
        QString word;
        int count;
        QList<int> first, final;
    };
    QList<Case> cases{{"歌", 66679}, {"琥珀", 1}, {"无匹配", 0}};
    for (int trial = -1; trial < 100; ++trial) {
        for (auto &c : cases) {
            probe.pageSize = std::min(50, c.count);
            probe.expected = c.count ? QString("共 %1 条").arg(c.count) : QStringLiteral("没有匹配的弹幕");
            probe.first = probe.final = -1;
            probe.age.start();
            edit->setText(c.word);
            check(waitFor([&] { return probe.final >= 0 && (!c.count || probe.first >= 0); }, 3500, 1),
                  "benchmark final count and first page painted");
            probe.age.invalidate();
            if (trial >= 0) {
                c.first.append(c.count ? probe.first : probe.final);
                c.final.append(probe.final);
            }
        }
    }
    for (auto &c : cases) {
        std::sort(c.first.begin(), c.first.end());
        std::sort(c.final.begin(), c.final.end());
        std::printf("%s: 100 hot UI searches, first/final P50 %d/%d, P95 %d/%d, P99 %d/%d ms\n",
                    c.word.toUtf8().constData(), c.first[49], c.final[49], c.first[94], c.final[94],
                    c.first[98], c.final[98]);
    }
}
void checkIndependentSearches(Store &store) {
    // Simultaneous instances of the same room share a disk lane, each has its own file and keys.
    QThread threads[4];
    std::vector<std::unique_ptr<ChatModel>> rooms;
    QList<ChatSearchIndex *> workers;
    QObject receiver;
    int complete = 0;
    for (int n = 0; n < 4; ++n) {
        rooms.push_back(std::make_unique<ChatModel>(store.cache, store.disk, nullptr));
        auto worker = new ChatSearchIndex;
        workers.append(worker);
        worker->moveToThread(&threads[n]);
        QObject::connect(&threads[n], &QThread::finished, worker, &QObject::deleteLater);
        threads[n].start(QThread::LowPriority);
        rooms.back()->add(QList<QJsonObject>(1000, message(QString::number(n), QString("标签 %1").arg(n), {}, 0)));
        QObject::connect(worker, &ChatSearchIndex::progress, &receiver, [&,n](int, int found, bool end, bool incomplete) {
            if (end && !incomplete && found == (n == 0 ? 1000 : 0))
                ++complete;
        });
    }
    store.disk.drain();
    QCoreApplication::processEvents();
    for (int n = 0; n < 4; ++n)
        QMetaObject::invokeMethod(workers[n], [w = workers[n], s = rooms[n]->searchSource()] {
            w->scan(0, s, {QStringLiteral("标签 0").toUtf8()});
        });
    const bool passed = waitFor([&] { return complete == 4; });
    for (auto &thread : threads) {
        thread.quit();
        thread.wait();
    }
    check(passed, "simultaneous search indexes remain isolated");
    QFile obstructed(store.root + "/not-a-directory");
    check(obstructed.open(QIODevice::WriteOnly), "prepare failed storage");
    ChatModel degraded(obstructed.fileName(), store.disk, nullptr);
    degraded.add(QList<QJsonObject>(2100, message("昵称", "正文", {}, 0)));
    check(waitFor([&] { return degraded.searchSource().storageFailed; }), "detect unavailable raw cache");
    ChatSearchIndex partial;
    bool warned = false;
    QObject::connect(&partial, &ChatSearchIndex::progress, [&](int, int count, bool done, bool incomplete) {
        warned |= done && incomplete && count == 2000;
    });
    partial.scan(0, degraded.searchSource(), {QStringLiteral("正文").toUtf8()});
    check(warned, "disk failure still searches hot rows and reports partial coverage");
}
void checkSearch(Store &store, bool benchmark) {
    ChatModel model(store.cache, store.disk, nullptr);
    constexpr int size = 100017;
    for (int pos = 0; pos < size;) {
        QList<QJsonObject> batch;
        while (batch.size() < 500 && pos < size) {
            auto m = message(pos % 3 ? "路人" : "ＡＢ歌", pos == 0 ? "最旧的琥珀信标" :
                             pos % 2 ? "副歌 Straße 👩‍🎤" : "空 格＆标点", {}, 0);
            if (pos % 10 == 0)
                m["type"] = "sc";
            if (pos % 10 == 1)
                m["sticker_only"] = true;
            batch.append(m);
            ++pos;
        }
        model.add(batch);
    }
    model.addHistory(recentChatMessages({{"room", QJsonArray{history("ＡＢ歌", "前缀 Straße", "pre")}}}));
    check(waitFor([&] { auto s = model.searchSource(); return s.sealed.ends.size() == 200 && s.prefix.size() == 1; }),
          "committed pages and unsealed tail published");
    auto src = model.searchSource();
    check(src.tail.size() == 17 && !src.incomplete, "complete search snapshot");
    ChatSearchIndex index;
    int found = -1, firstMs = -1;
    ChatHits hits;
    bool done = false;
    QElapsedTimer timer;
    QObject::connect(&index, &ChatSearchIndex::results, [&](int, int, ChatHits h) {
        if (!h.isEmpty() && firstMs < 0)
            firstMs = int(timer.elapsed());
        hits = std::move(h);
    });
    QObject::connect(&index, &ChatSearchIndex::progress, [&](int, int n, bool end, bool incomplete) {
        check(!incomplete, "full search range was available");
        found = n;
        done = end;
    });
    auto query = [&](QString word, SearchField field, int mode = 0, bool hide = false) {
        timer.restart();
        firstMs = -1;
        done = false;
        index.scan(++index.generation, src, {foldChatText(word.trimmed()).toUtf8(), field, mode, hide});
        check(done, "query reports completion");
        return found;
    };
    const int expected = size / 2 + 1;
    check(query(" STRASSE ", SearchField::Either) == expected && hits.size() == 50 &&
          hits.first().first == size - 2, "full case fold, tail and prefix included");
    std::printf("100017 live messages, first index scan: first hits %d ms, complete %lld ms\n", firstMs, timer.elapsed());
    index.fetch(index.generation, expected - 1);
    check(hits.size() == 1 && hits[0].first < -1, "oldest search page contains history");
    check(query("aB歌", SearchField::Name) == (size + 2) / 3 + 1, "NFKC name search");
    check(query("歌", SearchField::Either) == size / 2 + (size + 5) / 6 + 1, "one result per message for either field");
    check(query("琥珀", SearchField::Body, 2) == 1 && hits.first().first == 0, "SC on oldest disk page");
    check(query("空 格&", SearchField::Body) == (size - 1) / 2, "internal spaces and punctuation");
    check(query("👩‍🎤", SearchField::Body, 0, true) == size / 2 - (size + 8) / 10, "sticker filter and emoji");
    check(query("无匹配", SearchField::Either) == 0 && hits.isEmpty(), "complete empty search");
    auto html = chatMatchHtml("前🚶‍♀️Ａß<后", "ass", true, 20);
    check(html.contains(">Ａß</span>") && html.contains("🚶‍♀️") && html.contains("&lt;"), "safe original grapheme highlight");
    check(chatMatchHtml("x👩‍🎤y", "👩", true, 12).contains(">👩‍🎤</span>"), "whole emoji highlighted");
    index.scan(index.generation - 1, {}, {});
    check(found == 0, "stale search ignored");
    if (benchmark)
        benchmarkSearch(model);
}
struct WaitingReply {
    QPointer<QObject> owner;
    Reply cb;
    void finish(QJsonObject j, QString error = {}) {
        if (owner)
            cb(j, error);
    }
};
class MockApi : public Api {
  public:
    QList<WaitingReply> histories, superChats, catalogs, posts;
    QList<QUrlQuery> bodies;
    QStringList chatRooms;
    bool online = false;
    void get(QObject *owner, QString path, QUrlQuery q, Reply cb) override {
        if (path.endsWith("/gethistory")) {
            check(q.queryItemValue("roomid") == "98765", "history uses canonical room");
            histories.append({owner, cb});
            return;
        }
        if (path.endsWith("/av/v1/SuperChat/getMessageList")) {
            check(q.queryItemValue("room_id") == "98765", "SC snapshot uses canonical room");
            superChats.append({owner, cb});
            return;
        }
        if (path.endsWith("/GetEmoticons")) {
            check(q.queryItemValue("room_id") == "98765" && q.queryItemValue("platform") == "pc", "emoticon request contract");
            catalogs.append({owner, cb});
            return;
        }
        if (path.endsWith("/getDanmuInfo"))
            chatRooms.append(q.queryItemValue("id"));
        QJsonObject data;
        if (path.endsWith("/get_info"))
            data = {{"room_id", 98765}, {"live_status", int(online)}, {"live_time", 1234}};
        QTimer::singleShot(0, owner, [cb, data] { cb({{"code", 0}, {"data", data}}, {}); });
    }
    void post(QObject *owner, QString path, QUrlQuery q, Reply cb, QDeadlineTimer deadline, std::stop_token) override {
        check(path.endsWith("/msg/send"), "unexpected mock POST");
        check(!deadline.isForever() && deadline.remainingTime() <= 1000, "one-second network deadline");
        posts.append({owner, cb});
        bodies.append(q);
    }
};
QPushButton *findButton(QWidget *w, const QString &text) {
    for (auto b : w->findChildren<QPushButton *>())
        if (b->text() == text)
            return b;
    return nullptr;
}
QJsonObject pack(int type, QJsonArray items) {
    return {{"pkg_name", QString("包 %1").arg(type)}, {"pkg_type", type}, {"pkg_perm", 1}, {"emoticons", items}};
}
void checkEmoteGridSettles(QWidget *sidebar, QListWidget *grid, QTabBar *tabs) {
    sidebar->setFixedWidth(320);
    tabs->setCurrentIndex(3);
    auto *last = grid->item(9);
    check(last && waitFor([&] { return grid->visualItemRect(last).isValid(); }), "room emote cells laid out");
    // Ten items fit in three rows at four columns. At three columns the fourth row needs scrolling.
    waitFor([] { return false; }, 100);
    QRect lastRect = grid->visualItemRect(last);
    int changes = 0;
    waitFor([&] {
        auto rect = grid->visualItemRect(last);
        if (rect != lastRect) {
            ++changes;
            lastRect = rect;
        }
        return changes > 1;
    }, 250, 3);
    auto *bar = grid->verticalScrollBar();
    check(changes <= 1 && bar->maximum() == 0 && grid->viewport()->rect().contains(lastRect),
          "room emote grid settles with all three rows visible");
    sidebar->setFixedWidth(190);
    check(waitFor([&] { return bar->maximum() > 0; }), "narrow emote grid scrolls");
    grid->scrollToItem(last, QAbstractItemView::PositionAtBottom);
    check(waitFor([&] { return grid->viewport()->rect().contains(grid->visualItemRect(last)); }),
          "last room emote reachable after resizing");
    tabs->setCurrentIndex(0);
}
void checkRoom(Store &store, const QString &fixture) {
    MockApi api;
    api.cookie = "SESSDATA=mock; bili_jct=mock-csrf";
    api.device = "mock";
    api.mixin = "mock";
    store.settings["chat"] = false;
    store.settings["hotkey"] = false;
    Shell shell(store, api);
    shell.show();
    auto room = shell.openRoom("123");
    check(waitFor([&] { return room->id == "98765"; }) && api.histories.isEmpty(),
          "collapsed waiting room defers history");
    auto model = qobject_cast<ChatModel *>(room->model);
    QPointer<ChatWire> wire = room->findChild<ChatWire *>();
    check(wire && api.chatRooms.value(0) == "98765" && !room->online && !room->qn,
          "waiting room starts chat for the canonical room without a media stream");
    room->toggleChat();
    check(api.histories.size() == 1 && api.superChats.isEmpty(), "waiting room requests recent danmaku on expansion");
    wire->arrived({message("观众", "等待开播", "offline-live", 1000)});
    check(waitFor([&] { return model->rowCount() == 1; }), "waiting room displays realtime danmaku");
    api.histories.first().finish({{"data", QJsonObject{{"room", QJsonArray{
        history("观众", "下播时发送", "offline-history")}}}}});
    check(model->rowCount() == 3 &&
          model->index(0).data(Qt::UserRole).toJsonObject()["id_str"] == "offline-history",
          "waiting room displays recent danmaku");
    room->toggleChat();
    api.online = true;
    room->refresh();
    check(waitFor([&] { return room->online; }) && api.histories.size() == 1 && api.superChats.isEmpty(),
          "collapsed sidebar defers both snapshots");
    check(wire && room->findChild<ChatWire *>() == wire, "going live keeps the room chat connection");
    room->toggleChat();
    QElapsedTimer held;
    held.start();
    check(api.histories.size() == 2 && api.superChats.size() == 1 && api.catalogs.isEmpty(),
          "both snapshots requested independently, directory lazy");
    const int n = 100;
    QList<QJsonObject> live;
    for (int i = 0; i < n; ++i)
        live.append(message("实时", "直播正文", i ? QString::number(i) : QStringLiteral("live"), 2000));
    wire->arrived(live);
    check(waitFor([&] { return model->rowCount() == n; }), "live arrives while HTTP pending");
    QTcpServer media;
    if (!fixture.isEmpty()) {
        QFile input(fixture);
        check(input.open(QIODevice::ReadOnly) && input.size() < (32 << 20), "short FLV fixture");
        auto bytes = input.readAll();
        check(media.listen(QHostAddress::LocalHost), "local media source");
        QObject::connect(&media, &QTcpServer::newConnection, &media, [&, bytes] {
            auto peer = media.nextPendingConnection();
            QObject::connect(peer, &QTcpSocket::readyRead, peer, [peer, bytes] {
                peer->readAll();
                peer->write("HTTP/1.1 200 OK\r\nContent-Type: video/x-flv\r\nConnection: keep-alive\r\n\r\n");
                peer->write(bytes);
            });
        });
        room->usePlan({{QString("http://127.0.0.1:%1/view.flv").arg(media.serverPort())},{10000},10000,"AVC",false});
        check(waitFor([&] { return room->player->submittedVideoFrames() > 0; }, 5000), "first picture before HTTP history");
        room->record();
        check(waitFor([&] { return room->rec && !room->recordingPath().isEmpty(); }), "recording before history");
        check(waitFor([&] { return held.elapsed() >= 5000; }, 5500), "five-second delayed HTTP fixture");
    }
    auto list = room->findChild<ChatListView *>();
    list->pauseFollowRequested();
    list->scrollTo(model->index(42), QAbstractItemView::PositionAtTop);
    QApplication::processEvents();
    const int anchor = model->keyAtRow(list->indexAt({1,1}).row());
    const int y = list->visualRect(model->index(model->rowForKey(anchor))).y();
    auto j = QJsonObject{{"code", 0}, {"data", QJsonObject{{"room", QJsonArray{
        history("旧昵称", "旧正文", "old"), history("实时", "直播正文", "live")}}}}};
    api.histories.last().finish(j);
    QApplication::processEvents();
    check(model->rowCount() == n + 2 && model->rowForKey(anchor) >= 0 &&
          list->visualRect(model->index(model->rowForKey(anchor))).y() == y, "late prefix preserves pixel anchor");
    const auto now = QDateTime::currentSecsSinceEpoch();
    const auto scReply = QJsonObject{{"data", QJsonObject{{"list", QJsonArray{superChat(1, now - 60),
                                                                             superChat(2, now - 90)}}}}};
    api.superChats.first().finish(scReply);
    QApplication::processEvents();
    check(model->rowCount() == n + 4 && model->index(1).data(Qt::UserRole).toJsonObject()["id_str"] == "2" &&
          model->index(2).data(Qt::UserRole).toJsonObject()["id_str"] == "1" &&
          list->visualRect(model->index(model->rowForKey(anchor))).y() == y, "SCs merge in time order and preserve scroll");
    auto unread = room->findChild<QPushButton *>("unread");
    check(unread && unread->isHidden(), "history creates no unread");
    wire->arrived({message("实时", "录制中", "next", 2100)});
    check(waitFor([&] { return model->rowCount() == n + 5; }), "live continues after history");
    if (room->rec) {
        const auto file = room->recordingPath();
        room->stopRecord();
        check(waitFor([&] { return !room->rec; }), "recording sealed");
        QFile dm(QFileInfo(file).absolutePath() + "/" + QFileInfo(file).completeBaseName() + ".dm.ndjson");
        check(dm.open(QIODevice::ReadOnly), "recorded sidecar exists");
        auto data = dm.readAll();
        check(data.count('\n') == n + 1 && !data.contains("history") && !data.contains("offline-live") &&
              data.contains("next"), "exactly once recording of live danmaku");
    }
    room->openChatSearch();
    auto search = room->findChild<ChatSearchPanel *>();
    auto edit = search->findChild<QLineEdit *>();
    auto results = search->findChild<QListWidget *>();
    QInputMethodEvent preedit("jiu", {});
    QApplication::sendEvent(edit, &preedit);
    check(!waitFor([&] { return results->count() > 0; }, 120), "IME composition does not submit a query");
    QInputMethodEvent commit;
    commit.setCommitString("不命中");
    QApplication::sendEvent(edit, &commit);
    edit->setText("点歌");
    check(waitFor([&] { return results->count() == 2; }), "backfilled SCs are searchable");
    edit->setText("直播");
    edit->setText("旧正文");
    check(waitFor([&] { return results->count() == 1; }), "search displayed history");
    auto first = results->item(0)->data(Qt::UserRole);
    wire->arrived({message("新", "旧正文的新命中", "new", 2200)});
    check(waitFor([&] { return findButton(search, "有 1 条新结果 · 刷新") != nullptr; }) &&
          results->count() == 1 && results->item(0)->data(Qt::UserRole) == first, "new hits preserve search position");
    results->itemClicked(results->item(0));
    check(list->isVisible() && search->active(), "result opens context");
    room->openChatSearch();
    check(edit->text() == "旧正文" && results->count() == 1, "return from context");
    room->closeChatSearch();
    auto panel = room->findChild<RoomEmotes *>();
    auto entry = room->findChild<QLineEdit *>("chatEntry");
    QPushButton *smile = nullptr;
    for (auto b : room->findChildren<QPushButton *>())
        if (b->accessibleName() == "房间表情")
            smile = b;
    check(smile && entry && panel, "composer controls");
    QJsonObject image{{"emoji", "宽图"}, {"emoticon_unique", "official_1234567890123456789012345"},
                      {"perm", 1}, {"width", 200}, {"height", 60}};
    QJsonObject locked{{"emoji", "早上好"}, {"perm", 0}, {"unlock_show_text", "粉丝团"}};
    QJsonObject token{{"emoji", "[dog]"}, {"perm", 1}, {"width", 0}, {"height", 0}};
    QJsonArray roomEmotes;
    for (int i = 0; i < 10; ++i)
        roomEmotes.append(QJsonObject{{"emoji", QString("专属%1").arg(i)}, {"perm", 1},
                                      {"emoticon_unique", QString("room_%1").arg(i)}});
    auto catalog = QJsonObject{{"code", 0}, {"data", QJsonObject{{"data", QJsonArray{
        pack(1, {image, locked}), pack(3, {token}), pack(99, {image}), pack(2, roomEmotes)}}}}};
    entry->setText("a草稿");
    entry->setCursorPosition(1);
    smile->click();
    check(api.catalogs.size() == 1, "first popup requests catalog");
    api.catalogs[0].finish(catalog);
    auto grid = panel->findChild<QListWidget *>();
    auto tabs = panel->findChild<QTabBar *>();
    check(grid->count() == 2 && tabs->count() == 4 && grid->item(1)->toolTip().contains("粉丝团"), "catalog and lock state");
    const QString path = store.root + "/wide.png";
    QImage strip({200, 60}, QImage::Format_ARGB32);
    strip.fill(Qt::red);
    check(strip.save(path), "wide fixture");
    QSize decoded;
    api.image(panel, QUrl::fromLocalFile(path), {100, 58}, [&](QImage i) { decoded = i.size(); }, Qt::KeepAspectRatio);
    check(waitFor([&] { return decoded == QSize(100, 30); }), "image fits viewport using decoded aspect");
    auto sidebar = panel->parentWidget();
    for (int width : {190, 320, 450}) {
        sidebar->setFixedWidth(width);
        check(waitFor([&] {
            return panel->isVisible() && panel->width() <= width &&
                   !entry->geometry().intersects(smile->geometry());
        }), "emote panel fits and the composer controls do not overlap");
    }
    checkEmoteGridSettles(sidebar, grid, tabs);
    grid->itemClicked(grid->item(1));
    check(panel->isVisible() && api.posts.isEmpty(), "locked item cannot send");
    tabs->setCurrentIndex(2);
    grid->itemActivated(grid->item(0));
    check(panel->isVisible(), "unknown type cannot be selected");
    tabs->setCurrentIndex(1);
    grid->itemActivated(grid->item(0));
    check(!panel->isVisible() && entry->text() == "a[dog]草稿" && api.posts.isEmpty(), "inline marker inserted at cursor");
    findButton(room, "发送")->click();
    check(api.posts.size() == 1 && !api.bodies.last().hasQueryItem("dm_type") &&
          api.bodies.last().queryItemValue("msg", QUrl::FullyDecoded) == "a[dog]草稿", "text send contract");
    check(shell.focusWidget() == entry, "manual send keeps the composer ready");
    const auto center = room->player->rect().center();
    QMouseEvent outside(QEvent::MouseButtonPress, center, room->player->mapToGlobal(center),
                        Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(room->player, &outside);
    api.posts.last().finish({{"code", 0}});
    check(shell.focusWidget() != entry, "send acknowledgement stole focus back");
    entry->setText("保留草稿");
    smile->click();
    check(api.catalogs.size() == 1, "five-minute cached catalog");
    grid->itemClicked(grid->item(0));
    auto send = findButton(room, "发送");
    auto timeoutShown = [&] {
        for (auto label : room->findChildren<QLabel *>())
            if (label->isVisible() && label->text().contains("发送超时"))
                return true;
        return false;
    };
    QElapsedTimer elapsed;
    elapsed.start();
    send->click();
    send->click();
    check(api.posts.size() == 2 && api.bodies.last().queryItemValue("msg") == image["emoticon_unique"].toString() &&
          api.bodies.last().queryItemValue("dm_type") == "1" && api.bodies.last().queryItemValue("roomid") == "98765" &&
          api.bodies.last().queryItemValue("csrf") == "mock-csrf", "single POST with room, ID, CSRF and sticker type");
    check(!send->isEnabled() && send->text() == "发送中", "sticker send locks composer");
    check(waitFor([&] { return send->isEnabled(); }, 1600) && elapsed.elapsed() >= 950 && timeoutShown(),
          "missing sticker response unlocks after one second");
    check(entry->isReadOnly() && entry->text() == "保留草稿" && api.posts.size() == 2,
          "timeout preserves sticker and text, no automatic retry");
    send->click();
    api.posts[1].finish({{"code", 0}});
    check(entry->isReadOnly() && !send->isEnabled() && !timeoutShown(), "late success cannot clear a sticker retry");
    api.posts.last().finish({{"code", -403}, {"message", "表情权限不足"}}, "拒绝");
    check(api.catalogs.size() == 2 && !send->isEnabled(), "permission refusal refreshes the current room");
    api.catalogs.last().finish(catalog);
    check(send->isEnabled(), "refreshed permission applies to pending sticker");
    send->click();
    api.posts.last().finish({{"code", 0}});
    check(!entry->isReadOnly() && entry->text() == "保留草稿", "sticker acknowledgement restores draft");
    send->click();
    const auto textPost = api.posts.size() - 1;
    check(waitFor([&] { return send->isEnabled(); }, 1600) && timeoutShown() &&
          entry->text() == "保留草稿" && api.posts.size() == textPost + 1, "text timeout keeps the draft");
    send->click();
    api.posts[textPost].finish({{"code", -1}, {"message", "禁言"}}, "拒绝");
    check(!send->isEnabled() && send->text() == "发送中", "late failure does not finish text retry");
    api.posts.last().finish({{"code", 0}});
    check(entry->text().isEmpty() && !timeoutShown(), "only the current success clears the draft");
    entry->setText("新草稿");
    check(send->isEnabled(), "late failure cannot block later sends");
    shell.accountsChanged();
    check(api.histories.size() == 3 && model->rowCount() == 0, "identity reset invalidates old display");
    api.histories.last().finish({}, "超时");
    findButton(room, "近期弹幕暂不可用 · 重试")->click();
    check(api.histories.size() == 4 && api.superChats.size() == 2, "normal retry leaves pending SC request alone");
    wire = room->findChild<ChatWire *>();
    api.online = false;
    room->refresh();
    check(waitFor([&] { return !room->online; }), "confirmed offline");
    check(wire && room->findChild<ChatWire *>() == wire && api.histories.size() == 5,
          "going offline keeps the room chat connection and reloads recent danmaku");
    api.histories[3].finish(j);
    api.superChats.last().finish(scReply);
    check(model->rowCount() == 0, "discard old session response");
    wire->arrived({message("观众", "直播结束", "after-live", 2300)});
    check(waitFor([&] { return model->rowCount() == 1; }), "realtime danmaku continues after going offline");
    api.online = true;
    room->refresh();
    check(waitFor([&] { return api.histories.size() == 6; }), "next broadcast loads its own history");
    api.histories.last().finish({{"code", 0}, {"data", QJsonObject{{"room", QJsonArray{}}}}});
    api.superChats.last().finish({}, "超时");
    findButton(room, "醒目留言暂不可用 · 重试")->click();
    check(api.histories.size() == 6 && api.superChats.size() == 4, "SC retry leaves successful normal history alone");
    api.superChats.last().finish({{"code", 0}, {"data", QJsonObject{{"list", QJsonValue::Null}}}});
    check(!model->rowCount(), "empty history is normal success");
    smile->click();
    api.catalogs.last().finish({{"code", -101}}, "未登录");
    check(panel->isVisible() && findButton(panel, "去登录")->isVisible(), "expired catalog offers login");
    panel->hide();
    smile->click();
    api.catalogs.last().finish({{"code", 0}, {"data", QJsonObject{{"data", QJsonArray{pack(1, {})}}}}});
    check(!grid->isVisible(), "empty packages have no selectable grid");
    panel->hide();
    api.cookie.clear();
    shell.accountsChanged();
    api.superChats.last().finish(scReply);
    check(model->rowCount() == 3, "guest sees SC history while normal history is pending");
    const int scKey = model->keyAtRow(0);
    api.histories.last().finish(j);
    check(model->rowForKey(scKey) == 2, "SC keeps its key when older normal history arrives");
    const int scCalls = api.superChats.size();
    room->toggleChat();
    room->toggleChat();
    check(api.superChats.size() == scCalls, "reopening the sidebar keeps the same session snapshot");
    const int calls = api.catalogs.size();
    smile->click();
    check(findButton(panel, "去登录")->isVisible() && api.catalogs.size() == calls, "guest popup offers login without a request");
    shell.close();
}
}
void checkLiveChatFeatures(Store &store, const QString &fixture, bool benchmark) {
    checkHistory(store);
    checkIndependentSearches(store);
    checkSearch(store, benchmark);
    checkRoom(store, fixture);
}
