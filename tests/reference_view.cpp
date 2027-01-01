#include "../src/ui.h"
#include "qt_wait.h"
#include <QtEndian>
#include <windows.h>
#include <psapi.h>
#include <stdexcept>

static qint64 cpuTime() {
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    auto ticks = [](FILETIME value) { return (qint64(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    return ticks(kernel) + ticks(user);
}

int checkReferenceView(Shell &shell, const QUrl &source) {
    if (source.scheme() != "http" || !QHostAddress(source.host()).isLoopback())
        return 2;
    QJsonObject report;
    auto room = shell.openRoom("22908869");
    room->setMuted(true);
    try {
        if (!waitFor([&] { return room->qn && room->player->submittedVideoFrames(); }, 30000))
            throw std::runtime_error("initial guest stream did not play");
        const auto edge = room->ring->last();
        room->usePlan({{source.toString()}, {10000}, 10000, "AVC", false});
        if (!waitFor([&] { return room->qn == 10000 && room->qualityStart > edge &&
                                  room->player->number("video-params/h") == 1080; }, 12000))
            throw std::runtime_error("reference video did not replace the guest stream");
        auto wire = room->findChild<ChatWire *>();
        if (!wire)
            throw std::runtime_error("room has no message receiver");
        int injected = 0;
        const int beforeRows = room->model->rowCount();
        QElapsedTimer clock;
        clock.start();
        QTimer inject;
        inject.setTimerType(Qt::PreciseTimer);
        inject.setInterval(100);
        QObject::connect(&inject, &QTimer::timeout, &inject, [&] {
            const int target = int(std::min<qint64>(18000, clock.elapsed() * 30 / 1000));
            QByteArray batch;
            while (injected < target) {
                int index = ++injected;
                const auto name = QString("本地观众 %1").arg(index % 200);
                const auto message = QString("本地弹幕 %1").arg(index);
                QJsonObject event;
                if (index % 100 == 0) {
                    event = {{"cmd", "SUPER_CHAT_MESSAGE"}, {"data", QJsonObject{
                        {"uid", index % 200 + 1}, {"price", 30}, {"time", 60}, {"message", message},
                        {"user_info", QJsonObject{{"uname", name}}}}}};
                } else {
                    event = {{"cmd", "DANMU_MSG"}, {"info", QJsonArray{QJsonArray{}, message,
                        QJsonArray{index % 200 + 1, name}, QJsonArray{5, "本地"}, QJsonArray{},
                        QJsonArray{}, QJsonArray{}, index % 20 == 0 ? 3 : 0}}};
                }
                const auto json = QJsonDocument(event).toJson(QJsonDocument::Compact);
                QByteArray header(16, 0);
                qToBigEndian<quint32>(json.size() + 16, header.data());
                qToBigEndian<quint16>(16, header.data() + 4);
                qToBigEndian<quint32>(5, header.data() + 8);
                qToBigEndian<quint32>(1, header.data() + 12);
                batch += header + json;
            }
            if (!batch.isEmpty())
                wire->acceptPacket(batch);
        });
        inject.start();
        QJsonArray samples;
        auto previousCpu = cpuTime();
        qint64 previousMs = 0;
        for (int minute = 1; minute <= 10; ++minute) {
            waitFor([&] { return clock.elapsed() >= minute * 60000; }, 61000, 100);
            auto now = clock.elapsed(), cpu = cpuTime();
            PROCESS_MEMORY_COUNTERS mem{};
            GetProcessMemoryInfo(GetCurrentProcess(), &mem, sizeof(mem));
            auto player = room->player;
            samples.append(QJsonObject{{"ms", now}, {"working_set", qint64(mem.WorkingSetSize)},
                {"cpu_percent", (cpu - previousCpu) / (100. * (now - previousMs) * GetActiveProcessorCount(ALL_PROCESSOR_GROUPS))},
                {"stream_ms", room->ring->last()}, {"rows", room->model->rowCount()}, {"input_mbps", room->rate},
                {"fps", room->fps}, {"hwdec", player->string("hwdec-current")},
                {"width", player->number("width")}, {"height", player->number("height")},
                {"output_drops", player->number("frame-drop-count")},
                {"decoder_drops", player->number("decoder-frame-drop-count")},
                {"submitted", qint64(player->submittedVideoFrames())}});
            previousCpu = cpu;
            previousMs = now;
            report["minutes"] = samples;
            atomicWrite(shell.store.root + "/reference-view.json", QJsonDocument(report).toJson());
        }
        if (!waitFor([&] { return injected == 18000 && room->model->rowCount() >= beforeRows + 18000; }, 2000))
            throw std::runtime_error("some reference messages did not reach the view");
        if (room->qualityStart <= edge || room->ring->last() - room->qualityStart < 597000 ||
            room->player->number("width") != 1920 || room->player->string("hwdec-current") != "d3d11va")
            throw std::runtime_error("reference video was interrupted or lost native hardware decoding");
        report["injected_chat"] = injected;
        report["completed"] = true;
    } catch (const std::exception &e) {
        report["error"] = e.what();
    }
    const bool saved = atomicWrite(shell.store.root + "/reference-view.json", QJsonDocument(report).toJson());
    shell.close();
    return saved && report["completed"].toBool() ? 0 : 5;
}
