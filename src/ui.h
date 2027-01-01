#pragma once
#include <QtWidgets>
#include "store.h"
#include "chat.h"
#include "replay_chat.h"
#include "player.h"
#include "record.h"
#include "gpu_meter.h"
#include "send_feedback.h"
#include "auto_danmaku.h"
#include "room_status.h"
#include "chat_search_panel.h"
#include "room_emotes.h"
#include "icons.h"
#include <optional>
class Shell;
class AutoDanmakuDialog;
class AutoDanmakuStopButton;
QPushButton *button(QString text, QString tip = {}, bool accent = false);
QLabel *label(QString text, QString style = {});
QCheckBox *toggleSwitch(QString text = {});
QWidget *dialogHeading(Icon mark, QString title);
QPushButton *compactButton(std::optional<Icon> mark, QString text, QString tip, ink::Color color = ink::text);
void clearLayout(QLayout *layout);
void showAuth(Shell *shell);
void showSettings(Shell *shell);
class TabPage : public QWidget {
    Q_OBJECT
  public:
    explicit TabPage(Shell *owner) : shell(owner) {}
    Shell *shell;
};
class Room : public TabPage {
    Q_OBJECT
  public:
    Room(Shell *shell, QString id, QString file, bool anonymousEntry);
    ~Room();
    const bool anonymous;
    Api &api;
    QString id, title, name, file, condition;
    QString sessionKey = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool resumeRecording = false, resumeSilently = false;
    QString portraitUrl;
    QIcon portrait;
    bool portraitRequested = false;
    bool muted = false, pinned = false, background = false, silent = false, online = false, userShift = false,
         hls = false, autoStarted = false, frozen = false;
    int qn = 0, target = 250, policy = 0;
    double rate = 0, fps = 0;
    QSize incomingPixels;
    qint64 qualityStart = 0;
    Player *player = nullptr;
    Recorder *rec = nullptr;
    std::shared_ptr<Ring> ring;
    QAbstractListModel *model = nullptr;
    void refresh();
    void resolve(bool alternate = false);
    void usePlan(Plan next);
    void choose(int n);
    void record(bool autoMode = false);
    void screenshot();
    void setMuted(bool b);
    void visibility(bool active);
    void setSilentRecording(bool enabled);
    void refreshUserInfo();
    void syncAccount();
    void jump(qint64 diff);
    void togglePause();
    void toggleChat();
    void stopAutoDanmaku();
    bool closeChatSearch();
    void openChatSearch();
    void stopRecord();
    QString recordingState() const;
    QString recordingPath() const;
    void notice(QString message);
    void seek(qint64 time);
    void sessionChanged();
    void govern(int audioDelay, bool crowded, bool gpuBusy, bool freeze);
    qint64 lastViewed = 0;
    QSlider *timeline = nullptr;
    QLabel *status = nullptr;
  signals:
    void changed();
    void liveStatusChecked(bool live);

  private:
    Ingest *ingest = nullptr;
    QThread worker;
    ChatWire *wire = nullptr;
    QTimer tick, reconnect, flush, info, fade, recordGrace;
    Plan pendingPlan, plan;
    struct OpeningStream {
        QString room;
        int quality;
        std::optional<Plan> result;
        bool failed = false;
    };
    std::optional<OpeningStream> opening;
    int node = 0, attempt = 0, request = 0, failedFlvRounds = 0;
    quint64 latestNode = 0, retiredThrough = 0;
    bool hasSource = false, playing = false, closing = false, roomLoading = false;
    QString routeStatus;
    QTime lastRouteSwitch, lastJointStall;
    QHash<int, QString> measured;
    QElapsedTimer qualityAge;
    qint64 viewedAt = QDateTime::currentMSecsSinceEpoch();
    QElapsedTimer lastAnchorRequest;
    int danmakuLimit = defaultDanmakuLimit;
    int pressureTicks = 0;
    bool audioOnly = false, bothRoutesStalled = false, manualCatchUp = false;
    double liveSpeed = 1.0;
    QElapsedTimer backgroundAge;
    double prevDrops = 0, prevFrames = -1;
    qint64 seekTarget = -1, streamStart = 0;
    QElapsedTimer seekAge;
    ChatModel *liveChat = nullptr;
    ReplayChatModel *replayChat = nullptr;
    bool paintSoughtChat = false;
    QString chatError;
    QWidget *view = nullptr;
    RoomLiveStatus liveStatus;
    qint64 viewerCount = -1;
    QPointer<QPushButton> allChatButton;
    QPointer<QPushButton> favoriteButton;
    void updateFavoriteButton(bool favorite);
    QWidget *side = nullptr;
    ChatListView *list = nullptr;
    ChatSearchPanel *searchPanel = nullptr;
    RoomEmotes *emotePanel = nullptr;
    QWidget *composerBox = nullptr;
    QGridLayout *composer = nullptr;
    friend class AutoDanmakuDialog;
    QPointer<AutoDanmakuDialog> autoDialog;
    QPushButton *autoButton = nullptr;
    AutoDanmakuStopButton *autoStop = nullptr;
    QPushButton *emoteButton = nullptr, *pendingButton = nullptr, *historyRetry = nullptr;
    RoomEmote pendingEmote;
    struct HistoryRequest {
        enum State { Idle, Loading, Loaded, Failed } state = Idle;
        int generation = 0;
    };
    HistoryRequest danmakuHistory, scHistory;
    bool narrowComposer = false, chatLive = false;
    static constexpr int composerBreakpoint = 295;
    int historyGeneration = 0;
    qint64 chatStartedAt = 0;
    QString chatRoom;
    void requestHistory(bool retry = false);
    void updateHistoryRetry();
    void setupSearch(QVBoxLayout *column, QHBoxLayout *filters, QButtonGroup *group);
    void setupComposer(QVBoxLayout *column);
    void resetChatSession();
    void layoutComposer();
    void clearPendingEmote();
    QLineEdit *entry = nullptr;
    QLabel *sendHint = nullptr;
    SendFeedback feedback;
    FanMedal chatMedal;
    quint64 userInfoRequest = 0;
    quint64 accountRevision = 0;
    QList<QJsonObject> batch;
    QList<QPair<qint64, QString>> recSegments;
    int archiveIndex = -1;
    QPushButton *quality = nullptr, *recBtn = nullptr, *sound = nullptr, *playBtn = nullptr, *edge = nullptr,
                *unread = nullptr, *sendBtn = nullptr, *medal = nullptr, *retryBtn = nullptr;
    QPushButton *chatButton = nullptr, *fullButton = nullptr;
    void updateViewButtons();
    QPushButton *shotToast = nullptr;
    QPointer<QPushButton> catchUpButton;
    QTimer catchUpHide;
    QString lastShot;
    QLabel *offlineCover = nullptr;
    QString coverUrl;
    QLabel *clock = nullptr, *roomLabel = nullptr, *dmState = nullptr;
    int unseen = 0;
    bool follow = true, posting = false;
    void layoutUi();
    void refreshRoomLabel();
    void setViewerCount(qint64 count);
    void updateUi();
    bool eventFilter(QObject *watched, QEvent *event) override;
    void playLiveFrom(qint64 time);
    bool followingLive() const;
    void setLiveSpeed(double speed);
    void resetCatchUp();
    void startNode();
    void startWhenOnline();
    void accepted(quint64 source, Plan incoming, QSize pixels, double frameRate, qint64 mediaTime);
    void retryStream();
    void send();
    void postChat(QString msg, bool sticker, std::stop_token cancel = {});
    void openAutoDanmaku();
    void updateComposer();
    void qualityMenu();
    void messages();
    qint64 replayPosition();
    void startChat();
};
class Tabs : public QTabBar {
    Q_OBJECT
  public:
    using QTabBar::QTabBar;
    TabPage *page(int index) const { return tabData(index).value<TabPage *>(); }
  signals:
    void dragTab(TabPage *page, QPoint cursor, QPoint offset);

