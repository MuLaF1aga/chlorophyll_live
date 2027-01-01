#include "room_menu.h"
#include "ui.h"

namespace {
enum Role { RoomId = Qt::UserRole, Section, Status, FaceUrl, Requested };
constexpr int sectionHeight = 36, rowHeight = 48, inset = 8, shadow = 3;

void setHint(QListWidgetItem *item, const QString &hint) {
    item->setData(Qt::AccessibleTextRole, hint);
    item->setToolTip(hint.toHtmlEscaped());
}
void setStatus(QListWidgetItem *item, int status) {
    item->setData(Status, status);
    const auto state = RoomLiveStatus{status}.text();
    setHint(item, item->text() + " · " + (state.isEmpty() ? "状态未知" : state));
}

class RoomDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &index) const override {
        return {220, index.data(Section).isValid() ? sectionHeight : rowHeight};
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &index) const override {
        p->save();
        p->setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
        const QRectF row(o.rect);
        const QPointF center(row.left() + 28, row.center().y());
        if (index.data(Section).isValid()) {
            // Each badge straddles its section rule, aligned with the portraits below it.
            const auto mark = Icon(index.data(Section).toInt());
            const QRgb tone = mark == Icon::StarFilled ? 0xffdb54 : mark == Icon::History ? ink::mint : 0xff8299;
            p->setPen(QPen(ink::border.get(), 1));
            p->drawLine(QPointF(row.left() + 3, center.y()), QPointF(row.right() - 7, center.y()));
            const QRectF tile(center.x() - 13, center.y() - 13, 26, 26);
            p->setPen(Qt::NoPen);
            p->setBrush(ink::isDark() ? ink::raised.get() : QColor(ink::navy));
            p->drawRoundedRect(tile, 8, 8);
            paintIcon(*p, mark, tile.adjusted(4, 4, -4, -4), QColor(tone));
            p->restore();
            return;
        }
        if (o.state & (QStyle::State_MouseOver | QStyle::State_Selected)) {
            p->setPen(Qt::NoPen);
            p->setBrush(ink::selected.get());
            p->drawRoundedRect(row.adjusted(0, 1, -2, -1), 8, 8);
        }
        const QRectF face(center.x() - 16, center.y() - 16, 32, 32);
        const auto image = index.data(Qt::DecorationRole).value<QImage>();
        QPainterPath clip;
        clip.addEllipse(face);
        if (image.isNull()) {
            p->fillPath(clip, ink::raised.get());
            paintIcon(*p, Icon::Account, face.adjusted(6, 6, -6, -6), ink::muted.get());
        } else {
            p->save();
            p->setClipPath(clip);
            p->drawImage(face, image);
            p->restore();
        }
        const int status = index.data(Status).toInt();
        const bool live = status == 1;
        const auto ring = face.adjusted(-3, -3, 3, 3);
        p->setBrush(Qt::NoBrush);
        p->setPen(QPen(live ? ink::focus.get() : ink::track.get(), live ? 2.5 : 1.5,
                       status < 0 ? Qt::DotLine : Qt::SolidLine));
        p->drawEllipse(ring);
        if (live) {
            const QRectF pulse(center.x() + 7, center.y() + 7, 15, 15);
            p->setPen(Qt::NoPen);
            p->setBrush(ink::focus.get());
            p->drawEllipse(pulse);
            paintIcon(*p, Icon::Live, pulse.adjusted(2, 2, -2, -2), ink::isDark() ? QColor(ink::navy) : Qt::white);
        }
        const QRect label = o.rect.adjusted(59, 0, -10, 0);
        p->setPen(ink::text.get());
        p->setFont(o.font);
        p->drawText(label, Qt::AlignVCenter | Qt::AlignLeft | Qt::TextSingleLine,
                    o.fontMetrics.elidedText(index.data().toString(), Qt::ElideRight, label.width()));
        p->restore();
    }
};
}

