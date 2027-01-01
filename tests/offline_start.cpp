#include "../src/ui.h"
#include "qt_wait.h"

int checkGuestLiveCadence(Shell &shell, const QString &id) {
    if (!shell.api.cookie.isEmpty() || !shell.api.uid.isEmpty() || roomNumber(id) != id || id.isEmpty())
        return 2;
    QElapsedTimer watch;
    watch.start();
    QList<qint64> times;
    auto room = shell.openRoom(id);
    room->setMuted(true);
    QObject observer;
    QObject::connect(room, &Room::liveStatusChecked, &observer, [&](bool live) {
        if (live)
            times << watch.elapsed();
    });
    const bool seen = waitFor([&] { return times.size() >= 2 && room->player->submittedVideoFrames(); }, 75000, 100);
    const auto gap = times.size() >= 2 ? times[1] - times[0] : -1;
    const bool ok = seen && gap >= 55000 && gap <= 65000;
    const bool saved = atomicWrite(shell.store.root + "/online-cadence.json", QJsonDocument(QJsonObject{
        {"room", id}, {"guest", true}, {"interval_ms", gap}, {"completed", ok}}).toJson());
    shell.close();
    return ok && saved ? 0 : 5;
}

int checkOfflineStart(Shell &shell, QString roomId, int timeoutSeconds) {
    if (!shell.api.cookie.isEmpty() || !shell.api.uid.isEmpty() || roomNumber(roomId) != roomId ||
        roomId.isEmpty() || timeoutSeconds < 70 || timeoutSeconds > 86400)
        return 2;
    const auto path = shell.store.root + "/offline-start.json";
    auto toggle = shell.findChild<QCheckBox *>("anonymousEntry");
    if (!toggle)
        return 2;
    toggle->setChecked(true);
    QJsonObject report{{"room", roomId}, {"guest", true}, {"manual_refreshes", 0}, {"events", QJsonArray{}}};
    QElapsedTimer watch;
    watch.start();
    auto room = shell.openRoom(roomId);
    if (!room->anonymous || !room->api.uid.isEmpty() || !room->api.cookie.isEmpty())
        return 2;
    report["anonymous_switch"] = true;
    room->setMuted(true);
    auto event = [&](QString name) {
        auto events = report["events"].toArray();
        events.append(QJsonObject{{"event", name}, {"elapsed_ms", watch.elapsed()},
            {"utc", QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
            {"condition", room->condition}, {"qn", room->qn}, {"title", room->title}});
        report["events"] = events;
        atomicWrite(path, QJsonDocument(report).toJson());
    };
    bool offline = false, online = false, stopped = false;
    qint64 firstOnline = -1;
    QObject observer;
    QObject::connect(room, &Room::liveStatusChecked, &observer, [&](bool live) {
        if (!live) {
            offline = true;
            event("offline");
        }
        if (!online && live) {
            online = true;
            firstOnline = watch.elapsed();
            event("detected_live");
        }
    });
    event("open");
    const bool played = waitFor([&] {
        if (QFileInfo::exists(shell.store.root + "/stop-watching.flag")) {
            stopped = true;
            return true;
        }
        if (online && !offline)
            return true;
        return online && room->qn > 0 && room->player->submittedVideoFrames() >= 3 &&
               room->player->number("width") > 0 && room->player->number("time-pos") > 0;
    }, timeoutSeconds * 1000, 100);
    if (played && !stopped && offline && online) {
        event("playing");
        report["detection_to_picture_ms"] = watch.elapsed() - firstOnline;
        report["width"] = room->player->number("width");
        report["height"] = room->player->number("height");
        report["hwdec"] = room->player->string("hwdec-current");
        report["video_codec"] = room->player->string("video-codec");
        report["audio_codec"] = room->player->string("audio-codec-name");
        report["submitted_frames"] = qint64(room->player->submittedVideoFrames());
        bool gotMetadata = false;
        room->api.get(&observer, Api::live("/room/v1/Room/get_info"), QUrlQuery({{"room_id", roomId}}),
            [&](auto json, QString err) {
                if (err.isEmpty()) {
                    const auto data = json["data"].toObject();
                    report["reported_live_time"] = data["live_time"];
                    report["confirmed_live_status"] = data["live_status"];
                }
                gotMetadata = true;
            });
        waitFor([&] { return gotMetadata; }, 5000);
        shell.grab().save(shell.store.root + "/playing.png");
        report["completed"] = true;
    } else {
        report["completed"] = false;
        report["reason"] = stopped ? "finished_by_test_runner" : online && !offline ? "already_live_on_entry" : "timed_out";
    }
    atomicWrite(path, QJsonDocument(report).toJson());
    shell.close();
    return report["completed"].toBool() ? 0 : 5;
}
