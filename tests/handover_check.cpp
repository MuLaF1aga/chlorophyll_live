#include "../src/ui.h"
#include "../src/live_catchup.h"
#include "qt_wait.h"
#include <stdexcept>

namespace {
using liveCatchUp::automaticSpeed;
static_assert(automaticSpeed(1499, 1.0, false) == 1.0);
static_assert(automaticSpeed(1500, 1.0, false) == 1.12);
static_assert(automaticSpeed(2999, 1.0, false) == 1.12);
static_assert(automaticSpeed(3000, 1.0, false) == 1.5);
static_assert(automaticSpeed(3000, 1.12, false) == 1.5);
static_assert(automaticSpeed(9000, 1.0, false) == 1.5);
static_assert(automaticSpeed(851, 1.12, false) == 1.12);
static_assert(automaticSpeed(851, 1.5, false) == 1.5);
static_assert(automaticSpeed(850, 1.12, false) == 1.0);
static_assert(automaticSpeed(850, 1.5, false) == 1.0);
static_assert(automaticSpeed(3500, 1.5, true) == 1.0);
static_assert(automaticSpeed(3501, 1.0, true) == 1.5);

void require(bool ok, const char *reason) {
    if (!ok)
        throw std::runtime_error(reason);
}
struct Sample {
    QByteArray headers = flvHeader(), media;
    qint64 duration = 0;
    int pictures = 0;
};
Sample readSample(QString path, qint64 serverTime) {
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.read(13) == flvHeader(), "open sample FLV");
    Sample result;
    qint64 first = -1;
    while (!file.atEnd()) {
        auto packet = file.read(11);
        require(packet.size() == 11, "read sample header");
        const int size = tagSize(packet.data());
        packet += file.read(size - 11);
        require(packet.size() == size, "read sample packet");
        if (configTag(packet)) {
            result.headers += packet;
            continue;
        }
        if ((packet[0] != 9 && packet[0] != 8) || packet.size() < 17 || packet[12] != 1)
            continue;
        const auto ts = stamp(packet.data());
        if (first < 0 && keyTag(packet))
            first = ts;
        if (first < 0 || ts < first)
            continue;
        if (ts - first > 850)
            break;
        result.duration = std::max(result.duration, ts - first);
        result.pictures += packet[0] == 9;
        retime(packet, ts - first + serverTime);
        result.media += packet;
    }
    require(result.duration >= 700 && result.pictures > 10, "sample has a usable GOP");
    return result;
}

qsizetype untilTime(const QByteArray &media, int ms) {
    qsizetype i = 0;
    while (i < media.size() && stamp(media.data() + i) < ms)
        i += tagSize(media.data() + i);
    return i;
}
struct LocalLines {
    QTcpServer server;
    QHash<QByteArray, QList<QTcpSocket *>> peers;
    QObject owner;

