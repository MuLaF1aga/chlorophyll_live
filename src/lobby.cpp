#include "ui.h"
#include "room_card.h"

namespace {
QPainterPath cutRect(QRectF r, qreal cut) {
    QPainterPath path;
    path.moveTo(r.topLeft());
    path.lineTo(r.right() - cut, r.top());
    path.lineTo(r.right(), r.top() + cut);
    path.lineTo(r.bottomRight());
    path.lineTo(r.left() + cut, r.bottom());
    path.lineTo(r.left(), r.bottom() - cut);
    path.closeSubpath();
    return path;
}

class SearchButton final : public QPushButton {
  public:
    SearchButton() {
        setObjectName("roomSearch");
        setFixedWidth(62);
        setButtonIcon(this, Icon::Search, "搜索直播间", ink::navy);
        setCursor(Qt::PointingHandCursor);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto shape = cutRect(QRectF(rect()).adjusted(1, 1, -1, -4), 9);
        p.fillPath(shape.translated(0, 3), QColor("#21b6a7"));
        if (isDown())
            p.translate(0, 2);
        p.fillPath(shape, QColor(isDown() ? "#32e5cd" : underMouse() ? "#89ffec" : "#54f3d7"));
        if (hasFocus())
            p.strokePath(shape, QPen(QColor(ink::teal), 2));
        paintIcon(p, Icon::Search, QRectF((width() - 24) / 2., (height() - 27) / 2., 24, 24), ink::navy);
    }
};

class SearchBox final : public QWidget {
  public:
    QLineEdit *query = new QLineEdit;
    QPushButton *submit = new SearchButton;
    SearchBox() {
        auto row = new QHBoxLayout(this);
        setFixedHeight(56);
        row->setContentsMargins(14, 5, 5, 8);
        query->setObjectName("roomQuery");
        query->setClearButtonEnabled(true);
        query->setPlaceholderText("搜索主播、标题，或输入房间号 / 链接");
        query->setAccessibleName("搜索主播、直播间标题、房间号或链接");
        query->setMinimumWidth(50);
        query->installEventFilter(this);
        row->addWidget(query, 1);
        submit->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        row->addWidget(submit);
    }
    bool eventFilter(QObject *o, QEvent *e) override {
        if (e->type() == QEvent::FocusIn || e->type() == QEvent::FocusOut)
            update();
        return QWidget::eventFilter(o, e);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto frame = cutRect(QRectF(rect()).adjusted(1.5, 1.5, -1.5, -5), 14);
        p.fillPath(frame.translated(0, 4), ink::shadow.get());
        p.setPen(QPen(query->hasFocus() ? ink::focus.get() : ink::track.get(), 2));
        p.setBrush(ink::panel.get());
        p.drawPath(frame);
    }
};

class HomeBar final : public QTabBar {
  public:
    HomeBar() {
        setExpanding(false);
        setDrawBase(false);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
    }
    QSize tabSizeHint(int index) const override {
        return {std::max(106, fontMetrics().horizontalAdvance(tabText(index)) + 68), 42};
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        auto f = font();
        f.setPixelSize(15);
        f.setBold(true);
        p.setFont(f);
        for (int i = 0; i < count(); ++i) {
            const auto r = tabRect(i).adjusted(1, 1, -8, -5);
            const bool current = i == currentIndex();
            const bool hot = underMouse() && r.contains(mapFromGlobal(QCursor::pos()));
            const auto shape = cutRect(r, 8);
            p.fillPath(shape.translated(0, 3), current ? QColor(ink::mint) : ink::shadow.get());
            p.fillPath(shape, current ? QColor(ink::navy) : hot ? ink::selected.get() : ink::panel.get());
            if (current && hasFocus())
                p.strokePath(shape, QPen(QColor(ink::teal), 2));
            const int left = r.x() + (r.width() - p.fontMetrics().horizontalAdvance(tabText(i)) - 26) / 2;
            paintIcon(p, i ? Icon::History : Icon::Home, QRectF(left, r.center().y() - 10, 20, 20),
                      current ? QColor(ink::mint) : ink::muted.get());
            p.setPen(current ? QColor(Qt::white) : ink::muted.get());
            p.drawText(r.adjusted(left - r.x() + 26, 0, 0, 0), Qt::AlignVCenter, tabText(i));
        }
    }
};
class HomeTabs final : public QTabWidget {
  public:
    HomeTabs() {
        setObjectName("homeTabs");
        setTabBar(new HomeBar);
    }
};


class RoomGrid final : public QWidget {
    QGridLayout *grid = new QGridLayout(this);
    QList<RoomCard *> cards;
    int columns = 1;
  public:
    RoomGrid() {
        grid->setContentsMargins(0, 0, 0, 0);
        grid->setSpacing(12);
        grid->setColumnStretch(0, 1);
    }
    void append(RoomCard *card) {
        const int i = cards.size();
        cards << card;
        grid->addWidget(card, i / columns, i % columns);
    }
    void resizeEvent(QResizeEvent *e) override {
        const int count = std::clamp((e->size().width() + 12) / 294, 1, 6);
        if (count == columns)
            return;
        for (int i = 0; i < std::max(count, columns); ++i)
            grid->setColumnStretch(i, int(i < count));
        columns = count;
        for (int i = 0; i < cards.size(); ++i) {
            grid->removeWidget(cards[i]);
            grid->addWidget(cards[i], i / count, i % count);
        }
        updateGeometry();
    }
};

class Lobby final : public TabPage {
  public:
    explicit Lobby(Shell *owner);

