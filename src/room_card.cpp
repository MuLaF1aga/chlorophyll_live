#include "room_card.h"
#include <QPainterPath>
#include "icons.h"
#include <QPainter>

namespace {
constexpr int faceSize = 38;
constexpr int shadowDepth = 4;
}

RoomCard::RoomCard(Api &api, const QVariantMap &room, bool covers, bool refreshTitle)
    : api(api), id(room.value("id").toString()), title(room.value("title").toString()),
      faceUrl(room.value("face").toString()), coverUrl(room.value("cover").toString()), refreshTitle(refreshTitle) {
    const auto name = room.value("uname").toString();
    if (title.isEmpty())
        title = name.isEmpty() ? "直播间 " + id : name;
    detail = name.isEmpty() ? "房间 " + id : name + "  ·  " + id;
    liveStatus.status = room.value("live_status", -1).toInt();
    updateText();
    connect(&ticker, &QTimer::timeout, this, [this] {
        if (visibleRegion().isEmpty())
            ticker.stop();
        else
            refreshStatus();
    });
    setCursor(Qt::PointingHandCursor);
    setObjectName("card");
    setProperty("roomId", id);
    setCoverVisible(covers);
    if (refreshTitle)
        QTimer::singleShot(0, this, &RoomCard::refreshStatus);
}

void RoomCard::refreshStatus() {
    if (nextLookup.hasExpired()) {
        nextLookup.setRemainingTime(60000);
        api.roomInfo(this, id, [this](QJsonObject reply, QString error) {
            const auto data = reply["data"].toObject();
            const auto nextTitle = data["title"].toString();
            if (refreshTitle && error.isEmpty() && !nextTitle.isEmpty())
                title = nextTitle;
            liveStatus = error.isEmpty() ? RoomLiveStatus::fromInfo(data) : RoomLiveStatus{};
            nextLookup.setRemainingTime(error.isEmpty() ? 60000 : 15000);
            updateText();
        }, true);
    }
    updateText();
}

void RoomCard::updateText() {
    const auto state = liveStatus.text();
    const auto display = title + '\n' + detail + (state.isEmpty() ? QString() : "  ·  " + state);
    if (state == statusText && display == text())
        return;
    statusText = state;
    setText(display);
    setToolTip(text() + "\n右键管理收藏");
    update();
}

int RoomCard::footerHeight() const {
    return std::max(62, fontMetrics().height() * 2 + 18) + shadowDepth;
}

void RoomCard::setCoverVisible(bool visible) {
    showCover = visible;
    QSizePolicy policy(QSizePolicy::Ignored, visible ? QSizePolicy::Preferred : QSizePolicy::Fixed);
    policy.setHeightForWidth(visible);
    setSizePolicy(policy);
    updateGeometry();
    update();
}

int RoomCard::heightForWidth(int width) const {
    return footerHeight() + (showCover ? std::max(0, width - 2) * 9 / 16 : 0);
}

QSize RoomCard::sizeHint() const {
    return {280, heightForWidth(280)};
}

QSize RoomCard::minimumSizeHint() const {
    return {0, footerHeight()};
}