    LocalLines() {
        require(server.listen(QHostAddress::LocalHost), "listen for dual-line requests");
        QObject::connect(&server, &QTcpServer::newConnection, &owner, [this] {
            while (auto peer = server.nextPendingConnection()) {
                QObject::connect(peer, &QTcpSocket::readyRead, &owner, [this, peer] {
                    if (!peer->peek(8192).contains("\r\n\r\n"))
                        return;
                    const auto request = peer->readAll().split(' ');
                    const auto path = QUrl::fromEncoded(request.value(1)).path().toUtf8();
                    if (request.first() != "GET" || (path != "/a" && path != "/b")) {
                        peer->write("HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n");
                        peer->disconnectFromHost();
                        return;
                    }
                    peers[path] << peer;
                    peer->write("HTTP/1.1 200 OK\r\nContent-Type: video/x-flv\r\nConnection: close\r\n\r\n");
                });
            }
        });
    }
    Plan plan() const {
        const auto host = QString("http://127.0.0.1:%1").arg(server.serverPort());
        return {{host + "/a", host + "/a#copy", host + "/b"}, {250}, 250, "AVC", false};
    }
};
QJsonArray checkDualLine(Store &store, const Sample &sample, const Sample &other) {
    QJsonArray cases;
    for (QString fault : {"disconnect", "stall", "both-stall", "shifted", "lagging", "new-encoder", "cold-primary"}) {
        LocalLines lines;
        auto ring = std::make_shared<Ring>(store.cache + "/timeshift/" + fault);
        Ingest ingest(ring);
        auto &peers = lines.peers;
        QObject owner;
        int lost = 0, failures = 0, accepted = 0;
        QList<qint64> switchEdges;
        bool bothStalled = false;
        QString state;
        QObject::connect(&ingest, &Ingest::interrupted, &owner, [&] { ++lost; });
        QObject::connect(&ingest, &Ingest::failed, &owner, [&] { ++failures; });
        QObject::connect(&ingest, &Ingest::ready, &owner, [&] { ++accepted; });
        QObject::connect(&ingest, &Ingest::routeStatus, &owner, [&](QString s, bool stalled) {
            state = s;
            bothStalled = stalled;
        });
        QObject::connect(&ingest, &Ingest::routeSwitched, &owner, [&](quint64 source, qint64 edge) {
            require(source == 1, "handover belongs to the active plan");
            switchEdges << edge;
        });
        const auto plan = lines.plan();
        if (fault != "disconnect")
            ingest.setDualLine(true);
        ingest.start(plan.urls.first(), "fixture", plan, 1, "dual-line-check");
        require(waitFor([&] { return peers["/a"].size() == 1; }), "open preferred line");
        if (fault == "disconnect") {
            require(peers["/b"].isEmpty(), "default opens only one line");
            ingest.setDualLine(true);
        }
        require(waitFor([&] { return peers["/b"].size() == 1; }) && peers["/a"].size() == 1,
                "connect two distinct lines concurrently");
        auto a = peers["/a"].first(), b = peers["/b"].first();
        if (fault == "disconnect") {
            b->write(QByteArray(32, 'x'));
            require(waitFor([&] { return peers["/b"].size() == 2; }, 3500) &&
                    a->state() == QAbstractSocket::ConnectedState && !lost && !failures,
                    "retry a broken standby without disturbing the primary");
            b = peers["/b"].last();
        }
        const auto cut = untilTime(sample.media, 410);
        const auto head = sample.media.left(cut);
        QElapsedTimer primaryDelivery;
        if (fault != "cold-primary") {
            primaryDelivery.start();
            a->write(sample.headers + head);
            require(waitFor([&] { return ring->total() == head.size(); }), "publish primary packets");
        }
        auto backup = fault == "new-encoder" ? other : sample;
        if (fault == "shifted") {
            for (qsizetype i = 0; i < backup.media.size(); i += tagSize(backup.media.data() + i)) {
                auto p = backup.media.mid(i, tagSize(backup.media.data() + i));
                retime(p, stamp(p.data()) + 32500);
                backup.media.replace(i, p.size(), p);
            }
        }
        const auto partial = untilTime(sample.media, 190);
        const bool lag = fault == "lagging";
        auto initialBytes = backup.media.size();
        if (lag)
            initialBytes = partial;
        else if (fault == "stall" || fault == "both-stall")
            initialBytes = cut;
        else if (fault == "cold-primary" || fault == "new-encoder")
            initialBytes = tagSize(backup.media.data());
        b->write(backup.headers + backup.media.left(initialBytes));
        require(waitFor([&] { return state == "备线已缓冲"; }), "standby buffers media");
        require(ring->total() == (fault == "cold-primary" ? 0 : cut), "standby writes no duplicate packets");
        QElapsedTimer recovery;
        recovery.start();
        const auto previousEdge = ring->last();
        const bool openPrimary = fault == "stall" || fault == "both-stall";
        if (openPrimary) {
            if (fault == "both-stall") {
                require(waitFor([&] { return bothStalled; }) && switchEdges.isEmpty() && ring->total() == cut,
                        "two connected but stalled lines wait without switching");
                recovery.restart();
            }
            // Only the replica resumes. Its entire lead is available in one batch.
            b->write(backup.media.mid(cut));
        } else {
            a->disconnectFromHost();
            if (lag) {
                require(waitFor([&] { return lost == 1; }), "lagging replica waits for an overlap");
                b->write(backup.media.mid(partial));
            } else if (initialBytes < backup.media.size()) {
                require(waitFor([&] { return accepted == (fault == "cold-primary" ? 1 : 2); }),
                        "promote first buffered keyframe");
                b->write(backup.media.mid(initialBytes));
            }
        }
        const auto expectedSize = fault == "new-encoder" ? head.size() + other.media.size() : sample.media.size();
        require(waitFor([&] { return ring->total() == expectedSize; }), "backup takes over at the media edge");
        const auto elapsed = recovery.elapsed();
        require(switchEdges == (fault == "cold-primary" ? QList<qint64>{} : QList<qint64>{previousEdge}),
                "report the previous playable edge once per actual takeover");
        qint64 fromPrimary = -1;
        if (fault == "stall") {
            fromPrimary = primaryDelivery.elapsed();
            require(fromPrimary < 450, "an aligned, advancing FLV replica beats the normal stall timeout");
        }
        require(failures == 0 && lost == (lag ? 1 : 0) && accepted == (lag || fault == "new-encoder" ? 2 : 1),
                "successful failover preserves recording and reconnect state");
        if (openPrimary)
            require(peers["/a"].size() == 1 && a->state() == QAbstractSocket::ConnectedState,
                    "a stalled socket stays connected as the new standby");
        else
            require(waitFor([&] { return peers["/a"].size() == 2; }, 3500), "replenish standby after takeover");
        auto replacement = peers["/a"].last();
        if (fault == "shifted") {
            b->disconnectFromHost();
            require(waitFor([&] { return lost == 1; }), "report loss when standby is still warming");
            replacement->disconnectFromHost();
            require(waitFor([&] { return failures == 1; }), "return to normal retries after both lines fail");
        } else {
            ingest.setDualLine(false);
            require(waitFor([&] { return replacement->state() == QAbstractSocket::UnconnectedState; }) &&
                        b->state() == QAbstractSocket::ConnectedState, "turning off closes only the unused feed");
        }
        ingest.halt();
        ring->finish();
        Cursor cursor;
        RingReadFile reader;
        Block block;
        std::atomic_bool cancel = false;
        QByteArray actual;
        int lastEpoch = 0;
        while (ring->next(cursor, reader, block, cancel)) {
            actual += block.bytes;
            lastEpoch = block.epoch;
        }
        if (fault == "new-encoder") {
            require(actual.startsWith(head) && lastEpoch == 2 && keyTag(QByteArrayView(actual).sliced(cut)),
                    "a different encoder resumes on a keyframe in a new recording epoch");
        } else {
            require(actual == sample.media && lastEpoch == 1, "all audio and video packets match the uninterrupted stream");
        }
        QJsonObject result{{"fault", fault}, {"resume_ms", elapsed}, {"output_bytes", actual.size()},
                           {"recording_epochs", lastEpoch}, {"identical_to_single_line", actual == sample.media}};
        if (fault == "stall")
            result["from_primary_packet_ms"] = fromPrimary;
        cases.append(result);
    }
    return cases;
}
}

