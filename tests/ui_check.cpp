#include "../src/ui.h"
#include <cstdio>
#include "qt_wait.h"
#include <private/qhighdpiscaling_p.h>
#include <qpa/qwindowsysteminterface.h>

namespace {
// Resolve metadata locally so visual checks do not require a signed-in session or a live broadcast.
class PreviewApi final : public Api {
  public:
    QString title = "周末的放送室 · 点歌和闲聊";
    int wornId = 78;
    QHash<QString, int> userInfoRequests;
    bool delayNextInfo = false;
    std::function<void()> delayedInfo;
    PreviewApi() {
        device = "fixture";
        mixin = "fixture";
    }
    void get(QObject *owner, QString path, QUrlQuery params, Reply done) override {
        QJsonObject data;
        if (path.endsWith("/get_info")) {
            data = {{"room_id", params.queryItemValue("room_id").toInt()}, {"live_status", 0},
                    {"title", title}};
        } else if (path.endsWith("/get_anchor_in_room")) {
            data["info"] = QJsonObject{{"uname", "薄荷电台"}};
        } else if (path.endsWith("/getInfoByUser")) {
            const auto room = params.queryItemValue("room_id");
            ++userInfoRequests[room];
            const int shown = room == "1003" ? 77 : wornId;
            QJsonValue medal;
            if (shown == 77)
                medal = QJsonObject{{"medal_id", 77}, {"medal_name", "叶绿素"}, {"medal_level", 35}};
            else if (shown == 78)
                medal = QJsonObject{{"medal_name", "放送部"}, {"medal_level", 16}};
            data["medal"] = QJsonObject{{"curr_weared", medal}};
            if (std::exchange(delayNextInfo, false)) {
                delayedInfo = [done, data] { done({{"data", data}}, {}); };
                return;
            }
        } else if (path.endsWith("/fansMedal/panel")) {
            const QJsonObject first{{"medal_id", 77}, {"medal_name", "叶绿素"}, {"level", 35},
                                    {"wearing_status", int(wornId == 77)}};
            const QJsonObject other{{"medal_id", 78}, {"medal_name", "放送部"}, {"level", 16},
                                    {"wearing_status", int(wornId == 78)}};
            data["page_info"] = QJsonObject{{"total_page", 2}};
            if (params.queryItemValue("page") == "1")
                data["special_list"] = QJsonArray{
                    QJsonObject{{"medal", first}, {"anchor_info", QJsonObject{{"nick_name", "小松绿"}}}}};
            else
                data["list"] = QJsonArray{
                    QJsonObject{{"medal", other}, {"anchor_info", QJsonObject{{"nick_name", "薄荷电台"}}}}};
        } else {
            return;
        }
        QTimer::singleShot(0, owner, [done, data] { done({{"data", data}}, {}); });
    }
    void post(QObject *owner, QString path, QUrlQuery params, Reply done, QDeadlineTimer, std::stop_token) override {
        const bool wear = path.endsWith("/fansMedal/wear") && params.queryItemValue("medal_id") == "77";
        const bool unset = path.endsWith("/fansMedal/take_off") && !params.hasQueryItem("medal_id");
        if (wear || unset)
            wornId = wear ? 77 : 0;
        QTimer::singleShot(0, owner, [=] { done({}, wear || unset ? QString() : QStringLiteral("unexpected request")); });
    }
};

void settle(int ms = 70) {
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// Go through Qt's platform mouse routing. Sending a QMouseEvent directly to the window
// skips forwarding to an active popup and cannot detect a replayed button press.
bool checkPopupToggles(QPushButton *medal, QPushButton *smile) {
    auto *shell = medal->window();
    ulong timestamp = 1000;
    auto click = [&](QPushButton *button, bool rapid = false) {
        timestamp += rapid ? 50 : QApplication::doubleClickInterval();
        const auto global = button->mapToGlobal(button->rect().center());
        for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            // Exercise both delivery via the main window and mouse capture by the popup.
            auto *popup = QApplication::activePopupWidget();
            auto *window = rapid && popup ? popup->windowHandle() : shell->windowHandle();
            const auto local = window->mapFromGlobal(global);
            const auto buttons = type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton;
            QWindowSystemInterface::handleMouseEvent<QWindowSystemInterface::SynchronousDelivery>(
                window, timestamp++, QHighDpi::toNativeLocalPosition(local, window),
                QHighDpi::toNativeGlobalPosition(global, window), buttons, Qt::LeftButton, type);
            QCoreApplication::processEvents();
        }
    };
    for (auto button : {medal, smile}) {
        for (bool rapid : {false, true}) {
            click(button);
            if (!QApplication::activePopupWidget() || !button->isChecked()) {
                qWarning() << "Popup did not open" << button->objectName();
                return false;
            }
            click(button, rapid);
            settle(30);
            if (QApplication::activePopupWidget() || button->isChecked() || shell->focusWidget() == button) {
                qWarning() << "Second click reopened the popup or kept focus" << button->objectName();
                return false;
            }
        }
    }
    // A press on the other opener must still reach that button.
    click(medal);
    click(smile);
    if (!smile->isChecked() || medal->isChecked()) {
        qWarning() << "Could not switch from medals to emotes";
        return false;
    }
    click(smile);
    return !QApplication::activePopupWidget() && !smile->isChecked();
}
}

