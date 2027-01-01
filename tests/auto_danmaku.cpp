#include "../src/auto_danmaku.h"
#include "../src/story_import.h"
#include "../src/ui.h"
#include "../src/theme.h"
#include "qt_wait.h"
#include <QtCore/private/qzipwriter_p.h>
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

QString writeStory(const QString &path, const QByteArray &data) {
    QFile file(path);
    check(file.open(QIODevice::WriteOnly) && file.write(data) == data.size(), "write story fixture");
    return path;
}

void checkStoryFiles(const QString &dir) {
    QString error;
    auto read = [&](QString name, QByteArray data) {
        return readStoryFile(writeStory(dir + "/" + name, data), error);
    };
    check(read("中文.TXT", QByteArray::fromHex("efbbbf") + "甲😀\r\n\r\n乙\r丙") == "甲😀\n\n乙\n丙" &&
          error.isEmpty(), "UTF-8 BOM, emoji and original line breaks");
    check(read("old.txt", QByteArray::fromHex("d6d0cec4")) == "中文", "GBK text");
    check(read("unicode.txt", QByteArray::fromHex("fffe2d4e8765")) == "中文", "UTF-16 BOM");
    check(read("story.MARKDOWN", "# 第一章\r\n\r\n**你好**\r\n[再见](https://example.org)") ==
          "第一章\n你好\n再见", "Markdown text without syntax, keeping soft line breaks");
    check(read("blank.txt", "\r\n \t").isEmpty() && !error.isEmpty(), "empty text");
    check(read("binary.txt", QByteArray("a\0b", 3)).isEmpty() && !error.isEmpty(), "binary text");
    check(read("bad.txt", QByteArray::fromHex("efbbbfef")).isEmpty() && !error.isEmpty(), "truncated UTF-8");
    check(read("large.txt", QByteArray(4 * 1024 * 1024 + 1, 'x')).isEmpty() && !error.isEmpty(), "text size limit");
    check(read("bad.docx", "invalid").isEmpty() && !error.isEmpty(), "invalid DOCX");
    check(read("wrong.pdf", "text").isEmpty() && !error.isEmpty(), "unsupported file");
    check(readStoryFile(dir + "/missing.md", error).isEmpty() && !error.isEmpty(), "missing file");
    const auto docx = dir + "/story.docx";
    QZipWriter zip(docx);
    zip.addFile("word/header1.xml", QByteArray("ignored"));
    zip.addFile("word/document.xml", QByteArray(
        R"(<w:document xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main"><w:body>)"
        "<w:p><w:r><w:t>甲</w:t></w:r><w:r><w:t>乙</w:t></w:r></w:p>"
        "<w:p><w:r><w:t>丙</w:t><w:br/><w:t>丁&amp;戊</w:t></w:r></w:p></w:body></w:document>"));
    zip.close();
    check(readStoryFile(docx, error) == "甲乙\n丙\n丁&戊" && error.isEmpty(), "DOCX runs, paragraphs and breaks");
    std::puts("PASS story file formats / encodings / invalid files");
}

void checkSplit() {
    DanmakuItem item;
    QString error;
    check(danmakuLength(u" ~") == 2 && danmakuLength(u"\u001f\u007f") == 4, "printable ASCII range");
    check(danmakuLength(u"A 中!１，") == 9 && danmakuLength(u"[dog]") == 5, "mixed ASCII and wide text");
    check(danmakuLength(u"😀") == 4 && danmakuLength(u"👩‍🎤") == 10 &&
          danmakuLength(u"e\u0301") == 3 && danmakuLength(u"é") == 2, "UTF-16 weights without normalization");
    item.chars = 8;
    item.body = " 甲😀乙 ";
    check(item.messages(error) == QStringList{"甲😀乙"}, "validate the trimmed message that will be sent");
    item.body = "甲\n乙";
    check(item.messages(error).isEmpty() && !error.isEmpty(), "repeat rejects embedded line breaks");
    item.mode = DanmakuItem::Lines;
    item.chars = 6;
    item.body = " 甲 \r\n\n😀乙\r 丙\n";
    check(item.messages(error) == QStringList{"甲", "😀乙", "丙"}, "normalize CRLF and skip empty lines");
    item.body += "丁戊己庚";
    check(item.messages(error).isEmpty() && error.contains("第 5 行"), "reject full article on one long line");
    item.mode = DanmakuItem::Split;
    item.chars = 8;
    item.body = "甲乙\r\n😀丙丁戊己庚";
    check(item.messages(error) == QStringList{"甲乙😀", "丙丁戊己", "庚"}, "split over paragraph boundaries");
    item.chars = 10;
    item.body = "甲乙👩‍🎤é丙";
    check(item.messages(error) == QStringList{"甲乙", "👩‍🎤", "é丙"}, "preserve joined emoji and accents");
    item.chars = 9;
    check(item.messages(error).isEmpty() && !error.isEmpty(), "reject a single oversized grapheme");
    item.body = " \t \n";
    check(item.messages(error).isEmpty() && !error.isEmpty(), "reject blank story");
    item.chars = 20;
    item.body = QString("一二三😀").repeated(25000);
    const auto messages = item.messages(error);
    check(messages.size() == 12500 && messages.join("") == item.body, "100k scalars split without loss");
}