void RoomCard::paintEvent(QPaintEvent *) {
    // Load artwork and keep the clock ticking while the card is exposed.
    if (!ticker.isActive()) {
        ticker.start(1000);
        refreshStatus();
    }
    if (!faceRequested) {
        faceRequested = true;
        api.roomThumbnail(this, id, RoomImage::Portrait, faceUrl, [this](QImage image) {
            face = std::move(image);
            update();
        });
    }
    if (showCover && !coverRequested) {
        coverRequested = true;
        api.roomThumbnail(this, id, RoomImage::Cover, coverUrl, [this](QImage image) {
            cover = std::move(image);
            update();
        });
    }

    QPainter p(this);
    p.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    const bool hot = underMouse() || hasFocus();
    const QRectF frame = QRectF(rect()).adjusted(1.5, 1.5, -1.5, -shadowDepth - 1.5);
    QPainterPath outline;
    outline.addRoundedRect(frame, 10, 10);
    p.fillPath(outline.translated(0, shadowDepth), hot ? ink::focus.get() : ink::shadow.get());
    if (isDown())
        p.translate(0, shadowDepth - 1);
    p.fillPath(outline, hot ? ink::Color{0xf3fffd, 0x293d4e}.get() : ink::panel.get());
    const int top = height() - footerHeight();
    if (showCover && top > 0) {
        const QRect banner(1, 1, width() - 2, top);
        p.save();
        p.setClipPath(outline);
        if (cover.isNull()) {
            QLinearGradient tint(banner.topLeft(), banner.bottomRight());
            tint.setColorAt(0, ink::washStart.get());
            tint.setColorAt(1, ink::washEnd.get());
            p.fillRect(banner, tint);
            paintIcon(p, Icon::Video, QRectF(banner.center() - QPoint(18, 18), QSize(36, 36)), QColor("#9099bd"));
        } else {
            const QSize crop = banner.size().scaled(cover.size(), Qt::KeepAspectRatio);
            const QRect source(QPoint((cover.width() - crop.width()) / 2, (cover.height() - crop.height()) / 2), crop);
            p.drawImage(banner, cover, source);
        }
        p.restore();
    }
    p.strokePath(outline, QPen(hot ? ink::focus.get() : ink::border.get(), hot ? 2.5 : 1));
    const int band = footerHeight() - shadowDepth;
    const QRect avatar(12, top + (band - faceSize) / 2, faceSize, faceSize);
    QPainterPath circle;
    circle.addEllipse(avatar);
    p.save();
    p.setClipPath(circle);
    if (face.isNull()) {
        p.fillPath(circle, ink::raised.get());
        paintIcon(p, Icon::Account, avatar.adjusted(7, 7, -7, -7), QColor("#858bad"));
    } else {
        p.drawImage(avatar, face);
    }
    p.restore();

    auto bold = font(), small = font();
    bold.setBold(true);
    small.setPixelSize(std::max(12, fontInfo().pixelSize() - 2));
    const int left = avatar.right() + 11, span = std::max(0, width() - left - 12);
    const int titleHeight = QFontMetrics(bold).height();
    const int y = top + (band - titleHeight - 23) / 2;
    p.setFont(bold);
    p.setPen(ink::text.get());
    p.drawText(QRect(left, y, span, titleHeight), Qt::AlignVCenter | Qt::AlignLeft,
               p.fontMetrics().elidedText(title, Qt::ElideRight, span));
    p.setFont(small);
    const QRect line(left, y + titleHeight + 3, span, 20);
    int detailWidth = span;
    if (!statusText.isEmpty()) {
        const bool active = liveStatus.status == 1;
        const int extra = active ? 31 : 14;
        const int pill = std::min(span, p.fontMetrics().horizontalAdvance(statusText) + extra);
        const QRect state(line.right() - pill + 1, line.y(), pill, line.height());
        p.setPen(Qt::NoPen);
        p.setBrush(active ? ink::selected.get() : ink::raised.get());
        p.drawRoundedRect(state, 5, 5);
        p.setPen(active ? ink::accent.get() : ink::muted.get());
        if (active)
            paintIcon(p, Icon::Live, QRectF(state.left() + 6, state.top() + 3, 14, 14), p.pen().color());
        p.drawText(state.adjusted(extra - 7, 0, -7, 0), Qt::AlignCenter, statusText);
        detailWidth = std::max(0, span - pill - 6);
    }
    p.setPen(ink::muted.get());
    // Nickname-only search results already use the anchor name as their title.
    const auto caption = detail == title + "  ·  " + id ? "房间 " + id : detail;
    p.drawText(line, Qt::AlignVCenter | Qt::AlignLeft, p.fontMetrics().elidedText(caption, Qt::ElideRight, detailWidth));
}
