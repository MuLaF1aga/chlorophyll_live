#include "../src/ui.h"
#include <windows.h>
#include <psapi.h>

static quint64 processTicks() {
    FILETIME created, ended, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &ended, &kernel, &user))
        return 0;
    auto integer = [](FILETIME t) { return (quint64(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
    return integer(kernel) + integer(user);
}

int checkMultipleWindows(QApplication &app, Shell &shell) {
    QList<Room *> rooms;
    for (int i = 0; i < 4; ++i) {
        auto r = shell.openRoom("22908869", {}, true);
        r->setMuted(true);
        rooms << r;
        if (i < 3)
            shell.detach(r, QPoint(90 + i * 190, 120 + i * 74));
    }
    QElapsedTimer elapsed, sample;
    elapsed.start();
    QList<qint64> edges;
    auto cpu = processTicks();
    QJsonObject results;
    int stage = 0;
    bool success = false;
    auto beginSample = [&] {
        edges.clear();
        for (auto r : rooms)
            edges << r->ring->last();
        cpu = processTicks();
        sample.start();
    };
    auto sampleState = [&](QString name) {
        QJsonArray channels;
        for (int i = 0; i < rooms.size(); ++i) {
            auto r = rooms[i];
            channels.append(QJsonObject{{"width", r->player->number("video-out-params/w")},
                                        {"qn", r->qn},
                                        {"fps", r->fps},
                                        {"hwdec", r->player->string("hwdec-current")},
                                        {"video_track", r->player->string("vid")},
                                        {"advanced_ms", r->ring->last() - edges[i]}});
        }
        PROCESS_MEMORY_COUNTERS mem{};
        GetProcessMemoryInfo(GetCurrentProcess(), &mem, sizeof(mem));
        double percent =
            double(processTicks() - cpu) / (100.0 * sample.elapsed() * QThread::idealThreadCount());
        results[name] = QJsonObject{{"working_set", double(mem.WorkingSetSize)},
                                    {"cpu_percent", percent},
                                    {"sample_ms", sample.elapsed()},
                                    {"rooms", channels}};
        atomicWrite(shell.store.root + "/multi-window.json", QJsonDocument(results).toJson());
    };
    QTimer timer;
    timer.setInterval(75);
    int restoring = 0;
    const bool checkPhases = app.arguments().contains("--resume-phases");
    qint64 resumeFrame = -1;
    quint64 framesBefore = 0;
    QJsonObject recovery;
    QJsonArray recoveries;
    auto activate = [&] {
        auto r = rooms[restoring];
        recovery = {{"room_index", restoring}, {"audio_before", r->player->number("audio-pts")},
                    {"position_before", r->player->number("time-pos")},
                    {"cache_ms", r->ring->last()}, {"prior_video_track", r->player->string("vid")}};
        const auto audioMs = qRound64(r->player->number("audio-pts") * 1000.0) + r->player->startTime;
        recovery["preceding_gop_ms"] = audioMs - r->ring->locate(audioMs).time;
        resumeFrame = -1;
        framesBefore = r->player->submittedVideoFrames();
        sample.restart();
        shell.activate(r);
        recovery["activation_call_ms"] = sample.elapsed();
    };
    for (auto r : rooms) {
        QObject::connect(r->player, &QRhiWidget::frameSubmitted, &shell, [&, r] {
            if (stage != 4 || r != rooms[restoring] || resumeFrame >= 0)
                return;
            if (!recovery.contains("first_submission_ms"))
                recovery["first_submission_ms"] = sample.elapsed();
            if (r->player->submittedVideoFrames() > framesBefore) {
                resumeFrame = sample.elapsed();
                recovery["resume_observed_ms"] = resumeFrame;
                QTimer::singleShot(0, &shell, [&, r] {
                    recovery["audio_after"] = r->player->number("audio-pts");
                    recovery["avsync_sec"] = r->player->number("avsync");
                    recovery["hwdec"] = r->player->string("hwdec-current");
                });
            }
        });
    }
    QObject::connect(&timer, &QTimer::timeout, &shell, [&] {
        if (elapsed.elapsed() > (checkPhases ? 180000 : 90000)) {
            results["timed_out_at_stage"] = stage;
            timer.stop();
            while (shell.session->windows.size() > 1)
                shell.session->windows.last()->close();
            shell.close();
            return;
        }
        if (stage == 0) {
            for (auto r : rooms)
                if (!r->player->number("video-out-params/w") || r->player->number("time-pos") < 2)
                    return;
            if (qEnvironmentVariableIsSet("BILILIVE_TRACE_RESUME"))
                rooms.first()->player->property("log-file", shell.store.root + "/resume.log");
            beginSample();
            ++stage;
        } else if (stage == 1 && sample.elapsed() > 8000) {
            sampleState("four_visible");
            for (auto r : rooms)
                if (r->ring->last() <= edges[rooms.indexOf(r)])
                    return;
            for (int i = 0; i < 3; ++i)
                shell.merge(rooms[i]);
            shell.activate(rooms.last());
            ++stage;
        } else if (stage == 2) {
            for (int i = 0; i < 3; ++i)
                if (rooms[i]->player->string("vid") != "no")
                    return;
            beginSample();
            ++stage;
        } else if (stage == 3 && sample.elapsed() > 8000) {
            sampleState("three_audio_only");
            for (int i = 0; i < 4; ++i)
                if (rooms[i]->ring->last() <= edges[i])
                    return;
            stage = 5;
        } else if (stage == 4 && resumeFrame >= 0 && sample.elapsed() - resumeFrame >= 500) {
            recoveries.append(recovery);
            results["recoveries"] = recoveries;
            if (recoveries.size() == 1) {
                results["activation_call_ms"] = recovery["activation_call_ms"];
                results["resume_observed_ms"] = resumeFrame;
            }
            if (recoveries.size() < (checkPhases ? 9 : 3)) {
                restoring = (restoring + 1) % 3;
                stage = 5;
            } else {
                success = true;
                ++stage;
                timer.stop();
                shell.close();
            }
        } else if (stage == 5) {
            auto r = rooms[restoring];
            if (r->player->string("vid") != "no")
                return;
            if (checkPhases) {
                const auto now = qRound64(r->player->number("audio-pts") * 1000.0) + r->player->startTime;
                const auto start = r->ring->locate(now).time;
                const auto previous = r->ring->locate(start - 1).time;
                const double phase = double(now - start) / std::max<qint64>(1, start - previous);
                const double target[] = {0.1, 0.5, 0.9};
                if (std::abs(phase - target[(restoring + recoveries.size() / 3) % 3]) > 0.055)
                    return;
            }
            stage = 4;
            activate();
        }
    });
    timer.start();
    app.exec();
    atomicWrite(shell.store.root + "/multi-window.json", QJsonDocument(results).toJson());
    return success ? 0 : 5;
}
