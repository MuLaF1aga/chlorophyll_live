#include "ui.h"
#include "brand.h"
#include "theme.h"
#include <windows.h>
#include <dbghelp.h>
static wchar_t dumpFile[MAX_PATH]{};
static LONG WINAPI onCrash(EXCEPTION_POINTERS *p) {
    auto file =
        CreateFileW(dumpFile, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE) {
        MINIDUMP_EXCEPTION_INFORMATION info{GetCurrentThreadId(), p, FALSE};
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file,
                          static_cast<MINIDUMP_TYPE>(MiniDumpFilterMemory | MiniDumpWithoutOptionalData),
                          &info, nullptr, nullptr);
        CloseHandle(file);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}
int main(int argc, char **argv) {
    WindowsApartment apartment;
    prepareWindowsUi();
    QApplication app(argc, argv);
    app.setApplicationName(productName);
    app.setQuitOnLastWindowClosed(true);
    app.setWindowIcon(QIcon(":/app.png"));
    try {
        Store store;
        theme(app, store.settings["darkMode"].toBool());
        QLockFile lock(store.root + "/app.lock");
        lock.setStaleLockTime(0);
        auto serverName =
            productName + "-" +
            QString::fromLatin1(
                QCryptographicHash::hash(QFileInfo(store.root).canonicalFilePath().toLower().toUtf8(),
                                         QCryptographicHash::Sha256)
                    .toHex()
                    .left(24));
        if (!lock.tryLock()) {
            QLocalSocket client;
            client.connectToServer(serverName);
            if (client.waitForConnected(1500)) {
                auto payload =
                    QJsonDocument(QJsonArray{app.arguments().value(1)}).toJson(QJsonDocument::Compact) + "\n";
                client.write(payload);
                client.flush();
                if (client.bytesToWrite())
                    client.waitForBytesWritten(1000);
                client.disconnectFromServer();
                return 0;
            }
            QMessageBox::information(nullptr, productName, "播放器正在启动或关闭，请稍后再试");
            return 1;
        }
        auto dump = QDir::toNativeSeparators(store.root + "/crash.dmp").toStdWString();
        wcsncpy_s(dumpFile, dump.c_str(), _TRUNCATE);
        SetUnhandledExceptionFilter(onCrash);
        auto dirty = store.root + "/running.flag";
        bool crashed = QFileInfo::exists(dirty);
        atomicWrite(dirty, "1");
        for (QString sub : {"timeshift", "dm"}) {
            QDir dir(store.cache + "/" + sub);
            for (auto entry : dir.entryInfoList(QDir::NoDotAndDotDot | QDir::Files | QDir::Dirs)) {
                if (entry.isSymLink())
                    continue;
                if (entry.isDir() && sub == "timeshift" && !QUuid(entry.fileName()).isNull()) {
                    QDir orphan(entry.absoluteFilePath());
                    for (auto part : orphan.entryList({"*.flvpart"}, QDir::Files))
                        orphan.remove(part);
                    dir.rmdir(entry.fileName());
                } else if (sub == "dm" && (entry.fileName().endsWith(".dmpage") ||
                           (entry.fileName().startsWith("search-") && entry.fileName().endsWith(".idx"))))
                    dir.remove(entry.fileName());
            }
        }
        QJsonObject recovery;
        if (crashed) {
            QFile f(store.root + "/session.state.json");
            if (f.open(QIODevice::ReadOnly)) {
                const auto bytes = f.readAll();
                recovery = QJsonDocument::fromJson(bytes).object();
                atomicWrite(store.root + "/recovery.state.json", bytes);
            }
            for (auto value : recovery["tabs"].toArray()) {
                const auto tab = value.toObject();
                const QFileInfo media(tab["record_path"].toString());
                if (tab["recording"].toBool() && media.isAbsolute() && media.suffix().compare("flv", Qt::CaseInsensitive) == 0 &&
                    media.isFile() && QFileInfo::exists(media.filePath() + ".kfpart")) {
                    store.exec("INSERT OR IGNORE INTO recordings VALUES(?,?,?,?,?)",
                               {media.filePath(), tab["room"].toString(), tab["title"].toString(),
                                media.birthTime().toSecsSinceEpoch(), "recording"});
                }
            }
        }
        int repaired = 0;
        for (auto v : store.rows("SELECT path FROM recordings WHERE state IN ('recording','needs_repair')")) {
            auto p = v.toMap()["path"].toString();
            bool ok = repairRecording(p);
            if (ok)
                ++repaired;
            store.exec("UPDATE recordings SET state=? WHERE path=?", {ok ? "recovered" : "failed", p});
        }
        Api api(store.root);
        QString uid = store.settings["account"].toString();
        if (!uid.isEmpty())
            store.selectAccount(api, uid);
        Shell shell(store, api);
        shell.show();
        QLocalServer server;
        server.setSocketOptions(QLocalServer::UserAccessOption);
        server.listen(serverName);
        QObject::connect(&server, &QLocalServer::newConnection, &shell, [&] {
            while (auto socket = server.nextPendingConnection()) {
                socket->setReadBufferSize(8192);
                auto receive = [socket, &shell] {
                    if (!socket->canReadLine())
                        return;
                    auto input = QJsonDocument::fromJson(socket->readLine(8192)).array();
                    QString value = input.isEmpty() ? QString() : input.first().toString();
                    auto window = shell.currentWindow();
                    Room *opened = nullptr;
                    if (auto id = roomNumber(value); !id.isEmpty())
                        opened = window->openRoom(id);
                    else if (QFileInfo(value).isFile() && QStringList{"flv", "mkv", "mp4", "ts"}.contains(
                                                              QFileInfo(value).suffix().toLower()))
                        opened = window->openRoom("回放", QFileInfo(value).absoluteFilePath());
                    if (opened)
                        window = opened->shell;
                    if (window->isMinimized())
                        window->showNormal();
                    window->raise();
                    window->activateWindow();
                    socket->disconnectFromServer();
                };
                QObject::connect(socket, &QLocalSocket::readyRead, socket, receive);
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                receive();
            }
        });
        auto verify = [&] {
            if (api.uid.isEmpty())
                return;
            auto prior = api.uid;
            api.get(&shell, "https://api.bilibili.com/x/web-interface/nav", {}, [&, prior](auto j, auto) {
                if (api.uid != prior)
                    return;
                if (j["code"].toInt() == -101) {
                    api.cookie.clear();
                    api.uid.clear();
                    api.uname.clear();
                    shell.accountsChanged();
                    for (auto w : shell.session->windows)
                        w->accountBtn->setText("登录已过期");
                }
            });
        };
        QTimer verifyTimer;
        QObject::connect(&verifyTimer, &QTimer::timeout, &shell, verify);
        verifyTimer.start(6 * 3600000);
        verify();
        if (app.arguments().size() > 1) {
            auto input = app.arguments()[1];
            if (!roomNumber(input).isEmpty())
                shell.openRoom(roomNumber(input));
            else if (QFileInfo::exists(input))
                shell.openRoom("回放", QFileInfo(input).absoluteFilePath());
        }
        if (crashed) {
            auto bar = new QStatusBar(&shell);
            shell.setStatusBar(bar);
            bar->showMessage(QString("上次意外退出，已修复 %1 个录制文件").arg(repaired));
            auto restore = button(QString("恢复上次标签（%1）").arg(recovery["tabs"].toArray().size()));
            bar->addPermanentWidget(restore);
            QObject::connect(restore, &QPushButton::clicked, &shell, [&shell, bar, recovery] {
                shell.restore(recovery);
                bar->hide();
            });
            auto ignore = button("忽略");
            bar->addPermanentWidget(ignore);
            QObject::connect(ignore, &QPushButton::clicked, bar, &QWidget::hide);
        }
        if (crashed && store.settings["resumeRecord"].toBool())
            shell.restore(recovery, true);
        int result = app.exec();
        store.disk.drain();
        QFile::remove(dirty);
        return result;
    } catch (const std::exception &) {
        QMessageBox::critical(nullptr, "启动失败",
                              "无法打开数据目录或 SQLite 数据库，请检查目录权限和运行库。");
        return 1;
    }
}