RoomMenu::RoomMenu(Store &store, Api &account, Api &guest, QPushButton *anchor)
    : QFrame(anchor, Qt::Popup | Qt::FramelessWindowHint), account(account), guest(guest), anchor(anchor) {
    setObjectName("roomMenu");
    setAccessibleName("主播列表");
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_DeleteOnClose);
    auto col = new QVBoxLayout(this);
    col->setContentsMargins(inset, inset, inset, inset + shadow);
    col->setSizeConstraint(QLayout::SetNoConstraint);
    list = new QListWidget;
    list->setItemDelegate(new RoomDelegate(list));
    list->setMouseTracking(true);
    list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list->setFrameShape(QFrame::NoFrame);
    list->installEventFilter(this);
    col->addWidget(list);
    setFocusProxy(list);
    auto section = [this](Icon mark, const QString &hint) {
        auto item = new QListWidgetItem(list);
        item->setFlags(Qt::NoItemFlags);
        item->setData(Section, int(mark));
        setHint(item, hint);
        return item;
    };
    auto saved = [&](Icon mark, const QString &hint, const QString &sql) {
        const auto rows = store.rows(sql);
        section(mark, rows.isEmpty() ? "暂无" + hint : hint);
        for (const auto &row : rows) {
            auto room = row.toMap();
            append(room["id"].toString(), room["uname"].toString());
        }
    };
    saved(Icon::StarFilled, "收藏", "SELECT id,uname FROM rooms WHERE favorite=1 ORDER BY visited DESC,id");
    saved(Icon::History, "最近观看", "SELECT id,uname FROM rooms WHERE visited>0 ORDER BY visited DESC,id LIMIT 5");
    following = section(Icon::Follow, account.cookie.isEmpty() ? "登录后查看关注" : "正在加载关注");
    if (!account.cookie.isEmpty())
        nextPage = 1;
    auto choose = [this](QListWidgetItem *item) {
        const auto id = item->data(RoomId).toString();
        if (isVisible() && !id.isEmpty()) {
            close();
            emit roomChosen(id);
        }
    };
    connect(list, &QListWidget::itemClicked, this, choose);
    connect(list, &QListWidget::itemActivated, this, choose);
    connect(list->verticalScrollBar(), &QScrollBar::valueChanged, this, &RoomMenu::loadVisible);
    fit();
    QTimer::singleShot(0, this, &RoomMenu::loadVisible);
}

void RoomMenu::append(const QString &id, const QString &name, int status, const QString &face) {
    if (id.isEmpty())
        return;
    auto item = new QListWidgetItem(name.isEmpty() ? id : name, list);
    item->setData(RoomId, id);
    item->setData(FaceUrl, face);
    setStatus(item, status);
}

void RoomMenu::loadVisible() {
    if (!isVisible())
        return;
    const int first = std::max(0, list->indexAt({1, 1}).row());
    for (int i = first; i < list->count(); ++i) {
        auto item = list->item(i);
        if (list->visualItemRect(item).top() > list->viewport()->height() + rowHeight)
            return;
        const auto id = item->data(RoomId).toString();
        if (id.isEmpty() || item->data(Requested).toBool())
            continue;
        item->setData(Requested, true);
        // Rows are append-only for this popup's lifetime. All callbacks are guarded by the popup.
        if (item->data(Status).toInt() < 0)
            guest.roomInfo(this, id, [item](QJsonObject reply, QString error) {
                if (error.isEmpty())
                    setStatus(item, reply["data"].toObject()["live_status"].toInt(-1));
            }, true);
        auto portrait = [this, id, item](const QString &url) {
            guest.roomThumbnail(this, id, RoomImage::Portrait, url,
                                [item](QImage image) { item->setData(Qt::DecorationRole, image); });
        };
        if (item->text() != id) {
            portrait(item->data(FaceUrl).toString());
        } else {
            // A favorite saved from a room-number search can lack an anchor name.
            guest.get(this, Api::live("/live_user/v1/UserInfo/get_anchor_in_room"), QUrlQuery({{"roomid", id}}),
                      [item, portrait](QJsonObject reply, QString error) {
                const auto info = reply["data"].toObject()["info"].toObject();
                if (!error.isEmpty())
                    return;
                const auto name = info["uname"].toString();
                if (!name.isEmpty()) {
                    item->setText(name);
                    setStatus(item, item->data(Status).toInt());
                }
                const auto face = info["face"].toString();
                if (!face.isEmpty())
                    portrait(face);
            });
        }
    }
    if (nextPage)
        loadFollowing();
}

