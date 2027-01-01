#include "room_medals.h"
#include "ui.h"

namespace {
class MedalButton final : public QPushButton {
  public:
    explicit MedalButton(const QString &text) : QPushButton(text) {
        setCursor(Qt::PointingHandCursor);
        setToolTip(text.toHtmlEscaped());
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setCheckable(true);
    }
    // Keep the current medal highlighted until a change succeeds.
    void nextCheckState() override {}
    void paintEvent(QPaintEvent *) override {
        QStylePainter painter(this);
        QStyleOptionButton opt;
        initStyleOption(&opt);
        auto lines = text().split('\n');
        for (auto &line : lines)
            line = fontMetrics().elidedText(line, Qt::ElideRight, width() - 20);
        opt.text = lines.join('\n');
        painter.drawControl(QStyle::CE_PushButton, opt);
    }
};
}

RoomMedals::RoomMedals(Room *room, QWidget *side, QPushButton *anchor, QWidget *composer)
    : ComposerPopup(side, anchor, composer, "粉丝牌", "刷新粉丝牌"), api(room->api), session(room->shell->session.get()) {
    unset = button("不佩戴");
    col->addWidget(unset);
    scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    col->addWidget(scroll, 1);
    state = label({}, "muted");
    state->setAlignment(Qt::AlignCenter);
    state->setWordWrap(true);
    col->addWidget(state);
    connect(anchor, &QPushButton::clicked, this, [this] {
        if (togglePopup() && !saving)
            load();
    });
    connect(reload, &QPushButton::clicked, this, &RoomMedals::load);
    connect(unset, &QPushButton::clicked, this, [this] { wear({}); });
    connect(session, &WindowSession::accountsChanged, this, [this] {
        hide();
        delete scroll->takeWidget();
        grid = nullptr;
        buttons.clear();
        setSaving(false);
    });
}

void RoomMedals::resizeEvent(QResizeEvent *event) {
    ComposerPopup::resizeEvent(event);
    const int next = width() < 250 ? 1 : 2;
    if (next == columns)
        return;
    columns = next;
    if (grid)
        layoutButtons();
}

void RoomMedals::layoutButtons(int first) {
    grid->setColumnStretch(1, columns == 2 ? 1 : 0);
    for (int i = first; i < buttons.size(); ++i)
        grid->addWidget(buttons[i], i / columns, i % columns);
}

void RoomMedals::message(QString text) {
    state->setText(text);
    state->setVisible(!text.isEmpty());
}

void RoomMedals::load() {
    seen.clear();
    buttons.clear();
    auto items = new QWidget;
    grid = new QGridLayout(items);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(4);
    grid->setAlignment(Qt::AlignTop);
    grid->setColumnStretch(0, 1);
    // Replacing the scroll widget also retires the previous grid's pending replies.
    scroll->setWidget(items);
    message("正在读取粉丝牌…");
    loadPage(1);
}

void RoomMedals::loadPage(int page) {
    api.get(grid, Api::live("/xlive/app-ucenter/v1/fansMedal/panel"),
            QUrlQuery({{"page", QString::number(page)}, {"page_size", "50"}}),
            [this, page](QJsonObject reply, QString error) {
        if (!isVisible() || saving)
            return;
        if (!error.isEmpty()) {
            message(error);
            return;
        }
        const auto data = reply["data"].toObject();
        auto items = data["list"].toArray();
        if (page == 1)
            for (auto item : data["special_list"].toArray())
                items.append(item);
        int first = buttons.size();
        for (auto item : items) {
            const auto row = item.toObject(), m = row["medal"].toObject();
            const auto medal = FanMedal::fromJson(m);
            if (medal.name.isEmpty() || medal.id <= 0 || seen.contains(medal.id))
                continue;
            seen.insert(medal.id);
            auto b = new MedalButton(medal.name + " " + QString::number(medal.level) + "\n" +
                                     row["anchor_info"].toObject()["nick_name"].toString());
            // The panel selects the account's medal even in a room with a different chat medal.
            const bool current = m["wearing_status"].toInt() != 0;
            if (current && (buttons.isEmpty() || !buttons.first()->isChecked())) {
                b->setChecked(true);
                buttons.prepend(b);
                first = 0;
            } else
                buttons.append(b);
            connect(b, &QPushButton::clicked, this, [this, medal] { wear(medal); });
        }
        layoutButtons(first);
        message(buttons.isEmpty() ? "暂无粉丝牌" : QString());
        if (page < data["page_info"].toObject()["total_page"].toInt() && page < 200)
            loadPage(page + 1);
    });
}

void RoomMedals::setSaving(bool active) {
    saving = active;
    reload->setEnabled(!active);
    unset->setEnabled(!active);
    scroll->setEnabled(!active);
}

void RoomMedals::wear(FanMedal medal) {
    setSaving(true);
    message("正在切换粉丝牌…");
    const auto csrf = cookieField(api.cookie, "bili_jct");
    QUrlQuery q({{"csrf", csrf}, {"csrf_token", csrf}});
    if (medal.id)
        q.addQueryItem("medal_id", QString::number(medal.id));
    // The account change can succeed even if the originating tab closes before the reply.
    api.post(session, Api::live(medal.id ? "/xlive/web-room/v1/fansMedal/wear"
                                         : "/xlive/web-room/v1/fansMedal/take_off"),
             q, [this, windows = session, uid = api.uid, source = QPointer(grid)](auto, QString error) {
        if (error.isEmpty()) {
            for (auto r : windows->rooms)
                if (r->api.uid == uid)
                    r->refreshUserInfo();
        }
        if (!source)
            return;
        setSaving(false);
        if (!error.isEmpty())
            message(error);
        else
            hide();
    });
}
