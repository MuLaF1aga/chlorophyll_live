#include "room_emotes.h"
#include "icons.h"

namespace {
class EmoteDelegate : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;
    QSize sizeHint(const QStyleOptionViewItem &o, const QModelIndex &) const override {
        auto *view = qobject_cast<const QListView *>(o.widget);
        return view ? view->gridSize() : QSize(58, 76);
    }
    void paint(QPainter *p, const QStyleOptionViewItem &o, const QModelIndex &index) const override {
        const auto e = index.data(Qt::UserRole).value<RoomEmote>();
        const auto r = o.rect.adjusted(2, 2, -2, -2);
        const bool current = o.state.testFlag(QStyle::State_Selected);
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        p->setBrush(current ? ink::selected.get() : ink::raised.get());
        p->setPen(current ? ink::focus.get() : ink::border.get());
        p->drawRoundedRect(r, 6, 6);
        QRect image = r.adjusted(4, 3, -4, -31);
        const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        p->setPen(ink::muted.get());
        if (icon.isNull())
            p->drawText(image, Qt::AlignCenter, o.fontMetrics.elidedText(e.name, Qt::ElideRight, image.width()));
        else
            icon.paint(p, image, Qt::AlignCenter, e.available() ? QIcon::Normal : QIcon::Disabled);
        if (!e.available()) {
            paintIcon(*p, Icon::Lock, QRectF(image.right() - 13, image.top(), 14, 14), ink::yellow.get());
            p->drawText(QRect(r.x() + 2, r.bottom() - 15, r.width() - 4, 16), Qt::AlignCenter,
                        o.fontMetrics.elidedText(e.reason, Qt::ElideRight, r.width() - 4));
        }
        p->setPen(e.available() ? ink::text.get() : ink::muted.get());
        const QRect label(r.x() + 2, image.bottom() + 1, r.width() - 4, e.available() ? 29 : 16);
        p->drawText(label, Qt::AlignCenter, o.fontMetrics.elidedText(e.name, Qt::ElideRight, label.width()));
        p->restore();
    }
};
}

