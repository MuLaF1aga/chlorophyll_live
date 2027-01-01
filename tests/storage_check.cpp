#include "qt_wait.h"
#include "../src/ui.h"
#include "../src/theme.h"
#include <QtEndian>
#include <windows.h>
#include <psapi.h>
#include <cstdio>
#include <brotli/encode.h>
QJsonArray checkReplayView(Store &store, const QString &media, const QString &sidecarMedia);
QJsonObject checkChatScroll(Store &store, ChatModel &model);
void checkChatSelection(Store &store);
void checkLiveChatFeatures(Store &store, const QString &fixture, bool benchmark);
void checkHandover(Store &store, const QString &firstFile, const QString &otherFile);
void checkHandoverPlayback(Store &store, const QString &file);
static void require(bool ok, const char *reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
static void checkChatFocus(Shell &shell, Room *room, ChatListView *view) {
    // Dispatch through the window so Qt applies focus policies and routes outside clicks to the popup.
    auto click = [&](QWidget *widget, QPoint point = {}) {
        auto *window = shell.windowHandle();
        const auto global = widget->mapToGlobal(point.isNull() ? widget->rect().center() : point);
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            const auto buttons = type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton;
            QMouseEvent event(type, window->mapFromGlobal(global), global, Qt::LeftButton, buttons, Qt::NoModifier);
            QApplication::sendEvent(window, &event);
        }
        QCoreApplication::processEvents();
    };
    auto *entry = room->findChild<QLineEdit *>("chatEntry");
    auto *panel = room->findChild<QFrame *>("panel");
    auto *smile = room->findChild<QPushButton *>("emotes");
    auto *popup = room->findChild<RoomEmotes *>();
    auto *automatic = room->findChild<QPushButton *>("autoDanmaku");
    require(entry && panel && smile && popup && automatic, "missing chat focus controls");
    entry->setEnabled(true);
    entry->setText("弹幕草稿");
    auto focusEntry = [&] {
        click(entry);
        require(shell.focusWidget() == entry, "chat entry did not get focus on click");
    };
    focusEntry();
    const auto row = view->visualRect(room->model->index(room->model->rowCount() - 1));
    const auto pos = row.topLeft() + QPoint(5, 5);
    QMouseEvent hover(QEvent::MouseMove, pos, view->viewport()->mapToGlobal(pos), Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view->viewport(), &hover);
    require(shell.focusWidget() == entry, "hovering chat stole input focus");
    click(room->player);
    require(shell.focusWidget() != entry, "clicking video kept chat input focused");
    focusEntry();
    const QPoint blank(5, panel->height() - 4);
    click(panel, blank);
    require(shell.focusWidget() != entry, "clicking player panel kept chat input focused");

    focusEntry();
    click(smile);
    require(popup->isVisible() && smile->isChecked(), "emote popup did not open");
    click(smile);
    require(!popup->isVisible() && !smile->isChecked() && shell.focusWidget() != smile && shell.focusWidget() != entry,
            "second click did not dismiss the emote popup and release focus");
    click(smile);
    require(popup->isVisible() && smile->isChecked(), "emote popup did not reopen");
    click(room->player);
    require(!popup->isVisible() && !smile->isChecked() && shell.focusWidget() != smile && shell.focusWidget() != entry,
            "outside click kept emote button or chat entry focused");
    smile->click();
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(popup, &escape);
    require(!popup->isVisible() && shell.focusWidget() == smile, "Escape did not return focus to the emote button");
    smile->click();
    smile->click();
    require(!popup->isVisible() && !smile->isChecked() && shell.focusWidget() != smile,
            "toggling the focused emote button kept the popup or focus");
    smile->click();
    click(room->player);
    require(!popup->isVisible() && shell.focusWidget() != smile, "mouse dismissal restored keyboard focus");

    focusEntry();
    click(automatic);
    auto *dialog = room->findChild<QDialog *>("autoDanmakuDialog");
    require(dialog && dialog->isVisible(), "automatic danmaku editor did not open");
    dialog->close();
    QCoreApplication::processEvents();
    require(shell.focusWidget() != automatic && shell.focusWidget() != entry, "auto dialog restored stale focus");
    automatic->setFocus(Qt::TabFocusReason);
    click(panel, blank);
    require(shell.focusWidget() != automatic, "background click kept auto danmaku button focused");
    require(entry->text() == "弹幕草稿", "clicking outside lost the draft");
}
static void checkChatFollow(Store &store) {
    Api api(store.root);
    store.settings["hotkey"] = false;
    Shell shell(store, api);
    auto *room = shell.openRoom("0");
    auto *view = room->findChild<ChatListView *>("chatList");
    auto *model = qobject_cast<ChatModel *>(room->model);
    require(view && model, "missing live chat list");
    shell.show();
    const QJsonObject message{{"type", "normal"}, {"text", "滚动测试"}};
    model->add(QList<QJsonObject>(40, message));
    auto *bar = view->verticalScrollBar();
    auto atBottom = [&] { return bar->value() == bar->maximum(); };
    auto append = [&] {
        model->add({message});
        QCoreApplication::processEvents();
    };
    require(waitFor([&] { return view->indexWidget(model->index(39)) && bar->maximum() > 0 && atBottom(); }),
            "chat did not initially follow");
    const QPoint pos(5, 5);
    const QPoint global = view->viewport()->mapToGlobal(pos);
    QEnterEvent enter(pos, pos, global);
    QApplication::sendEvent(view, &enter);
    require(view->underMouse(), "chat did not receive hover");
    append();
    require(atBottom(), "hover paused chat");
    checkChatFocus(shell, room, view);

    auto mouse = [](QWidget *widget, QEvent::Type type, QPoint p, Qt::MouseButton button) {
        QMouseEvent event(type, p, widget->mapToGlobal(p), type == QEvent::MouseMove ? Qt::NoButton : button,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : button, Qt::NoModifier);
        QApplication::sendEvent(widget, &event);
    };
    auto click = [&](QWidget *widget, Qt::MouseButton button) {
        mouse(widget, QEvent::MouseButtonPress, pos, button);
        mouse(widget, QEvent::MouseButtonRelease, pos, button);
    };
    auto body = [&] {
        auto *editor = view->indexWidget(model->index(model->rowCount() - 1));
        require(editor, "missing visible chat text");
        return editor;
    };
    click(body(), Qt::RightButton);
    click(view->viewport(), Qt::MiddleButton);
    append();
    require(atBottom(), "secondary click paused chat");
    click(body(), Qt::LeftButton);
    append();
    require(!atBottom(), "clicking selectable text did not pause");
    auto unread = room->findChild<QPushButton *>("unread");
    require(unread && unread->isVisible() && unread->text() == QStringLiteral("有 1 条新弹幕"),
            "missing unread count");
    append();
    require(unread->text() == QStringLiteral("有 2 条新弹幕"), "unread count did not accumulate");
    unread->click();
    append();
    require(atBottom() && unread->isHidden(), "unread button did not restore follow");
    click(view->viewport(), Qt::LeftButton);
    append();
    require(!atBottom(), "clicking the viewport did not pause");
    unread->click();
    QCoreApplication::processEvents();

    auto wheel = [&](QWidget *widget, int delta) {
        const QPoint globalPos = widget->mapToGlobal(widget->rect().center());
        auto *window = shell.windowHandle();
        QWheelEvent event(window->mapFromGlobal(globalPos), globalPos, {}, QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QApplication::sendEvent(window, &event);
    };
    wheel(body(), 120);
    view->viewport()->repaint();
    const auto topRow = view->indexAt(QPoint(0, 0));
    const int top = view->visualRect(topRow).top();
    require(!atBottom(), "wheel did not scroll chat up");
    append();
    require(view->visualRect(topRow).top() == top && unread->isVisible(), "wheel did not preserve the visible row");
    wheel(view->viewport(), -1200);
    append();
    require(atBottom() && unread->isHidden(), "scrolling to the bottom did not restore follow");

    const QPoint barTop(bar->width() / 2, 5);
    auto barBottom = [&] { return QPoint(barTop.x(), bar->height() - 6); };
    auto drag = [&](QPoint from, QPoint to) {
        mouse(bar, QEvent::MouseButtonPress, from, Qt::LeftButton);
        require(bar->isSliderDown(), "missed the chat scrollbar handle");
        mouse(bar, QEvent::MouseMove, to, Qt::LeftButton);
        mouse(bar, QEvent::MouseButtonRelease, to, Qt::LeftButton);
    };
    drag(barBottom(), barTop);
    append();
    require(!atBottom() && unread->isVisible(), "dragging away from the bottom did not pause follow");
    drag(barTop, barBottom());
    require(atBottom() && unread->isHidden(), "dragging to the bottom did not clear unread");
    append();
    require(atBottom() && unread->isHidden(), "dragging to the bottom did not restore follow");
    drag(barBottom(), QPoint(barTop.x(), bar->height() - 1));
    append();
    require(atBottom() && unread->isHidden(), "releasing the handle at the bottom paused follow");

    drag(barBottom(), barTop);
    append();
    require(unread->text() == QStringLiteral("有 1 条新弹幕"), "dragging to the bottom did not reset unread count");
    for (int i = 0; i < 10 && !atBottom(); ++i)
        wheel(view->viewport(), -1200);
    require(atBottom(), "wheel did not reach the bottom after dragging");
    wheel(view->viewport(), -120);
    wheel(bar, -120);
    append();
    require(atBottom() && unread->isHidden(), "extra wheel events at the bottom paused follow");
    click(body(), Qt::LeftButton);
    wheel(body(), -120);
    append();
    require(atBottom() && unread->isHidden(), "scrolling down at the bottom did not resume after a click");
}
static QByteArray wirePacket(int version, const QByteArray &body) {
    QByteArray header(16, 0);
    qToBigEndian<quint32>(16 + body.size(), header.data());
    qToBigEndian<quint16>(16, header.data() + 4);
    qToBigEndian<quint16>(version, header.data() + 6);
    qToBigEndian<quint32>(5, header.data() + 8);
    return header + body;
}
static void checkWire() {
    Api api;
    ChatWire wire(api, "1");
    QList<QJsonObject> events;
    QEventLoop wait;
    QObject::connect(&wire, &ChatWire::arrived, &wait, [&](QList<QJsonObject> batch) {
        events.append(std::move(batch));
        wait.quit();
    });
    auto normal =
        wirePacket(0, R"({"cmd":"DANMU_MSG","info":[[],"hello",[123,"guest"],[5,"medal"],[],[],[],3]})");
    auto sc = wirePacket(
        0,
        R"({"cmd":"SUPER_CHAT_MESSAGE","data":{"uid":123,"price":100,"time":300,"message":"hi","user_info":{"uname":"guest"}}})");
    auto gift = wirePacket(0, R"({"cmd":"SEND_GIFT","data":{"message":"discard"}})");
    auto source = normal + gift + sc;
    size_t size = BrotliEncoderMaxCompressedSize(source.size());
    QByteArray zipped(size, Qt::Uninitialized);
    require(BrotliEncoderCompress(3, BROTLI_DEFAULT_WINDOW, BROTLI_MODE_GENERIC, source.size(),
                                  reinterpret_cast<const uint8_t *>(source.data()), &size,
                                  reinterpret_cast<uint8_t *>(zipped.data())),
            "compress fixture");
    zipped.resize(size);
    wire.acceptPacket(wirePacket(3, zipped));
    QTimer::singleShot(2000, &wait, &QEventLoop::quit);
    wait.exec();
    require(events.size() == 2 && events[0]["guard"].toInt() == 3 &&
                events[0]["medal"].toString() == "medal" && events[1]["price"].toInt() == 100,
            "Brotli chat, guard, SC and gift filtering");
}
static void checkStickerFilter(Store &store) {
    ChatSocket socket;
    QList<QJsonObject> messages;
    QObject::connect(&socket, &ChatSocket::messages, [&](QList<QJsonObject> batch) { messages.append(batch); });
    auto send = [&](QString text, int type, QJsonValue sticker = {}, QJsonValue extra = {}) {
        QJsonArray meta;
        while (meta.size() < 12)
            meta.append(0);
        meta.append(type);
        meta.append(sticker);
        meta.append("{}");
        meta.append(QJsonObject{{"extra", extra}});
        QJsonObject event{{"cmd", "DANMU_MSG:4:0"}, {"info", QJsonArray{meta, text}}};
        socket.receive(wirePacket(0, QJsonDocument(event).toJson(QJsonDocument::Compact)));
    };
    const QJsonObject image{{"emoticon_unique", "emoji_278"}};
    const QJsonObject inlineExtra{{"emots", QJsonObject{{"[热]", image}, {"[笑]", image}}}};
    send("离谱", 1);
    send("点赞", 0, QJsonObject{{"emoticon_unique", "room_1_12"}});
    send("贴贴", 0, {}, QJsonObject{{"dm_type", 1}});
    send(" [热][笑] [热] ", 0, {}, QString::fromUtf8(QJsonDocument(inlineExtra).toJson()));
    send("离谱", 0);
    send("😂", 0);
    send("好热[热]", 0, {}, inlineExtra);
    send("[笑]😂", 0, {}, inlineExtra);
    send("[热][手打]", 0, {}, inlineExtra);
    send("[热]", 0, "{}", "bad extra");
    socket.receive(wirePacket(0, R"({"cmd":"SUPER_CHAT_MESSAGE","data":{"message":"[热]","price":30}})"));
    require(messages.size() == 11, "all sticker fixtures received");
    for (int i = 0; i < messages.size(); ++i)
        require(messages[i]["sticker_only"].toBool() == (i < 4), "distinguish web stickers from text and emoji");

    ChatModel model(store.cache + "/dm", store.disk, nullptr);
    model.add(messages);
    require(model.rowCount() == 11, "stickers visible by default");
    model.filter(0, true);
    require(model.rowCount() == 7, "hide stickers already on screen");
    int inserted = 0;
    QObject::connect(&model, &QAbstractItemModel::rowsInserted, [&](const QModelIndex &, int first, int last) {
        inserted += last - first + 1;
    });
    model.add(QList<QJsonObject>(5 * ChatPages::pageSize, messages.first()));
    require(model.rowCount() == 7 && inserted == 0, "hidden-only pages add no visible rows");
    model.add(messages);
    require(model.rowCount() == 14 && inserted == 7, "mixed batch announces only visible messages");
    auto row = [&](int i) { return model.index(i).data(Qt::UserRole).toJsonObject(); };
    require(waitFor([&] { return row(0) == messages[4]; }) && row(7) == messages[4],
            "visible order across cold, hidden and hot pages");
    model.filter(1, true);
    require(model.rowCount() == 12 && row(6) == messages[4], "regular filter combined with sticker filter");
    model.filter(2, true);
    require(model.rowCount() == 2 && row(0) == messages.last(), "SC survives sticker filter");
    model.filter(0, false);
    require(model.rowCount() == 22 + 5 * ChatPages::pageSize && row(0) == messages.first(),
            "restore hidden history when filter is turned off");

    constexpr qint64 uid = 9876543210LL;
    auto mine = messages.first();
    mine["uid"] = uid;
    mine["name"] = "同名";
    auto other = mine;
    other["uid"] = 42;
    QJsonObject past{{"nickname", "同名"}, {"text", mine["text"]}, {"uid", QString::number(uid)}, {"dm_type", 1}};
    auto pastOther = past;
    pastOther["uid"] = "42";
    ChatModel personal(store.cache + "/dm", store.disk, nullptr, uid);
    personal.filter(0, true);
    personal.addHistory(recentChatMessages({{"room", QJsonArray{pastOther, past}}}));
    QList<QJsonObject> page(ChatPages::pageSize, other);
    page[0] = mine;
    personal.add(page);
    personal.add({other, mine, messages.first()});
    require(personal.rowCount() == 4 && personal.keyAtRow(0) < -1 &&
            personal.at(personal.keyAtRow(0))["uid"] == QString::number(uid) && personal.keyAtRow(1) == -1 &&
            personal.keyAtRow(2) == 0 && personal.keyAtRow(3) == ChatPages::pageSize + 1 &&
            personal.rowForKey(1) == -1 && personal.at(0) == mine, "only own stickers pass, originals stay intact");
    personal.filter(2, true);
    require(!personal.rowCount(), "own normal messages still respect SC mode");
    personal.filter(0, false);
    require(personal.rowCount() == ChatPages::pageSize + 6, "disabling filter restores other senders");
    personal.filter(0, true);
    require(waitFor([&] { return personal.searchSource().sealed.ends.size() == 1; }), "sticker page committed");
    ChatSearchIndex index;
    ChatHits hits;
    QObject::connect(&index, &ChatSearchIndex::results, [&](int, int, ChatHits rows) { hits = std::move(rows); });
    index.warm(0, personal.searchSource());
    index.scan(0, personal.searchSource(), {mine["text"].toString().toUtf8(), SearchField::Body, 0, true});
    require(hits.size() == 3 && hits[0].first == personal.keyAtRow(3) && hits[1].first == personal.keyAtRow(2) &&
            hits[2].first == personal.keyAtRow(0), "search agrees on own stickers in tail, indexed page and history");
    personal.beginSession(42);
    personal.add({mine, other});
    require(personal.rowCount() == 1 && personal.at(personal.keyAtRow(0)) == other, "account switch replaces whitelist");
    personal.beginSession();
    auto unknown = mine;
    unknown["uid"] = 0;
    personal.add({mine, other, unknown, messages.first()});
    require(!personal.rowCount(), "guest never matches a previous, zero or missing UID");
}
static qint64 workingSet() {
    PROCESS_MEMORY_COUNTERS c{};
    GetProcessMemoryInfo(GetCurrentProcess(), &c, sizeof(c));
    return qint64(c.WorkingSetSize);
}
static QByteArray tag(int type, int payload, qint64 time) {
    QByteArray a = QByteArray::fromHex("090000020000000000000017010000000d");
    a[0] = type;
    a[11] = char(payload);
    retime(a, time);
    return a;
}
static void checkRecordingLifetime(Store &store) {
    auto model = std::make_unique<ChatModel>(store.cache + "/dm", store.disk, nullptr);
    model->add({QJsonObject{{"stream_ms", 10}, {"text", "before close"}}});
    auto pending = model->snapshot(0);
    model.reset();
    QMetaObject::invokeMethod(store.disk.context(), [] {
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }, Qt::BlockingQueuedConnection);
    auto snapshot = pending.get();
    pending = {};
    QFile file(snapshot.path);
    require(snapshot.valid && snapshot.file && file.open(QIODevice::ReadOnly) && file.seek(snapshot.begin) &&
            QJsonDocument::fromJson(file.readLine()).object()["text"] == "before close",
            "history remains readable after the room view closes");
    file.close();
    snapshot.file.reset();
    require(!file.exists(), "release history after recorder consumes the snapshot");

    auto ring = std::make_shared<Ring>(store.cache + "/timeshift/overflow");
    auto cfg = tag(9, 0x17, 0);
    cfg[12] = 0;
    for (int ms : {0, 40})
        require(ring->append(tag(9, 0x17, ms), true, cfg, 1, ms), "overflow fixture");
    require(ring->publish(), "publish overflow fixture");
    Recorder recorder(ring, {store.recDir, "queue"});
    QObject receiver;
    QString reason, path;
    int warnings = 0;
    QObject::connect(&recorder, &Recorder::warning, &receiver, [&](QString) { ++warnings; });
    QObject::connect(&recorder, &Recorder::closed, &receiver, [&](QString name) { path = name; });
    QObject::connect(&recorder, &Recorder::done, &receiver, [&](QString error) { reason = error; });
    std::promise<ChatRange> gate;
    recorder.start(true, {}, gate.get_future().share());
    const QJsonObject message{{"stream_ms", 40}, {"text", "queued"}};
    for (int i = 0; i < 100002; ++i)
        recorder.message(message);
    require(warnings == 1, "warn once at the chat queue limit");
    gate.set_value({});
    recorder.join();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    require(reason.contains("积压") && !path.isEmpty() && !QFileInfo::exists(path + ".kfpart"),
            "seal recording on overflow");
    QFile sidecar(sideBase(path) + ".ndjson");
    require(sidecar.open(QIODevice::ReadOnly) && sidecar.readAll().count('\n') == 100000,
            "all messages admitted before overflow are recorded");
    const auto repair = store.recDir + "/repair.flv";
    const auto dmPath = sideBase(repair) + ".ndjson", indexPath = sideBase(repair) + ".dmidx";
    const QByteArray first = "{\"offset_ms\":0}\n", last = "{\"offset_ms\":20}\n";
    require(QFile::copy(path, repair) && atomicWrite(dmPath, first + "bad\n" + last), "create repair fixture");
    require(!repairRecording(repair) && QFileInfo(dmPath).size() == first.size() + 4 + last.size(),
            "interior corruption must preserve subsequent messages");
    require(atomicWrite(dmPath, first + last + "{") && QDir().mkdir(indexPath), "simulate an unavailable sidecar index");
    require(!repairRecording(repair) && QFileInfo(dmPath).size() == first.size() + last.size() + 1,
            "failed index creation is reported");
    require(QDir().rmdir(indexPath) && repairRecording(repair) && QFileInfo(dmPath).size() == first.size() + last.size() &&
                QFileInfo(indexPath).size() == 16, "retry repair and remove only incomplete tail");
    const auto missing = store.cache + "/timeshift/missing";
    auto damaged = std::make_shared<Ring>(missing);
    for (int ms : {0, 40, 80})
        require(damaged->append(tag(9, 0x17, ms), true, cfg, 1, ms), "write missing-slice fixture");
    require(damaged->publish() && QFile::remove(missing + "/2.flvpart"), "remove the middle cached GOP");
    Recorder interrupted(damaged, {store.recDir, "prefix"});
    reason.clear();
    path.clear();
    QObject::connect(&interrupted, &Recorder::closed, &receiver, [&](QString saved) { path = saved; });
    QObject::connect(&interrupted, &Recorder::done, &receiver, [&](QString error) { reason = error; });
    interrupted.start(true, {});
    interrupted.join();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    require(reason.contains("缓存读取失败") && !path.isEmpty() && !QFileInfo::exists(path + ".kfpart"),
            "report missing cached media and seal the readable prefix");
    require(atomicWrite(store.root + "/lifetime.json", QJsonDocument(QJsonObject{
        {"history_survived_view", true}, {"temporary_file_released", true}, {"overflow_warnings", warnings},
        {"accepted_messages_written", 100000}, {"segment_sealed", true}, {"recoverable_index_failure", true},
        {"preserved_data_after_invalid_interior_line", true}, {"missing_gop_reported_and_prefix_sealed", true}
        }).toJson()), "save lifetime report");
}
static void checkNetworkProfile() {
    QTemporaryDir dir;
    require(dir.isValid(), "isolated network profile");
    const auto file = dir.filePath("network.json");
    const auto old = QString("https://api.live.bilibili.com/room/old");
    const auto updated = QString("https://api.live.bilibili.com/room/current");
    Api api(dir.path());
    const auto initial = api.userAgent();
    QJsonObject config{{"user_agent", "chlorophyLive-Profile-Test"},
                       {"endpoints", QJsonObject{{old, updated}}}};
    atomicWrite(file, QJsonDocument(config).toJson());

    require(waitFor([&] {
                return api.endpoint(old) == QUrl(updated) && api.userAgent() == "chlorophyLive-Profile-Test";
            }),
            "hot reload network overrides");
    require(QFile::remove(file), "remove isolated profile");
    require(waitFor([&] { return api.endpoint(old) == QUrl(old) && api.userAgent() == initial; }),
            "restore profile defaults");
}
static void checkImageRequests() {
    Api api;
    QSet<QThread *> lanes;
    for (int i = 0; i < 8; ++i)
        lanes.insert(api.io.next()->thread());
    require(lanes.size() == 4 && !lanes.contains(QThread::currentThread()), "four shared IO event loops");
    QTcpServer server;
    require(server.listen(QHostAddress::LocalHost), "local image fixture");
    QImage original(8, 8, QImage::Format_RGB32);
    original.fill(QColor("#fc7184"));
    QBuffer buffer;
    buffer.open(QIODevice::WriteOnly);
    require(original.save(&buffer, "PNG"), "encode image fixture");
    int requests = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            if (!socket->peek(8192).contains("\r\n\r\n"))
                return;
            socket->readAll();
            ++requests;
            socket->write("HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: image/png\r\nContent-Length: " +
                          QByteArray::number(buffer.size()) + "\r\n\r\n" + buffer.data());
            socket->disconnectFromHost();
        });
    });
    QUrl url(QString("http://127.0.0.1:%1/avatar.png").arg(server.serverPort()));
    QEventLoop wait;
    int delivered = 0;
    bool unexpected = false;
    auto display = [&](QImage image) {
        if (image.size() == QSize(32, 32) && image.pixelColor(0, 0) == QColor("#fc7184"))
            ++delivered;
        if (delivered == 2 || delivered == 3)
            wait.quit();
    };
    auto removed = new QObject;
    api.image(&wait, url, {32, 32}, display);
    api.image(removed, url, {32, 32}, [&](QImage) { unexpected = true; });
    api.image(&wait, url, {32, 32}, display);
    delete removed;
    QTimer::singleShot(4000, &wait, &QEventLoop::quit);
    wait.exec();
    require(delivered == 2 && requests == 1 && !unexpected, "shared avatar delivery and cancelled owner");
    api.image(&wait, url, {32, 32}, display);
    QTimer::singleShot(1000, &wait, &QEventLoop::quit);
    wait.exec();
    require(delivered == 3 && requests == 1, "cached avatar reuse");
}
static void checkRecordingNames(const QString &directory) {
    QDir().mkpath(directory);
    auto ring = std::make_shared<Ring>(directory + "/source");
    auto cfg = tag(9, 0x17, 0);
    cfg[12] = 0;
    for (int ms : {0, 4000, 8000})
        require(ring->append(tag(9, 0x17, ms), true, cfg, 1, ms), "record name input");
    require(ring->publish(), "publish name fixture");

    const auto orphan = directory + "/same.dm.ndjson";
    const auto orphanPart = directory + "/same_1_part02.flv.kfpart";
    for (auto name : {orphan, orphanPart})
        require(atomicWrite(name, "preserve"), "create orphan sidecar");

    RecordOptions options{directory, "same", 1LL << 30, 4000};
    Recorder first(ring, options), second(ring, options);
    std::promise<ChatRange> gate;
    auto history = gate.get_future().share();
    QStringList paths, errors;
    QObject receiver;
    for (auto rec : {&first, &second}) {
        QObject::connect(rec, &Recorder::closed, &receiver, [&](QString path) { paths << path; });
        QObject::connect(rec, &Recorder::done, &receiver, [&](QString error) { errors << error; });
        rec->start(true, {}, history);
        rec->stop();
    }
    gate.set_value({});
    first.join();
    second.join();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    require(errors.size() == 2 && errors[0].isEmpty() && errors[1].isEmpty(), "both duplicate recordings complete");
    require(paths.size() == 6 && QSet<QString>(paths.begin(), paths.end()).size() == paths.size(),
            "independent duplicate recording segments");
    for (auto path : paths)
        require(QFileInfo(path).size() > 0 && QFileInfo::exists(sideBase(path) + ".ndjson") &&
                QFileInfo::exists(sideBase(path) + ".dmidx") && !QFileInfo::exists(path + ".kfpart"), "sealed segment set");
    for (auto path : {orphan, orphanPart}) {
        QFile file(path);
        require(file.open(QIODevice::ReadOnly) && file.readAll() == "preserve", "existing sidecar preserved");
    }
    require(!QFileInfo::exists(directory + "/same.flv") && !QFileInfo::exists(directory + "/same_1_part02.flv"),
            "partial reservations removed");
}
static void checkReferenceBackfill(Store &store, const QString &source) {
    QFile seed(source);
    require(seed.open(QIODevice::ReadOnly) && seed.size() < (16 << 20) && seed.read(13) == flvHeader(),
            "provide a short H.264/AAC FLV GOP");
    QByteArray config;
    QList<QByteArray> packets;
    qint64 origin = -1, end = 0;
    while (!seed.atEnd()) {
        auto packet = seed.read(11);
        require(packet.size() == 11, "fixture tag header");
        const int size = tagSize(packet.constData());
        packet += seed.read(size - packet.size());
        require(packet.size() == size, "fixture tag size");
        if (configTag(packet))
            config += packet;
        else if ((packet[0] == 8 || packet[0] == 9) && packet.size() > 16 && packet[12] == 1) {
            const auto time = stamp(packet.constData());
            if (origin < 0 && keyTag(packet))
                origin = time;
            if (origin >= 0 && time >= origin) {
                end = std::max(end, time);
                packets.append(std::move(packet));
            }
        }
    }
    require(!packets.isEmpty() && !config.isEmpty() && end - origin >= 3000, "incomplete reference GOP");
    auto ring = std::make_shared<Ring>(store.cache + "/timeshift/reference");
    int pictures = 0;
    for (qint64 base = 0; base < 600000; base += end - origin + 1) {
        for (const auto &packet : packets) {
            const auto time = base + stamp(packet.constData()) - origin;
            if (time >= 600000)
                continue;
            require(ring->append(packet, keyTag(packet), config, 1, time), "reference ring write");
            pictures += packet[0] == 9;
        }
    }
    require(ring->publish(), "reference ring publish");
    ChatModel model(store.cache + "/dm", store.disk, nullptr);
    int rows = 0;
    for (int second = 0; second < 600; ++second) {
        QList<QJsonObject> batch;
        for (int i = 0; i < 30; ++i) {
            qint64 t = second * 1000 + i * 1000 / 30;
            if (t > ring->last())
                break;
            QJsonObject item{{"stream_ms", t}, {"type", i % 10 ? "normal" : "sc"}, {"name", "观众"},
                             {"text", QString::number(rows++)}, {"guard", i % 4}};
            if (!(i % 10))
                item["price"] = 100;
            batch.append(item);
        }
        model.add(batch);
    }
    Recorder recorder(ring, {store.recDir, "reference"});
    QString path, error;
    QObject receiver;
    QObject::connect(&recorder, &Recorder::closed, &receiver, [&](QString name) { path = name; });
    QObject::connect(&recorder, &Recorder::done, &receiver, [&](QString message) { error = message; });
    QElapsedTimer clock;
    clock.start();
    recorder.start(true, {}, model.snapshot(ring->first()));
    recorder.stop();
    recorder.join();
    const auto elapsed = clock.nsecsElapsed() / 1.0e6;
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    require(error.isEmpty() && !path.isEmpty(), "reference recording did not seal");
    QFile side(sideBase(path) + ".ndjson");
    require(side.open(QIODevice::ReadOnly), "reference sidecar");
    int saved = 0;
    while (!side.atEnd()) {
        const auto item = QJsonDocument::fromJson(side.readLine()).object();
        require(item["text"].toString() == QString::number(saved), "recorded message order");
        ++saved;
    }
    require(saved == rows && saved >= 17900 && recorder.duration >= 599000, "incomplete reference history");
    QJsonObject metrics{{"duration_ms", recorder.duration.load()}, {"archive_bytes", QFileInfo(path).size()},
                        {"source_video_frames", pictures}, {"chat_messages", saved}, {"backfill_and_seal_ms", elapsed}};
    require(atomicWrite(store.root + "/reference.json", QJsonDocument(metrics).toJson()), "save reference report");
}
int main(int argc, char **argv) {
    WindowsApartment apartment;
    prepareWindowsUi();
    QApplication app(argc, argv);
    theme(app);
    try {
        auto args = app.arguments();
        if ((args.size() == 2 || args.size() == 3) &&
            (args[1] == "--live-chat-features" || args[1] == "--chat-search-benchmark")) {
            QTemporaryDir directory;
            require(directory.isValid(), "temporary live chat directory");
            Store store(directory.path());
            checkLiveChatFeatures(store, args.value(2), args[1] == "--chat-search-benchmark");
            return 0;
        }
        if (args.size() == 2 && args[1] == "--chat-stickers") {
            QTemporaryDir directory;
            require(directory.isValid(), "temporary chat directory");
            Store store(directory.path());
            checkStickerFilter(store);
            return 0;
        }
        if (args.size() == 2 && (args[1] == "--chat-selection" || args[1] == "--chat-follow")) {
            QTemporaryDir directory;
            require(directory.isValid(), "temporary chat directory");
            Store store(directory.path());
            if (args[1] == "--chat-follow")
                checkChatFollow(store);
            else
                checkChatSelection(store);
            return 0;
        }
        if (args.size() == 3 && args[1] == "--record-lifetime" && !QFileInfo::exists(args[2])) {
            Store store(args[2]);
            checkRecordingLifetime(store);
            return 0;
        }
        if (args.size() == 5 && args[1] == "--handover" && !QFileInfo::exists(args[2])) {
            Store store(args[2]);
            checkHandover(store, args[3], args[4]);
            return 0;
        }
        if (args.size() == 4 && args[1] == "--handover-playback" && !QFileInfo::exists(args[2])) {
            Store store(args[2]);
            checkHandoverPlayback(store, args[3]);
            return 0;
        }
        if (args.size() == 4 && args[1] == "--reference-backfill" && !QFileInfo::exists(args[2])) {
            Store store(args[2]);
            checkReferenceBackfill(store, args[3]);
            return 0;
        }
        if (args.size() == 3 && args[1] == "--record-names" && !QFileInfo::exists(args[2])) {
            checkRecordingNames(args[2]);
            return 0;
        }
        if (args.size() == 5 && args[1] == "--replay-view") {
            Store isolated(args[2]);
            auto bytes = QJsonDocument(checkReplayView(isolated, args[3], args[4])).toJson();
            fwrite(bytes.data(), 1, bytes.size(), stdout);
            return 0;
        }
        require(args.size() == 3, "pass fresh output directory and long FLV fixture");
        require(!QFileInfo::exists(args[1]), "output directory already exists");
        Store store(args[1]);
        checkRecordingNames(store.root + "/concurrent-names");
        checkNetworkProfile();
        checkImageRequests();
        auto path = args[2];
        auto ring = std::make_shared<Ring>(store.cache + "/timeshift/fixture");
        auto cfg = tag(9, 0x17, 0);
        cfg[12] = 0;
        for (int i = 0; i <= 700000; i += 4000)
            require(ring->append(tag(9, 0x17, i), true, cfg, 1, i), "ring write");
        ring->publish();
        require(ring->last() - ring->first() == 600000, "ten-minute eviction");
        require(ring->locate(100500).time == 100000, "GOP seek");
        Recorder rec(ring, {store.recDir, "fixture", 1LL << 30, 900000});
        QString recordPath;
        QObject::connect(&rec, &Recorder::opened, &app, [&](QString p) { recordPath = p; });
        QJsonObject message{{"stream_ms", 104000}, {"type", "normal"}, {"name", "测试"}, {"text", "同步"}};
        rec.start(true, {message});
        rec.stop();
        rec.join();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        require(QFileInfo::exists(recordPath), "record path");
        require(rec.duration >= 600000, "full backfill");
        auto text = replayMessages(recordPath, 3900, 4100);
        require(text.size() == 1 && text[0]["offset_ms"].toInteger() == 4000, "backfilled chat offset");
        auto original = QFileInfo(recordPath).size();
        {
            QFile f(recordPath);
            require(f.open(QIODevice::Append), "open recording");
            f.write("partial");
            QFile dm(sideBase(recordPath) + ".ndjson");
            require(dm.open(QIODevice::Append), "open chat");
            dm.write("{broken");
        }
        require(repairRecording(recordPath) && QFileInfo(recordPath).size() == original,
                "repair partial FLV tail");
        require(replayMessages(recordPath, 0, 10000).size() == 1, "repair chat and index");
        checkWire();
        checkStickerFilter(store);
        ChatModel model(store.cache + "/dm", store.disk, &app);
        auto memory = workingSet();
        QElapsedTimer timer;
        timer.start();
        for (int page = 0; page < 1000; ++page) {
            QList<QJsonObject> batch;
            for (int i = 0; i < 100; ++i) {
                int n = page * 100 + i;
                QJsonObject message{{"type", n % 10 ? "normal" : "sc"}, {"text", QString::number(n)},
                                    {"name", "测试观众"}, {"stream_ms", n}, {"guard", n % 4}};
                if (!(n % 3)) {
                    message["medal"] = "观赛";
                    message["level"] = 12;
                }
                if (!(n % 10)) {
                    message["price"] = 100;
                    message["duration"] = 300;
                }
                if (n % 997 == 314)
                    message["text"] = QStringLiteral("看看这回合的回放，最后一秒的配合很精彩。").repeated(4);
                batch.append(std::move(message));
            }
            model.add(batch);
        }
        require(model.rowCount() == 100000, "virtual row count");
        QEventLoop pageWait;
        QObject::connect(&model, &QAbstractItemModel::dataChanged, &pageWait, [&] {
            if (model.at(27)["text"].toString() == "27")
                pageWait.quit();
        });
        if (model.at(27).isEmpty()) {
            QTimer::singleShot(5000, &pageWait, &QEventLoop::quit);
            pageWait.exec();
        }
        require(model.at(27)["text"].toString() == "27", "asynchronous cold page");
        model.filter(2);
        require(model.rowCount() == 10000, "SC filter");
        require(model.index(3).data(Qt::UserRole).toJsonObject()["text"] == "30", "filtered cold page");
        require(model.index(9999).data(Qt::UserRole).toJsonObject()["text"] == "99990", "filtered hot row");
        model.filter(1);
        require(model.rowCount() == 90000, "normal filter");
        require(model.index(0).data(Qt::UserRole).toJsonObject()["text"] == "1", "first filtered row");
        auto pendingHistory = model.snapshot(99500);
        model.add({QJsonObject{{"type", "normal"}, {"text", "after snapshot"}, {"stream_ms", 100000}}});
        auto capturedHistory = pendingHistory.get();
        QFile captured(capturedHistory.path);
        require(capturedHistory.valid && captured.open(QIODevice::ReadOnly) && captured.seek(capturedHistory.begin),
                "ordered disk snapshot");
        int historyCount = 0;
        while (captured.pos() < capturedHistory.end) {
            auto m = QJsonDocument::fromJson(captured.readLine()).object();
            require(m["stream_ms"].toInteger() == 99500 + historyCount, "history ordering");
            ++historyCount;
        }
        require(historyCount == 500, "exclude live packets queued after snapshot");
        QJsonObject stats{{"cache_ms", ring->last() - ring->first()},
                          {"backfill_ms", rec.duration.load()},
                          {"hot_model_ws_delta", workingSet() - memory},
                          {"model_insert_ms", timer.elapsed()},
                          {"chat_rows", 100000},
                          {"repair", true}};
        stats["scroll"] = checkChatScroll(store, model);
        // Build a separate large-file sidecar with an entry every 10 seconds.
        auto timeline = store.root + "/index-fixture.flv";
        QFile side(sideBase(timeline) + ".ndjson"), idx(sideBase(timeline) + ".dmidx");
        require(side.open(QIODevice::WriteOnly | QIODevice::NewOnly) &&
                    idx.open(QIODevice::WriteOnly | QIODevice::NewOnly),
                "fresh long-file sidecars");
        qint64 bucket = -1;
        for (int n = 0; n < 200000; ++n) {
            qint64 t = qint64(n) * 81;
            if (t / 10000 != bucket) {
                char entry[16];
                qToBigEndian(t, entry);
                qToBigEndian(side.pos(), entry + 8);
                idx.write(entry, 16);
                bucket = t / 10000;
            }
            side.write("{\"type\":\"normal\",\"name\":\"test\",\"text\":\"" + QByteArray::number(n) +
                       "\",\"offset_ms\":" + QByteArray::number(t) + "}\n");
        }
        side.close();
        idx.close();
        timer.restart();
        auto window = replayMessages(timeline, 11800000, 12040000);
        stats["dm_window_ms"] = timer.elapsed();
        stats["dm_window_rows"] = window.size();
        require(window.size() > 2900 && window.size() < 3000, "4h sidecar range");
        QProcess replayWindow;
        replayWindow.start(app.applicationFilePath(), {"--replay-view", store.root + "/room-view", path, timeline});
        require(replayWindow.waitForFinished(45000), "normal replay window timed out");
        auto viewResults = QJsonDocument::fromJson(replayWindow.readAllStandardOutput());
        if (replayWindow.exitCode() || !viewResults.isArray()) {
            auto errors = replayWindow.readAllStandardError();
            fwrite(errors.data(), 1, errors.size(), stderr);
            throw std::runtime_error("normal replay window failed");
        }
        stats["replay_view"] = viewResults.array();
        Player player(ring);
        player.resize(720, 405);
        player.show();
        player.property("mute", "yes");
        player.open(path);

        require(waitFor(
                    [&] {
                        return player.number("time-pos") > 0.2 && player.number("width") > 0 &&
                               player.number("duration") > 16000;
                    },
                    15000),
                "4.5h decode");
        bool restarted = false;
        QObject::connect(&player, &Player::restarted, &app, [&] { restarted = true; });
        timer.restart();
        player.command({"seek", "11920", "absolute+exact"});
        require(waitFor(
                    [&] {
                        auto pts = player.number("time-pos");
                        return restarted && pts >= 11919.9 && pts < 11925;
                    },
                    8000),
                "03:18:40 seek and decode");
        stats["seek_ms"] = timer.elapsed();
        QJsonArray samples;
        for (double target : {61.75, 3673.5, 8500.25, 15001.125, 16198.0}) {
            restarted = false;
            timer.restart();
            player.command({"seek", QByteArray::number(target, 'f', 3), "absolute+exact"});
            require(waitFor(
                        [&] {
                            const auto pts = player.number("time-pos");
                            return restarted && pts >= target - 0.05 && pts < target + 2.0;
                        },
                        8000),
                    "indexed seek across long recording");
            samples.append(QJsonObject{{"seconds", target}, {"seek_ms", timer.elapsed()}});
        }
        stats["seek_samples"] = samples;
        stats["replay_ws"] = workingSet();
        stats["duration_sec"] = player.number("duration");
        stats["fixture_bytes"] = QFileInfo(path).size();
        auto bytes = QJsonDocument(stats).toJson();
        atomicWrite(store.root + "/storage-check.json", bytes);
        fwrite(bytes.data(), 1, bytes.size(), stdout);
        return 0;
    } catch (const std::exception &e) {
        fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