  private:
    Store &store;
    Api &api;
    QLineEdit *search;
    QCheckBox *homeCovers;
    QTabWidget *homeTabs;
    QVBoxLayout *favoriteList, *followedList, *historyList, *homeList;
    QWidget *homeRooms, *roomSearchResults = nullptr;
    void rebuildHome();
    void refreshFavorites();
    void refreshHistory();
    void loadFollowedRooms(QVBoxLayout *list, int page = 1, QVariantList rows = {}, QSet<qint64> seen = {});
    void searchRooms();
    void dismissRoomSearch();
    void roomCards(QString heading, QVariantList rooms, QVBoxLayout *to, bool refreshTitle = false);

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const int w = width(), h = height();
        QLinearGradient wash(0, 0, w, h * .4);
        wash.setColorAt(0, ink::washStart.get());
        wash.setColorAt(.44, ink::washMiddle.get());
        wash.setColorAt(1, ink::washEnd.get());
        p.fillRect(QRect(0, 0, w, h), wash);
        p.setPen(Qt::NoPen);
        p.save();
        p.scale(w / 1220., h / 700.);
        if (ink::isDark())
            p.setOpacity(.18);
        auto polygon = [&](QPolygonF points, QColor color) {
            p.setBrush(color);
            p.drawPolygon(points);
        };
        polygon({{0, 0}, {315, 0}, {0, 450}}, QColor(255, 255, 255, 105));
        polygon({{0, 570}, {360, 700}, {0, 700}}, QColor(111, 242, 219, 64));
        polygon({{0, 630}, {220, 700}, {0, 700}}, QColor(89, 212, 212, 60));
        polygon({{670, 0}, {760, 0}, {280, 700}, {190, 700}}, QColor(255, 255, 255, 85));
        polygon({{1220, 0}, {1220, 700}, {720, 700}}, QColor(160, 157, 240, 41));
        // A fading halftone print at the edges rather than a texture under the text.
        p.setBrush(QColor(59, 171, 183, 63));
        for (int x = 0; x <= 340; x += 8)
            for (int y = 0; y < 250 - x * .75; y += 8) {
                const auto r = 1.8 * (1 - (x * .75 + y) / 250.);
                p.drawEllipse(QPointF(x, y), r, r);
                p.drawEllipse(QPointF(1220 - x, 700 - y), r, r);
            }
        polygon({{1220, 415}, {1220, 700}, {1018, 700}}, QColor(255, 255, 255, 140));
        polygon({{1220, 500}, {1220, 700}, {1078, 700}}, QColor(89, 235, 219, 110));
        polygon({{1220, 595}, {1220, 700}, {1144, 700}}, QColor(117, 116, 228, 145));
        p.restore();
    }
};
} // namespace

void Shell::createHome() {
    addTab(new Lobby(this));
}

