#pragma once
#include <QIcon>
#include <QPushButton>

// All marks use a 24-unit grid. The same artwork is used by buttons, tabs and delegates.
enum class Icon {
    Home, Add, Close, Minimize, Maximize, Restore, Library, Settings, Account, History, Search,
    Play, Pause, Sound, Muted, Camera, Record, Stop, Down, Left, Right, Forward, Refresh, Signal,
    Star, StarFilled, Follow, Chat, ChatOff, Fullscreen, ExitFullscreen, Smile, Send, Medal, Lock, Snow,
    Folder, Video, Trash, Copy, Pin, Keyboard, Check, Qr, Live, Dot, Sun, Moon, AutoDanmaku, Import
};
namespace ink {
bool isDark();
// Keep both tones in vector icons so existing tabs and buttons can repaint in place.
struct Color {
    QRgb light, dark;
    constexpr Color(QRgb value) : light(value), dark(value) {}
    constexpr Color(QRgb light, QRgb dark) : light(light), dark(dark) {}
    QColor get() const { return QColor::fromRgb(isDark() ? dark : light); }
};
inline constexpr QRgb navy = 0xff383755, mint = 0xff54f3d7, teal = 0xff00877f;
inline constexpr Color text{navy, 0xeef1ff}, muted{0x626680, 0xb6bbd5}, accent{0x00776f, mint};
inline constexpr Color canvas{0xf2f4fb, 0x17182b}, panel{0xffffff, 0x24243b}, raised{0xeceff8, 0x353653};
inline constexpr Color border{0xd3d8e9, 0x454764}, hover{0xe0e6f5, 0x494b6e}, selected{0xc5f6ee, 0x314e5b};
inline constexpr Color track{0xd2d8ea, 0x555977}, shadow{0xc9cde4, 0x161729}, focus{0x009b91, mint};
inline constexpr Color washStart{0xd9f9f8, 0x1b3541}, washMiddle{0xf7f7ff, 0x1d2038}, washEnd{0xe6e3ff, 0x2f2b51};
inline constexpr Color coral{0xbf3457, 0xff8299}, yellow{0x986000, 0xffdb54};
}
QIcon icon(Icon mark, ink::Color color = ink::text);
void paintIcon(QPainter &p, Icon mark, QRectF bounds, QColor color);
QPushButton *iconButton(Icon mark, QString title, int extent = 34, int size = 20, ink::Color color = ink::text);
void setButtonIcon(QPushButton *button, Icon mark, const QString &title, ink::Color color = ink::text);