int checkUi(Store &store, const QString &sample) {
    PreviewApi api;
    store.settings["anonymousEntry"] = false;
    Shell shell(store, api);
    const auto available = shell.screen()->availableGeometry().size() - QSize(24, 24);
    const auto desktop = QSize(1220, 750).boundedTo(available);
    const QSize compact(640, 336);
    bool ok = true;
    auto capture = [&](QWidget *widget, const QString &name) {
        if (!widget || !widget->isVisible() || !widget->grab().save(store.root + "/" + name + ".png")) {
            qWarning() << "Failed to capture" << name;
            ok = false;
        }
    };
    auto window = [&](const QString &name, QSize size) {
        shell.resize(size);
        settle();
        if (shell.size() != size) {
            std::fprintf(stderr, "%s expected %dx%d, got %dx%d, minimum %dx%d\n", qPrintable(name),
                         size.width(), size.height(), shell.width(), shell.height(), shell.minimumWidth(), shell.minimumHeight());
            ok = false;
        }
        capture(&shell, name);
    };
    if (shell.size().width() > available.width() || shell.size().height() > available.height()) {
        qWarning() << "Initial window" << shell.size() << "exceeds desktop bounds" << available;
        return 5;
    }
    shell.show();
    auto roomQuery = shell.home->findChild<QLineEdit *>("roomQuery");
    auto submit = shell.home->findChild<QPushButton *>("roomSearch");
    auto pages = shell.home->findChild<QTabWidget *>("homeTabs");
    if (!roomQuery || !submit || !pages || pages->count() != 2 || !shell.home->findChildren<QPushButton *>("card").isEmpty())
        return 5;
    window("home", desktop);
    auto mode = shell.findChild<QPushButton *>("themeToggle");
    auto showsMode = [](QPushButton *toggle, bool dark) {
        const auto title = dark ? QStringLiteral("切换到浅色模式") : QStringLiteral("切换到深色模式");
        return toggle && toggle->isVisible() && !toggle->icon().isNull() &&
               toggle->accessibleName() == title && toggle->toolTip() == title &&
               (qApp->palette().window().color().lightness() < 128) == dark;
    };
    auto checkMode = [&](QPushButton *toggle, bool dark) {
        QFile config(store.root + "/config.toml");
        return showsMode(toggle, dark) && store.settings["darkMode"].toBool() == dark &&
               config.open(QIODevice::ReadOnly) &&
               config.readAll().contains(dark ? "darkMode = true" : "darkMode = false");
    };
    if (!showsMode(mode, false))
        return 5;
    mode->click();
    window("home-dark", desktop);
    if (!checkMode(mode, true))
        return 5;
    mode->click();
    if (!checkMode(mode, false))
        return 5;
    auto menu = shell.findChild<QPushButton *>("roomMenuButton");
    QPointer<QWidget> homeClose = shell.tabs->tabButton(0, QTabBar::RightSide);
    auto checkNav = [&] {
        return menu && menu->isVisible() && !menu->icon().isNull() &&
               shell.tabs->isVisible() && shell.tabs->count() == 1 && shell.tabs->tabText(0) == "新页面" &&
               homeClose && homeClose->isVisible() && shell.tabs->childAt(homeClose->geometry().center()) == homeClose &&
               shell.stack->currentWidget() == shell.home && !menu->geometry().intersects(shell.tabs->geometry());
    };
    if (!checkNav())
        return 5;
    window("home-small", compact);
    if (!checkNav())
        return 5;
    window("home-wide", QSize(1600, 900).boundedTo(available));
    window("home-mid", QSize(900, 540).boundedTo(available));
    shell.resize(desktop);
    pages->setCurrentIndex(1);
    window("history", desktop);
    pages->setCurrentIndex(0);
    auto dialog = [&](const QString &name, void (*show)(Shell *)) {
        QTimer::singleShot(120, &shell, [&] {
            auto d = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            capture(d, name);
            if (auto nav = d ? d->findChild<QListWidget *>("settingsNav") : nullptr) {
                for (int i = 1; i < nav->count(); ++i) {
                    nav->setCurrentRow(i);
                    QApplication::processEvents();
                    capture(d, name + "-" + QString::number(i));
                }
            }
            if (d)
                d->reject();
        });
        show(&shell);
    };
    dialog("settings", showSettings);
    dialog("account", showAuth);
    mode->click();
    dialog("settings-dark", showSettings);
    dialog("account-dark", showAuth);
    shell.library();
    settle();
    auto library = shell.findChild<QDialog *>();
    capture(library, "library-dark");
    mode->click();
    settle();
    capture(library, "library");
    if (library)
        library->close();
    if (!store.exec("INSERT INTO rooms(id,uname,visited) VALUES('1001','薄荷电台',1)"))
        return 5;
    menu->click();
    if (!QApplication::activePopupWidget())
        return 5;
    menu->click();
    if (QApplication::activePopupWidget())
        return 5;
    menu->click();
    auto popup = QApplication::activePopupWidget();
    auto list = popup ? popup->findChild<QListWidget *>() : nullptr;
    if (!list || popup->objectName() != "roomMenu" ||
        !menu->screen()->availableGeometry().contains(popup->geometry()))
        return 5;
    auto matches = list->findItems("薄荷电台", Qt::MatchExactly);
    if (matches.size() != 1)
        return 5;
    const auto pos = list->visualItemRect(matches.first()).center();
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        QMouseEvent click(type, pos, list->viewport()->mapToGlobal(pos), Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
        QApplication::sendEvent(list->viewport(), &click);
    }
    auto room = shell.active();
    if (!room || room->id != "1001" || shell.tabs->count() != 1 || QApplication::activePopupWidget() ||
        !waitFor([&] { return room->name == "薄荷电台"; }))
        return 5;
    auto model = qobject_cast<ChatModel *>(room->model);
    if (!model)
        return 5;
    model->add({QJsonObject{{"name", "晴天"}, {"text", "晚上好！"}, {"type", "normal"}},
                QJsonObject{{"name", "橘子汽水"}, {"guard", 3}, {"medal", "放送部"}, {"level", 16},
                            {"text", "今天的歌单有新曲吗？"}, {"type", "normal"}},
                QJsonObject{{"name", "晴天"}, {"text", "等开播，先去泡一杯茶。"}, {"type", "normal"}},
                QJsonObject{{"name", "黑胶唱片"}, {"price", 100}, {"duration", 120}, {"text", "点一首适合周末的歌！"}, {"type", "sc"}},
                QJsonObject{{"name", "Lily"}, {"guard", 2}, {"text", "好久不见，大家晚上好"}, {"type", "normal"}}});
    settle(250);
    window("room", desktop);
    auto player = room->player;
    mode->click();
    auto medal = room->findChild<QPushButton *>("fanMedal");
    if (!medal || !medal->isHidden())
        return 5;
    api.cookie = "SESSDATA=fixture; bili_jct=fixture";
    room->refreshUserInfo();
    if (!waitFor([&] { return medal->isVisible() && medal->text() == "16 放送部"; }))
        return 5;
    medal->setFocus(Qt::TabFocusReason);
    medal->click();
    if (!QApplication::activePopupWidget() || !medal->isChecked())
        return 5;
    medal->click();
    if (QApplication::activePopupWidget() || medal->isChecked() || shell.focusWidget() == medal)
        return 5;
    settle();
    auto chooseMedal = [&](QPushButton *anchor, QString current, QString title, Room *closeOnClick = nullptr) {
        anchor->click();
        auto card = QApplication::activePopupWidget();
        if (!card || QApplication::activeModalWidget() || !anchor->isChecked())
            return false;
        settle();
        if (!anchor->screen()->availableGeometry().contains(card->geometry()))
            return false;
        capture(card, current.isEmpty() ? "medals-none" : title == "不佩戴" ? "medals-dark-small" : "medals-dark");
        auto scroll = card->findChild<QScrollArea *>();
        auto grid = scroll && scroll->widget() ? qobject_cast<QGridLayout *>(scroll->widget()->layout()) : nullptr;
        auto cell = grid ? grid->itemAtPosition(0, 0) : nullptr;
        auto first = cell ? qobject_cast<QPushButton *>(cell->widget()) : nullptr;
        if (!first || grid->count() != 2 || (!current.isEmpty() && (!first->isChecked() || first->text() != current)))
            return false;
        QPushButton *choice = nullptr;
        for (auto b : card->findChildren<QPushButton *>()) {
            if (b->isChecked() && b->text() != current)
                return false;
            if (b->text() == title)
                choice = b;
        }
        if (!choice || !choice->isVisible())
            return false;
        choice->click();
        if (closeOnClick) {
            shell.closeRoom(closeOnClick);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
            return true;
        }
        return waitFor([&] { return !card->isVisible(); }) && !anchor->isChecked() && shell.focusWidget() != anchor;
    };
    // A restricted room displays its own medal, but the panel still selects the account's medal.
    auto restricted = shell.openRoom("1003");
    auto fixedMedal = restricted->findChild<QPushButton *>("fanMedal");
    const QHash<QString, int> bothRooms{{"1001", 1}, {"1003", 1}};
    if (!fixedMedal || !waitFor([&] { return fixedMedal->text() == "35 叶绿素"; }) ||
        medal->text() != "16 放送部" || api.userInfoRequests != bothRooms) {
        qWarning() << "Unexpected room medals or requests" << medal->text() << api.userInfoRequests;
        return 5;
    }
    api.delayNextInfo = true;
    room->refreshUserInfo();
    api.userInfoRequests.clear();
    if (!api.delayedInfo || !chooseMedal(fixedMedal, "放送部 16\n薄荷电台", "叶绿素 35\n小松绿") ||
        api.userInfoRequests != bothRooms || !waitFor([&] { return medal->text() == "35 叶绿素"; }))
        return 5;
    api.delayedInfo();
    if (medal->text() != "35 叶绿素")
        return 5;
    shell.activate(room);
    auto automatic = room->findChild<QPushButton *>("autoDanmaku");
    auto entry = room->findChild<QLineEdit *>("chatEntry");
    auto send = room->findChild<QPushButton *>("send");
    auto smile = room->findChild<QPushButton *>("emotes");
    if (!automatic || !entry || !send || !smile)
        return 5;
    settle();
    if (!checkPopupToggles(medal, smile))
        return 5;
    automatic->click();
    auto editor = room->findChild<QDialog *>("autoDanmakuDialog");
    if (!editor)
        return 5;
    capture(editor, "auto-danmaku-dark");
    editor->close();
    entry->setText("晚上好！");
    window("room-dark", desktop);
    if (!checkMode(mode, true) || room->player != player || room->model != model || model->rowCount() != 5)
        return 5;
    window("room-dark-small", compact);
    entry->clear();
    api.userInfoRequests.clear();
    if (!chooseMedal(medal, "叶绿素 35\n小松绿", "不佩戴") || api.userInfoRequests != bothRooms)
        return 5;
    if (!waitFor([&] { return medal->text() == "粉丝牌"; }) || fixedMedal->text() != "35 叶绿素")
        return 5;
    // The account has no medal selected. Close the initiating tab before the next wear reply arrives.
    shell.activate(restricted);
    if (!chooseMedal(fixedMedal, {}, "叶绿素 35\n小松绿", restricted) ||
        !waitFor([&] { return medal->text() == "35 叶绿素"; })) {
        qWarning() << "Remaining room missed the medal change after tab close";
        return 5;
    }
    api.cookie.clear();
    room->syncAccount();
    mode->click();
    window("room-small", compact);
    auto closeTab = shell.tabs->tabButton(0, QTabBar::RightSide);
    if (!shell.rect().contains(QRect(mode->mapTo(&shell, QPoint()), mode->size())) ||
        !closeTab || closeTab != homeClose || shell.tabs->childAt(closeTab->geometry().center()) != closeTab)
        return 5;
    auto chat = room->findChild<ChatListView *>("chatList");
    if (!chat || !waitFor([&] {
            auto bar = chat->verticalScrollBar();
            return bar->maximum() > 0 && bar->value() == bar->maximum() &&
                   chat->indexWidget(model->index(model->rowCount() - 1));
        })) {
        qWarning() << "Chat lost the latest message after shrinking the window";
        return 5;
    }
    room->setMuted(true);
    auto sound = room->findChild<QPushButton *>("sound");
    if (!sound || sound->icon().isNull() || sound->accessibleName() != "取消静音")
        return 5;
    sound->click();
    room->openChatSearch();
    auto panel = room->findChild<ChatSearchPanel *>();
    auto query = panel ? panel->findChild<QLineEdit *>() : nullptr;
    auto results = panel ? panel->findChild<QListWidget *>() : nullptr;
    if (!query || !results)
        return 5;
    query->setText("歌");
    if (!waitFor([&] { return results->count() == 2; }))
        return 5;
    window("chat-search", QSize(960, 540).boundedTo(available));
    mode->click();
    window("chat-search-dark", shell.size());
    if (!results->isVisible() || results->count() != 2 || query->text() != "歌")
        return 5;
    room->closeChatSearch();
    shell.detach(room);
    settle();
    auto otherMode = room->shell->findChild<QPushButton *>("themeToggle");
    if (room->shell == &shell || !checkMode(otherMode, true))
        return 5;
    otherMode->click();
    settle();
    if (!checkMode(mode, false) || !checkMode(otherMode, false))
        return 5;
    shell.merge(room);
    shell.resize(compact);
    settle();
    for (const auto &name : {"quality", "record", "favorite", "fullscreen", "toggleChat", "chatSearch", "emotes"}) {
        auto b = room->findChild<QPushButton *>(name);
        if (!b || b->icon().isNull() || !b->isVisible() || b->width() < 26 ||
            !room->rect().contains(QRect(b->mapTo(room, QPoint()), b->size()))) {
            qWarning() << "Missing or clipped control" << name;
            ok = false;
        }
    }
    room->toggleChat();
    window("video-small", compact);
    room->toggleChat();
    // The home tab left by detach is now before the merged room. Navigate from a search card there.
    shell.tabs->setCurrentIndex(0);
    auto search = shell.home ? shell.home->findChild<QLineEdit *>("roomQuery") : nullptr;
    if (!search)
        return 5;
    search->setText("1002");
    emit search->returnPressed();
    auto card = [&] { return shell.home->findChild<QPushButton *>("card"); };
    if (!waitFor(card))
        return 5;
    QPointer<QPushButton> secondClose = qobject_cast<QPushButton *>(shell.tabs->tabButton(0, QTabBar::RightSide));
    card()->click();
    auto second = shell.active();
    if (!second || second->id != "1002" || shell.tabs->count() != 2 || shell.tabs->currentIndex() != 0 ||
        shell.tabs->page(1) != room || !room->background || !secondClose ||
        shell.tabs->tabButton(0, QTabBar::RightSide) != secondClose)
        return 5;
    // Background title changes must not displace the most recently viewed tab.
    auto mostRecent = [&] {
        return store.rows("SELECT id FROM rooms WHERE visited>0 ORDER BY visited DESC,id LIMIT 1")
            .value(0).toMap().value("id").toString();
    };
    if (!waitFor([&] { return !second->name.isEmpty(); }) || mostRecent() != "1002")
        return 5;
    api.title = "新标题";
    room->refresh();
    if (!waitFor([&] { return room->title == api.title; }) || mostRecent() != "1002")
        return 5;
    shell.activate(room);
    if (mostRecent() != "1001" || !secondClose)
        return 5;
    secondClose->click();
    if (shell.active() != room || shell.tabs->count() != 1 || shell.rooms.size() != 1)
        return 5;
    // Changing accounts with a page in flight must dismiss the card and retire its replies.
    api.cookie = "SESSDATA=fixture; bili_jct=fixture";
    room->syncAccount();
    medal->click();
    if (!medal->isChecked() || !QApplication::activePopupWidget())
        return 5;
    api.cookie.clear();
    shell.accountsChanged();
    settle();
    if (medal->isVisible() || medal->isChecked() || medal->text() != "粉丝牌" || QApplication::activePopupWidget())
        return 5;
    if (!sample.isEmpty()) {
        auto replay = shell.openRoom("回放", sample);
        if (!replay || !waitFor([&] { return replay->player->submittedVideoFrames() >= 3; }, 5000))
            return 5;
        replay->player->property("pause", "yes");
        replay->seek(qint64(replay->player->number("duration") * 430));
        settle(700);
        window("replay", desktop);
        mode->click();
        window("replay-dark", desktop);
        if (!replay->player->paused())
            return 5;
        mode->click();
        window("replay-small", compact);
    }
    shell.close();
    qInfo() << "UI snapshots:" << store.root;
    return ok ? 0 : 5;
}