struct Post {
    QPointer<QObject> owner;
    Reply callback;
    std::stop_token token;
    QString text;
    void finish(QString message = {}, int code = 0) const {
        if (owner)
            callback({{"code", code}, {"message", message}}, {});
    }
};
class OfflineApi final : public Api {
  public:
    OfflineApi() {
        device = "local";
        mixin = "local";
        cookie = "SESSDATA=mock; bili_jct=fake";
    }
    bool live = true;
    quint16 localPort = 0;
    QJsonValue limit = 30;
    QList<Post> posts;
    void get(QObject *owner, QString path, QUrlQuery, Reply cb) override {
        QJsonObject data;
        if (path.endsWith("/get_info"))
            data = {{"room_id", 900001}, {"live_status", int(live)}, {"live_time", 1234}};
        else if (path.endsWith("/getInfoByUser"))
            data = {{"property", QJsonObject{{"danmu", QJsonObject{{"length", limit}}}}}};
        // No host list, token, image or stream URL is supplied to any client.
        QTimer::singleShot(0, owner, [data, cb] { cb({{"code", 0}, {"data", data}}, {}); });
    }
    void post(QObject *owner, QString path, QUrlQuery q, Reply cb, QDeadlineTimer deadline,
              std::stop_token token) override {
        check(path.endsWith("/msg/send") && q.queryItemValue("roomid") == "900001" &&
              q.queryItemValue("csrf") == "fake" && !q.hasQueryItem("dm_type") &&
              !deadline.isForever() && deadline.remainingTime() <= 1000, "text send contract");
        check(!token.stop_requested(), "no POST with a cancelled token");
        if (localPort) {
            Api::post(owner, QString("http://127.0.0.1:%1/msg/send").arg(localPort), q, cb, deadline, token);
            return;
        }
        posts.append({owner, cb, token, q.queryItemValue("msg", QUrl::FullyDecoded)});
    }
    void expectQuiet(int ms = 1210) {
        const auto n = posts.size();
        check(!waitFor([&] { return posts.size() != n; }, ms), "unexpected extra POST after stop or error");
    }
};

void checkLoopback(OfflineApi &api, QPushButton *start, QPushButton *stop) {
    // Use the production request queue and callback path, with only the destination replaced.
    int received = 0;
    bool hold = true, disconnected = false;
    QTcpServer server;
    check(server.listen(QHostAddress::LocalHost), "listen on loopback");
    api.localPort = server.serverPort();
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        while (auto socket = server.nextPendingConnection()) {
            QObject::connect(socket, &QTcpSocket::readyRead, &server, [&, socket] {
                // csrf_token is the last field in the encoded form.
                if (!socket->peek(socket->bytesAvailable()).endsWith("csrf_token=fake"))
                    return;
                socket->readAll();
                ++received;
                if (hold) {
                    QObject::connect(socket, &QTcpSocket::disconnected, &server, [&] { disconnected = true; });
                    return;
                }
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: 10\r\nConnection: close\r\n\r\n{\"code\":0}");
                socket->disconnectFromHost();
            });
        }
    });

    // Delay dispatch deterministically. The queued POST must never reach the server.
    auto gate = std::make_shared<QSemaphore>();
    QMetaObject::invokeMethod(api.io.forHost("127.0.0.1"), [gate] { gate->tryAcquire(1, 2000); });
    start->click();
    check(stop->isEnabled(), "queued run started");
    stop->click();
    gate->release();
    check(waitFor([&] { return start->isEnabled(); }) && received == 0, "queued POST cancelled at source");

    start->click();
    check(waitFor([&] { return received == 1; }), "in-flight POST reached loopback");
    stop->click();
    check(waitFor([&] { return disconnected && start->isEnabled(); }, 850), "abort before normal timeout");
    hold = false;
    start->click();
    check(waitFor([&] { return received == 3; }, 2600), "two consecutive POSTs while enabled");
    stop->click();
    check(!waitFor([&] { return received != 3; }, 2200) && !stop->isEnabled(),
          "no POST reaches server for two intervals after stop");
    api.localPort = 0;
    std::puts("PASS UI to loopback / 0 delivered from queue / active POST aborted / 2 sent / 0 after stop");
}

