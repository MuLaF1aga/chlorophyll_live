#include "../src/ui.h"
#include "qt_wait.h"

static bool chooseFavoriteAction(QPushButton *card, const QString &expected) {
    const auto pos = card->rect().center();
    QContextMenuEvent rightClick(QContextMenuEvent::Mouse, pos, card->mapToGlobal(pos));
    QApplication::sendEvent(card, &rightClick);
    auto menu = card->findChild<QMenu *>();
    if (!menu || menu->actions().size() != 1 || menu->actions().first()->text() != expected)
        return false;
    menu->actions().first()->trigger();
    menu->close();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return true;
}

int checkHomeCards(Store &store, Api &api) {
    const QJsonObject sample{{"live_status", 1}, {"live_time", "2024-01-01 08:00:00"}};
    const auto live = RoomLiveStatus::fromInfo(sample);
    if (live.startedAt != 1704067200 || live.text(live.startedAt + 90061) != "已直播 25:01:01" ||
        live.text(live.startedAt - 1) != "直播中" ||
        RoomLiveStatus::fromInfo({{"live_status", 1}, {"live_time", "0000-00-00 00:00:00"}}).text() != "直播中" ||
        RoomLiveStatus::fromInfo({{"live_status", 0}, {"live_time", sample["live_time"]}}).text() != "未开播" ||
        RoomLiveStatus::fromInfo({{"live_status", 2}}).text() != "轮播中")
        return 5;
    const QString id = "22908869", savedTitle = "测试观看记录";
    if (!store.exec("INSERT INTO rooms(id,title,visited,favorite) VALUES(?,?,1,1)", {id, savedTitle}))
        return 5;
    Shell shell(store, api);
    shell.resize(1150, 670);
    auto pages = shell.home->findChild<QTabWidget *>();
    auto toggle = shell.home->findChild<QCheckBox *>("homeRoomCovers");
    if (!pages || pages->count() != 2 || pages->currentIndex() != 0 || pages->tabText(1) != "观看历史" ||
        !toggle || toggle->isChecked())
        return 5;
    auto cards = [&](int tab) { return pages->widget(tab)->findChildren<QPushButton *>("card"); };
    auto titleRefreshed = [&](QPushButton *card) {
        const auto title = card->text().section('\n', 0, 0);
        return !title.isEmpty() && title != savedTitle && card->toolTip().startsWith(title + '\n');
    };
    auto startupFavorite = cards(0).value(0);
    if (!startupFavorite || !waitFor([&] { return titleRefreshed(startupFavorite); }, 15000) ||
        startupFavorite->isVisible() || !shell.rooms.isEmpty()) {
        qWarning("Saved favorite title did not refresh before the startup window was shown");
        return 5;
    }
    shell.setRoomFavorite(id, false, {}, {});
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (!cards(0).isEmpty())
        return 5;
    shell.show();
    pages->setCurrentIndex(1);
    if (cards(1).size() != 1 || !chooseFavoriteAction(cards(1).first(), "添加收藏") ||
        !shell.rooms.isEmpty() || !shell.isRoomFavorite(id) || cards(0).size() != 1 || pages->currentIndex() != 1)
        return 5;
    pages->setCurrentIndex(0);
    auto favorite = cards(0).first();
    if (!waitFor([&] { return favorite->isVisible() && favorite->height() == favorite->sizeHint().height(); }))
        return 5;
    const int compact = favorite->height();
    const QRegularExpression state("已直播 (?:\\d+:)?\\d{2}:\\d{2}|未开播|轮播中|直播中");
    if (!waitFor([&] { return favorite->text().contains(state); }, 15000))
        return 5;
    if (!titleRefreshed(favorite) || !shell.rooms.isEmpty()) {
        qWarning("Favorite title did not refresh before opening the room");
        return 5;
    }
    if (favorite->text().contains("已直播")) {
        const auto first = favorite->text();
        if (!waitFor([&] { return favorite->text() != first; }, 3000))
            return 5;
    }

    // Check the actual thumbnail decoder even when the room uses monochrome artwork.
    auto decodedThumbnail = [&](RoomImage kind) {
        bool decoded = false;
        QObject request;
        api.roomThumbnail(&request, id, kind, {}, [&](QImage image) { decoded = !image.isNull(); });
        return waitFor([&] { return decoded; }, 20000, 100);
    };
    if (!decodedThumbnail(RoomImage::Portrait)) {
        qWarning("Room portrait failed to load");
        return 5;
    }
    shell.grab().save(shell.store.root + "/compact.png");
    // The saved room has no local nickname. Resolve it and reuse its portrait in both menu sections.
    auto arrow = shell.findChild<QPushButton *>("roomMenuButton");
    if (!arrow)
        return 5;
    arrow->click();
    auto popup = QApplication::activePopupWidget();
    auto list = popup ? popup->findChild<QListWidget *>() : nullptr;
    if (!list || list->count() != 5 || !waitFor([&] {
            const auto name = list->item(1)->text();
            return !name.isEmpty() && name != id && name == list->item(3)->text() &&
                   !list->item(1)->data(Qt::DecorationRole).value<QImage>().isNull() &&
                   !list->item(3)->data(Qt::DecorationRole).value<QImage>().isNull();
        }, 15000)) {
        qWarning("Menu portrait or anchor name missing");
        return 5;
    }
    popup->grab().save(shell.store.root + "/room-menu.png");
    arrow->click();
    if (QApplication::activePopupWidget())
        return 5;
    toggle->click();
    if (!waitFor([&] { return favorite->height() > compact; }))
        return 5;
    const int expanded = favorite->height();
    if (!decodedThumbnail(RoomImage::Cover)) {
        qWarning("Room cover failed to load");
        return 5;
    }
    shell.grab().save(shell.store.root + "/covers.png");
    shell.store.disk.drain();
    QFile config(shell.store.root + "/config.toml");
    if (!config.open(QIODevice::ReadOnly) || !config.readAll().contains("homeRoomCovers = true"))
        return 5;
    toggle->click();
    if (!waitFor([&] { return favorite->height() == compact; }) || !chooseFavoriteAction(favorite, "取消收藏") ||
        !cards(0).isEmpty() || shell.isRoomFavorite(id))
        return 5;

    pages->setCurrentIndex(1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (cards(1).size() != 1)
        return 5;
    cards(1).first()->click();
    auto room = shell.active();
    if (!room || room->id != id)
        return 5;
    if (!waitFor([&] { return !room->name.isEmpty(); }, 15000))
        return 5;
    emit room->player->moved();
    bool hoverVerified = false;
    for (auto overlay : room->findChildren<QLabel *>("overlay")) {
        const auto text = overlay->text();
        if (overlay->isVisible() && text.contains(room->name) && text.contains(room->title) && text.contains(state))
            hoverVerified = true;
    }
    if (!hoverVerified)
        return 5;
    auto star = room->findChild<QPushButton *>("favorite");
    if (!star || star->isChecked() || star->icon().isNull() || star->accessibleName() != "添加收藏")
        return 5;
    star->click();
    shell.discovery();
    pages = shell.home->findChild<QTabWidget *>();
    if (!pages || pages->currentIndex() != 0)
        return 5;
    pages->setCurrentIndex(1);
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QPushButton *clear = nullptr;
    for (auto button : pages->widget(1)->findChildren<QPushButton *>())
        if (button->text() == "清除观看记录")
            clear = button;
    if (!clear || pages->currentIndex() != 1)
        return 5;
    clear->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    if (!cards(1).isEmpty() || pages->currentIndex() != 1 ||
        !shell.store.rows("SELECT id FROM rooms WHERE visited>0").isEmpty())
        return 5;
    pages->setCurrentIndex(0);
    if (cards(0).size() != 1 || !star->isChecked() || star->accessibleName() != "取消收藏" ||
        !chooseFavoriteAction(cards(0).first(), "取消收藏") || star->isChecked() || shell.isRoomFavorite(id) ||
        !cards(0).isEmpty())
        return 5;
    qInfo() << "Favorite menu, room star, portrait, cover and saved preference verified. Card heights:"
            << compact << expanded;
    shell.close();
    return 0;
}
