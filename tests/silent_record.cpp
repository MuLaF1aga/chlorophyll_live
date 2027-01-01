#include "../src/ui.h"
#include "qt_wait.h"
#include <stdexcept>

// Use real CDN video and the normal recorder. Marker messages enter only the
// local receive path, so this check never posts anything to the room.
int checkSilentRecording(Shell &shell) {
    auto require = [](bool ok, const char *message) {
        if (!ok)
            throw std::runtime_error(message);
    };
    QPointer<Room> room = shell.openRoom("22908869");
    room->setMuted(true);
    shell.store.settings["closeRecord"] = 1;
    QJsonObject report;
    QJsonObject silentSession;
    QStringList markers;
    try {
        require(waitFor([&] { return room->qn && room->player->submittedVideoFrames() &&
                                      room->ring->last() > 4000; }, 30000), "initial playback");
        auto wire = room->findChild<ChatWire *>();
        require(wire, "missing chat receiver");
        auto marker = [&](QString name) {
            markers << "silent-record-check/" + name;
            wire->arrived({QJsonObject{{"type", "normal"}, {"text", markers.last()}}});
        };
        marker("before");
        room->record();
        require(room->rec, "recorder did not start");
        auto writer = room->rec;
        const auto ring = room->ring;
        for (int pass = 1; pass <= 2; ++pass) {
            if (pass == 2)
                shell.detach(room);
            QPointer<Player> previous = room->player;
            QPointer<QAbstractItemModel> model = room->model;
            const auto start = room->ring->last();
            const auto before = writer->bytes.load();
            shell.closeRoom(room);
            require(room->silent && !room->player && !room->model && !previous && !model &&
                    room->findChildren<QWidget *>().isEmpty(), "view survived closing");
            require(room->rec == writer && room->ring == ring && room->findChild<ChatWire *>() == wire,
                    "capture pipeline changed");
            marker(QString::number(pass));
            if (pass == 1)
                room->choose(250); // The replacement source is accepted while no player exists.
            require(waitFor([&] { return room && room->qn == 250 && room->ring->last() > start + 2000 &&
                                         room->rec == writer && writer->bytes.load() > before; }, 25000),
                    "silent capture did not advance");
            require(!room->player && !room->model, "stream handover recreated the view");
            report[QString("silent_%1_added_bytes").arg(pass)] = writer->bytes.load() - before;
            if (pass == 2) {
                shell.snapshot();
                shell.store.disk.drain();
                QFile saved(shell.store.root + "/session.state.json");
                require(saved.open(QIODevice::ReadOnly), "read silent recording session");
                silentSession = QJsonDocument::fromJson(saved.readAll()).object();
                auto tab = silentSession["tabs"].toArray().at(0).toObject();
                require(tab["silent"].toBool() && tab["recording"].toBool() &&
                        QFileInfo::exists(tab["record_path"].toString()), "save active recording path");
            }
            shell.activate(room);
            require(room->rec == writer && room->model && room->player, "recorder lost on reopen");
            require(waitFor([&] { return room->player->submittedVideoFrames() &&
                                         room->player->number("video-params/h") == room->incomingPixels.height();
                                 }, 25000), "new view did not show current stream");
            require(room->player->string("mute") == "yes", "mute state lost on reopen");
        }
        marker("after");
        const auto edge = room->ring->last();
        require(waitFor([&] { return room->ring->last() > edge + 500; }, 10000), "final media not published");
        room->stopRecord();
        require(waitFor([&] { return !room->rec; }, 10000), "recording did not seal");
        QStringList observed;
        for (const auto &path : shell.store.recorded()) {
            QFile sidecar(sideBase(path) + ".ndjson");
            require(sidecar.open(QIODevice::ReadOnly) && !QFileInfo::exists(path + ".kfpart"), "unsealed segment");
            while (!sidecar.atEnd()) {
                const auto text = QJsonDocument::fromJson(sidecar.readLine()).object()["text"].toString();
                if (text.startsWith("silent-record-check/"))
                    observed << text;
            }
        }
        observed.sort();
        markers.sort();
        require(observed == markers, "marker missing or duplicated in sealed recordings");
        report["markers"] = QJsonArray::fromStringList(observed);
        report["segments"] = shell.store.recorded().size();
        shell.closeRoom(room);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        shell.store.settings["resumeRecord"] = true;
        shell.store.settings["closeRecord"] = 0;
        shell.restore(silentSession, true);
        require(shell.rooms.size() == 1, "restore the active recording once");
        room = shell.rooms.first();
        require(waitFor([&] { return room && room->silent && !room->player && room->rec &&
                                     room->rec->bytes.load() > 0; }, 30000), "resume silent recording on live media");
        shell.restore(silentSession);
        require(shell.rooms.size() == 1 && room->silent && room->policy == 0,
                "restoring the other tabs preserves one silent recording and the room policy");
        shell.closeRoom(room);
        require(waitFor([&] { return shell.rooms.isEmpty(); }, 10000), "seal resumed recording");
        report["resumed_silent_recording"] = true;
        report["completed"] = true;
    } catch (const std::exception &e) {
        report["error"] = e.what();
        if (room && room->rec) {
            room->stopRecord();
            room->rec->join();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        }
    }
    bool saved = atomicWrite(shell.store.root + "/silent-record.json", QJsonDocument(report).toJson());
    shell.close();
    return saved && report["completed"].toBool() ? 0 : 5;
}