template<class T> T *child(QWidget *parent, const char *name) {
    auto widget = parent->findChild<T *>(name);
    check(widget, name);
    return widget;
}
QPushButton *action(QWidget *parent, QString text) {
    for (auto b : parent->findChildren<QPushButton *>())
        if (b->text() == text)
            return b;
    throw std::runtime_error("missing action");
}
void confirm(QPushButton *button) {
    QTimer::singleShot(0, button, [] {
        auto box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (box)
            box->button(QMessageBox::Yes)->click();
    });
    button->click();
}

void chooseStory(QPushButton *button, const QString &path, bool discard = false) {
    QTimer poll;
    bool picked = false;
    QObject::connect(&poll, &QTimer::timeout, [&] {
        auto modal = QApplication::activeModalWidget();
        if (auto picker = qobject_cast<QFileDialog *>(modal)) {
            if (picked || path.isEmpty()) {
                picker->reject();
                return;
            }
            auto edit = picker->findChild<QLineEdit *>("fileNameEdit");
            if (!edit) {
                picker->reject();
                return;
            }
            picked = true;
            edit->setText(path);
            static_cast<QDialog *>(picker)->accept();
        } else if (auto question = qobject_cast<QMessageBox *>(modal)) {
            question->button(discard ? QMessageBox::Discard : QMessageBox::Cancel)->click();
        }
    });
    poll.start(25);
    button->click();
    check(path.isEmpty() || picked, "file picker opened");
}

