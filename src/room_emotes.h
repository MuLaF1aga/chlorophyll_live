#pragma once
#include "api.h"
#include "composer_popup.h"

struct RoomEmote {
    QString name, value, reason;
    QUrl image;
    int packageId = 0, packageType = -1;
    bool inlineText = false, dynamic = false;
    bool available() const { return reason.isEmpty() && !value.isEmpty(); }
    static RoomEmote parse(const QJsonObject &package, const QJsonObject &item);
};
Q_DECLARE_METATYPE(RoomEmote)
class RoomEmotes : public ComposerPopup {
    Q_OBJECT
  public:
    RoomEmotes(Api &api, QWidget *side, QPushButton *button, QWidget *composer);
    void toggle(const QString &id, bool online);
    void invalidate();
    void setCatalog(const QJsonArray &packages);
  signals:
    void chosen(RoomEmote emote);
    void loginRequested();
  protected:
    bool eventFilter(QObject *obj, QEvent *event) override;
    void hideEvent(QHideEvent *) override;
  private:
    Api &api;
    QPushButton *action;
    QTabBar *tabs;
    QListWidget *grid;
    QLabel *state, *picture, *description;
    QWidget *preview;
    QPointer<QMovie> movie;
    QJsonArray packages;
    QString room;
    int request = 0, previewToken = 0;
    bool login = false;
    void load();
    void fill(int tab);
    void tiles();
    void inspect(QListWidgetItem *item);
    void message(QString text, QString button = {});
};
