#include "../src/ui.h"
#include "qt_wait.h"
#include <stdexcept>

static void require(bool ok, const char *reason) {
    if (!ok)
        throw std::runtime_error(reason);
}

static void checkVolume(Room &room) {
    auto volume = room.findChild<QSlider *>("volume");
    require(volume, "find room volume slider");
    auto mouse = [&](QEvent::Type type, int x) {
        const QPoint pos(x, volume->rect().center().y() + 3);
        const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
        const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
        QMouseEvent event(type, pos, volume->mapToGlobal(pos), button, buttons, Qt::NoModifier);
        QApplication::sendEvent(volume, &event);
    };
    auto click = [&](int x) {
        mouse(QEvent::MouseButtonPress, x);
        const int value = volume->value();
        require(room.player->number("volume") == value, "apply volume on press");
        mouse(QEvent::MouseButtonRelease, x);
        require(room.shell->store.settings["volume"].toInt() == value, "save clicked volume on release");
        return value;
    };
    require(click(volume->width() - 1) == 100 && click(0) == 0, "click both volume endpoints");
    const int center = volume->rect().center().x();
    const int middle = click(center);
    require(std::abs(middle - 50) <= 2, "click directly to half volume");
    mouse(QEvent::MouseButtonPress, center + 2);
    require(volume->value() == middle, "grabbing the handle preserves the current volume");
    mouse(QEvent::MouseMove, center + 12);
    const int dragged = volume->value();
    require(dragged > middle && dragged < 100 && room.player->number("volume") == dragged, "update volume during drag");
    mouse(QEvent::MouseButtonRelease, center + 12);
    require(room.shell->store.settings["volume"].toInt() == dragged, "save dragged volume");
}

