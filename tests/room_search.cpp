#include "../src/ui.h"
#include "qt_wait.h"

namespace {
QList<QPushButton *> cards(Shell &shell) {
    QList<QPushButton *> visible;
    for (auto card : shell.home->findChildren<QPushButton *>("card"))
        if (card->isVisibleTo(shell.home))
            visible.append(card);
    return visible;
}

bool hasLabel(Shell &shell, const QString &text) {
    for (auto label : shell.home->findChildren<QLabel *>())
        if (label->isVisibleTo(shell.home) && label->text() == text)
            return true;
    return false;
}

void submit(QLineEdit *edit, const QString &text) {
    edit->setText(text);
    emit edit->returnPressed();
}

class SearchFixture : public Api {
  public:
    int followRequests = 0;
    std::function<void()> deliverLate;

    SearchFixture() {
        cookie = "local-test";
        device = "fixture";
        mixin = "fixture";
    }

    void get(QObject *owner, QString path, QUrlQuery query, Reply reply) override {
        if (path.endsWith("/get_info")) {
            const auto id = query.queryItemValue("room_id");
            if (id == "1234") {
                const QJsonObject result{{"room_id", 1234}, {"title", "海边的直播间"}, {"live_status", 1}};
                reply({{"data", result}}, {});
            } else if (id == "6789") {
                deliverLate = [guard = QPointer<QObject>(owner), reply] {
                    if (guard)
                        reply({{"data", QJsonObject{{"room_id", 6789}}}}, {});
                };
            } else {
                reply({}, {});
            }
            return;
        }
        if (path.endsWith("/following")) {
            ++followRequests;
            QJsonObject followed{{"roomid", 99}, {"uname", "关注主播"}, {"live_status", 1}};
            reply({{"data", QJsonObject{{"list", QJsonArray{followed}}, {"live_count", 1}}}}, {});
            return;
        }
        const auto keyword = query.queryItemValue("keyword", QUrl::FullyDecoded);
        const auto type = query.queryItemValue("search_type");
        if (keyword == "迟到" && type == "live_user") {
            deliverLate = [guard = QPointer<QObject>(owner), reply] {
                if (guard)
                    reply({{"data", QJsonObject{{"result", QJsonArray{}}}}}, {});
            };
            return;
        }
        QJsonArray items;
        if (keyword == "十六") {
            if (type == "live_user") {
                items = {QJsonObject{{"roomid", 100}, {"uname", "我是十六"}},
                         QJsonObject{{"roomid", 101}, {"uname", "<em class=\"keyword\">十六</em>"}, {"live_status", 0}}};
            } else if (type == "bili_user") {
                items = {QJsonObject{{"room_id", "9876543210"}, {"uname", "十六号Test"}},
                         QJsonObject{{"room_id", 0}, {"mid", 888}, {"uname", "十六没有直播间"}}};
            } else {
                items = {QJsonObject{{"roomid", 101}, {"uname", "十六"}, {"title", "演唱会"}},
                         QJsonObject{{"roomid", 102}, {"uname", "隔壁主播"}, {"title", "十六首歌 &amp; 点歌"}},
                         QJsonObject{{"roomid", 103}, {"uname", "无关主播"}, {"title", "推荐内容"}},
                         QJsonObject{{"uname", "十六无房间号"}}};
            }
        }
        if (keyword == "接口异常") {
            reply({{"data", QJsonObject{{"v_voucher", "fixture"}}}}, {});
            return;
        }
        QJsonObject data{{"numResults", int(items.size())}};
        if (!items.isEmpty())
            data["result"] = type == "live_room" ? QJsonValue(QJsonObject{{type, items}}) : QJsonValue(items);
        reply({{"data", data}}, {});
    }
};
}

