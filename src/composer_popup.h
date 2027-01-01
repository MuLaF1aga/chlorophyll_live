#pragma once
#include <QtWidgets>

class ComposerPopup : public QFrame {
  protected:
    ComposerPopup(QWidget *side, QPushButton *button, QWidget *composer, QString title, QString refreshTip);
    bool togglePopup();
    bool eventFilter(QObject *obj, QEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    QVBoxLayout *col;
    QPushButton *reload;

  private:
    void geometryAboveInput();
    QPointer<QPushButton> anchor;
    QWidget *composer;
};
