#include "theme.h"
#include "ui.h"

namespace {
bool darkMode = false;

// Stylesheet subcontrols still handle native hit testing. Paint the same chevron as the player menu.
class Selector final : public QComboBox {
  protected:
    void paintEvent(QPaintEvent *event) override {
        QComboBox::paintEvent(event);
        QStyleOptionComboBox option;
        initStyleOption(&option);
        const auto arrow = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxArrow, this);
        QPainter p(this);
        p.translate(QRectF(arrow).center());
        paintIcon(p, Icon::Down, {-8, -8, 16, 16}, ink::text.get());
    }
};

class Stepper final : public QSpinBox {
    void paintEvent(QPaintEvent *event) override {
        QSpinBox::paintEvent(event);
        QStyleOptionSpinBox option;
        initStyleOption(&option);
        QPainter p(this);
        for (auto control : {QStyle::SC_SpinBoxUp, QStyle::SC_SpinBoxDown}) {
            const bool up = control == QStyle::SC_SpinBoxUp;
            const auto arrow = style()->subControlRect(QStyle::CC_SpinBox, &option, control, this);
            p.save();
            p.translate(QRectF(arrow).center());
            if (up)
                p.rotate(180);
            if (!(option.stepEnabled & (up ? StepUpEnabled : StepDownEnabled)))
                p.setOpacity(.3);
            paintIcon(p, Icon::Down, {-7, -7, 14, 14}, ink::text.get());
            p.restore();
        }
    }
};

// Keep QCheckBox's keyboard, focus, accessibility and toggled() behaviour.
class Switch final : public QCheckBox {
    QVariantAnimation slide;
  public:
    explicit Switch(QString text) : QCheckBox(text) {
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        slide.setDuration(130);
        slide.setEasingCurve(QEasingCurve::OutCubic);
        connect(&slide, &QVariantAnimation::valueChanged, this, [this] { update(); });
        connect(this, &QCheckBox::toggled, this, [this](bool checked) {
            const auto from = slide.state() == QAbstractAnimation::Running ? slide.currentValue() : QVariant(double(!checked));
            slide.stop();
            if (!isVisible() || !style()->styleHint(QStyle::SH_Widget_Animate, nullptr, this))
                return;
            slide.setStartValue(from);
            slide.setEndValue(double(checked));
            slide.start();
        });
    }
    QSize sizeHint() const override {
        return {38 + (text().isEmpty() ? 0 : 7 + fontMetrics().horizontalAdvance(text())),
                std::max({minimumHeight(), 28, fontMetrics().height() + 6})};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }
  protected:
    bool hitButton(const QPoint &pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (!isEnabled())
            p.setOpacity(.5);
        const qreal y = (height() - 18) / 2.;
        const bool dark = ink::isDark();
        const QColor active = dark ? ink::mint : ink::teal;
        const QColor track = isChecked() ? active : QColor(dark ? "#666886" : "#a9aec7");
        p.setPen(Qt::NoPen);
        p.setBrush(underMouse() ? track.lighter(110) : track);
        p.drawRoundedRect(QRectF(3, y, 32, 18), 9, 9);
        const qreal fraction = slide.state() == QAbstractAnimation::Running ? slide.currentValue().toDouble()
                                                                          : double(isChecked());
        const qreal x = 12 + 14 * fraction;
        p.setBrush(dark && isChecked() ? QColor(ink::navy) : Qt::white);
        p.drawEllipse(QPointF(x, y + 9), isDown() ? 6 : 7, 7);
        if (isChecked())
            paintIcon(p, Icon::Check, {x - 5, y + 4, 10, 10}, active);
        if (hasFocus()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(active, 1.5));
            p.drawRoundedRect(QRectF(1, y - 2, 36, 22), 11, 11);
        }
        p.setPen(ink::text.get());
        p.drawText(rect().adjusted(42, 0, 0, 0), Qt::AlignVCenter | Qt::AlignLeft, text());
    }
};
}
QComboBox *comboBox() {
    return new Selector;
}
QSpinBox *spinBox() {
    return new Stepper;
}
QCheckBox *toggleSwitch(QString text) {
    return new Switch(text);
}

QWidget *dialogHeading(Icon mark, QString title) {
    auto host = new QWidget;
    auto row = new QHBoxLayout(host);
    row->setContentsMargins(0, 0, 0, 8);
    auto image = new QLabel;
    image->setObjectName("headingIcon");
    image->setFixedSize(36, 36);
    image->setAlignment(Qt::AlignCenter);
    image->setPixmap(icon(mark, ink::mint).pixmap({22, 22}, host->devicePixelRatioF()));
    row->addWidget(image);
    row->addWidget(label(title, "title"));
    auto rule = new QFrame;
    rule->setObjectName("headingRule");
    rule->setFixedHeight(4);
    row->addWidget(rule, 1);
    return host;
}