int checkRoomSearch(Store &store) {
    SearchFixture api;
    Shell shell(store, api);
    auto edit = shell.home->findChild<QLineEdit *>();
    auto followed = cards(shell).value(0);
    if (!edit || !followed || !followed->text().contains("关注主播"))
        return 5;
    shell.setRoomFavorite("1234", true, "海边的直播间", "海边");
    if (cards(shell).size() != 2 || !hasLabel(shell, "收藏") || !hasLabel(shell, "关注"))
        return 5;
    shell.setRoomFavorite("1234", false, {}, {});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (cards(shell) != QList<QPushButton *>{followed})
        return 5;
    auto search = shell.home->findChild<QPushButton *>("roomSearch");
    if (!search || search->accessibleName().isEmpty())
        return 5;
    edit->setText("1234");
    search->click();
    if (shell.active() || !shell.rooms.isEmpty() || cards(shell).size() != 1 ||
        !cards(shell).first()->text().startsWith("海边的直播间"))
        return 5;
    submit(edit, "https://live.bilibili.com/1234?from=search");
    if (!shell.rooms.isEmpty() || cards(shell).size() != 1 || !hasLabel(shell, "房间号匹配"))
        return 5;
    submit(edit, "2345");
    if (!shell.rooms.isEmpty() || !cards(shell).isEmpty() || !hasLabel(shell, "没有找到直播间"))
        return 5;
    submit(edit, "6789");
    edit->setText("十六");
    search->click();
    if (!api.deliverLate)
        return 5;
    api.deliverLate();
    const auto hits = cards(shell);
    QStringList roomIds;
    for (auto hit : hits)
        roomIds << hit->property("roomId").toString();
    if (roomIds != QStringList{"101", "9876543210", "100", "102"})
        return 5;
    if (!hits[0]->text().contains("演唱会") || !hits[0]->text().contains("十六") || hits[0]->text().contains("<em") ||
        !hits[1]->text().contains("十六号Test") || !hits[2]->text().contains("我是十六") ||
        !hits[3]->text().contains("十六首歌 & 点歌") || !hasLabel(shell, "直播间标题匹配") ||
        followed->isVisibleTo(shell.home))
        return 5;
    submit(edit, "没有这个名字");
    if (!hasLabel(shell, "没有找到直播间"))
        return 5;
    auto clear = edit->findChild<QToolButton *>();
    if (!clear)
        return 5;
    clear->click();
    if (hasLabel(shell, "没有找到直播间") || cards(shell) != QList<QPushButton *>{followed})
        return 5;
    submit(edit, "迟到");
    edit->setText("   ");
    if (!api.deliverLate)
        return 5;
    api.deliverLate();
    if (!followed->isVisibleTo(shell.home) || hasLabel(shell, "没有找到直播间") || hasLabel(shell, "正在搜索…"))
        return 5;
    submit(edit, "迟到");
    submit(edit, "十六");
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    api.deliverLate();
    if (cards(shell).size() != 4 || !hasLabel(shell, "主播昵称匹配"))
        return 5;
    submit(edit, "接口异常");
    if (!hasLabel(shell, "搜索暂不可用 · 接口未返回搜索列表"))
        return 5;
    edit->clear();
    if (api.followRequests != 1 || !followed->isVisibleTo(shell.home))
        return 5;
    submit(edit, "十六");
    auto tabs = shell.tabs;
    auto first = shell.home;
    auto plus = shell.findChild<QPushButton *>("newRoom");
    if (!plus || tabs->count() != 1 || tabs->tabText(0) != "新页面" || tabs->page(0) != first)
        return 5;
    plus->click();
    auto second = shell.home;
    if (!second || first == second || tabs->count() != 2 || tabs->currentIndex() != 1 ||
        tabs->tabText(1) != "新页面" || shell.stack->currentWidget() != second ||
        !second->findChild<QLineEdit *>("roomQuery")->text().isEmpty() || cards(shell).size() != 1)
        return 5;
    tabs->setCurrentIndex(0);
    if (shell.home != first || edit->text() != "十六" || cards(shell).size() != 4)
        return 5;
    auto close = qobject_cast<QPushButton *>(tabs->tabButton(1, QTabBar::RightSide));
    if (!close || !close->isVisible())
        return 5;
    close->click();
    if (tabs->count() != 1 || shell.home != first || shell.stack->count() != 1)
        return 5;
    api.cookie.clear();
    shell.accountsChanged();
    submit(edit, "没有这个名字");
    edit->clear();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (!cards(shell).isEmpty() || hasLabel(shell, "没有找到直播间"))
        return 5;
    qInfo("Room search ranking, deduplication, followed rooms, guest view and stale replies verified");
    return 0;
}

int checkLiveRoomSearch(Shell &shell, const QString &keyword, const QString &id) {
    if (id.isEmpty() || roomNumber(id) != id)
        return 5;
    auto selectMatch = [&](const QString &input) {
        auto edit = shell.home->findChild<QLineEdit *>();
        if (!edit)
            return false;
        const auto before = shell.rooms;
        submit(edit, input);
        QPointer<QPushButton> match;
        if (!waitFor([&] {
                for (auto card : cards(shell)) {
                    if (card->property("roomId") == id) {
                        match = card;
                        return true;
                    }
                }
                return false;
            }, 30000) || shell.active() || shell.rooms != before) {
            for (auto status : shell.home->findChildren<QLabel *>())
                if (status->isVisibleTo(shell.home))
                    qWarning().noquote() << status->text();
            return false;
        }
        if (before.isEmpty()) {
            // Let the grid reflow and the public thumbnails arrive before recording the result view.
            QEventLoop loop;
            QTimer::singleShot(900, &loop, &QEventLoop::quit);
            loop.exec();
            if (!match || !match->isVisible() || shell.active() || !shell.rooms.isEmpty() ||
                !shell.grab().save(shell.store.root + "/results.png"))
                return false;
        }
        match->click();
        return true;
    };
    if (!selectMatch(keyword))
        return 5;
    auto room = shell.active();
    if (!room || !waitFor([&] { return room->id == id && !room->name.isEmpty(); }, 15000))
        return 5;
    const QStringList direct{id, "https://live.bilibili.com/" + id + "?from=search",
                             "https://live.bilibili.com/h5/" + id, "live.bilibili.com/blanc/" + id,
                             "bililive://room/" + id};
    for (const auto &input : direct) {
        shell.discovery();
        if (!selectMatch(input) || shell.active() != room || shell.rooms.size() != 1)
            return 5;
    }
    qInfo().noquote() << "Opened" << room->name << room->id << "using" << keyword << "and direct links";
    shell.close();
    return 0;
}