void checkDialog(Store &store, const QString &screens) {
    OfflineApi api;
    store.settings["hotkey"] = false;
    store.settings["chat"] = true;
    Shell shell(store, api);
    shell.show();
    auto room = shell.openRoom("1");
    check(waitFor([&] { return room->online && room->id == "900001"; }), "mock room online");
    QApplication::processEvents();
    auto open = child<QPushButton>(room, "autoDanmaku");
    check(open->accessibleName() == "自动弹幕", "automatic sender has an accessible name");
    auto quickStop = child<QPushButton>(room, "autoDanmakuStop");
    auto manual = child<QLineEdit>(room, "chatEntry");
    auto manualSend = child<QPushButton>(room, "send");
    const auto thirty = QString(12, QChar(u'字')) + "a 😀";
    manual->setText(thirty);
    check(waitFor([&] { return manualSend->isEnabled(); }), "manual composer accepts exactly 30 units");
    manual->setText(thirty + "!");
    check(!manualSend->isEnabled(), "manual composer rejects 31 units");
    manual->setText(QString(15, QChar(u'字')));
    check(manualSend->isEnabled(), "room limit of 30 admits 15 Chinese characters");
    manual->setText(QString(16, QChar(u'字')));
    check(!manualSend->isEnabled(), "room limit of 30 rejects 16 Chinese characters");
    manual->setText("保留草稿");
    open->click();
    auto dialog = child<QDialog>(room, "autoDanmakuDialog");
    auto tabs = child<QTabBar>(dialog, "autoModes");
    auto list = child<QListWidget>(dialog, "autoLibrary");
    auto text = child<QLineEdit>(dialog, "repeatText");
    auto title = child<QLineEdit>(dialog, "storyTitle");
    auto importButton = child<QPushButton>(dialog, "storyImport");
    check(!importButton->isVisible(), "import is restricted to stories");
    auto body = child<QPlainTextEdit>(dialog, "storyBody");
    auto chars = child<QSpinBox>(dialog, "storyChars");
    auto split = child<QComboBox>(dialog, "storySplit");
    auto seconds = child<QSpinBox>(dialog, "autoSeconds");
    auto summary = child<QLabel>(dialog, "autoSummary");
    auto state = child<QLabel>(dialog, "autoState");
    auto save = action(dialog, "保存"), start = action(dialog, "开启"), stop = action(dialog, "停止");
    auto capture = [&](QWidget *widget, QString name) {
        if (!screens.isEmpty()) {
            QApplication::processEvents();
            check(widget->grab().save(screens + "/" + name + ".png"), "save screenshot");
        }
    };
    check(dialog->isVisible() && !start->isEnabled() && !stop->isEnabled() && api.posts.isEmpty(),
          "opening the library does not arm sending");
    text->setText(thirty);
    check(save->isEnabled() && summary->text().contains("30 / 30"), "repeat uses the same weighted limit");
    text->setText(thirty + "!");
    check(!save->isEnabled() && summary->text().contains("31"), "repeat rejects 31 units");
    text->setText("晚上好 😀");
    seconds->setValue(1);
    save->click();
    check(start->isEnabled() && list->count() == 1 && api.posts.isEmpty(), "save without posting");
    capture(dialog, "repeat");
    auto sidebar = room->findChild<RoomEmotes *>()->parentWidget();
    sidebar->setFixedWidth(190);
    start->click();
    start->click();
    check(api.posts.size() == 1 && api.posts.last().text == text->text() && stop->isEnabled() &&
          quickStop->isVisible() && !tabs->isEnabled(), "double start sends once");
    const auto inFlight = api.posts.last();
    QApplication::processEvents();
    for (auto b : {open, quickStop, child<QPushButton>(room, "send")}) {
        const QRect rect(b->mapTo(sidebar, QPoint()), b->size());
        check(b->isVisible() && b->width() >= 28 && sidebar->rect().contains(rect), "controls fit narrow sidebar");
    }
    capture(sidebar, "narrow");
    sidebar->setMinimumWidth(190);
    sidebar->setMaximumWidth(450);
    stop->click();
    stop->click();
    start->click();
    check(!stop->isEnabled() && !quickStop->isVisible() && inFlight.token.stop_requested() &&
          api.posts.size() == 1, "stop is immediate and idempotent during a POST");
    inFlight.finish();
    check(start->isEnabled() && !stop->isEnabled(), "no rearm on success after stop");
    api.expectQuiet();

    start->click();
    auto previous = api.posts.last();
    previous.finish();
    QElapsedTimer elapsed;
    elapsed.start();
    check(waitFor([&] { return api.posts.size() >= 3; }, 1700) && elapsed.elapsed() >= 930 &&
          api.posts.size() == 3 && api.posts.last().text == previous.text, "repeat once on interval");
    api.posts.last().finish();
    capture(&shell, "running");
    quickStop->click();
    check(!stop->isEnabled() && start->isEnabled(), "sidebar shutdown reflects in editor");
    api.expectQuiet(2150);

    start->click();
    api.posts.last().finish();
    QThread::msleep(1050); // Simulate a stalled event loop with a due timeout, then stop before dispatch.
    stop->click();
    api.expectQuiet(150);
    manualSend->click();
    check(!api.posts.last().token.stop_possible() && !start->isEnabled(), "manual post blocks auto start");
    api.posts.last().finish();
    manual->setText("保留草稿");

    const auto before = api.posts.size();
    for (int n = 0; n < 40; ++n) {
        start->click();
        check(api.posts.size() == before + n + 1, "one request per explicit enable");
        auto current = api.posts.last();
        previous.finish("禁言", -1);
        check(stop->isEnabled() && !start->isEnabled(), "stale completion cannot stop a new run");
        if (n % 2)
            current.finish();
        stop->click();
        current.finish();
        check(current.token.stop_requested() && !stop->isEnabled(), "rapid toggles release every run");
        previous = current;
    }
    api.expectQuiet();
    start->click();
    const auto hiddenPost = api.posts.last();
    dialog->close();
    check(!dialog->isVisible() && quickStop->isVisible() && !hiddenPost.token.stop_requested(),
          "closing the editor keeps the in-flight request and sidebar stop");
    const auto hiddenCount = api.posts.size();
    hiddenPost.finish();
    elapsed.restart();
    api.limit = "12";
    room->refreshUserInfo();
    api.expectQuiet(480);
    capture(sidebar, "countdown");
    check(waitFor([&] { return api.posts.size() > hiddenCount; }, 1200) && elapsed.elapsed() >= 930 &&
          api.posts.size() == hiddenCount + 1, "one POST after the interval with the editor closed");
    api.posts.last().finish();
    quickStop->click();
    check(!quickStop->isVisible() && !dialog->isVisible(), "sidebar stops without reopening");
    api.expectQuiet();
    open->click();
    check(text->text() == "晚上好 😀" && !stop->isEnabled() && summary->text().contains("11 / 12"),
          "numeric string limit updates while hidden without interrupting a valid repeat");
    start->click();
    api.posts.last().finish();
    dialog->close();
    api.expectQuiet(450);
    if (!screens.isEmpty()) {
        setDarkMode(true);
        capture(sidebar, "countdown-dark");
        setDarkMode(false);
    }
    const auto reopening = api.posts.size();
    open->click();
    check(stop->isEnabled() && !start->isEnabled() && !tabs->isEnabled() && state->text().contains("已发 1 条") &&
          api.posts.size() == reopening, "reopening preserves the running item without a duplicate POST");
    stop->click();
    check(!quickStop->isVisible() && start->isEnabled(), "reopened editor stops the active run");
    api.expectQuiet();

    start->click();
    api.posts.last().finish();
    dialog->close();
    const auto backgroundCount = api.posts.size();
    auto other = shell.openRoom(room->id, {}, true);
    check(!quickStop->isVisible() && waitFor([&] { return api.posts.size() > backgroundCount; }, 1700) &&
          api.posts.size() == backgroundCount + 1, "background tab sends independently of button paints");
    api.posts.last().finish();
    child<QPushButton>(other, "autoDanmaku")->click();
    check(dialog->isVisible() && stop->isEnabled() && !other->findChild<QDialog *>("autoDanmakuDialog"),
          "another tab reveals the original sender instead of opening a second one");
    stop->click();
    dialog->close();
    shell.activate(room);
    shell.closeRoom(other);
    open->click();
    check(!quickStop->isVisible() && start->isEnabled(), "background sender stopped");

    start->click();
    api.posts.last().finish();
    api.expectQuiet(550);
    manualSend->click();
    const auto concurrent = api.posts.last();
    const auto duringManual = api.posts.size();
    check(!concurrent.token.stop_possible() && waitFor([&] { return state->text().contains("等待手动"); }, 800) &&
          api.posts.size() == duringManual, "lap waits for a pending manual send");
    concurrent.finish();
    check(api.posts.size() == duringManual + 1 && api.posts.last().text == text->text(),
          "completed lap sends exactly once when the composer is free");
    quickStop->click();
    api.posts.last().finish();
    manual->setText("保留草稿");
    start->click();
    auto timeout = api.posts.last();
    check(waitFor([&] { return !stop->isEnabled(); }, 1600) && state->text().contains("超时"), "timeout shuts down");
    start->click();
    timeout.finish();
    check(stop->isEnabled() && !start->isEnabled(), "late success cannot complete a newer POST");
    api.posts.last().finish("内容被屏蔽");
    check(!stop->isEnabled() && manual->text() == "保留草稿", "moderation failure stops, draft intact");
    api.expectQuiet();
    std::puts("PASS repeat / 40 rapid toggles / in-flight stop / timer stop / late replies");
    std::puts("PASS hidden sender / send interval / both stop controls / background tab / manual overlap");
    checkLoopback(api, start, stop);

    start->click();
    api.posts.last().finish();
    dialog->close();
    api.limit = 10;
    room->refreshUserInfo();
    check(waitFor([&] { return !quickStop->isVisible(); }), "lower limit stops an oversized hidden repeat");
    api.expectQuiet();
    open->click();
    check(!start->isEnabled(), "cannot start an oversized saved repeat");
    api.limit = QJsonValue::Undefined;
    room->refreshUserInfo();
    check(waitFor([&] { return summary->text().contains("11 / 20"); }), "missing length falls back to 20");
    api.limit = 12;
    room->refreshUserInfo();
    check(waitFor([&] { return summary->text().contains("11 / 12"); }) && start->isEnabled(),
          "repeat is revalidated after a limit update");

    const auto oldBody = QStringLiteral("甲乙丙丁戊己庚辛壬癸下一段");
    check(store.exec("INSERT INTO auto_danmaku(mode,title,body,chars,seconds,sent) VALUES(2,?,?,12,1,1)",
                     {"旧分段", oldBody}), "insert story using the old scalar counter");
    tabs->setCurrentIndex(1);
    check(chars->value() == 12 && chars->maximum() == 12 && body->toPlainText() == oldBody &&
          !start->isEnabled() && save->isEnabled() && summary->text().contains("重置") &&
          DanmakuItem::library(store, true).first().sent == 1, "review changed chunks before resetting a saved checkpoint");
    dialog->close();
    open->click();
    save->click();
    const auto resized = DanmakuItem::library(store, true).first();
    QString splitError;
    check(resized.sent == 0 && resized.chars == 12 && resized.mode == DanmakuItem::Split &&
          resized.body == oldBody && resized.messages(splitError).first() == "甲乙丙丁戊己",
          "resave old checkpoint at weighted boundaries without losing text");
    start->click();
    const auto lastChunk = api.posts.last();
    check(lastChunk.text == "甲乙丙丁戊己", "weighted story starts at the reviewed boundary");
    api.limit = 8;
    room->refreshUserInfo();
    check(waitFor([&] { return lastChunk.token.stop_requested(); }) && !quickStop->isVisible(),
          "a smaller room limit cancels a now-invalid split in flight");
    lastChunk.finish();
    check(summary->text().contains("重置") && DanmakuItem::library(store, true).first().sent == 1,
          "late confirmation records the original chunk and reviews the shorter preview");
    api.limit = 12;
    room->refreshUserInfo();
    check(waitFor([&] { return chars->value() == 12 && start->isEnabled(); }) &&
          summary->text().contains("已发 1 / 3"), "restoring the budget recovers the saved checkpoint");
    confirm(action(dialog, "删除"));

    check(store.exec("INSERT INTO auto_danmaku(mode,title,body,chars,seconds,sent) VALUES(1,?,?,3,1,1)",
                     {"旧按行文章", "甲乙\n丙丁"}), "insert older line-based story");
    dialog->close();
    open->click();
    check(!start->isEnabled() && summary->text().contains("第 1 行"), "old lines are validated at web weights");
    chars->setValue(4);
    check(save->isEnabled() && summary->text().contains("已发 1 / 2"), "unchanged lines retain progress");
    save->click();
    check(start->isEnabled() && DanmakuItem::library(store, true).first().sent == 1,
          "resaved line-based story resumes at the correct line");
    confirm(action(dialog, "删除"));
    check(!list->count() && chars->value() == 12 && chars->maximum() == 12, "new story uses room limit");
    api.limit = 40;
    room->refreshUserInfo();
    check(waitFor([&] { return chars->value() == 40 && chars->maximum() == 40; }),
          "a new story follows a late room limit even above 20");
    chars->setValue(8);
    api.limit = 12;
    room->refreshUserInfo();
    check(waitFor([&] { return chars->maximum() == 12; }) && chars->value() == 8,
          "refresh preserves a smaller chosen chunk length");
    std::puts("PASS weighted length / room limits / manual / repeat / story / old checkpoints");
    seconds->setValue(1);
    chars->setValue(4);
    body->setPlainText("一二\n\n三四五六七\n八九");
    check(!save->isEnabled() && summary->text().contains("第 3 行"), "editor identifies overlong original line");
    body->setPlainText("一二\n\n三四\n五六");
    check(!save->isEnabled(), "title required independently");
    title->setText("第一篇 · 不要发送");
    save->click();
    check(list->count() == 1 && list->item(0)->text() == title->text(), "library lists title only");
    capture(dialog, "story");
    start->click();
    check(api.posts.last().text == "一二" && importButton->isVisible() && !importButton->isEnabled(),
          "story starts with body and locks import");
    stop->click();
    check(!importButton->isEnabled(), "pending request still locks import");
    api.posts.last().finish();
    auto saved = [&] { return DanmakuItem::library(store, true).first(); };
    check(!stop->isEnabled() && saved().sent == 1, "success just after shutdown is saved once");
    api.expectQuiet();
    QTemporaryDir docs;
    check(docs.isValid() && importButton->isEnabled(), "import ready after reply");
    const auto count = api.posts.size();
    const auto md = writeStory(docs.filePath("山海.第一回.md"), "# 山海\n\n**开篇**\n下一行");
    const auto txt = writeStory(docs.filePath("长文.txt"), oldBody.toUtf8());
    chooseStory(importButton, md);
    capture(dialog, "import");
    if (!screens.isEmpty()) {
        setDarkMode(true);
        capture(dialog, "import-dark");
        capture(sidebar, "sidebar-dark");
        setDarkMode(false);
    }
    check(title->text() == "山海.第一回", "import uses filename without extension");
    check(body->toPlainText() == "山海\n开篇\n下一行", "Markdown import populates story editor");
    check(list->currentRow() == -1 && split->currentIndex() == 0 && !start->isEnabled() && save->isEnabled() &&
          saved().sent == 1, "import creates an unsaved story without replacing progress");
    body->appendPlainText("草稿");
    const auto draft = body->toPlainText();
    chooseStory(importButton, {});
    chooseStory(importButton, writeStory(docs.filePath("空白.txt"), "\n"));
    check(state->text().contains("导入失败") && body->toPlainText() == draft, "empty import preserves draft");
    chooseStory(importButton, txt);
    check(body->toPlainText() == draft && title->text() == "山海.第一回", "cancel discarding unsaved import");
    chooseStory(importButton, txt, true);
    check(title->text() == "长文" && split->currentIndex() == 1 && chars->value() == 12 &&
          save->isEnabled() && !start->isEnabled(), "long lines use room-sized chunks");
    save->click();
    check(list->count() == 2 && saved().sent == 0 && start->isEnabled() && api.posts.size() == count,
          "saving import does not send or inherit progress");
    confirm(action(dialog, "删除"));
    check(saved().sent == 1 && title->text() == "第一篇 · 不要发送", "import kept original story and progress");
    std::puts("PASS import / cancel / draft / auto split / save / progress isolation");
    title->setText("重命名");
    save->click();
    check(saved().sent == 1 && saved().title == title->text(), "renaming preserves progress");
    dialog->close();
    open->click();
    check(start->isEnabled() && state->text().contains("第 2 条"), "progress restored on reopen");
    start->click();
    check(api.posts.last().text == "三四", "resume at next line");
    api.posts.last().finish("网络失败", -1);
    check(!stop->isEnabled() && saved().sent == 1, "failed line is not skipped");
    start->click();
    check(api.posts.last().text == "三四", "retry failed line only by user action");
    api.posts.last().finish();
    const auto mid = api.posts.size();
    check(waitFor([&] { return api.posts.size() > mid; }, 1700) && api.posts.last().text == "五六",
          "last line in sequence");
    api.posts.last().finish();
    check(saved().sent == 3 && !stop->isEnabled() && !start->isEnabled(), "auto finish does not wrap");
    api.expectQuiet();
    auto adjust = action(dialog, "调整进度");
    QTimer::singleShot(0, adjust, [] {
        auto input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        if (input) {
            input->setIntValue(0);
            input->accept();
        }
    });
    adjust->click();
    check(start->isEnabled() && saved().sent == 0, "explicit reset");
    action(dialog, "新建")->click();
    title->setText("第二篇");
    split->setCurrentIndex(1);
    chars->setValue(8);
    seconds->setValue(1);
    body->setPlainText("甲乙\n😀丙丁戊己庚");
    save->click();
    check(list->count() == 2 && saved().mode == DanmakuItem::Split, "save second story with split settings");
    start->click();
    check(api.posts.last().text == "甲乙😀", "first automatic segment");
    api.posts.last().finish();
    capture(dialog, "split-running");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(dialog, &escape);
    check(!dialog->isVisible() && saved().sent == 1 && quickStop->isVisible(), "Esc keeps the story active");
    const auto splitCount = api.posts.size();
    check(waitFor([&] { return api.posts.size() > splitCount; }, 1700) && api.posts.last().text == "丙丁戊己",
          "split mode continues at the next chunk while hidden");
    auto late = api.posts.last();
    open->click();
    check(tabs->currentIndex() == 1 && body->isReadOnly() && stop->isEnabled() &&
          summary->text().contains("1 / 3") && api.posts.size() == splitCount + 1,
          "reopened story retains progress and in-flight request");
    dialog->close();
    check(!late.token.stop_requested(), "closing leaves pending request active");
    quickStop->click();
    check(late.token.stop_requested() && !quickStop->isVisible(), "sidebar cancels pending request while hidden");
    api.expectQuiet();
    late.finish();
    check(saved().sent == 1, "late reply after timeout cannot move progress");
    open->click();
    body->appendPlainText("新内容");
    save->click();
    check(saved().sent == 1, "editing the unsent tail preserves progress");
    body->setPlainText("替换开头" + body->toPlainText());
    check(summary->text().contains("重置"), "warn about changing progress");
    save->click();
    check(saved().sent == 0 && DanmakuItem::library(store, false).size() == 1, "body change resets only its own item");
    confirm(action(dialog, "删除"));
    check(list->count() == 1 && title->text() == "重命名", "deletion keeps other story");
    check(store.exec("CREATE TRIGGER reject_progress BEFORE UPDATE OF sent ON auto_danmaku "
                     "BEGIN SELECT RAISE(FAIL, 'test failure'); END"), "simulate storage failure");
    start->click();
    api.posts.last().finish();
    check(saved().sent == 0 && !stop->isEnabled() && state->text().contains("进度保存失败"),
          "failed progress write stops immediately");
    api.expectQuiet();
    check(store.exec("DROP TRIGGER reject_progress"), "restore progress writes");
    start->click();
    api.posts.last().finish();
    check(saved().sent == 1, "persistent story setup");
    std::puts("PASS story / limits / title exclusion / ordered resume / split / reset / Esc");

    shell.accountsChanged();
    check(!stop->isEnabled(), "account change cancels active timer");
    api.expectQuiet();
    start->click();
    auto stale = api.posts.last();
    api.cookie.clear();
    shell.accountsChanged();
    check(stale.token.stop_requested() && !start->isEnabled(), "sign-out cancels pending and disables start");
    stale.finish();
    check(saved().sent == 1, "old account cannot advance progress");
    api.cookie = "SESSDATA=mock; bili_jct=fake";
    shell.accountsChanged();
    start->click();
    api.posts.last().finish("禁言", -1);
    check(!start->isEnabled() && !stop->isEnabled(), "mute shuts down");
    shell.accountsChanged();
    start->click();
    api.posts.last().finish("发送太快", -1);
    check(!start->isEnabled() && !stop->isEnabled(), "cooldown shuts down");
    api.expectQuiet(3300);
    check(waitFor([&] { return start->isEnabled(); }), "cooldown expiry does not restart");
    start->click();
    auto offlinePost = api.posts.last();
    dialog->close();
    api.live = false;
    room->refresh();
    check(waitFor([&] { return !room->online; }) && !start->isEnabled() && !stop->isEnabled() &&
          offlinePost.token.stop_requested() && !quickStop->isVisible(), "broadcast end cancels hidden request");
    offlinePost.finish();
    open->click();
    api.live = true;
    room->refresh();
    check(waitFor([&] { return room->online; }) && !stop->isEnabled(), "new broadcast requires fresh enable");
    start->click();
    auto interrupted = api.posts.last();
    room->setSilentRecording(true);
    check(interrupted.token.stop_requested() && !interrupted.owner, "silent recording tears down sender");
    interrupted.finish();
    room->setSilentRecording(false);
    child<QPushButton>(room, "autoDanmaku")->click();
    dialog = child<QDialog>(room, "autoDanmakuDialog");
    child<QTabBar>(dialog, "autoModes")->setCurrentIndex(1);
    start = action(dialog, "开启");
    check(start->isEnabled() && !action(dialog, "停止")->isEnabled(), "recreating view never restarts automatically");
    start->click();
    auto closingPost = api.posts.last();
    check(closingPost.text == "三四", "new sender resumes the stored article");
    dialog->close();
    shell.closeRoom(room);
    check(closingPost.token.stop_requested(), "close tab cancels before deferred deletion");
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    closingPost.finish();
    api.expectQuiet();
    check(saved().sent == 1, "closing a room cannot advance pending line");
    std::puts("PASS session reset / sign-out / mute / cooldown / offline / tab close");
}
}

int main(int argc, char **argv) {
    WindowsApartment apartment;
    prepareWindowsUi();
    QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication app(argc, argv);
    theme(app);
    try {
        checkSplit();
        std::puts("PASS segmentation");
        QTemporaryDir directory;
        check(directory.isValid(), "isolated store");
        checkStoryFiles(directory.path());
        const auto screens = app.arguments().value(1);
        check(screens.isEmpty() || QDir().mkpath(screens), "screenshot directory");
        {
            Store store(directory.path());
            checkDialog(store, screens);
        }
        QSqlDatabase::removeDatabase(QSqlDatabase::defaultConnection);
        {
            Store reopened(directory.path());
            const auto stories = DanmakuItem::library(reopened, true);
            check(stories.size() == 1 && stories[0].sent == 1 && stories[0].title == "重命名" &&
                  DanmakuItem::library(reopened, false).size() == 1, "both libraries and progress survive DB reopen");
        }
        QSqlDatabase::removeDatabase(QSqlDatabase::defaultConnection);
        std::puts("PASS reopen database");
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
