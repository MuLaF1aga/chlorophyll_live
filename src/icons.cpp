#include "icons.h"
#include <QIconEngine>
#include <QPainter>
#include <QPainterPath>

void paintIcon(QPainter &p, Icon mark, QRectF bounds, QColor color) {
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    const auto scale = std::min(bounds.width(), bounds.height()) / 24.;
    p.translate(bounds.center());
    p.scale(scale, scale);
    p.translate(-12, -12);
    const QPen stroke(color, 2.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(stroke);
    p.setBrush(Qt::NoBrush);
    auto line = [&](qreal x, qreal y, qreal u, qreal v) { p.drawLine(QLineF(x, y, u, v)); };
    auto path = [&](QPolygonF points) { p.drawPolyline(points); };
    auto solid = [&](QPolygonF points) {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPolygon(points);
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
    };
    auto box = [&](QRectF r, qreal radius = 2) { p.drawRoundedRect(r, radius, radius); };
    auto circle = [&](qreal x, qreal y, qreal r) { p.drawEllipse(QPointF(x, y), r, r); };
    auto dot = [&](qreal x, qreal y, qreal r) {
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        circle(x, y, r);
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
    };
    switch (mark) {
    case Icon::Home:
        solid({{1, 11}, {12, 1.8}, {23, 11}, {20, 11}, {20, 21}, {14.5, 21}, {14.5, 14},
               {9.5, 14}, {9.5, 21}, {4, 21}, {4, 11}});
        break;
    case Icon::Add: line(4, 12, 20, 12); line(12, 4, 12, 20); break;
    case Icon::Close: line(5, 5, 19, 19); line(5, 19, 19, 5); break;
    case Icon::Minimize: line(4, 12, 20, 12); break;
    case Icon::Sun:
        circle(12, 12, 4.6);
        p.translate(12, 12);
        for (int i = 0; i < 8; ++i) {
            line(0, 8, 0, 10.2);
            p.rotate(45);
        }
        break;
    case Icon::Moon: {
        QPainterPath crescent;
        crescent.moveTo(10, 2.8);
        crescent.cubicTo(5.8, 3.7, 2.7, 7.4, 2.7, 12);
        crescent.cubicTo(2.7, 23.4, 18.6, 24.8, 21.2, 14);
        crescent.cubicTo(13.8, 17.5, 6.5, 10.2, 10, 2.8);
        p.drawPath(crescent);
        line(17.5, 3.5, 17.5, 8.5);
        line(15, 6, 20, 6);
        break;
    }
    case Icon::Maximize: box({4, 4, 16, 16}, 1); break;
    case Icon::Restore:
        box({3, 8, 13, 13}, 1);
        path({{8, 4}, {8, 3}, {21, 3}, {21, 16}, {20, 16}});
        break;
    case Icon::Library:
        line(7, 3, 17, 3);
        line(5, 6.5, 19, 6.5);
        box({2.5, 10, 19, 11}, 2);
        solid({{10, 12}, {16, 15.5}, {10, 19}});
        break;
    case Icon::Settings: {
        QPainterPath gear;
        gear.addEllipse(QPointF(12, 12), 8, 8);
        gear.addEllipse(QPointF(12, 12), 3.6, 3.6);
        p.fillPath(gear, color);
        p.translate(12, 12);
        for (int i = 0; i < 8; ++i) {
            solid({{-2.7, -7}, {-1.9, -10.6}, {1.9, -10.6}, {2.7, -7}});
            p.rotate(45);
        }
        break;
    }
    case Icon::Account: {
        circle(12, 7.5, 4.3);
        QPainterPath shoulders;
        shoulders.moveTo(3.5, 21);
        shoulders.cubicTo(4, 12, 20, 12, 20.5, 21);
        p.drawPath(shoulders);
        break;
    }
    case Icon::History:
        p.drawArc(QRectF(3, 3, 18, 18), 180 * 16, -324 * 16);
        path({{1, 7}, {3, 12}, {8, 10}});
        path({{12, 7}, {12, 12}, {15, 14}});
        break;
    case Icon::Search: circle(10.25, 10.25, 7.2); line(15.5, 15.5, 21, 21); break;
    case Icon::Play:
        p.setBrush(color);
        p.drawPolygon(QPolygonF{{5.7, 3.5}, {20, 12}, {5.7, 20.5}});
        break;
    case Icon::Pause:
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        box({5, 3, 5, 18}, 1.2);
        box({14, 3, 5, 18}, 1.2);
        break;
    case Icon::Sound:
    case Icon::Muted:
        solid({{1, 8.5}, {5.5, 8.5}, {12, 3.2}, {12, 20.8}, {5.5, 15.5}, {1, 15.5}});
        if (mark == Icon::Sound) {
            p.drawArc(QRectF(6, 6, 11, 12), -45 * 16, 90 * 16);
            p.drawArc(QRectF(0.5, 1.5, 21, 21), -45 * 16, 90 * 16);
        } else {
            line(16, 9, 22, 15);
            line(16, 15, 22, 9);
        }
        break;
    case Icon::Camera:
        path({{2, 9}, {2, 7}, {7, 7}, {9, 4}, {15, 4}, {17, 7}, {22, 7}, {22, 20}, {2, 20}, {2, 9}});
        circle(12, 13, 4);
        break;
    case Icon::Record: circle(12, 12, 9.5); dot(12, 12, 5.5); break;
    case Icon::Stop: p.setBrush(color); box({5, 5, 14, 14}, 1); break;
    case Icon::Down: path({{5, 9}, {12, 16}, {19, 9}}); break;
    case Icon::Left: path({{15, 5}, {8, 12}, {15, 19}}); break;
    case Icon::Right: path({{9, 5}, {16, 12}, {9, 19}}); break;
    case Icon::Forward:
        solid({{2, 5}, {12, 12}, {2, 19}});
        solid({{12, 5}, {22, 12}, {12, 19}});
        break;
    case Icon::Refresh:
        p.drawArc(QRectF(3, 3, 18, 18), 42 * 16, 292 * 16);
        path({{14, 7}, {20, 7}, {20, 1.5}});
        break;
    case Icon::Signal:
        for (int i = 0; i < 4; ++i)
            p.fillRect(QRectF(3 + i * 5, 15 - i * 4, 3, 5 + i * 4), color);
        break;
    case Icon::Star:
    case Icon::StarFilled:
        if (mark == Icon::StarFilled)
            p.setBrush(color);
        p.drawPolygon(QPolygonF{{12, 2}, {15.2, 8.4}, {22, 9.6}, {17, 14.7}, {18.2, 21.5}, {12, 18.2},
                                {5.8, 21.5}, {7, 14.7}, {2, 9.6}, {8.8, 8.4}});
        break;
    case Icon::Follow: {
        QPainterPath heart;
        heart.moveTo(12, 21);
        heart.cubicTo(9, 18.5, 2, 14, 2, 8.5);
        heart.cubicTo(2, 2.5, 9, 1, 12, 6);
        heart.cubicTo(15, 1, 22, 2.5, 22, 8.5);
        heart.cubicTo(22, 14, 15, 18.5, 12, 21);
        p.fillPath(heart, color);
        break;
    }
    case Icon::Chat:
    case Icon::ChatOff:
        path({{3, 4}, {21, 4}, {21, 17}, {11, 17}, {6, 21}, {6, 17}, {3, 17}, {3, 4}});
        if (mark == Icon::ChatOff)
            line(2, 2, 22, 22);
        else
            for (int x : {8, 12, 16})
                dot(x, 10.5, 1.3);
        break;
    case Icon::Fullscreen:
    case Icon::ExitFullscreen:
        p.translate(12, 12);
        for (int i = 0; i < 4; ++i) {
            if (mark == Icon::Fullscreen)
                path({{-9, -3.5}, {-9, -9}, {-3.5, -9}});
            else
                path({{-4, -10}, {-4, -4}, {-10, -4}});
            p.rotate(90);
        }
        break;
    case Icon::Send:
        solid({{1, 10}, {23, 2}, {15, 23}, {11, 14}, {18, 7}, {9, 12.5}});
        break;
    case Icon::Smile:
    case Icon::AutoDanmaku:
        p.setPen(QPen(color, 1.8));
        circle(12, 12, 10.5);
        if (mark == Icon::Smile) {
            dot(8.5, 9.5, 1.3);
            dot(15.5, 9.5, 1.3);
            p.drawArc(QRectF(7, 7, 10, 10), 214 * 16, 112 * 16);
            break;
        }
        // Draw 車 on the same grid as the ring, independent of installed fonts.
        p.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        line(6.8, 6.5, 17.2, 6.5);
        box({7.5, 9.2, 9, 5.4}, 0.5);
        line(7.5, 11.9, 16.5, 11.9);
        line(6.2, 17.3, 17.8, 17.3);
        line(12, 4.8, 12, 19.4);
        break;
    case Icon::Import:
        line(12, 2.5, 12, 15);
        path({{7, 10}, {12, 15}, {17, 10}});
        path({{3, 14}, {3, 20.5}, {21, 20.5}, {21, 14}});
        break;
    case Icon::Medal:
        circle(12, 9, 6.7);
        dot(12, 9, 2.8);
        path({{7, 14}, {6, 22}, {12, 19}, {18, 22}, {17, 14}});
        break;
    case Icon::Lock:
        box({4, 10, 16, 11}, 1.5);
        p.drawArc(QRectF(7, 2, 10, 14), 0, 180 * 16);
        line(12, 14, 12, 17);
        break;
    case Icon::Snow:
        p.translate(12, 12);
        for (int i = 0; i < 6; ++i) {
            line(0, 0, 0, 10);
            path({{-3, 7}, {0, 5}, {3, 7}});
            p.rotate(60);
        }
        break;
    case Icon::Folder:
        path({{2, 20}, {2, 4}, {9, 4}, {11, 7}, {21, 7}, {21, 11}});
        p.drawPolygon(QPolygonF{{2, 20}, {5, 11}, {22, 11}, {19, 20}});
        break;
    case Icon::Video:
        box({2, 4, 20, 16}, 2);
        solid({{10, 8}, {16, 12}, {10, 16}});
        break;
    case Icon::Trash:
        line(3, 6, 21, 6);
        line(9, 3, 15, 3);
        path({{5, 7}, {6, 21}, {18, 21}, {19, 7}});
        line(10, 10, 10, 17); line(14, 10, 14, 17);
        break;
    case Icon::Copy: box({8, 8, 13, 13}, 1); path({{4, 16}, {3, 16}, {3, 3}, {16, 3}, {16, 4}}); break;
    case Icon::Pin:
        solid({{11, 1}, {23, 13}, {19, 13}, {14, 17}, {14, 21}, {3, 10}, {7, 10}, {11, 5}});
        line(9, 15, 2, 22);
        break;
    case Icon::Keyboard:
        box({1.5, 5, 21, 14}, 2);
        for (int x : {6, 10, 14, 18})
            for (int y : {9, 12})
                dot(x, y, 1);
        line(8, 15.5, 16, 15.5);
        break;
    case Icon::Check: path({{3.5, 12}, {9, 18}, {20, 6}}); break;
    case Icon::Qr:
        for (auto pt : {QPointF(3, 3), QPointF(14, 3), QPointF(3, 14)})
            box(QRectF(pt, QSizeF(7, 7)), 0);
        path({{14, 14}, {17, 14}, {17, 17}, {21, 17}});
        line(14, 20, 14, 21); line(20, 21, 21, 21);
        break;
    case Icon::Live:
        for (int x : {4, 12, 20})
            line(x, 8, x, 16);
        for (int x : {8, 16})
            line(x, 4, x, 20);
        break;
    case Icon::Dot: dot(12, 12, 7.5); break;
    }
    p.restore();
}

namespace {
class VectorIcon final : public QIconEngine {
    Icon mark;
    ink::Color color;
  public:
    VectorIcon(Icon mark, ink::Color color) : mark(mark), color(color) {}
    QIconEngine *clone() const override { return new VectorIcon(mark, color); }
    void paint(QPainter *p, const QRect &r, QIcon::Mode mode, QIcon::State) override {
        auto fill = color.get();
        if (mode == QIcon::Disabled) {
            fill = ink::text.get();
            fill.setAlpha(120);
        }
        paintIcon(*p, mark, r, fill);
    }
    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override {
        return scaledPixmap(size, mode, state, 1);
    }
    QPixmap scaledPixmap(const QSize &size, QIcon::Mode mode, QIcon::State state, qreal scale) override {
        QPixmap out(size * scale);
        out.setDevicePixelRatio(scale);
        out.fill(Qt::transparent);
        QPainter p(&out);
        paint(&p, QRect(QPoint(), size), mode, state);
        return out;
    }
};
}
QIcon icon(Icon mark, ink::Color color) {
    return QIcon(new VectorIcon(mark, color));
}
void setButtonIcon(QPushButton *b, Icon mark, const QString &title, ink::Color color) {
    b->setIcon(icon(mark, color));
    b->setToolTip(title);
    b->setAccessibleName(title);
}
QPushButton *iconButton(Icon mark, QString title, int extent, int size, ink::Color color) {
    auto b = new QPushButton;
    b->setProperty("iconOnly", true);
    b->setFixedSize(extent, extent);
    b->setIconSize({size, size});
    b->setCursor(Qt::PointingHandCursor);
    b->setFocusPolicy(Qt::TabFocus);
    setButtonIcon(b, mark, title, color);
    return b;
}
