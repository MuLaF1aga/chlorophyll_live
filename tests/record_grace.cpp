#include "../src/ui.h"
#include "qt_wait.h"
#include <stdexcept>

int checkRecordGrace(Shell &shell, const QString &fixture) {
    auto room = shell.openRoom("22908869");
    room->setMuted(true);
    QJsonObject report;
    QTcpServer server;
    try {
        auto require = [](bool ok, const char *reason) {
            if (!ok)
                throw std::runtime_error(reason);
        };
        QFile source(fixture);
        require(source.open(QIODevice::ReadOnly) && source.size() < (16 << 20) && source.read(13) == flvHeader(),
                "provide the short 640x360 FLV fixture");
        QByteArray body = flvHeader();
        while (!source.atEnd()) {
            auto packet = source.read(11);
            require(packet.size() == 11, "read fixture header");
            const int size = tagSize(packet.data());
            packet += source.read(size - 11);
            require(packet.size() == size, "read fixture packet");
            if (packet[0] == 8 || packet[0] == 9) {
                retime(packet, 0x70000000 + stamp(packet.data()));
                body += packet;
            }
        }
        require(server.listen(QHostAddress::LocalHost), "start loopback sources");
        QPointer<QTcpSocket> active;
        int peers = 0;
        QObject owner;
        QObject::connect(&server, &QTcpServer::newConnection, &owner, [&] {
            while (auto peer = server.nextPendingConnection()) {
                QObject::connect(peer, &QTcpSocket::readyRead, &owner, [&, peer] {
                    if (!peer->peek(8192).contains("\r\n\r\n"))
                        return;
                    const auto request = peer->readAll();
                    ++peers;
                    peer->write("HTTP/1.1 200 OK\r\nContent-Type: video/x-flv\r\nConnection: close\r\n\r\n");
                    if (request.startsWith("GET /0 ")) {
                        active = peer;
                        peer->write(body);
                    } else {
                        // The connection is established but the CDN sends no playable packets.
                        peer->write(flvHeader());
                    }
                });
            }
        });
        require(waitFor([&] { return room->qn && room->player->submittedVideoFrames(); }, 30000), "guest playback");
        Plan next{{}, {250}, 250, "AVC", false};
        for (int i = 0; i <= 12; ++i)
            next.urls << QString("http://127.0.0.1:%1/%2").arg(server.serverPort()).arg(i);
        room->usePlan(next);
        require(waitFor([&] { return active && room->incomingPixels == QSize(640, 360); }, 6000), "accept test source");
        room->record();
        require(waitFor([&] { return room->rec && room->rec->bytes.load() > 0; }, 3000), "record test source");
        QElapsedTimer timer;
        timer.start();
        active->disconnectFromHost();
        require(waitFor([&] { return room->recordingState().startsWith("等待重连"); }, 3000), "enter recording grace");
        report["initial_status"] = room->recordingState();
        require(waitFor([&] { return !room->rec; }, 65000, 100), "recording did not stop after timeout");
        auto elapsed = timer.elapsed();
        require(elapsed >= 60000 && elapsed < 64000 && peers > 2, "a failing spare must not extend the grace deadline");
        const auto files = shell.store.recorded();
        require(!files.isEmpty(), "interrupted recording missing from library");
        for (const auto &path : files)
            require(QFileInfo(path).size() > 0 && !QFileInfo::exists(path + ".kfpart"), "seal every recorded segment");
        report["ms_to_sealed"] = elapsed;
        report["http_connections"] = peers;
        report["sealed_files"] = files.size();
        report["completed"] = true;
    } catch (const std::exception &e) {
        report["error"] = e.what();
        if (room->rec) {
            room->stopRecord();
            room->rec->join();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        }
    }
    const bool saved = atomicWrite(shell.store.root + "/grace.json", QJsonDocument(report).toJson());
    shell.close();
    return saved && report["completed"].toBool() ? 0 : 5;
}