int checkPlayerActions(Shell &shell, const QString &file) {
    QJsonObject report;
    try {
        SendFeedback feedback;
        const auto now = QDateTime::currentMSecsSinceEpoch();
        require(!feedback.apply({{"message", "发送频率过快"}}, "error", now) && feedback.retryAt == now + 3000,
                "three second rate limit");
        feedback = {};
        require(!feedback.apply({{"code", 0}, {"message", "f"}}, {}, now) && feedback.error.contains("未发出"),
                "filtered message is not treated as sent");
        const qint64 until = now / 1000 + 600;
        require(!feedback.apply({{"message", "你已被本房禁言"}, {"data", QJsonObject{{"unblock_time", until}}}},
                                "error", now) && feedback.blocked && feedback.unblockAt == until * 1000,
                "respect reported ban expiry");
        feedback.roomState({}, now);
        require(feedback.blocked, "unspecified room status cannot lift a ban");
        feedback.roomState({{"block_user", false}}, now);
        require(!feedback.blocked && feedback.error.isEmpty(), "server lifts ban");
        require(feedback.apply({{"code", 0}, {"message", "0"}}, {}, now), "acknowledge successful submission");
        report["synthetic_send_responses"] = true;

        auto first = shell.openRoom("录像一", file);
        first->setMuted(true);
        auto second = shell.openRoom("录像二", file, true);
        second->setMuted(true);
        shell.detach(second);
        shell.activate(first);
        require(waitFor([&] { return first->player->submittedVideoFrames() && second->player->submittedVideoFrames(); },
                        10000), "open both replay windows");
        checkVolume(*first);
        QDir output(shell.store.root);
        const auto requested = output.filePath("frame.png");
        require(atomicWrite(requested, "preserve") && atomicWrite(output.filePath("frame_01.png"), "original"),
                "prepare occupied names");
        QStringList paths, errors;
        QObject owner;
        for (auto room : {first, second}) {
            QObject::connect(room->player, &Player::captured, &owner, [&](QString path) { paths << path; });
            QObject::connect(room->player, &Player::error, &owner, [&](QString error) { errors << error; });
            room->player->screenshot(requested);
        }
        require(waitFor([&] { return paths.size() == 2 || !errors.isEmpty(); }, 7000) && errors.isEmpty(),
                "both simultaneous captures succeed");
        paths.sort();
        require(paths == QStringList{output.filePath("frame_02.png"), output.filePath("frame_03.png")},
                "choose separate unused names");
        QFile original(requested), next(output.filePath("frame_01.png"));
        require(original.open(QIODevice::ReadOnly) && original.readAll() == "preserve" &&
                next.open(QIODevice::ReadOnly) && next.readAll() == "original", "preserve existing screenshots");
        for (const auto &path : paths) {
            QImageReader reader(path);
            require(reader.canRead() && reader.size() == QSize(first->player->number("width"), first->player->number("height")),
                    "saved image has the native video dimensions");
        }
        require(output.entryList({".chlorophyLive-*"}, QDir::Files | QDir::Hidden).isEmpty(), "remove staging files");
        report["screenshots"] = QJsonArray{"frame_02.png", "frame_03.png"};
        report["preserved_existing_files"] = true;
        first->player->property("pause", "yes");
        first->seek(1100);
        first->pinned = true;
        require(waitFor([&] { return std::abs(first->player->number("time-pos") - 1.1) < 0.15; }, 5000),
                "pause first replay at a known position");
        auto peer = second->shell;
        auto third = peer->openRoom("录像三", file, true);
        const auto secondKey = second->sessionKey, thirdKey = third->sessionKey;
        peer->activate(second);
        shell.snapshot();
        shell.store.disk.drain();
        QFile saved(output.filePath("session.state.json"));
        require(saved.open(QIODevice::ReadOnly), "read saved windows");
        const auto session = QJsonDocument::fromJson(saved.readAll()).object();
        const auto key = first->sessionKey;
        require(session["tabs"].toArray().size() == 3 &&
                    session["windows"].toArray().first().toObject()["selected"] == key, "save both replay windows");
        shell.closeRoom(third);
        shell.closeRoom(second);
        shell.closeRoom(first);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        shell.restore(session);
        shell.restore(session);
        auto restored = qobject_cast<Room *>(shell.stack->currentWidget());
        require(shell.rooms.size() == 3 && shell.session->windows.size() == 2 && restored && restored->sessionKey == key &&
                    restored->pinned && restored->muted, "restore duplicate files, selected tab, pin and mute once");
        require(waitFor([&] { return restored->player->paused() &&
                   std::abs(restored->player->number("time-pos") - 1.1) < 0.2; }, 7000),
                "resume replay at saved paused position");
        auto restoredPeer = shell.session->windows.last();
        require(restoredPeer->tabs->count() == 2 && restoredPeer->active()->sessionKey == secondKey &&
                    restoredPeer->tabs->tabData(1).value<Room *>()->sessionKey == thirdKey, "restore peer tab group");
        report["restored_replay_windows"] = 2;

        auto legacyTabs = session["tabs"].toArray();
        legacyTabs.removeLast();
        auto detached = legacyTabs.last().toObject();
        detached["detached"] = true;
        detached["on_top"] = true;
        detached["window_geometry"] = session["windows"].toArray().last().toObject()["geometry"];
        for (int i = 0; i < legacyTabs.size(); ++i) {
            auto item = i == 0 ? legacyTabs.first().toObject() : detached;
            item.remove("window");
            legacyTabs[i] = item;
        }
        restoredPeer->close();
        shell.closeRoom(restored);
        shell.restore({{"schema_version", 2}, {"selected", key}, {"tabs", legacyTabs}});
        peer = shell.session->windows.last();
        require(shell.session->windows.size() == 2 && peer->active()->sessionKey == secondKey &&
                    !peer->windowFlags().testFlag(Qt::WindowStaysOnTopHint), "migrate a legacy floating window");
        report["restored_legacy_window"] = true;
        report["completed"] = true;
    } catch (const std::exception &e) {
        report["error"] = e.what();
    }
    const bool saved = atomicWrite(shell.store.root + "/actions.json", QJsonDocument(report).toJson());
    while (shell.session->windows.size() > 1)
        shell.session->windows.last()->close();
    shell.close();
    return saved && report["completed"].toBool() ? 0 : 5;
}
