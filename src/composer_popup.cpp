#include "composer_popup.h"
#include "icons.h"

ComposerPopup::ComposerPopup(QWidget *side, QPushButton *button, QWidget *composer, QString title, QString refreshTip)
    : QFrame(side, Qt::Popup), anchor(button), composer(composer) {
    anchor->setCheckable(true);
    anchor->setProperty("opensComposerPopup", true);
    setObjectName("chatPanel");
    setAccessibleName(title);
    col = new QVBoxLayout(this);
    col->setSizeConstraint(QLayout::SetNoConstraint);
    col->setContentsMargins(6, 5, 6, 5);
    col->setSpacing(3);
    auto header = new QHBoxLayout;
    col->addLayout(header);
    header->addWidget(new QLabel(title), 1);
    reload = iconButton(Icon::Refresh, refreshTip, 26, 16);
    reload->setFocusPolicy(Qt::StrongFocus);
    header->addWidget(reload);
    auto close = iconButton(Icon::Close, "关闭" + title, 26, 16);
    close->setFocusPolicy(Qt::StrongFocus);
    header->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QWidget::hide);
}

void ComposerPopup::geometryAboveInput() {
    const auto top = composer->mapToGlobal(QPoint());
    const int available = top.y() - parentWidget()->mapToGlobal(QPoint()).y() - 4;
    const int height = std::clamp(available, 1, 360);
    setGeometry(top.x(), top.y() - height, composer->width(), height);
}

bool ComposerPopup::togglePopup() {
    if (isVisible()) {
        hide();
        return false;
    }
    if (auto other = dynamic_cast<ComposerPopup *>(QApplication::activePopupWidget()))
        other->hide();
    geometryAboveInput();
    qApp->installEventFilter(this);
    show();
    anchor->setChecked(true);
    return true;
}

void ComposerPopup::hideEvent(QHideEvent *event) {
    qApp->removeEventFilter(this);
    if (anchor) {
        anchor->setChecked(false);
        anchor->clearFocus();
        composer->clearFocus();
    }
    QFrame::hideEvent(event);
}

bool ComposerPopup::eventFilter(QObject *obj, QEvent *event) {
    if (!isVisible())
        return false;
    // Qt can replay an outside press on the opener after closing the popup. Handle
    // presses on either popup button once, before Qt decides whether to replay.
    if (event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        const auto pos = composer->mapFromGlobal(mouse->globalPosition().toPoint());
        auto *button = qobject_cast<QPushButton *>(composer->childAt(pos));
        if (mouse->button() == Qt::LeftButton && button && button->property("opensComposerPopup").toBool()) {
            mouse->accept();
            hide();
            if (button != anchor)
                button->click();
            return true;
        }
    }
    if (obj == composer) {
        if (event->type() == QEvent::Move || event->type() == QEvent::Resize)
            geometryAboveInput();
        else if (event->type() == QEvent::Hide)
            hide();
    }
    if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
        const auto key = static_cast<QKeyEvent *>(event)->key();
        if (event->type() == QEvent::ShortcutOverride &&
            (key == Qt::Key_Escape || key == Qt::Key_Space || (key >= Qt::Key_Left && key <= Qt::Key_Down))) {
            event->accept();
            return true;
        }
        if (key == Qt::Key_Escape && event->type() == QEvent::KeyPress) {
            hide();
            if (anchor)
                anchor->setFocus(Qt::PopupFocusReason);
            return true;
        }
    }
    return false;
}
