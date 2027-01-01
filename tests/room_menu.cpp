#include "../src/room_menu.h"
#include "../src/store.h"
#include "../src/theme.h"
#include "qt_wait.h"
#include <stdexcept>

namespace {
void check(bool ok, const char *message) {
    if (!ok)
        throw std::runtime_error(message);
}

class OfflineApi final : public Api {
  public:
    QList<int> pages;
    void get(QObject *owner, QString path, QUrlQuery query, Reply cb) override {
        QJsonObject data;
        if (path.endsWith("/following")) {
            check(!cookie.isEmpty(), "signed-in session for follows");
            const auto page = query.queryItemValue("page").toInt();
            pages << page;
            QJsonArray rooms;
            for (int id = page == 1 ? 11 : 20; id <= (page == 1 ? 20 : 23); ++id)
                rooms.append(QJsonObject{{"roomid", id}, {"uname", QString("关注主播 %1").arg(id)},
                                         {"live_status", id % 2}});
            data = {{"list", rooms}, {"live_count", 1}, {"totalPage", 2}};
        } else {
            check(cookie.isEmpty(), "public session for room and portrait data");
            if (path.endsWith("/get_info"))
                data = {{"live_status", query.queryItemValue("room_id").toInt() % 2}};
            else if (path.endsWith("/get_anchor_in_room"))
                data = {{"info", QJsonObject{{"uname", "海风电台"}}}};
            else
                check(false, "unexpected API");
        }
        QTimer::singleShot(0, owner, [data, cb] { cb({{"data", data}}, {}); });
    }
};

void checkMenu(Store &store, const QString &screens) {
    OfflineApi account, guest;
    QPushButton anchor;
    anchor.setFixedSize(34, 34);
    anchor.move(anchor.screen()->availableGeometry().topLeft() + QPoint(55, 55));
    anchor.show();
    auto open = [&] {
        auto menu = new RoomMenu(store, account, guest, &anchor);
        menu->show();
        menu->setFocus(Qt::PopupFocusReason);
        return menu;
    };
    QPointer<RoomMenu> empty = open();
    auto list = empty->findChild<QListWidget *>();
    check(list && list->count() == 3 && list->item(2)->toolTip().contains("登录"), "empty signed-out sources");
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QApplication::sendEvent(list, &escape);
    check(waitFor([&] { return !empty; }), "Escape dismisses and releases popup");

    const QStringList names{"远山", "过期记录", "初夏的雨", "云朵收集站", "极光", "东方白", "午后茶馆", ""};
    for (int i = 1; i <= names.size(); ++i)
        check(store.exec("INSERT INTO rooms(id,uname,visited,favorite) VALUES(?,?,?,?)",
                         {i, names[i - 1], i == 8 ? 0 : i, i == 8 || i == 1}), "seed rooms");
    account.cookie = "mock";
    QPointer<RoomMenu> menu = open();
    list = menu->findChild<QListWidget *>();
    check(waitFor([&] { return list->count() == 20 && list->item(2)->text() == "海风电台" &&
                                list->item(1)->toolTip().contains("直播中"); }), "resolve missing name and live status");
    check(waitFor([&] { return list->verticalScrollBar()->maximum() > 0; }) && account.pages == QList<int>{1},
          "paginate on demand");
    check(list->item(0)->toolTip() == "收藏" && list->item(3)->toolTip() == "最近观看" &&
          list->item(9)->toolTip() == "关注", "ordered sections");
    for (int i = 0; i < 5; ++i)
        check(list->item(4 + i)->text() == names[6 - i], "five latest visits in descending order");
    for (int i : {0, 3, 9})
        check(!list->item(i)->flags().testFlag(Qt::ItemIsSelectable), "section markers cannot be selected");
    check(list->item(2)->toolTip().contains("未开播") && list->item(11)->toolTip().contains("未开播"),
          "offline favorites and follows included");
    const auto cursor = list->visualItemRect(list->item(0)).center();
    QHelpEvent hover(QEvent::ToolTip, cursor, list->viewport()->mapToGlobal(cursor));
    QApplication::sendEvent(list->viewport(), &hover);
    check(QToolTip::text() == "收藏", "hover on disabled marker");
    QToolTip::hideText();
    if (!screens.isEmpty()) {
        check(QDir().mkpath(screens), "screenshot directory");
        check(menu->grab().save(screens + "/room-menu-light.png"), "light menu");
        setDarkMode(true);
        check(menu->grab().save(screens + "/room-menu-dark.png"), "dark menu");
    }
    list->verticalScrollBar()->setValue(list->verticalScrollBar()->maximum());
    check(waitFor([&] { return list->count() == 23 && account.pages == QList<int>{1, 2}; }),
          "deduplicate across pages and continue past live_count");
    QString selected;
    QObject::connect(menu, &RoomMenu::roomChosen, &anchor, [&](QString id) { selected = id; });
    list->scrollToItem(list->item(11));
    auto viewport = list->viewport();
    const auto pos = list->visualItemRect(list->item(11)).center();
    for (auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
        const auto buttons = type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton;
        QMouseEvent click(type, pos, viewport->mapToGlobal(pos), Qt::LeftButton, buttons, Qt::NoModifier);
        QApplication::sendEvent(viewport, &click);
    }
    check(selected == "12" && waitFor([&] { return !menu; }), "choose offline room and release popup");
    menu = open();
    const QPoint outside(-10, -10);
    QMouseEvent click(QEvent::MouseButtonPress, outside, menu->mapToGlobal(outside), Qt::LeftButton,
                      Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(menu, &click);
    check(!menu->isVisible(), "outside click dismisses popup");
    const auto previous = menu;
    menu = open();
    check(waitFor([&] { return !previous; }) && menu->isVisible(), "rapid reopen");
    list = menu->findChild<QListWidget *>();
    list->setCurrentRow(2);
    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
    QApplication::sendEvent(list, &down);
    check(list->currentRow() == 4, "skip section heading during keyboard navigation");
    QObject::connect(menu, &RoomMenu::roomChosen, &anchor, [&](QString id) { selected = id; });
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(list, &enter);
    check(selected == "7" && waitFor([&] { return !menu; }), "keyboard selection");
}
}

int main(int argc, char **argv) {
    WindowsApartment apartment;
    prepareWindowsUi();
    QApplication app(argc, argv);
    theme(app);
    try {
        QTemporaryDir directory;
        check(directory.isValid(), "isolated store");
        {
            Store store(directory.path());
            checkMenu(store, app.arguments().value(1));
        }
        QSqlDatabase::removeDatabase(QSqlDatabase::defaultConnection);
        std::puts("PASS room menu sources, hover, live status, scrolling, selection and dismissal");
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL %s\n", e.what());
        return 1;
    }
}
