#include "../src/ui.h"
#include "../src/theme.h"
#include <QAccessible>
#include <cstdio>
#include "check_crash.h"
#include "qt_wait.h"
#include <psapi.h>
int checkMultipleWindows(QApplication &app, Shell &shell);
int checkRecordPerformance(Shell &shell, bool fullWindow);
int checkSilentRecording(Shell &shell);
int checkPlayerActions(Shell &shell, const QString &file);
int checkRecordGrace(Shell &shell, const QString &file);
int checkReferenceView(Shell &shell, const QUrl &source);
int checkOfflineStart(Shell &shell, QString roomId, int timeoutSeconds);
int checkGuestLiveCadence(Shell &shell, const QString &room);
int checkAnonymousEntry(Shell &shell);
int checkHomeCards(Store &store, Api &api);
int checkWindowSnap(Shell &shell);
int checkTabWindows(Shell &shell, const QString &file);
int checkUi(Store &store, const QString &sample);
int checkRoomSearch(Store &store);
int checkLiveRoomSearch(Shell &shell, const QString &keyword, const QString &id);

static int checkChatTabs(Shell &shell, const QString &roomId) {
    auto room = shell.openRoom(roomId);
    room->setMuted(true);
    const auto tabs = room->findChildren<QPushButton *>("filter");
    if (tabs.size() != 2 || !tabs[0]->isChecked() || tabs[1]->text() != "SC")
        return 5;
    auto chat = qobject_cast<ChatModel *>(room->model);
    const QJsonObject normal{{"type", "normal"}, {"text", "普通弹幕"}};
    const QJsonObject sc{{"type", "sc"}, {"text", "醒目留言"}};
    const auto before = chat->rowCount();
    chat->add({normal, sc});
    if (chat->rowCount() != before + 2)
        return 5;
    tabs[1]->click();
    if (chat->rowCount() >= before + 2 || chat->index(chat->rowCount() - 1).data(Qt::UserRole).toJsonObject() != sc)
        return 5;
    const QRegularExpression countLabel(QStringLiteral("^全部\\([0-9]+\\)$"));
    if (!waitFor([&] { return countLabel.match(tabs[0]->text()).hasMatch(); }, 20000) || !tabs[1]->isChecked())
        return 5;
    tabs[0]->click();
    if (!tabs[0]->isChecked() || chat->index(before).data(Qt::UserRole).toJsonObject() != normal)
        return 5;
    qInfo().noquote() << tabs[0]->text() << tabs[1]->text();
    shell.close();
    return 0;
}

static int checkDualLineSetting(Shell &shell, QString roomId) {
    auto room = shell.openRoom(roomId);
    room->setMuted(true);
    auto select = [&](bool enabled) {
        bool clicked = false;
        QTimer::singleShot(0, &shell, [&] {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto box = dialog->findChild<QCheckBox *>("dualLine");
            if (box && box->isChecked() != enabled) {
                box->click();
                clicked = true;
            }
            dialog->accept();
        });
        showSettings(&shell);
        return clicked && shell.store.settings["dualLine"].toBool() == enabled;
    };
    auto route = [&]() -> QString {
        for (auto button : room->findChildren<QPushButton *>())
            if (button->toolTip().contains("Mbps"))
                return button->toolTip();
        return {};
    };
    QJsonObject report;
    bool played = waitFor([&] { return room->player->submittedVideoFrames() >= 3; }, 30000);
    report["single_line_playback"] = played;
    const bool enabled = select(true);
    const bool buffered = waitFor([&] { return route().contains("备线已缓冲"); }, 25000);
    report["dual_line_status"] = route();
    auto before = room->player->submittedVideoFrames();
    const bool advanced = waitFor([&] { return room->player->submittedVideoFrames() >= before + 15; }, 4000);
    report["decoded_while_buffered"] = advanced;
    const bool disabled = select(false);
    const bool cleared = waitFor([&] { return route().contains("Mbps") && !route().contains("备线"); });
    const bool ok = played && enabled && buffered && advanced && disabled && cleared;
    report["completed"] = ok;
    const bool saved = atomicWrite(shell.store.root + "/dual-line.json", QJsonDocument(report).toJson());
    shell.close();
    return saved && ok ? 0 : 5;
}

