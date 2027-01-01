#include "ui.h"
#include "brand.h"
#include <qrcodegen.hpp>
#include "theme.h"
static QPixmap qrImage(QString value) {
    auto qr = qrcodegen::QrCode::encodeText(value.toUtf8().constData(), qrcodegen::QrCode::Ecc::MEDIUM);
    int scale = 5, n = qr.getSize();
    QImage image((n + 8) * scale, (n + 8) * scale, QImage::Format_RGB32);
    image.fill(Qt::white);
    QPainter p(&image);
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::black);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            if (qr.getModule(x, y))
                p.drawRect((4 + x) * scale, (4 + y) * scale, scale, scale);
    return QPixmap::fromImage(image);
}
void showAuth(Shell *s) {
    QDialog d(s);
    d.setWindowTitle("账号");
    d.setMinimumWidth(450);
    auto l = new QVBoxLayout(&d);
    l->setContentsMargins(22, 18, 22, 20);
    l->setSpacing(10);
    l->addWidget(dialogHeading(Icon::Account, "账号"));
    if (!s->store.accounts.isEmpty()) {
        l->addWidget(label("已保存账号", "section"));
        auto accounts = comboBox();
        for (auto it = s->store.accounts.begin(); it != s->store.accounts.end(); ++it)
            accounts->addItem(it.value().toObject()["name"].toString(), it.key());
        accounts->setCurrentIndex(std::max(0, accounts->findData(s->api.uid)));
        auto row = new QHBoxLayout;
        l->addLayout(row);
        row->addWidget(accounts, 1);
        auto use = button("切换");
        row->addWidget(use);
        auto remove = button("移除账号");
        remove->setIcon(icon(Icon::Trash));
        row->addWidget(remove);
        QObject::connect(use, &QPushButton::clicked, &d, [&, accounts] {
            if (!s->store.selectAccount(s->api, accounts->currentData().toString())) {
                QMessageBox::information(&d, "账号", "此账号凭据无法解密，请重新导入");
                return;
            }
            s->accountsChanged();
            d.accept();
        });
        QObject::connect(remove, &QPushButton::clicked, &d, [&, accounts] {
            auto id = accounts->currentData().toString();
            if (id == s->api.uid) {
                s->api.uid.clear();
                s->api.uname.clear();
                s->api.cookie.clear();
                s->store.set("account", "");
            }
            s->store.accounts.remove(id);
            s->store.persistAccounts();
            s->accountsChanged();
            d.accept();
        });
    }
    auto tabs = new QTabWidget;
    l->addWidget(tabs);
    auto qr = new QWidget;
    auto ql = new QVBoxLayout(qr);
    ql->setAlignment(Qt::AlignCenter);
    auto picture = new QLabel;
    picture->setMinimumSize(240, 240);
    picture->setAlignment(Qt::AlignCenter);
    ql->addWidget(picture);
    auto refresh = button("刷新二维码");
    refresh->setIcon(icon(Icon::Refresh));
    ql->addWidget(refresh);
    tabs->addTab(qr, icon(Icon::Qr), "扫码登录");
    auto imported = new QWidget;
    auto il = new QVBoxLayout(imported);
    auto raw = new QPlainTextEdit;
    raw->setPlaceholderText("粘贴含 SESSDATA 和 bili_jct 的 Cookie");
    raw->setMaximumHeight(130);
    il->addWidget(raw);
    auto load = button("选择 cookies.txt");
    auto submit = button("验证并保存", "", true);
    load->setIcon(icon(Icon::Folder));
    submit->setIcon(icon(Icon::Check, ink::navy));
    il->addWidget(load);
    il->addWidget(submit);
    tabs->addTab(imported, icon(Icon::Copy), "Cookie 导入");
    auto state = label("", "muted");
    state->setWordWrap(true);
    l->addWidget(state);
    auto verify = [&](QByteArray cookie) {
        if (cookieField(cookie, "SESSDATA").isEmpty() || cookieField(cookie, "bili_jct").isEmpty()) {
            state->setText("缺少 SESSDATA 或 bili_jct");
            return;
        }
        // Use a separate client until the service confirms the candidate session.
        auto candidate = new Api;
        candidate->setParent(&d);
        candidate->cookie = cookie;
        state->setText("正在验证账号…");
        candidate->get(&d, "https://api.bilibili.com/x/web-interface/nav", {},
                       [&, cookie, candidate](auto j, QString err) {
                           candidate->deleteLater();
                           auto data = j["data"].toObject();
                           if (!err.isEmpty() || !data["isLogin"].toBool()) {
                               state->setText("登录态无效或已过期 · " + err);
                               return;
                           }
                           auto uid = QString::number(data["mid"].toInteger());
                           auto crypt = protectBytes(cookie, false);
                           if (crypt.isEmpty()) {
                               state->setText("Windows DPAPI 加密失败");
                               return;
                           }
                           auto before = s->store.accounts;
                           s->store.accounts[uid] =
                               QJsonObject{{"name", data["uname"]},
                                           {"face", data["face"]},
                                           {"blob", QString::fromLatin1(crypt.toBase64())}};
                           if (!s->store.persistAccounts()) {
                               s->store.accounts = before;
                               state->setText("凭据保存失败");
                               return;
                           }
                           s->store.selectAccount(s->api, uid);
                           s->accountsChanged();
                           d.accept();
                       });
    };
    QObject::connect(load, &QPushButton::clicked, &d, [&] {
        auto path =
            QFileDialog::getOpenFileName(&d, "导入 Netscape Cookie", {}, "Cookie 文件 (*.txt);;所有文件 (*)");
        if (path.isEmpty())
            return;
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && f.size() <= 4 * 1024 * 1024)
            verify(parseCookie(QString::fromUtf8(f.readAll())));
        else
            state->setText("Cookie 文件无法读取或过大");
    });
    QObject::connect(submit, &QPushButton::clicked, &d, [&] { verify(parseCookie(raw->toPlainText())); });
    QTimer poll;
    poll.setInterval(2500);
    QString key;
    bool busy = false;
    int gen = 0;
    auto generate = [&] {
        ++gen;
        int serial = gen;
        poll.stop();
        key.clear();
        picture->clear();
        picture->setPixmap(icon(Icon::Qr, 0xa1aac9).pixmap({70, 70}, d.devicePixelRatioF()));
        state->setText("正在生成二维码…");
        s->api.get(&d, "https://passport.bilibili.com/x/passport-login/web/qrcode/generate", {},
                   [&, serial](auto j, QString err) {
                       if (gen != serial)
                           return;
                       auto data = j["data"].toObject();
                       if (!err.isEmpty() || data["url"].toString().isEmpty()) {
                           state->setText("二维码获取失败 · " + err);
                           return;
                       }
                       key = data["qrcode_key"].toString();
                       picture->setPixmap(qrImage(data["url"].toString()));
                       state->setText("打开哔哩哔哩 App 扫码");
                       if (tabs->currentIndex() == 0)
                           poll.start();
                   });
    };
    QObject::connect(refresh, &QPushButton::clicked, &d, generate);
    QObject::connect(&poll, &QTimer::timeout, &d, [&] {
        if (busy || key.isEmpty())
            return;
        busy = true;
        int serial = gen;
        s->api.get(&d, "https://passport.bilibili.com/x/passport-login/web/qrcode/poll",
                   QUrlQuery({{"qrcode_key", key}}), [&, serial](auto j, QString err) {
                       busy = false;
                       if (serial != gen)
                           return;
                       auto data = j["data"].toObject();
                       if (!err.isEmpty()) {
                           state->setText(err);
                           return;
                       }
                       switch (data["code"].toInt(-1)) {
                       case 86101:
                           break;
                       case 86090:
                           state->setText("已扫码，请在手机端确认");
                           break;
                       case 86038:
                           poll.stop();
                           picture->clear();
                           picture->setText("二维码已过期");
                           break;
                       case 0: {
                           poll.stop();
                           QUrlQuery q(QUrl(data["url"].toString()));
                           QByteArrayList kv;
                           for (auto pair : q.queryItems(QUrl::FullyEncoded))
                               kv << pair.first.toUtf8() + "=" + pair.second.toUtf8();
                           auto c = j["_session"].toString().toUtf8();
                           verify(c.isEmpty() ? kv.join("; ") : c);
                           break;
                       }
                       default:
                           state->setText("扫码状态暂不可用");
                       }
                   });
    });
    QObject::connect(tabs, &QTabWidget::currentChanged, &d, [&](int i) {
        if (i) {
            poll.stop();
            state->clear();
        } else if (key.isEmpty())
            generate();
        else
            poll.start();
    });
    generate();
    d.exec();
}
void showSettings(Shell *s) {
    QDialog d(s);
    d.setWindowTitle("设置");
    d.resize(746, 494);
    auto body = new QHBoxLayout(&d);
    body->setContentsMargins(20, 16, 20, 20);
    body->setSpacing(16);
    auto nav = new QListWidget;
    nav->setObjectName("settingsNav");
    nav->setIconSize({21, 21});
    nav->setFixedWidth(153);
    nav->setAccessibleName("设置分类");
    nav->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    nav->setCursor(Qt::PointingHandCursor);
    body->addWidget(nav);
    auto pages = new QStackedWidget;
    body->addWidget(pages, 1);
    auto page = [&](QString text, Icon mark) {
        auto item = new QListWidgetItem(icon(mark), text, nav);
        item->setSizeHint(QSize(148, 46));
        auto w = new QWidget;
        w->setObjectName("settingsPage");
        auto l = new QFormLayout(w);
        l->setContentsMargins(20, 18, 20, 18);
        l->setHorizontalSpacing(20);
        l->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        l->setVerticalSpacing(14);
        l->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        pages->addWidget(w);
        return l;
    };
    auto check = [&](QFormLayout *l, QString caption, QString key, bool initial) {
        auto b = toggleSwitch();
        b->setAccessibleName(caption);
        b->setChecked(s->store.settings[key].toBool(initial));
        l->addRow(caption, b);
        QObject::connect(b, &QCheckBox::toggled, &d, [s, key](bool v) {
            s->store.set(key, v);
            if (key == "hotkey")
                s->applyHotkey();
        });
        return b;
    };
    auto dir = [&](QFormLayout *l, QString caption, QString key, QString *value) {
        auto b = compactButton(Icon::Folder, QDir::toNativeSeparators(*value), *value);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setAccessibleName(caption);
        l->addRow(caption, b);
        QObject::connect(b, &QPushButton::clicked, &d, [&, b, value, key] {
            auto p = QFileDialog::getExistingDirectory(&d, "选择目录", *value);
            if (!p.isEmpty()) {
                *value = p;
                s->store.set(key, p);
                b->setText(QDir::toNativeSeparators(p));
                b->setToolTip(p);
            }
        });
    };
    auto play = page("播放与画质", Icon::Play);
    auto qual = comboBox();
    for (int n : {10000, 400, 250, 150, 80})
        qual->addItem(QString::number(n), n);
    qual->setCurrentIndex(std::max(0, qual->findData(s->store.settings["quality"].toInt(10000))));
    play->addRow("默认目标档位", qual);
    QObject::connect(qual, &QComboBox::currentIndexChanged, &d,
                     [&, qual] { s->store.set("quality", qual->currentData().toInt()); });
    auto dualLine = check(play, "双线路热备", "dualLine", false);
    dualLine->setObjectName("dualLine");
    dualLine->setToolTip("有备用节点时同时接收两路直播，当前线路卡住或断开时自动切换。每个房间的下行流量约为两倍。");
    QObject::connect(dualLine, &QCheckBox::toggled, s->session.get(), &WindowSession::dualLineChanged);
    dir(play, "截图目录", "shotDir", &s->store.shotDir);
    check(play, "截图使用 JPG（92%）", "jpg", false);
    auto rec = page("录制与缓存", Icon::Record);
    check(rec, "进房自动录制", "autoRecord", false);
    check(rec, "恢复标签时自动续录", "resumeRecord", false);
    dir(rec, "录制目录", "recordDir", &s->store.recDir);
    const auto cacheDir = QDir::toNativeSeparators(s->store.settings["cacheDir"].toString(s->store.cache));
    auto cache = compactButton(Icon::Folder, cacheDir, cacheDir);
    cache->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    rec->addRow("缓存目录（重启生效）", cache);
    QObject::connect(cache, &QPushButton::clicked, &d, [&, cache] {
        auto dir = QFileDialog::getExistingDirectory(&d, "选择缓存目录", s->store.cache);
        if (!dir.isEmpty()) {
            auto path = QDir(dir).filePath(productName + "-cache");
            s->store.set("cacheDir", path);
            cache->setText(QDir::toNativeSeparators(path));
            cache->setToolTip(path);
        }
    });
    auto spin = [&](QString caption, QString key, int def, int max) {
        auto n = spinBox();
        n->setRange(1, max);
        n->setValue(s->store.settings[key].toInt(def));
        rec->addRow(caption, n);
        QObject::connect(n, &QSpinBox::valueChanged, &d, [s, key](int v) { s->store.set(key, v); });
    };
    spin("分段大小（MB）", "splitMb", 4096, 65536);
    spin("分段时长（分钟）", "splitMin", 120, 1440);
    auto tpl = new QLineEdit(
        s->store.settings["template"].toString("{yyyyMMdd}_{HHmmss}_{room_id}_{uname}_{title}"));
    rec->addRow("文件名模板", tpl);
    QObject::connect(tpl, &QLineEdit::editingFinished, &d,
                     [s, tpl] { s->store.set("template", tpl->text()); });
    auto reset = button("重置关闭标签时的选择");
    reset->setIcon(icon(Icon::Refresh));
    rec->addRow(reset);
    QObject::connect(reset, &QPushButton::clicked, &d, [s, reset] {
        s->store.set("closeRecord", -1);
        reset->setText("下次关闭时询问");
    });
    auto dm = page("弹幕显示", Icon::Chat);
    check(dm, "打开房间时展开弹幕", "chat", true);
    auto stickers = check(dm, "屏蔽直播间纯表情包弹幕", "hideChatStickers", false);
    stickers->setToolTip("隐藏其他人发送的纯网页表情包弹幕。自己发的表情包、带文字的弹幕和 Unicode emoji 仍会显示。");
    QObject::connect(stickers, &QCheckBox::toggled, s->session.get(), &WindowSession::chatStickerFilterChanged);
    auto keys = page("快捷键", Icon::Keyboard);
    check(keys, "启用全局截图", "hotkey", true);
    auto seq = new QKeySequenceEdit(QKeySequence(s->store.settings["shotKey"].toString("Ctrl+Shift+S")));
    seq->setMaximumSequenceLength(1);
    keys->addRow("全局截图", seq);
    QObject::connect(seq, &QKeySequenceEdit::editingFinished, &d, [s, seq] {
        s->store.set("shotKey", seq->keySequence().toString());
        s->applyHotkey();
    });
    keys->addRow("窗口截图", label("F12"));
    keys->addRow("播放 / 暂停", label("空格"));
    keys->addRow("快退 / 快进", label("左右方向键 5 秒，按住 Shift 30 秒"));
    keys->addRow("搜索弹幕", label("Ctrl + F"));
    keys->addRow("搜索直播间", label("Ctrl + T"));
    auto account = page("账号与数据", Icon::Account);
    auto manage = button("管理账号", {}, true);
    manage->setIcon(icon(Icon::Account, ink::navy));
    account->addRow(manage);
    QObject::connect(manage, &QPushButton::clicked, &d, [s] { showAuth(s); });
    auto folder = button("打开数据目录");
    folder->setIcon(icon(Icon::Folder));
    account->addRow(folder);
    QObject::connect(folder, &QPushButton::clicked, &d,
                     [s] { QDesktopServices::openUrl(QUrl::fromLocalFile(s->store.root)); });
    account->addRow("存储模式", label(s->store.portable ? "便携版" : "当前 Windows 用户"));
    QObject::connect(nav, &QListWidget::currentRowChanged, pages, &QStackedWidget::setCurrentIndex);
    nav->setCurrentRow(0);
    d.exec();
}