bool ink::isDark() {
    return darkMode;
}

void setLabelTone(QLabel *label, const QString &tone) {
    if (label->property("tone") == tone)
        return;
    label->setProperty("tone", tone);
    label->style()->unpolish(label);
    label->style()->polish(label);
    label->update();
}

void theme(QApplication &app, bool dark) {
    app.setStyle("Fusion");
    app.setFont(QFont("Microsoft YaHei UI", 10));
    setDarkMode(dark);
}

void setDarkMode(bool dark) {
    darkMode = dark;
    qApp->styleHints()->setColorScheme(dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
    const ink::Color field{0xffffff, 0x1b1c30}, disabled{0x82879e, 0x969bb5}, placeholder{0x717690, 0xa3a8c7};
    QPalette palette;
    palette.setColor(QPalette::Window, ink::canvas.get());
    palette.setColor(QPalette::Base, field.get());
    palette.setColor(QPalette::AlternateBase, ink::raised.get());
    palette.setColor(QPalette::Button, ink::panel.get());
    palette.setColor(QPalette::Highlight, ink::selected.get());
    palette.setColor(QPalette::HighlightedText, ink::text.get());
    palette.setColor(QPalette::PlaceholderText, placeholder.get());
    palette.setColor(QPalette::ToolTipBase, ink::panel.get());
    palette.setColor(QPalette::ToolTipText, ink::text.get());
    palette.setColor(QPalette::Link, ink::accent.get());
    palette.setColor(QPalette::Accent, ink::accent.get());
    for (auto role : {QPalette::Text, QPalette::ButtonText, QPalette::WindowText}) {
        palette.setColor(role, ink::text.get());
        palette.setColor(QPalette::Disabled, role, disabled.get());
    }
    qApp->setPalette(palette);

    QString sheet = R"q(
QMainWindow,QDialog,QStatusBar { background:@canvas; color:@text; }
QLabel { background:transparent; color:@text; }
QLabel#title { font-size:23px; font-weight:bold; }
QLabel#headingIcon { background:#383755; border-radius:9px; border-bottom:3px solid #31d9c1; }
QFrame#headingRule { background:qlineargradient(x1:0,y1:0,x2:1,y2:0,stop:0 #63efd9,stop:0.19 #63efd9,stop:0.192 @border,stop:1 @border); }
QLabel#emptyTitle { font-size:19px; font-weight:bold; }
QLabel#section { font-weight:bold; font-size:16px; margin:6px 0 3px 0; padding-left:9px; border-left:4px solid #11c7b2; }
QLabel#muted { color:@muted; font-size:13px; }
QLabel[tone="idle"] { color:@muted; }
QLabel[tone="success"] { color:@accent; }
QLabel[tone="running"] { color:@accent; font-weight:bold; }
QLabel[tone="warning"] { color:@warning; }
QLabel[tone="error"] { color:@error; }
QPushButton { color:@text; background:@button; border:1px solid @border; border-bottom:3px solid @shadow;
              border-radius:7px; padding:6px 12px; font-weight:bold; }
QPushButton:hover { background:@tint; border-color:@focus; }
QPushButton:focus { border-color:@focus; }
QPushButton:checked { color:@accent; background:@selected; border-color:@focus; }
QPushButton:pressed { background:@selected; padding-top:8px; padding-bottom:4px; }
QPushButton:disabled,QPushButton#accent:disabled { color:@disabled; background:@raised; border-color:@border; }
QPushButton#accent { background:#59f1d6; border-color:#1eb9a8; color:#292c4c; }
QPushButton#accent:hover { background:#88ffea; }
QLineEdit,QPlainTextEdit,QSpinBox,QKeySequenceEdit,QComboBox {
    background:@field; color:@text; border:1px solid @outline; border-radius:7px; padding:7px 9px;
    selection-background-color:@selected; selection-color:@text; placeholder-text-color:@placeholder;
}
QLineEdit:focus,QPlainTextEdit:focus,QSpinBox:focus,QComboBox:focus { border-color:@focus; }
QSpinBox QLineEdit,QKeySequenceEdit QLineEdit { padding:0; border:0; }
QComboBox { padding-right:28px; }
QComboBox::drop-down { border:0; background:transparent; width:26px; }
QComboBox::down-arrow { image:none; }
QSpinBox { padding-right:28px; }
QSpinBox::up-button,QSpinBox::down-button { width:24px; border:0; background:@raised; }
QSpinBox::up-button { subcontrol-position:top right; border-top-right-radius:6px; }
QSpinBox::down-button { subcontrol-position:bottom right; border-bottom-right-radius:6px; }
QSpinBox::up-button:hover,QSpinBox::down-button:hover { background:@selected; }
QSpinBox::up-arrow,QSpinBox::down-arrow { image:none; }
QAbstractItemView,QScrollArea { background:@panel; color:@text; border:0; border-radius:8px; outline:0; }
QHeaderView::section { background:@raised; padding:10px; color:@text; border:0; font-weight:bold; }
QHeaderView::section:first { border-top-left-radius:8px; }
QHeaderView::section:last { border-top-right-radius:8px; }
QTreeView::item,QListWidget#settingsNav::item { padding:10px; }
QTreeView::item:hover,QListWidget#settingsNav::item:hover { background:@tint; }
QAbstractItemView::item:selected { background:@selected; color:@text; }
QListWidget#settingsNav { background:transparent; }
QListWidget#settingsNav::item { border-radius:6px; margin-bottom:5px; font-weight:bold; }
QListWidget#settingsNav::item:selected { background:@selected; border-bottom:3px solid #33c3b2; }
QWidget#settingsPage { background:@panel; border-radius:10px; }
QTabWidget::pane { background:@panel; border:0; border-radius:8px; }
QTabBar::tab { background:@raised; color:@muted; padding:8px 13px; margin-right:4px; border-radius:6px; font-weight:bold; }
QTabBar::tab:hover { background:@hover; }
QTabBar::tab:selected { background:@selected; color:@text; }
QMenu,QToolTip { background:@panel; color:@text; border:1px solid @outline; padding:6px; }
QMenu::item { padding:7px 19px 7px 29px; border-radius:5px; }
QMenu::item:selected { color:@accent; background:@tint; }
QMenu::item:disabled { color:@disabled; }
QMenu::separator { height:1px; background:@border; margin:4px; }
QScrollBar:vertical { background:transparent; width:8px; margin:0; }
QScrollBar::handle:vertical { background:#858ba7; border-radius:4px; min-height:22px; }
QScrollBar::handle:vertical:hover { background:#36bdad; }
QScrollBar::add-line:vertical,QScrollBar::sub-line:vertical { height:0; }
QScrollBar::add-page:vertical,QScrollBar::sub-page:vertical { background:transparent; }

QWidget#chrome { background:@chrome; border-bottom:1px solid @border; }
QWidget#chrome QPushButton { color:@text; background:transparent; border:0; padding:5px 9px; }
QWidget#chrome QPushButton:hover { background:@hover; }
QWidget#chrome QPushButton:focus { border:1px solid @focus; }
QWidget#chrome QPushButton:pressed { background:@selected; }
QWidget#chrome QPushButton#account { background:@tab; padding:5px 12px; }
QWidget#chrome QPushButton#account:hover { background:@hover; }
QWidget#chrome QPushButton#closeWindow:hover { background:@close; }
QTabBar#roomTabs::tab { background:@tab; color:@muted; padding:5px 6px; margin-right:3px;
                        border-radius:6px; border-bottom:2px solid transparent; font-weight:normal; }
QTabBar#roomTabs::tab:hover { background:@hover; }
QTabBar#roomTabs::tab:selected { background:@active; color:@text; border-bottom-color:@focus; }
QTabBar#roomTabs QToolButton { background:@chrome; color:@text; border:none; }
QTabBar#roomTabs QToolButton:hover { background:@hover; }
QTabWidget#homeTabs::pane { background:transparent; border:0; }
QScrollArea#homeScroll,QScrollArea#homeScroll > QWidget > QWidget { background:transparent; }
QLineEdit#roomQuery { font-size:15px; background:transparent; border:0; padding:0 4px; }
QPushButton#card { background:transparent; border:0; padding:0; font-weight:normal; }

QFrame#panel,QFrame#chatPanel { background:@panel; border:1px solid @border; border-radius:9px; }
QFrame#panel QLabel#muted,QFrame#chatPanel QLabel#muted { font-size:12px; }
QWidget#video { background:#0c0d18; }
QFrame#panel QLabel#overlay { background:rgba(27,28,51,218); color:white; border-radius:5px; border-left:3px solid #54f3d7; padding:8px 12px; margin:10px; }
QFrame#panel QPushButton,QFrame#chatPanel QPushButton {
    color:@text; background:@raised; border:0; border-radius:6px; padding:6px 9px;
}
QFrame#panel QPushButton:hover,QFrame#chatPanel QPushButton:hover { background:@hover; }
QFrame#panel QPushButton:pressed,QFrame#chatPanel QPushButton:pressed { background:@active; }
QFrame#panel QPushButton:checked,QFrame#chatPanel QPushButton:checked { color:@accent; background:@selected; }
QFrame#panel QPushButton:disabled,QFrame#chatPanel QPushButton:disabled { color:@disabled; background:@canvas; }
QFrame#panel QPushButton:focus,QFrame#chatPanel QPushButton:focus { border:1px solid @focus; }
QWidget#chrome QPushButton[iconOnly="true"],QFrame#panel QPushButton[iconOnly="true"],QFrame#chatPanel QPushButton[iconOnly="true"] { padding:0; }
QFrame#panel QPushButton[iconOnly="true"]:!hover:!checked,QFrame#chatPanel QPushButton[iconOnly="true"]:!hover:!checked { background:transparent; }
QFrame#panel QPushButton#playPause { background:#54f3d7; border-bottom:3px solid #12baaa; border-radius:10px; }
QFrame#panel QPushButton#playPause:hover { background:#91ffec; }
QFrame#panel QPushButton#playPause:disabled { background:@track; border-bottom-color:@outline; }
QFrame#panel QPushButton#playPause:pressed { background:#2bd6c2; border-bottom:0; }
QFrame#panel QPushButton#liveEdge { color:@accent; background:@tint; }
QFrame#panel QPushButton#liveEdge:hover { background:@selected; }
QFrame#panel QPushButton#catchUp { background:@raised; border:1px solid @outline; }
QFrame#panel QPushButton#catchUp:hover:enabled { background:@hover; border-color:@focus; }
QFrame#panel QPushButton[recording="true"] { background:#be3457; color:white; }
QFrame#panel QPushButton[recording="true"]:hover { background:#d33b62; }
QFrame#panel QPushButton#shotToast { color:white; background:rgba(43,45,70,230); border:1px solid #54f3d7; padding:7px; margin:10px; }
QFrame#panel QLabel#clock { font-family:Consolas; font-weight:bold; font-size:13px; }
QFrame#chatPanel QPushButton#filter { padding:7px 5px; color:@muted; background:@raised; }
QFrame#chatPanel QPushButton#filter:checked { background:#54f3d7; color:#24243b; }
QFrame#chatPanel QPushButton#filter:hover { border-bottom:2px solid @focus; padding-bottom:5px; }
QFrame#chatPanel QPushButton#pendingEmote { color:@accent; padding:6px 26px; }
QFrame#chatPanel QPushButton#fanMedal { padding:6px 3px; }
QFrame#chatPanel QPushButton#send { padding:6px; }
QFrame#chatPanel QPushButton#send:enabled,QFrame#chatPanel QPushButton#unread { background:#54f3d7; color:#24243b; }
QFrame#chatPanel QPushButton#send:enabled:hover,QFrame#chatPanel QPushButton#unread:hover { background:#92ffef; }
QFrame#chatPanel QLineEdit,QFrame#chatPanel QComboBox { padding:6px; border-radius:6px; }
QFrame#chatPanel QComboBox { padding-right:28px; }
QFrame#chatPanel QLineEdit:disabled { color:@disabled; background:@canvas; }
QFrame#chatPanel QTabBar::tab { padding:6px 9px; }
QFrame#chatPanel QTabBar::tab:selected { background:#54f3d7; color:#24243b; }
QSlider::groove:horizontal { height:4px; background:@track; border-radius:2px; }
QSlider::sub-page:horizontal { background:@focus; border-radius:2px; }
QSlider::handle:horizontal { width:12px; margin:-4px 0; border-radius:6px; background:@text; }
QSlider::handle:horizontal:hover { background:@focus; }
)q";
    auto bind = [&](const char *token, ink::Color color) { sheet.replace(token, color.get().name()); };
    bind("@canvas", ink::canvas);
    bind("@panel", ink::panel);
    bind("@raised", ink::raised);
    bind("@text", ink::text);
    bind("@muted", ink::muted);
    bind("@accent", ink::accent);
    bind("@border", ink::border);
    bind("@selected", ink::selected);
    bind("@hover", ink::hover);
    bind("@warning", ink::yellow);
    bind("@error", ink::coral);
    bind("@field", field);
    bind("@disabled", disabled);
    bind("@placeholder", placeholder);
    bind("@button", {0xffffff, 0x353653});
    bind("@shadow", ink::shadow);
    bind("@outline", {0xc1c8de, 0x545875});
    bind("@focus", ink::focus);
    bind("@tint", {0xe0faf6, 0x2d454f});
    bind("@chrome", {0xffffff, 0x30314e});
    bind("@tab", {0xeff1f9, 0x24253e});
    bind("@active", {0xd8f6f2, 0x505171});
    bind("@close", {0xffc9d2, 0xd84362});
    bind("@track", ink::track);
    qApp->setStyleSheet(sheet);
}