void RoomMenu::loadFollowing() {
    const int page = std::exchange(nextPage, 0);
    QUrlQuery query({{"page", QString::number(page)}, {"page_size", "10"}, {"hit_ab", "true"}, {"ignoreRecord", "1"}});
    account.get(this, Api::live("/xlive/web-ucenter/user/following"), query,
                [this, page](QJsonObject reply, QString error) {
        const auto data = reply["data"].toObject();
        if (!error.isEmpty() || !data["list"].isArray()) {
            setHint(following, "关注加载失败，重新打开可重试");
            return;
        }
        for (const auto &value : data["list"].toArray()) {
            const auto room = value.toObject();
            const auto number = room["roomid"].toVariant().toLongLong();
            const auto id = QString::number(number);
            if (number <= 0 || seen.contains(id))
                continue;
            seen.insert(id);
            append(id, room["uname"].toString(), room["live_status"].toInt(-1), room["face"].toString());
        }
        if (page < data["totalPage"].toInt())
            nextPage = page + 1;
        setHint(following, seen.isEmpty() && !nextPage ? "暂无关注的直播间" : "关注");
        fit();
        QTimer::singleShot(0, this, &RoomMenu::loadVisible);
    });
}

void RoomMenu::fit() {
    const auto bounds = anchor->screen()->availableGeometry().adjusted(4, 4, -4, -4);
    const auto pos = anchor->mapToGlobal(QPoint());
    const int below = pos.y() + anchor->height() + 4;
    const int remaining = bounds.bottom() - below + 1;
    const bool above = remaining < 260 && pos.y() - bounds.top() > remaining;
    const int width = std::min(264, bounds.width());
    const int content = 3 * sectionHeight + (list->count() - 3) * rowHeight + 2 * inset + shadow;
    const int height = std::min({content, 516, above ? pos.y() - 4 - bounds.top() : remaining});
    setGeometry(std::clamp(pos.x(), bounds.left(), bounds.right() - width + 1),
                above ? pos.y() - 4 - height : below, width, height);
}

void RoomMenu::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const auto frame = QRectF(rect()).adjusted(.5, .5, -.5, -shadow - .5);
    p.setPen(Qt::NoPen);
    p.setBrush(ink::shadow.get());
    p.drawRoundedRect(frame.translated(0, shadow), 11, 11);
    p.setPen(ink::border.get());
    p.setBrush(ink::panel.get());
    p.drawRoundedRect(frame, 11, 11);
}

void RoomMenu::hideEvent(QHideEvent *event) {
    // Do not replay an outside click on the chevron, which would immediately open a second popup.
    if (anchor->rect().contains(anchor->mapFromGlobal(QCursor::pos())))
        setAttribute(Qt::WA_NoMouseReplay);
    QFrame::hideEvent(event);
}

bool RoomMenu::eventFilter(QObject *obj, QEvent *event) {
    if (obj == list && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (event->type() == QEvent::ShortcutOverride && (key == Qt::Key_Escape || key == Qt::Key_Space ||
            (key >= Qt::Key_Left && key <= Qt::Key_Down))) {
            event->accept();
            return true;
        }
        if (key == Qt::Key_Escape) {
            close();
            return true;
        }
    }
    return QFrame::eventFilter(obj, event);
}

void showRoomMenu(Shell *shell, QPushButton *anchor) {
    if (auto open = qobject_cast<RoomMenu *>(QApplication::activePopupWidget()); open && open->parentWidget() == anchor) {
        open->close();
        return;
    }
    auto menu = new RoomMenu(shell->store, shell->api, shell->api.roomSession(true), anchor);
    QObject::connect(menu, &RoomMenu::roomChosen, shell, [shell](const QString &id) { shell->openRoom(id); });
    menu->show();
    menu->setFocus(Qt::PopupFocusReason);
}