  protected:
    QSize minimumTabSizeHint(int index) const override;
    void mousePressEvent(QMouseEvent *e) override;
    void mouseMoveEvent(QMouseEvent *e) override;

  private:
    friend class TabDrag;
    QPoint pressed, tabOffset;
    QPointer<TabPage> pressedPage;
};
class WindowSession : public QObject {
    Q_OBJECT
  public:
    QList<Shell *> windows;
    QList<Room *> rooms;
    QPointer<Shell> lastWindow;
    QTimer saver, governor;
    std::unique_ptr<GpuMeter> gpuMeter;
    quint64 visitOrder = 0;
  signals:
    void roomFavoriteChanged(QString id, bool favorite);
    void accountsChanged();
    void chatStickerFilterChanged();
    void dualLineChanged(bool enabled);
    void anonymousEntryChanged(bool enabled);
    void themeChanged();
    void coversChanged(bool enabled);
};
class TabDrag;
class Shell : public QMainWindow {
    Q_OBJECT
  public:
    Shell(Store &s, Api &a);
    ~Shell();
    std::shared_ptr<WindowSession> session;
    Shell *currentWindow() const;
    Store &store;
    Api &api;
    Tabs *tabs;
    QStackedWidget *stack;
    TabPage *home = nullptr; // The selected home page, null while watching a room.
    QList<Room *> &rooms;
    QPushButton *accountBtn = nullptr, *libBtn = nullptr;
    QPointer<Room> focused;
    Room *openRoom(QString id, QString file = {}, bool duplicate = false, bool keepAnonymous = false);
    Room *active();
    void discovery();
    void library();
    void accountsChanged();
    void detach(Room *r, QPoint pos = {});
    void merge(Room *r, int index = -1);
    void closeRoom(Room *r, std::optional<bool> continueInBackground = {});
    void updateTabs();
    void snapshot();
    void restore(const QJsonObject &session, bool recordingsOnly = false);
    void hotkey();
    void activate(Room *r);
    bool isRoomFavorite(const QString &id);
    void setRoomFavorite(const QString &id, bool favorite, const QString &title, const QString &name);
    void toggleMax();
    void applyHotkey();
    void accountFace();

  protected:
    void closeEvent(QCloseEvent *e) override;
    bool nativeEvent(const QByteArray &, void *, qintptr *) override;
    bool event(QEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

  private:
    friend class TabDrag;
    Shell(Store &s, Api &a, std::shared_ptr<WindowSession> session);
    Shell *newWindow();
    void beginTabDrag(TabPage *page, QPoint cursor, QPoint offset);
    void addTab(TabPage *page, int index = -1);
    void takeTab(TabPage *page, int index);
    void closeTab(TabPage *page, std::optional<bool> continueInBackground = {});
    void removeTab(TabPage *page);
    void handleEmptyWindow();
    void selectTab(int index);
    int tabIndex(TabPage *page) const;
    bool acceptsTab(QPoint global) const;
    int insertionIndex(QPoint global) const;
    void syncVisibility();
    void retireWindow();
    std::optional<bool> recordingCloseChoice(const QString &prompt);
    QString windowKey = QUuid::createUuid().toString(QUuid::WithoutBraces);
    bool closingWindow = false;
    void govern();
    QWidget *chrome = nullptr;
    QPushButton *maximizeButton = nullptr;
    void resizeChrome();
    void createHome();
    QPointer<QDialog> libraryDialog;

    bool hotRegistered = false;
    void menu(int idx, QPoint pos);
};