Lobby::Lobby(Shell *owner) : TabPage(owner), store(owner->store), api(owner->api) {
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(28, 18, 28, 12);
    layout->setSpacing(14);
    auto input = new SearchBox;
    layout->addWidget(input);
    homeTabs = new HomeTabs;
    layout->addWidget(homeTabs, 1);
    homeCovers = toggleSwitch("显示直播间封面");
    homeCovers->setObjectName("homeRoomCovers");
    homeCovers->setFixedHeight(42);
    homeCovers->setChecked(store.settings["homeRoomCovers"].toBool());
    homeTabs->setCornerWidget(homeCovers);
    connect(homeCovers, &QCheckBox::toggled, this, [this](bool enabled) {
        if (store.settings["homeRoomCovers"].toBool() != enabled) {
            store.set("homeRoomCovers", enabled);
            emit shell->session->coversChanged(enabled);
        }
    });
    connect(shell->session.get(), &WindowSession::coversChanged, homeCovers, &QCheckBox::setChecked);
    search = input->query;
    setFocusProxy(search);
    connect(input->submit, &QPushButton::clicked, this, &Lobby::searchRooms);
    connect(search, &QLineEdit::returnPressed, this, &Lobby::searchRooms);
    connect(search, &QLineEdit::textChanged, this, &Lobby::dismissRoomSearch);
    auto addPage = [this](const QString &title) {
        auto scroll = new QScrollArea;
        scroll->setObjectName("homeScroll");
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto content = new QWidget;
        auto list = new QVBoxLayout(content);
        list->setContentsMargins(0, 12, 2, 10);
        list->setSpacing(6);
        scroll->setWidget(content);
        homeTabs->addTab(scroll, title);
        return list;
    };
    homeList = addPage("主页");
    homeRooms = new QWidget;
    auto overview = new QVBoxLayout(homeRooms);
    overview->setContentsMargins(0, 0, 0, 0);
    overview->setSpacing(6);
    homeList->addWidget(homeRooms);
    favoriteList = new QVBoxLayout;
    overview->addLayout(favoriteList);
    followedList = new QVBoxLayout;
    overview->addLayout(followedList);
    homeList->addStretch();
    historyList = addPage("观看历史");
    connect(homeTabs, &QTabWidget::currentChanged, this, [this](int index) {
        if (index == 1)
            refreshHistory();
    });
    connect(shell->session.get(), &WindowSession::roomFavoriteChanged, this, &Lobby::refreshFavorites);
    connect(shell->session.get(), &WindowSession::accountsChanged, this, &Lobby::rebuildHome);
    rebuildHome();
}
void Lobby::roomCards(QString heading, QVariantList rows, QVBoxLayout *to, bool refreshTitle) {
    if (rows.isEmpty())
        return;
    if (!heading.isEmpty())
        to->addWidget(label(heading, "section"));
    auto grid = new RoomGrid;
    to->addWidget(grid);
    for (auto v : rows) {
        auto r = v.toMap();
        auto id = r["id"].toString();
        if (id.isEmpty())
            continue;
        auto card = new RoomCard(api.roomSession(true), r, homeCovers->isChecked(), refreshTitle);
        connect(homeCovers, &QCheckBox::toggled, card, &RoomCard::setCoverVisible);
        card->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(card, &QWidget::customContextMenuRequested, card,
                [this, card, id, title = r["title"].toString(), name = r["uname"].toString()](QPoint pos) {
                    auto menu = new QMenu(card);
                    menu->setAttribute(Qt::WA_DeleteOnClose);
                    const bool favorite = shell->isRoomFavorite(id);
                    menu->addAction(icon(favorite ? Icon::Star : Icon::StarFilled, ink::yellow),
                                    favorite ? "取消收藏" : "添加收藏", this, [this, id, title, name, favorite] {
                        shell->setRoomFavorite(id, !favorite, title, name);
                    });
                    menu->popup(card->mapToGlobal(pos));
                });
        grid->append(card);
        connect(card, &QPushButton::clicked, this, [this, id] { shell->openRoom(id); });
    }
}
void Lobby::refreshFavorites() {
    clearLayout(favoriteList);
    auto rows = store.rows("SELECT * FROM rooms WHERE favorite=1 ORDER BY visited DESC, id");
    homeTabs->setTabToolTip(0, rows.isEmpty() ? QStringLiteral("右键直播间卡片或点击播放器中的星标即可收藏") : QString());
    if (rows.isEmpty())
        return;
    roomCards("收藏", rows, favoriteList, /*refreshTitle=*/true);
    // A separator is only needed when favorites precede the following feed.
    if (!api.cookie.isEmpty())
        favoriteList->addWidget(label("关注", "section"));
}
void Lobby::refreshHistory() {
    clearLayout(historyList);
    auto rows = store.rows("SELECT * FROM rooms WHERE visited>0 ORDER BY visited DESC, id");
    if (rows.isEmpty()) {
        historyList->addWidget(label("暂无观看记录", "muted"));
    } else {
        auto clear = button("清除观看记录");
        clear->setIcon(icon(Icon::Trash));
        historyList->addWidget(clear, 0, Qt::AlignRight);
        connect(clear, &QPushButton::clicked, this, [this] {
            if (store.exec("UPDATE rooms SET visited=0 WHERE visited>0"))
                refreshHistory();
        });
        roomCards({}, rows, historyList);
    }
    historyList->addStretch();
}
void Lobby::rebuildHome() {
    refreshFavorites();
    if (homeTabs->currentIndex() == 1)
        refreshHistory();
    dismissRoomSearch();
    clearLayout(followedList);
    if (!api.cookie.isEmpty()) {
        auto cards = new QWidget;
        auto l = new QVBoxLayout(cards);
        l->setContentsMargins(0, 0, 0, 0);
        l->setSpacing(6);
        followedList->addWidget(cards);
        l->addWidget(label("正在加载关注的直播间…", "muted"));
        loadFollowedRooms(l);
    }
}
void Lobby::loadFollowedRooms(QVBoxLayout *list, int page, QVariantList rows, QSet<qint64> seen) {
    // The web preview is capped even in its expanded mode. The following feed provides pages and a live count.
    QUrlQuery query({{"page", QString::number(page)}, {"page_size", "10"}, {"hit_ab", "true"}, {"ignoreRecord", "1"}});
    api.get(list, Api::live("/xlive/web-ucenter/user/following"), query,
            [this, list, page, rows = std::move(rows), seen = std::move(seen)](QJsonObject reply, QString error) mutable {
                const auto data = reply["data"].toObject();
                const auto items = data["list"];
                if (error.isEmpty() && !items.isArray())
                    error = QStringLiteral("接口未返回关注列表");
                for (const auto &item : items.toArray()) {
                    const auto room = item.toObject();
                    const auto id = room["roomid"].toInteger();
                    if (room["live_status"].toInt() != 1 || id <= 0 || seen.contains(id))
                        continue;
                    seen.insert(id);
                    rows << QVariantMap{{"id", QString::number(id)}, {"live_status", 1}, {"title", room["title"].toString()},
                                        {"uname", room["uname"].toString()}, {"face", room["face"].toString()},
                                        {"cover", room["room_cover"].toString()}};
                }
                const int liveCount = data["live_count"].toInt(-1);
                if (error.isEmpty() && (liveCount < 0 || seen.size() < liveCount) && page < data["totalPage"].toInt()) {
                    loadFollowedRooms(list, page + 1, std::move(rows), std::move(seen));
                    return;
                }
                if (error.isEmpty() && seen.size() < liveCount)
                    error = QString("本次取得 %1 间，接口报告 %2 间在播").arg(seen.size()).arg(liveCount);
                clearLayout(list);
                roomCards({}, rows, list);
                if (!error.isEmpty())
                    list->addWidget(label("关注列表加载未完成 · " + error, "muted"));
                else if (rows.isEmpty())
                    list->addWidget(label("暂无正在开播的关注", "muted"));
            });
}
void Lobby::dismissRoomSearch() {
    if (!roomSearchResults)
        return;
    roomSearchResults->hide();
    homeList->removeWidget(roomSearchResults);
    roomSearchResults->deleteLater();
    roomSearchResults = nullptr;
    homeRooms->show();
}
void Lobby::searchRooms() {
    auto q = search->text().trimmed();
    if (q.isEmpty())
        return;
    homeTabs->setCurrentIndex(0);
    dismissRoomSearch();
    homeRooms->hide();
    auto cards = roomSearchResults = new QWidget;
    auto l = new QVBoxLayout(cards);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(6);
    homeList->insertWidget(0, cards);
    auto msg = label("正在搜索…", "muted");
    l->addWidget(msg);
    auto scroll = qobject_cast<QScrollArea *>(homeTabs->currentWidget());
    scroll->verticalScrollBar()->setValue(0);
    auto &searchApi = api.roomSession(store.settings["anonymousEntry"].toBool());
    if (const auto id = roomNumber(q); !id.isEmpty()) {
        searchApi.roomInfo(cards, id, [this, cards, l, msg](QJsonObject reply, QString error) {
            if (cards != roomSearchResults)
                return;
            const auto data = reply["data"].toObject();
            const auto roomId = data["room_id"].toInteger();
            if (!error.isEmpty() || roomId <= 0) {
                msg->setText(error.isEmpty() ? "没有找到直播间" : "搜索暂不可用 · " + error);
                return;
            }
            msg->hide();
            const QVariantMap room{{"id", QString::number(roomId)}, {"title", data["title"].toString()},
                                   {"cover", data["user_cover"].toString()}, {"live_status", data["live_status"].toInt(-1)}};
            roomCards("房间号匹配", {room}, l);
        }, true);
        return;
    }
    searchApi.searchRooms(cards, q, [this, cards, l, msg](RoomSearchResults results) {
        if (roomSearchResults != cards)
            return;
        if (results.anchors.isEmpty() && results.titles.isEmpty()) {
            msg->setText(results.error.isEmpty() ? "没有找到直播间" : "搜索暂不可用 · " + results.error);
            return;
        }
        msg->hide();
        roomCards("主播昵称匹配", results.anchors, l);
        roomCards("直播间标题匹配", results.titles, l);
        if (!results.error.isEmpty())
            l->addWidget(label("部分搜索结果暂不可用 · " + results.error, "muted"));
    });
}