static int checkLoginReopen(Shell &shell) {
    auto room = shell.openRoom("22908869");
    QPushButton *roomLogin = nullptr;
    for (auto button : room->findChildren<QPushButton *>())
        if (button->text() == QStringLiteral("去登录"))
            roomLogin = button;
    if (!roomLogin || !roomLogin->isEnabled()) {
        qWarning("Room login button unavailable");
        return 5;
    }

    for (auto button : {roomLogin, roomLogin, shell.accountBtn, shell.accountBtn}) {
        QAccessible::Id dialogId = 0;
        QObject context;
        QTimer::singleShot(0, &context, [&] {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            if (dialog->windowTitle() == QStringLiteral("账号")) {
                if (auto iface = QAccessible::queryAccessibleInterface(dialog))
                    dialogId = QAccessible::uniqueId(iface);
            }
            dialog->close();
        });
        button->click();
        if (!dialogId || shell.active() != room) {
            qWarning("Login dialog did not open and return to the room");
            return 5;
        }
        if (QAccessible::accessibleInterface(dialogId)) {
            qWarning("Closed login dialog is still in the accessibility cache");
            return 5;
        }
    }
    shell.close();
    return 0;
}

// Explicitly invoked with a fresh output directory and optional user-supplied DPAPI file.
int main(int argc, char **argv) {
    SetUnhandledExceptionFilter(reportCheckCrash);
    WindowsApartment apartment;
    prepareWindowsUi();
    QApplication app(argc, argv);
    theme(app);
    auto args = app.arguments();
    if (args.size() < 2 || QFileInfo::exists(args[1]))
        return 2;
    if (args.contains("--await-start") && (args.size() != 5 || args[2] != "--await-start"))
        return 2; // An offline-to-live run always starts with a fresh anonymous profile.
    if (args.contains("--guest-live-poll") && (args.size() != 4 || args[2] != "--guest-live-poll"))
        return 2;
    if (args.contains("--anonymous-entry") && (args.size() != 3 || args[2] != "--anonymous-entry"))
        return 2;
    Store s(args[1]);
    Api api(s.root);
    if (args.size() > 2 && !args[2].startsWith("--")) {
        QFile f(args[2]);
        if (!f.open(QIODevice::ReadOnly))
            return 3;
        api.cookie = protectBytes(f.readAll(), true);
        if (api.cookie.isEmpty())
            return 4;
        api.uid = cookieField(api.cookie, "DedeUserID");
        api.uname = "测试会话";
    }
    if (!api.cookie.isEmpty() && api.uid.isEmpty()) {
        QEventLoop wait;
        api.get(&wait, "https://api.bilibili.com/x/web-interface/nav", {}, [&](auto j, auto) {
            api.uid = QString::number(j["data"].toObject()["mid"].toInteger());
            wait.quit();
        });
        wait.exec();
    }
    s.settings["volume"] = 0;
    s.settings["hotkey"] = false;
    if ((args.size() == 3 || args.size() == 4) && args[2] == "--ui-check")
        return checkUi(s, args.value(3));
    if (args.size() == 3 && args[2] == "--room-search")
        return checkRoomSearch(s);
    if (args.size() == 3 && args[2] == "--home-cards")
        return checkHomeCards(s, api);
    Shell shell(s, api);
    shell.resize(1150, 670);
    shell.show();
    if (args.size() == 4 && args[2] == "--tab-windows")
        return checkTabWindows(shell, args[3]);
    if (args.size() == 3 && args[2] == "--window-snap")
        return checkWindowSnap(shell);
    if (args.size() == 5 && args[2] == "--find-room")
        return checkLiveRoomSearch(shell, args[3], args[4]);
    if (args.size() == 4 && args[2] == "--chat-tabs")
        return checkChatTabs(shell, args[3]);
    if (args.size() == 3 && args[2] == "--login-reopen")
        return checkLoginReopen(shell);
    if (args.size() == 4 && args[2] == "--dual-line")
        return checkDualLineSetting(shell, args[3]);
    if (args.contains("--anonymous-entry"))
        return checkAnonymousEntry(shell);
    if (args.contains("--guest-live-poll"))
        return checkGuestLiveCadence(shell, args[3]);
    if (args.contains("--await-start"))
        return checkOfflineStart(shell, args[3], args[4].toInt());
    if (args.contains("--reference-view"))
        return checkReferenceView(shell, QUrl(args.last()));
    if (args.contains("--record-grace"))
        return checkRecordGrace(shell, args.last());
    if (args.contains("--player-actions"))
        return checkPlayerActions(shell, args.last());
    if (args.contains("--multi-window"))
        return checkMultipleWindows(app, shell);
    if (args.contains("--record-cost"))
        return checkRecordPerformance(shell, args.contains("--full-window"));
    if (args.contains("--silent-record"))
        return checkSilentRecording(shell);
    QElapsedTimer elapsed;
    elapsed.start();
    Room *r = shell.openRoom("22908869");
    const qint64 roomOpened = elapsed.elapsed();
    qint64 streamReady = -1, fileLoaded = -1;
    QObject::connect(r, &Room::changed, &shell, [&] {
        if (streamReady < 0 && r->qn)
            streamReady = elapsed.elapsed();
    });
    QObject::connect(r->player, &Player::loaded, &shell, [&] {
        if (fileLoaded < 0)
            fileLoaded = elapsed.elapsed();
    });
    r->setMuted(true);
    QJsonArray log;
    int stage = 0;
    bool finished = false;
    QTimer check;
    check.setInterval(500);
    auto event = [&](QString name, qint64 submissionMs = -1) {
        QJsonObject o{{"event", name},
                      {"ms", submissionMs >= 0 ? submissionMs : elapsed.elapsed()},
                      {"qn", r->qn},
                      {"mbps", r->rate},
                      {"view_present", r->player != nullptr},
                      {"input_width", r->incomingPixels.width()},
                      {"input_height", r->incomingPixels.height()},
                      {"quality_start_ms", r->qualityStart},
                      {"fps", r->fps},
                      {"stream_ms", r->ring->last()},
                      {"status", r->condition}};
        if (auto p = r->player) {
            o["video"] = p->string("video-codec");
            o["audio"] = p->string("audio-codec-name");
            o["hwdec"] = p->string("hwdec-current");
            o["width"] = p->number("width");
            o["height"] = p->number("height");
            o["position"] = p->number("time-pos");
            o["playback_stream_ms"] = p->startTime + qRound64(p->number("time-pos") * 1000);
            o["messages"] = r->model->rowCount();
            const auto cache = QJsonDocument::fromJson(p->string("demuxer-cache-state").toUtf8()).object();
            if (cache.contains("total-bytes")) {
                o["demux_cache_bytes"] = cache["total-bytes"];
                o["demux_forward_bytes"] = cache["fw-bytes"];
            }
        }
        if (name == "first_picture") {
            o["room_opened_ms"] = roomOpened;
            o["stream_ready_ms"] = streamReady;
            o["file_loaded_ms"] = fileLoaded;
        }
        PROCESS_MEMORY_COUNTERS memory{};
        if (GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory)))
            o["working_set"] = qint64(memory.WorkingSetSize);
        log.append(o);
        auto bytes = QJsonDocument(o).toJson(QJsonDocument::Compact);
        fprintf(stdout, "%s\n", bytes.constData());
        fflush(stdout);
        atomicWrite(s.root + "/check.json", QJsonDocument(log).toJson());
    };
    bool firstFrame = false;
    const bool startupOnly = args.contains("--first-picture");
    QObject::connect(r->player, &QRhiWidget::frameSubmitted, &shell, [&] {
        if (!firstFrame && r->player->submittedVideoFrames()) {
            firstFrame = true;
            const auto submitted = elapsed.elapsed();
            QTimer::singleShot(0, &shell, [&, submitted] {
                event("first_picture", submitted);
                if (startupOnly) {
                    finished = true;
                    check.stop();
                    shell.close();
                }
            });
        }
    });
    bool fullWindow = args.contains("--full-window");
    auto playingInput = [&] {
        return !r->incomingPixels.isEmpty() &&
               r->player->number("video-params/h") == r->incomingPixels.height() &&
               r->player->startTime + qRound64(r->player->number("time-pos") * 1000) >= r->qualityStart;
    };
    qint64 before = 0, at = 0;
    QObject::connect(&check, &QTimer::timeout, &shell, [&] {
        qint64 now = elapsed.elapsed();
        if (startupOnly) {
            if (now > 30000) {
                event("timeout");
                check.stop();
                shell.close();
            }
            return;
        }
        if (fullWindow) {
            if (!stage && r->ring->last() > 610000 && r->ring->first() > 0) {
                event("real_window");
                r->record();
                stage = 1;
                at = now;
            } else if (stage == 1 && r->rec && r->rec->duration > 600000 && now - at > 10000) {
                before = r->rec->bytes.load();
                r->seek(std::max<qint64>(0, r->ring->first() - 8000));
                stage = 2;
                at = now;
            } else if (stage == 2 && now - at > 4000 && r->player->string("path").endsWith(".flv") &&
                       r->player->number("width") > 0) {
                event("recording_archive_seek");
                s.settings["closeRecord"] = 1;
                shell.closeRoom(r);
                stage = 3;
                at = now;
            } else if (stage == 3 && now - at > 4500 && r->silent && r->rec &&
                       r->rec->bytes.load() > before) {
                event("background_capture");
                shell.activate(r);
                r->stopRecord();
                stage = 4;
                at = now;
            } else if (stage == 4 && !r->rec) {
                event("complete");
                finished = true;
                check.stop();
                shell.close();
                return;
            }
            if (now > 720000) {
                event("timeout");
                if (r->rec) {
                    r->stopRecord();
                    r->rec->join();
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                }
                check.stop();
                shell.close();
                return;
            }
            if (int(now / 500) % 120 == 0)
                event("progress");
            return;
        }
        if (!stage && r->player->number("width") > 0 && r->player->number("time-pos") > 1 &&
            r->ring->last() > 6000) {
            event("live");
            r->screenshot();
            shell.grab().save(s.root + "/window.png");
            r->record();
            stage++;
            at = now;
        } else if (stage == 1 && now - at > 4000 && r->rec && r->rec->duration > 6000) {
            event("backfill");
            r->seek(r->ring->first());
            stage++;
            at = now;
        } else if (stage == 2 && now - at > 3000) {
            event("timeshift");
            shell.detach(r);
            stage++;
            at = now;
        } else if (stage == 3 && now - at > 1500) {
            event("detached");
            shell.merge(r);
            r->seek(r->ring->last());
            r->choose(250);
            stage++;
            at = now;
        } else if (stage == 4 && now - at > 7000 && r->qn == 250 && playingInput()) {
            event("quality_250");
            if (!api.cookie.isEmpty()) {
                r->choose(400);
                stage = 8;
            } else {
                r->stopRecord();
                stage = 5;
            }
            at = now;
        } else if (stage == 8 && r->qn == 400 && now - at > 5000 && playingInput()) {
            event("quality_400");
            r->resolve(true);
            stage = 9;
            at = now;
        } else if (stage == 9 && r->hls && now - at > 6500) {
            event("hls");
            r->stopRecord();
            stage = 5;
            at = now;
        } else if (stage == 5 && !r->rec) {
            event("sealed");
            auto paths = s.recorded();
            if (paths.isEmpty()) {
                app.exit(6);
                return;
            }
            shell.closeRoom(r);
            r = shell.openRoom("回放", paths.last());
            r->setMuted(true);
            stage++;
            at = now;
        } else if (stage == 6 && r->player->number("time-pos") > 1 && r->player->number("duration") > 3) {
            event("replay");
            r->seek(3000);
            r->player->property("speed", "1.5");
            r->screenshot();
            stage++;
            at = now;
        } else if (stage == 7 && now - at > 2000) {
            event("complete");
            finished = true;
            check.stop();
            shell.close();
            return;
        }
        if (now > 130000) {
            event("timeout");
            check.stop();
            if (r->rec) {
                r->stopRecord();
                r->rec->join();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            }
            shell.close();
            return;
        }
        if (int(now / 500) % 20 == 0)
            event("progress");
    });
    check.start();
    app.exec();
    return finished ? 0 : 5;
}