void checkHandoverPlayback(Store &store, const QString &file) {
    const auto sample = readSample(file, 0);
    QByteArray media;
    for (int start = 0; start < 60000; start += sample.duration + 20) {
        for (qsizetype i = 0; i < sample.media.size(); i += tagSize(sample.media.data() + i)) {
            auto packet = sample.media.mid(i, tagSize(sample.media.data() + i));
            retime(packet, start + stamp(packet.constData()));
            media += packet;
        }
    }
    LocalLines lines;
    // The fixture supplies the room's live status and plan. Reject all external API requests locally.
    QNetworkProxy::setApplicationProxy({QNetworkProxy::HttpProxy, "127.0.0.1", lines.server.serverPort()});
    store.settings["dualLine"] = true;
    store.settings["hotkey"] = false;
    store.settings["volume"] = 0;
    Api api;
    Shell shell(store, api);
    shell.show();
    auto room = shell.openRoom("123");
    require(waitFor([&] { return room->condition.startsWith("房间信息获取失败"); }, 5000), "isolate room metadata");
    room->online = true;
    room->usePlan(lines.plan());
    require(waitFor([&] { return !lines.peers["/a"].isEmpty() && !lines.peers["/b"].isEmpty(); }), "open local pair");
    auto a = lines.peers["/a"].first(), b = lines.peers["/b"].first();
    auto sent = untilTime(media, 700);
    a->write(sample.headers + media.left(sent));
    b->write(sample.headers + media.left(sent));
    require(waitFor([&] { return room->qn > 0; }), "accept the first local GOP");
    auto cut = untilTime(media, 2000);
    a->write(media.constData() + sent, cut - sent);
    b->write(media.constData() + sent, cut - sent);
    sent = cut;
    auto player = room->player;
    auto delay = [&] { return room->ring->last() - player->startTime - qRound64(1000 * player->number("time-pos")); };
    require(waitFor([&] {
        return room->ring->last() >= 1900 && player->submittedVideoFrames() >= 3 && delay() < 800;
    }, 6000), "play through the old edge before recovery");
    QElapsedTimer resumed;
    resumed.start();
    QTimer feed;
    auto *active = b;
    auto sendThrough = [&](int ms) {
        const auto end = untilTime(media, ms);
        active->write(media.constData() + sent, end - sent);
        sent = end;
    };
    int backlogEnd = 5200;
    QObject::connect(&feed, &QTimer::timeout, [&] { sendThrough(backlogEnd + resumed.elapsed()); });
    feed.start(40);
    require(waitFor([&] { return player->number("speed") == 1.5; }), "boost actual mpv playback after takeover");
    const auto startDelay = delay(), started = resumed.elapsed();
    const auto before = player->submittedVideoFrames();
    require(waitFor([&] { return delay() < 2300; }, 7000) && player->number("speed") == 1.5,
            "stay at 1.5x after crossing below three seconds");
    // Keep the old primary connected through the longer chase, before its HTTP transfer timeout.
    a->write(media.constData() + cut, sent - cut);
    cut = sent;
    require(waitFor([&] { return player->number("speed") == 1.0 && delay() <= 1100; }, 9000) &&
            player->submittedVideoFrames() > before && delay() < startDelay - 500, "drain backlog and restore normal speed");
    const auto buttons = room->findChildren<QPushButton *>();
    require(std::any_of(buttons.begin(), buttons.end(), [](QPushButton *button) {
        const auto tip = button->toolTip();
        return tip.contains("上次自动切线") && tip.contains("上次双线停帧");
    }), "retain the two route diagnostics after playback recovers");
    QJsonObject report{{"initial_delay_ms", startDelay}, {"final_delay_ms", delay()},
                       {"chase_ms", resumed.elapsed() - started}, {"playback_speed", 1.5}};

    // Give both lines a shared backlog above the target, then let the old primary pull ahead.
    feed.stop();
    backlogEnd += resumed.elapsed() + 700;
    sendThrough(backlogEnd);
    require(waitFor([&] { return delay() > 1100; }), "build up extra delay before switching");
    report["before_second_switch_ms"] = delay();
    a->write(media.constData() + cut, sent - cut);
    active = a;
    backlogEnd += 600;
    resumed.restart();
    sendThrough(backlogEnd);
    b->disconnectFromHost();
    feed.start();
    auto edge = room->findChild<QPushButton *>("liveEdge");
    auto boost = room->findChild<QPushButton *>("catchUp");
    require(edge && boost, "live controls provide a catch-up action");
    auto gentle = [&] { return player->number("speed") == 1.12; };
    require(waitFor(gentle) && edge->text().contains("1.12×"),
            "use 1.12x for a smaller backlog on the second takeover");
    report["second_delay_ms"] = delay();
    require(waitFor([&] { return delay() < 1300; }, 12000) && gentle(),
            "continue gentle catch-up below the start threshold");
    require(waitFor([&] { return player->number("speed") == 1.0 && delay() <= 1000; }, 8000),
            "drain the pre-switch backlog to the FLV buffer target");
    report["second_final_delay_ms"] = delay();
    room->seek(room->ring->first());
    const auto soughtAt = resumed.elapsed();
    require(waitFor([&] { return resumed.elapsed() - soughtAt >= 1100 && room->userShift && delay() >= 3000; }) &&
            player->number("speed") == 1.0,
            "manual timeshift keeps normal speed");

    store.settings["dualLine"] = false;
    shell.session->dualLineChanged(false);
    auto mouseAt = [&](QPoint pos, QEvent::Type type = QEvent::MouseMove) {
        auto window = edge->window()->windowHandle();
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton;
        QMouseEvent event(type, pos, window->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(window, &event);
        QCoreApplication::processEvents();
    };
    auto center = [&](QWidget *widget) { return widget->mapTo(edge->window(), widget->rect().center()); };
    auto hover = [&](QWidget *widget) { mouseAt(center(widget)); };
    const QPoint seam = edge->mapTo(edge->window(), edge->rect().topRight());
    mouseAt(seam + QPoint(20, 0));
    hover(edge);
    require(boost->isVisible() && boost->geometry().bottom() + 1 == edge->y(), "show catch-up directly above live");
    for (int y = 3; y >= -3; --y) {
        mouseAt(seam + QPoint(-2, y));
        require(boost->isVisible(), "stay open across every pixel of the seam");
    }
    mouseAt(seam + QPoint(2, -1));
    require(!waitFor([&] { return boost->isHidden(); }, 300), "allow a slight sideways drift at the seam");
    mouseAt(seam + QPoint(12, -1));
    hover(boost);
    require(!waitFor([&] { return boost->isHidden(); }, 300), "cancel dismissal when moving back onto catch-up");
    mouseAt(seam + QPoint(25, 0));
    require(waitFor([&] { return boost->isHidden(); }), "hide catch-up after leaving both buttons");

    room->togglePause();
    const auto playbackStart = player->startTime;
    const auto pausedAt = player->number("time-pos");
    hover(edge);
    hover(boost);
    const auto clickAt = center(boost);
    mouseAt(clickAt, QEvent::MouseButtonPress);
    mouseAt(clickAt, QEvent::MouseButtonRelease);
    require(!player->paused() && player->number("speed") == 1.5 && player->startTime == playbackStart &&
            std::abs(player->number("time-pos") - pausedAt) < 0.25 && edge->text().contains("1.5×"),
            "resume in place at 1.5x");
    room->togglePause();
    require(player->paused() && player->number("speed") == 1.0, "pause cancels manual catch-up");
    require(waitFor([&] { return boost->isEnabled(); }), "offer catch-up again while paused");
    hover(edge);
    boost->click();
    room->seek(room->ring->last() - 3500);
    require(player->number("speed") == 1.0, "seeking cancels manual catch-up");
    require(waitFor([&] { return boost->isEnabled() && delay() >= 3000; }), "enable catch-up after rewinding");
    const auto rewoundStart = player->startTime;
    const auto manualFrames = player->submittedVideoFrames();
    hover(edge);
    boost->click();
    require(player->number("speed") == 1.5, "start manual catch-up on one line");
    require(waitFor([&] { return player->number("speed") == 1.0 && delay() <= 1100 && !room->userShift; }, 12000) &&
            player->startTime == rewoundStart && player->submittedVideoFrames() > manualFrames,
            "play through the moving live edge and return to normal speed without reloading");
    backlogEnd += 1200;
    require(waitFor([&] { return gentle() && boost->isEnabled(); }),
            "start gentle catch-up without a route change");
    boost->click();
    require(player->number("speed") == 1.5 && delay() < 3000, "manual boost overrides gentle catch-up");
    require(waitFor([&] { return player->number("speed") == 1.0 && delay() <= 1100; }, 5000),
            "manual boost returns to the FLV buffer target");
    backlogEnd += 8500;
    require(waitFor([&] { return player->number("speed") == 1.5; }) && delay() > 8000,
            "automatically catch up on a single line even beyond eight seconds");
    room->togglePause();
    require(player->paused() && player->number("speed") == 1.0, "pause cancels accelerated playback immediately");
    room->togglePause();
    room->seek(room->ring->first());
    edge->click();
    require(player->startTime > rewoundStart && !room->userShift && player->number("speed") == 1.0,
            "a direct live click still jumps to the latest keyframe");
    report["manual_catch_up"] = true;
    require(atomicWrite(store.root + "/handover-playback.json", QJsonDocument(report).toJson()), "save playback report");
}

void checkHandover(Store &store, const QString &firstFile, const QString &otherFile) {
    const auto first = readSample(firstFile, 2000);
    const auto resumed = readSample(firstFile, 0);
    const auto changed = readSample(otherFile, 20000);
    const auto switched = readSample(otherFile, 40000);
    const auto dualLine = checkDualLine(store, resumed, changed);
    QTcpServer server;
    require(server.listen(QHostAddress::LocalHost), "listen on loopback");
    auto ring = std::make_shared<Ring>(store.cache + "/timeshift/handover");
    Ingest ingest(ring);
    Recorder recorder(ring, {store.recDir, "handover"});
    QList<quint64> ready, lost, failed;
    QList<qint64> joins;
    QList<QSize> sizes;
    QList<bool> switching;
    QStringList sealed;
    QString error;
    QObject owner;
    QObject::connect(&ingest, &Ingest::ready, &owner,
        [&](quint64 source, Plan plan, QSize size, double, qint64 at) {
            require(plan.codec == QString::number(source), "ready reports the accepted source plan");
            ready << source;
            joins << at;
            sizes << size;
        });
    QObject::connect(&ingest, &Ingest::interrupted, &owner, [&](quint64 source) { lost << source; });
    QObject::connect(&ingest, &Ingest::failed, &owner, [&](quint64 source, QString, bool live) {
        failed << source;
        switching << live;
    });
    QObject::connect(&recorder, &Recorder::closed, &owner, [&](QString path) { sealed << path; });
    QObject::connect(&recorder, &Recorder::done, &owner, [&](QString reason) { error = reason; });
    auto connectSource = [&](quint64 id, int quality) {
        QUrl url(QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(id));
        Plan plan{{url.toString()}, {400, 250}, quality, QString::number(id), false};
        ingest.start(url, "fixture", plan, id, "local-check");
        require(waitFor([&] { return server.hasPendingConnections(); }), "candidate reaches server");
        auto peer = server.nextPendingConnection();
        require(waitFor([&] { return peer->peek(8192).contains("\r\n\r\n"); }), "receive HTTP request");
        peer->readAll();
        peer->write("HTTP/1.1 200 OK\r\nContent-Type: video/x-flv\r\nConnection: close\r\n\r\n");
        return peer;
    };
    auto deliver = [&](QTcpSocket *peer, quint64 id, const Sample &sample) {
        peer->write(sample.media);
        require(waitFor([&] { return ready.contains(id) && ring->last() >= joins.last() + sample.duration; }),
                "candidate advances past its first keyframe");
    };
    auto a = connectSource(1, 400);
    a->write(first.headers);
    deliver(a, 1, first);
    recorder.start(true, {});
    auto b = connectSource(2, 400);
    b->write(resumed.headers);
    a->disconnectFromHost();
    require(waitFor([&] { return lost.size() == 1; }) && lost.first() == 1 && failed.isEmpty(),
            "losing the active source keeps a pending replacement alive");
    deliver(b, 2, resumed);
    auto c = connectSource(3, 400);
    c->write(QByteArray(32, 'x'));
    require(waitFor([&] { return failed.size() == 1; }) && failed.first() == 3 && switching.first() && lost.size() == 1,
            "a bad candidate triggers one failure without interrupting the active stream");
    auto d = connectSource(4, 400);
    d->write(changed.headers);
    deliver(d, 4, changed);
    auto e = connectSource(5, 250);
    e->write(switched.headers);
    deliver(e, 5, switched);
    e->disconnectFromHost();
    require(waitFor([&] { return failed.size() == 2; }) && failed.last() == 5 && !switching.last() &&
                lost == QList<quint64>{1, 5}, "unreplaced disconnection triggers exactly one retry");
    auto f = connectSource(6, 250);
    f->write(switched.headers);
    ingest.halt();
    QCoreApplication::processEvents();
    recorder.stop();
    recorder.join();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    require(ready == QList<quint64>{1, 2, 4, 5} && joins == QList<qint64>{0, first.duration + 1,
                first.duration + resumed.duration + 2, first.duration + resumed.duration + changed.duration + 3},
            "rebase each source immediately after the previous media edge");
    require(sizes[0].isValid() && sizes[2].isValid() && sizes[0] != sizes[2] && sizes[2] == sizes[3],
            "measure resolution from actual encoded sources");
    require(failed.size() == 2 && lost.size() == 2 && error.isEmpty() && sealed.size() == 3,
            "same configuration stays in one recording, SPS or quality changes split once");
    QJsonArray parts;
    const QList<int> expected{first.pictures + resumed.pictures, changed.pictures, switched.pictures};
    for (int i = 0; i < sealed.size(); ++i) {
        QFile file(sealed[i]);
        require(!QFileInfo::exists(sealed[i] + ".kfpart") && file.open(QIODevice::ReadOnly) &&
                    file.read(13) == flvHeader(), "sealed FLV segment");
        int pictures = 0;
        qint64 previous = -1;
        while (!file.atEnd()) {
            auto tag = file.read(11);
            require(tag.size() == 11, "complete recorded header");
            const int size = tagSize(tag.data());
            tag += file.read(size - 11);
            require(tag.size() == size, "complete recorded tag");
            if (tag[0] != 9 || configTag(tag))
                continue;
            const auto ts = stamp(tag.data());
            require(ts > previous && (previous >= 0 || (ts == 0 && keyTag(tag))), "monotonic recorded video DTS");
            ++pictures;
            previous = ts;
        }
        require(pictures == expected[i], "all supplied pictures recorded exactly once");
        parts.append(QJsonObject{{"file", QFileInfo(sealed[i]).fileName()}, {"pictures", pictures}, {"last_video_ms", previous}});
    }
    require(atomicWrite(store.root + "/handover.json", QJsonDocument(QJsonObject{
        {"dual_line", dualLine}, {"accepted_sources", QJsonArray{1, 2, 4, 5}}, {"interruptions", int(lost.size())},
        {"failed_sources", QJsonArray{3, 5}}, {"segments", parts}}).toJson()), "save handover report");
}