RoomEmote RoomEmote::parse(const QJsonObject &pkg, const QJsonObject &item) {
    RoomEmote e;
    const int type = pkg["pkg_type"].toInt(-1);
    e.packageId = pkg["pkg_id"].toInt();
    e.packageType = type;
    e.name = item["emoji"].toString();
    if (e.name.isEmpty())
        e.name = item["descript"].toString();
    e.inlineText = type == 3;
    e.value = e.inlineText ? item["emoji"].toString() : item["emoticon_unique"].toString();
    e.image = Api::stickerImageUrl(item["url"].toString());
    e.dynamic = item["is_dynamic"].toInt() == 1;
    static const QRegularExpression unique("^[A-Za-z0-9_:-]+$");
    const auto perm = item["perm"].toInt(-1);
    const auto packagePerm = pkg["pkg_perm"].toInt(-1);
    if (perm == 0 || packagePerm == 0)
        e.reason = item["unlock_show_text"].toString().trimmed();
    if (e.reason.isEmpty() && (perm != 1 || (pkg.contains("pkg_perm") && packagePerm != 1) ||
        (type != 1 && type != 2 && type != 3) || e.value.isEmpty() ||
        (!e.inlineText && !unique.match(e.value).hasMatch())))
        e.reason = "暂不可用";
    return e;
}
RoomEmotes::RoomEmotes(Api &a, QWidget *s, QPushButton *b, QWidget *c)
    : ComposerPopup(s, b, c, "房间表情", "刷新本房表情权限"), api(a) {
    connect(reload, &QPushButton::clicked, this, [this] {
        if (!room.isEmpty() && !api.cookie.isEmpty()) {
            api.clearRoomEmotes(room);
            load();
        }
    });
    tabs = new QTabBar;
    tabs->setUsesScrollButtons(true);
    tabs->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    tabs->setExpanding(false);
    col->addWidget(tabs);
    state = new QLabel;
    state->setWordWrap(true);
    state->setAlignment(Qt::AlignCenter);
    col->addWidget(state, 1);
    action = new QPushButton;
    col->addWidget(action);
    connect(action, &QPushButton::clicked, this, [this] {
        if (login) {
            hide();
            emit loginRequested();
        } else
            load();
    });
    grid = new QListWidget;
    grid->setItemDelegate(new EmoteDelegate(grid));
    grid->setViewMode(QListView::IconMode);
    grid->setMovement(QListView::Static);
    grid->setResizeMode(QListView::Adjust);
    grid->setSelectionMode(QAbstractItemView::SingleSelection);
    grid->setWordWrap(false);
    grid->setTextElideMode(Qt::ElideRight);
    grid->setIconSize({60, 38});
    grid->setMouseTracking(true);
    grid->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    col->addWidget(grid, 1);
    preview = new QWidget;
    auto row = new QHBoxLayout(preview);
    row->setContentsMargins(2, 0, 2, 0);
    picture = new QLabel;
    picture->setFixedSize(76, 46);
    picture->setAlignment(Qt::AlignCenter);
    row->addWidget(picture);
    description = new QLabel;
    description->setTextFormat(Qt::PlainText);
    description->setWordWrap(true);
    row->addWidget(description, 1);
    col->addWidget(preview);
    connect(tabs, &QTabBar::currentChanged, this, &RoomEmotes::fill);
    connect(grid->verticalScrollBar(), &QScrollBar::valueChanged, this, &RoomEmotes::tiles);
    connect(grid, &QListWidget::itemEntered, this, &RoomEmotes::inspect);
    connect(grid, &QListWidget::currentItemChanged, this, [this](auto *i, auto *) { inspect(i); });
    auto choose = [this](QListWidgetItem *i) {
        if (!i || !isVisible())
            return;
        auto e = i->data(Qt::UserRole).value<RoomEmote>();
        if (e.available()) {
            hide();
            emit chosen(e);
        } else
            inspect(i);
    };
    connect(grid, &QListWidget::itemClicked, this, choose);
    connect(grid, &QListWidget::itemActivated, this, choose);
}
void RoomEmotes::toggle(const QString &id, bool online) {
    if (!togglePopup())
        return;
    room = online ? id : QString();
    if (api.cookie.isEmpty()) {
        login = true;
        message("登录后可使用房间表情", "去登录");
    } else if (room.isEmpty())
        message("开播后可使用房间表情");
    else
        load();
}
void RoomEmotes::load() {
    login = false;
    message("正在加载房间表情…");
    const int token = ++request;
    api.roomEmotes(this, room, [this, token](QJsonObject j, QString err) {
        if (token != request)
            return;
        if (!err.isEmpty()) {
            login = j["code"].toInt() == -101;
            message(login ? "登录已失效" : "加载失败", login ? "去登录" : "重试");
        } else
            setCatalog(j["data"].toObject()["data"].toArray());
    });
}
void RoomEmotes::message(QString text, QString button) {
    state->setText(text);
    state->show();
    action->setText(button);
    action->setVisible(!button.isEmpty());
    tabs->hide();
    grid->hide();
    preview->hide();
    inspect(nullptr);
}
void RoomEmotes::setCatalog(const QJsonArray &rows) {
    packages = {};
    {
        QSignalBlocker block(tabs);
        while (tabs->count())
            tabs->removeTab(0);
        for (auto v : rows) {
            auto pkg = v.toObject();
            if (pkg["emoticons"].toArray().isEmpty())
                continue;
            tabs->addTab(pkg["pkg_name"].toString());
            packages.append(pkg);
        }
    }
    if (packages.isEmpty()) {
        message("本房暂无可用表情");
        return;
    }
    tabs->show();
    state->hide();
    action->hide();
    grid->show();
    preview->show();
    fill(0);
    if (isVisible())
        grid->setFocus();
}
void RoomEmotes::fill(int tab) {
    grid->clear();
    if (tab < 0 || tab >= packages.size())
        return;
    auto pkg = packages[tab].toObject();
    for (auto v : pkg["emoticons"].toArray()) {
        auto e = RoomEmote::parse(pkg, v.toObject());
        if (e.name.isEmpty())
            continue;
        auto item = new QListWidgetItem(e.name, grid);
        item->setData(Qt::UserRole, QVariant::fromValue(e));
        const auto accessible = e.available() ? e.name : e.name + "，暂不可用，" + e.reason;
        item->setData(Qt::AccessibleTextRole, accessible);
        item->setToolTip(accessible.toHtmlEscaped());
    }
    grid->setCurrentRow(0);
    QTimer::singleShot(0, this, &RoomEmotes::tiles);
}
void RoomEmotes::tiles() {
    if (!grid->isVisible())
        return;
    // Reserve the scrollbar width even when it is hidden. Otherwise showing the bar can
    // shrink the cells enough to fit another column, hide the bar and repeat the layout.
    const int width = grid->maximumViewportSize().width() - grid->verticalScrollBar()->sizeHint().width();
    const int columns = std::clamp(width / 65, 2, 4);
    const QSize size(std::max(52, width / columns), 76);
    if (grid->gridSize() != size)
        grid->setGridSize(size);
    for (int row = 0; row < grid->count(); ++row) {
        auto item = grid->item(row);
        if (item->data(Qt::UserRole + 1).toBool() || !grid->visualItemRect(item).intersects(grid->viewport()->rect()))
            continue;
        item->setData(Qt::UserRole + 1, true);
        auto e = item->data(Qt::UserRole).value<RoomEmote>();
        if (!e.image.isEmpty())
            api.image(this, e.image, {100, 58}, [this, key = QPersistentModelIndex(grid->indexFromItem(item))](QImage image) {
                if (key.isValid() && !image.isNull())
                    grid->item(key.row())->setIcon(QPixmap::fromImage(image));
            }, Qt::KeepAspectRatio);
    }
}
void RoomEmotes::inspect(QListWidgetItem *item) {
    auto token = ++previewToken;
    delete movie.data();
    picture->clear();
    description->clear();
    if (!item || !isVisible())
        return;
    auto e = item->data(Qt::UserRole).value<RoomEmote>();
    description->setText(e.available() ? e.name : e.name + "\n" + e.reason);
    if (e.image.isEmpty())
        return;
    api.image(this, e.image, picture->size(), [this, token](QImage image) {
        if (token == previewToken && !movie && !image.isNull())
            picture->setPixmap(QPixmap::fromImage(image));
    }, Qt::KeepAspectRatio);
    if (e.dynamic)
        api.stickerAnimation(this, e.image, [this, token](QByteArray bytes) {
            if (token != previewToken || bytes.isEmpty())
                return;
            auto buffer = new QBuffer;
            buffer->setData(bytes);
            buffer->open(QIODevice::ReadOnly);
            auto animation = new QMovie(buffer, {}, this);
            buffer->setParent(animation);
            if (!animation->isValid() || !animation->jumpToFrame(0)) {
                delete animation;
                return;
            }
            animation->setScaledSize(animation->currentImage().size().scaled(picture->size(), Qt::KeepAspectRatio));
            movie = animation;
            picture->setMovie(animation);
            animation->start();
        });
}
void RoomEmotes::invalidate() {
    ++request;
    room.clear();
    packages = {};
    grid->clear();
    hide();
}
void RoomEmotes::hideEvent(QHideEvent *event) {
    inspect(nullptr);
    ComposerPopup::hideEvent(event);
}
bool RoomEmotes::eventFilter(QObject *obj, QEvent *event) {
    if (!isVisible())
        return false;
    if (obj == grid->viewport() && event->type() == QEvent::Resize)
        QTimer::singleShot(0, this, &RoomEmotes::tiles);
    if ((obj == grid->viewport() && event->type() == QEvent::Leave) ||
        (obj == grid && event->type() == QEvent::FocusOut))
        QTimer::singleShot(0, this, [this] {
            if (!isVisible())
                return;
            const auto hover = grid->itemAt(grid->viewport()->mapFromGlobal(QCursor::pos()));
            inspect(hover ? hover : grid->hasFocus() ? grid->currentItem() : nullptr);
        });
    return ComposerPopup::eventFilter(obj, event);
}
