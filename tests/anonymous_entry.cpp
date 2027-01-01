#include "../src/ui.h"
#include "qt_wait.h"

// This example never opens a connection. Both identities use the same builders
// as the real HTTP and WebSocket transports.
static bool isolatedCredentials() {
    Api account;
    account.uid = "1234567";
    account.cookie = "SESSDATA=local-test; DedeUserID=1234567; bili_jct=local-csrf; buvid3=account-example";
    account.device = "account-device";
    account.mixin = "account-mixin";
    auto &guest = account.roomSession(true);
    const QUrl url(Api::live("/room/v1/Room/get_info"));
    const bool fresh = guest.cookie.isEmpty() && guest.uid.isEmpty() && guest.device.isEmpty() &&
                       guest.mixin.isEmpty() && !guest.webRequest(url).hasRawHeader("Cookie");
    guest.device = "visitor-example";
    const auto request = guest.webRequest(url);
    const auto handshake = ChatWire::authentication(guest, "22908869", "local-only");
    const auto signedIn = ChatWire::authentication(account, "22908869", "local-only");
    return fresh && request.rawHeader("Cookie") == "buvid3=visitor-example" &&
           request.attribute(QNetworkRequest::CookieLoadControlAttribute).toInt() == QNetworkRequest::Manual &&
           handshake["uid"].toInteger(-1) == 0 && handshake["buvid"] == "visitor-example" &&
           &account.roomSession(false) == &account && account.webRequest(url).rawHeader("Cookie") == account.cookie &&
           signedIn["uid"].toInteger() == 1234567 && signedIn["buvid"] == "account-example";
}

int checkAnonymousEntry(Shell &shell) {
    if (!shell.api.cookie.isEmpty() || !shell.api.uid.isEmpty())
        return 2;
    auto toggle = shell.findChild<QCheckBox *>("anonymousEntry");
    if (!toggle || toggle->isChecked())
        return 5;
    QJsonObject report{{"credential_isolation", isolatedCredentials()}, {"external_connections_guest_only", true}};
    toggle->click();
    QFile settings(shell.store.root + "/config.toml");
    report["persisted"] = settings.open(QIODevice::ReadOnly) && settings.readAll().contains("anonymousEntry = true");
    settings.close();
    const QString id = "22908869";
    auto room = shell.openRoom(id);
    QObject observer;
    QPointer<ChatWire> wire;
    bool joined = false;
    QString chatStatus;
    auto observeChat = [&] {
        if (wire)
            return;
        wire = room->findChild<ChatWire *>();
        if (wire)
            QObject::connect(wire, &ChatWire::status, &observer, [&](QString message) {
                chatStatus = message;
                if (message.isEmpty())
                    joined = true;
            });
    };
    QObject::connect(room, &Room::changed, &observer, observeChat);
    observeChat();
    report["anonymous_on_entry"] = room->anonymous && &room->api == &shell.api.roomSession(true) &&
                                   room->api.uid.isEmpty() && room->api.cookie.isEmpty();
    report["playing"] = waitFor([&] { return room->qn > 0 && room->player->submittedVideoFrames() >= 3 &&
                                             room->player->number("width") > 0; }, 45000, 100);
    report["quality"] = room->qn;
    report["width"] = room->player->number("width");
    report["height"] = room->player->number("height");
    report["hardware_decoder"] = room->player->string("hwdec-current");
    report["guest_chat_join_accepted"] = waitFor([&] { return joined; }, 35000, 100);
    report["chat_status"] = chatStatus;
    report["chat_uid"] = ChatWire::authentication(room->api, id, "local-only")["uid"];
    auto entry = room->findChild<QLineEdit *>("chatEntry");
    report["read_only_chat"] = entry && !entry->isEnabled() && entry->placeholderText() == "匿名观看中";
    shell.accountsChanged();
    report["account_change_preserves_session"] = wire && room->findChild<ChatWire *>() == wire;
    shell.grab().save(shell.store.root + "/anonymous.png");
    shell.snapshot();
    shell.store.disk.drain();
    QFile snapshot(shell.store.root + "/session.state.json");
    if (!snapshot.open(QIODevice::ReadOnly))
        return 5;
    const auto saved = QJsonDocument::fromJson(snapshot.readAll()).object();
    report["saved_identity"] = saved["tabs"].toArray().at(0).toObject()["anonymous"].toBool();
    toggle->click();
    auto regular = shell.openRoom(id); // The outer session is also a real guest throughout this run.
    report["same_room_separate_identities"] = regular != room && !regular->anonymous && &regular->api == &shell.api;
    toggle->click();
    report["reuses_anonymous_tab"] = shell.openRoom(id) == room;
    toggle->click();
    shell.closeRoom(room);
    shell.closeRoom(regular);
    shell.restore(saved);
    report["restored_anonymous_with_switch_off"] = shell.rooms.size() == 1 && shell.rooms.first()->anonymous &&
                                                 &shell.rooms.first()->api == &shell.api.roomSession(true);
    // Old snapshots do not include an entry mode. The current privacy preference
    // must take effect before issuing their first room request.
    toggle->click();
    shell.restore({{"tabs", QJsonArray{QJsonObject{{"room", id}, {"target", 10000}}}}});
    report["legacy_restore_honors_switch"] = shell.rooms.size() == 2 && shell.rooms.last()->anonymous &&
                                            shell.rooms.last()->target == 250;
    bool passed = report["chat_uid"].toInteger(-1) == 0;
    for (auto value : report)
        if (value.isBool())
            passed = passed && value.toBool();
    report["completed"] = passed;
    const bool written = atomicWrite(shell.store.root + "/anonymous-entry.json", QJsonDocument(report).toJson());
    shell.close();
    return passed && written ? 0 : 5;
}
