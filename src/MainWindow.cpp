#include "MainWindow.h"
#include "MpvWidget.h"
#include "KinoApiClient.h"
#include "AuthManager.h"
#include "DeviceAuthDialog.h"
#include "AppSettings.h"
#include "ClickableSlider.h"

#include <QWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QListWidget>
#include <QLabel>
#include <QComboBox>
#include <QCheckBox>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QStatusBar>
#include <QNetworkProxy>
#include <QUrl>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QKeyEvent>
#include <QCloseEvent>
#include <QDebug>
#include <QTimer>
#include <QCoreApplication>
#include <QEvent>
#include <QDialog>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    m_auth = new AuthManager(this);
    m_api = new KinoApiClient(this);
    m_settings = new AppSettings();
    buildUi();
    buildSettingsDialog();

    connect(m_auth, &AuthManager::authorized, this, &MainWindow::onAuthorized);
    connect(m_auth, &AuthManager::authFailed, this, &MainWindow::onAuthFailed);

    connect(m_api, &KinoApiClient::searchResults, this, &MainWindow::onSearchResults);
    connect(m_api, &KinoApiClient::itemLoaded, this, &MainWindow::onItemLoaded);
    connect(m_api, &KinoApiClient::historyLoaded, this, &MainWindow::onHistoryLoaded);
    connect(m_api, &KinoApiClient::requestFailed, this, &MainWindow::onRequestFailed);
    connect(m_api, &KinoApiClient::requestStarted, this, &MainWindow::onApiRequestStarted);
    connect(m_api, &KinoApiClient::requestFinished, this, &MainWindow::onApiRequestFinished);

    connect(m_mpv, &MpvWidget::positionChanged, this, &MainWindow::onPositionChanged);
    connect(m_mpv, &MpvWidget::durationChanged, this, &MainWindow::onDurationChanged);
    connect(m_mpv, &MpvWidget::volumeChanged, this, &MainWindow::onVolumeChanged);
    connect(m_mpv, &MpvWidget::playbackStateChanged, this, &MainWindow::onPlaybackStateChanged);
    connect(m_mpv, &MpvWidget::networkStatusChanged, this, &MainWindow::onNetworkStatusChanged);
    connect(m_mpv, &MpvWidget::tracksChanged, this, &MainWindow::onTracksChanged);
    connect(m_mpv, &MpvWidget::fullscreenToggleRequested, this, &MainWindow::onFullscreenToggleRequested);
    connect(m_mpv, &MpvWidget::mpvError, this, [this](const QString &err) {
        qWarning().noquote() << "[player] обрыв, авто-retry:" << err;
        handleStreamFailure("Обрыв");
    });
    connect(m_mpv, &MpvWidget::stalled, this, [this]() {
        // ffmpeg-шный reconnect иногда крутится молча бесконечно и никогда не отдаёт ошибку
        // наверх — сюда попадаем именно в этом случае (обычный mpvError выше тут не сработает,
        // раз mpv сам не считает что что-то пошло не так).
        handleStreamFailure("Зависло");
    });

    // таймер автоскрытия нижней панели в фуллскрине — стартует/дёргается только там
    m_hideControlsTimer = new QTimer(this);
    m_hideControlsTimer->setSingleShot(true);
    m_hideControlsTimer->setInterval(10000);
    connect(m_hideControlsTimer, &QTimer::timeout, this, [this]() {
        if (m_isFullscreen) m_bottomBar->hide();
    });

    // периодически шлём позицию на сервер (marktime), пока реально что-то играет — на случай
    // если пользователь просто закроет приложение форс-килом, а не через Стоп/закрытие окна
    m_progressSaveTimer = new QTimer(this);
    m_progressSaveTimer->setInterval(20000);
    connect(m_progressSaveTimer, &QTimer::timeout, this, [this]() {
        if (m_hasStartedPlayback) saveCurrentProgress();
    });
    m_progressSaveTimer->start();

    // глобальный фильтр — ловим движение мыши/нажатие любой клавиши где угодно в приложении,
    // чтобы во время фуллскрина показывать панель и сбрасывать 10-секундный таймер
    qApp->installEventFilter(this);

    m_clientIdEdit->setText(m_auth->clientId());
    m_clientSecretEdit->setText(m_auth->clientSecret());

    applyStartupSettings();

    setWindowTitle("kino.pub Player");
    resize(1280, 800);

    m_statusLabel->setText("проверяем сохранённую сессию...");
    m_auth->tryAutoLogin();
}

MainWindow::~MainWindow()
{
    delete m_settings;
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    saveCurrentProgress();
    QMainWindow::closeEvent(event);
}

void MainWindow::buildUi()
{
    auto *central = new QWidget(this);
    auto *rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // ================= левая панель =================
    m_leftPanel = new QWidget(this);
    m_leftPanel->setFixedWidth(340);
    auto *leftLayout = new QVBoxLayout(m_leftPanel);

    m_settingsBtn = new QPushButton("⚙ Настройки", this);
    leftLayout->addWidget(m_settingsBtn);
    connect(m_settingsBtn, &QPushButton::clicked, this, [this]() {
        m_settingsDialog->show();
        m_settingsDialog->raise();
        m_settingsDialog->activateWindow();
    });

    m_statusLabel = new QLabel("не авторизован", this);
    m_statusLabel->setStyleSheet("color: #888;");
    leftLayout->addWidget(m_statusLabel);

    leftLayout->addSpacing(12);
    auto *historyHeaderLayout = new QHBoxLayout();
    historyHeaderLayout->addWidget(new QLabel("Недавно смотрели"));
    historyHeaderLayout->addStretch();
    m_historyRefreshBtn = new QPushButton("⟳", this);
    m_historyRefreshBtn->setToolTip("Обновить список");
    m_historyRefreshBtn->setFixedWidth(28);
    historyHeaderLayout->addWidget(m_historyRefreshBtn);
    leftLayout->addLayout(historyHeaderLayout);
    connect(m_historyRefreshBtn, &QPushButton::clicked, this, [this]() {
        m_api->fetchHistory();
    });

    m_historyList = new QListWidget(this);
    leftLayout->addWidget(m_historyList, 1);
    connect(m_historyList, &QListWidget::itemActivated, this, &MainWindow::onHistoryItemActivated);
    connect(m_historyList, &QListWidget::itemDoubleClicked, this, &MainWindow::onHistoryItemActivated);

    leftLayout->addSpacing(12);
    leftLayout->addWidget(new QLabel("Поиск"));
    m_searchEdit = new QLineEdit(this);
    m_searchEdit->setPlaceholderText("название, минимум 3 символа");
    m_searchEdit->setEnabled(false);
    leftLayout->addWidget(m_searchEdit);
    connect(m_searchEdit, &QLineEdit::returnPressed, this, &MainWindow::onSearchClicked);

    m_searchBtn = new QPushButton("Найти", this);
    m_searchBtn->setEnabled(false);
    leftLayout->addWidget(m_searchBtn);
    connect(m_searchBtn, &QPushButton::clicked, this, &MainWindow::onSearchClicked);

    leftLayout->addWidget(new QLabel("Результаты"));
    m_resultsList = new QListWidget(this);
    leftLayout->addWidget(m_resultsList, 1);
    connect(m_resultsList, &QListWidget::itemActivated, this, &MainWindow::onResultActivated);
    connect(m_resultsList, &QListWidget::itemDoubleClicked, this, &MainWindow::onResultActivated);

    leftLayout->addWidget(new QLabel("Серии"));
    m_episodesList = new QListWidget(this);
    leftLayout->addWidget(m_episodesList, 1);
    connect(m_episodesList, &QListWidget::itemActivated, this, &MainWindow::onEpisodeActivated);
    connect(m_episodesList, &QListWidget::itemDoubleClicked, this, &MainWindow::onEpisodeActivated);
    // ================= правая панель (плеер) =================
    auto *rightPanel = new QWidget(this);
    m_rightLayout = new QVBoxLayout(rightPanel);
    m_rightLayout->setContentsMargins(0, 0, 0, 0);

    m_curTitleLabel = new QLabel("Ничего не выбрано", this);
    m_curTitleLabel->setStyleSheet("font-weight: 600; font-size: 14px;");
    m_rightLayout->addWidget(m_curTitleLabel);

    m_mpv = new MpvWidget(this);
    m_mpv->setMinimumHeight(400);
    m_mpv->setMouseTracking(true); // нужно чтобы ловить движение мыши без нажатой кнопки (для автоскрытия панели)
    m_rightLayout->addWidget(m_mpv, 1);

    m_bottomBar = new QWidget(this);
    auto *bottomBarLayout = new QVBoxLayout(m_bottomBar);
    bottomBarLayout->setContentsMargins(0, 0, 0, 0);

    auto *seekRow = new QHBoxLayout();
    m_seekSlider = new ClickableSlider(Qt::Horizontal, this);
    m_seekSlider->setRange(0, 1000);
    seekRow->addWidget(m_seekSlider, 1);
    m_timeLabel = new QLabel("00:00 / 00:00", this);
    seekRow->addWidget(m_timeLabel);
    bottomBarLayout->addLayout(seekRow);

    connect(m_seekSlider, &ClickableSlider::sliderPressed, this, [this]() { m_seeking = true; });
    connect(m_seekSlider, &ClickableSlider::sliderReleased, this, [this]() {
        m_seeking = false;
        if (m_duration > 0)
            m_mpv->seekAbsolute((m_seekSlider->value() / 1000.0) * m_duration);
    });

    auto *controlsRow = new QHBoxLayout();

    m_playerStatusLabel = new QLabel("", this);
    m_playerStatusLabel->setStyleSheet("color: #ffb238;");
    controlsRow->addWidget(m_playerStatusLabel);

    auto *back10Btn = new QPushButton("-10с", this);
    connect(back10Btn, &QPushButton::clicked, this, [this]() { m_mpv->seekRelative(-10); });
    controlsRow->addWidget(back10Btn);

    auto *fwd10Btn = new QPushButton("+10с", this);
    connect(fwd10Btn, &QPushButton::clicked, this, [this]() { m_mpv->seekRelative(10); });
    controlsRow->addWidget(fwd10Btn);

    m_volumeLabel = new QLabel("Громкость: 100%", this);
    controlsRow->addWidget(m_volumeLabel);

    m_fullscreenBtn = new QPushButton("Полный экран", this);
    connect(m_fullscreenBtn, &QPushButton::clicked, this, &MainWindow::onFullscreenToggleRequested);
    controlsRow->addWidget(m_fullscreenBtn);


    controlsRow->addStretch(1);
    bottomBarLayout->addLayout(controlsRow);

    m_rightLayout->addWidget(m_bottomBar);

    m_tracksBar = new QWidget(this);
    auto *tracksRow = new QHBoxLayout(m_tracksBar);
    tracksRow->setContentsMargins(0, 0, 0, 0);

    tracksRow->addWidget(new QLabel("Качество:"));
    m_qualityCombo = new QComboBox(this);
    tracksRow->addWidget(m_qualityCombo, 1);
    connect(m_qualityCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onQualityChanged);

    tracksRow->addWidget(new QLabel("Аудио:"));
    m_audioCombo = new QComboBox(this);
    tracksRow->addWidget(m_audioCombo, 1);
    connect(m_audioCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onAudioTrackChanged);

    tracksRow->addWidget(new QLabel("Субтитры:"));
    m_subtitleCombo = new QComboBox(this);
    tracksRow->addWidget(m_subtitleCombo, 1);
    connect(m_subtitleCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onSubtitleTrackChanged);

    m_playBtn = new QPushButton("▶ Играть", this);
    m_playBtn->setEnabled(false);
    connect(m_playBtn, &QPushButton::clicked, this, &MainWindow::onPlayButtonClicked);
    tracksRow->addWidget(m_playBtn);

    m_playPauseBtn = new QPushButton("⏸", this);
    connect(m_playPauseBtn, &QPushButton::clicked, m_mpv, &MpvWidget::togglePause);
    tracksRow->addWidget(m_playPauseBtn);

    m_stopBtn = new QPushButton("⏹ Стоп", this);
    m_stopBtn->setEnabled(false);
    connect(m_stopBtn, &QPushButton::clicked, this, &MainWindow::onStopButtonClicked);
    tracksRow->addWidget(m_stopBtn);

    m_rightLayout->addWidget(m_tracksBar);

    rootLayout->addWidget(m_leftPanel);
    rootLayout->addWidget(rightPanel, 1);

    setCentralWidget(central);

    m_connStatusLabel = new QLabel("не авторизован", this);
    m_connStatusLabel->setStyleSheet("color: #888;");
    statusBar()->addPermanentWidget(m_connStatusLabel);
}

void MainWindow::buildSettingsDialog()
{
    m_settingsDialog = new QDialog(this);
    m_settingsDialog->setWindowTitle("Настройки");
    m_settingsDialog->resize(380, 0);
    auto *dlgLayout = new QVBoxLayout(m_settingsDialog);

    dlgLayout->addWidget(new QLabel("client_id"));
    m_clientIdEdit = new QLineEdit(m_settingsDialog);
    m_clientIdEdit->setPlaceholderText("получи на support@kino.pub");
    dlgLayout->addWidget(m_clientIdEdit);

    dlgLayout->addWidget(new QLabel("client_secret"));
    m_clientSecretEdit = new QLineEdit(m_settingsDialog);
    m_clientSecretEdit->setEchoMode(QLineEdit::Password);
    dlgLayout->addWidget(m_clientSecretEdit);

    m_loginBtn = new QPushButton("Войти", m_settingsDialog);
    dlgLayout->addWidget(m_loginBtn);
    connect(m_loginBtn, &QPushButton::clicked, this, &MainWindow::onLoginClicked);

    dlgLayout->addSpacing(12);

    // ---- сеть/буфер/дамп ----
    auto *netBox = new QGroupBox("Сеть", m_settingsDialog);
    auto *netLayout = new QVBoxLayout(netBox);

    netLayout->addWidget(new QLabel("Прокси (http://host:port или socks5://host:port)"));
    auto *proxyRow = new QHBoxLayout();
    m_proxyEdit = new QLineEdit(netBox);
    m_proxyEdit->setPlaceholderText("пусто = без прокси");
    proxyRow->addWidget(m_proxyEdit, 1);
    m_proxyApplyBtn = new QPushButton("OK", netBox);
    m_proxyApplyBtn->setFixedWidth(36);
    proxyRow->addWidget(m_proxyApplyBtn);
    netLayout->addLayout(proxyRow);
    connect(m_proxyApplyBtn, &QPushButton::clicked, this, &MainWindow::onProxyApplyClicked);
    connect(m_proxyEdit, &QLineEdit::returnPressed, this, &MainWindow::onProxyApplyClicked);

    auto *bufferRow = new QHBoxLayout();
    bufferRow->addWidget(new QLabel("Буфер, сек:"));
    m_bufferSpin = new QSpinBox(netBox);
    m_bufferSpin->setRange(1, 600);
    bufferRow->addWidget(m_bufferSpin, 1);
    netLayout->addLayout(bufferRow);
    connect(m_bufferSpin, QOverload<int>::of(&QSpinBox::valueChanged), this, &MainWindow::onBufferSecondsChanged);

    m_dumpCheck = new QCheckBox("Писать видео в файл (~/.cache/kinopub/...)", netBox);
    netLayout->addWidget(m_dumpCheck);
    connect(m_dumpCheck, &QCheckBox::toggled, this, &MainWindow::onDumpToggled);

    auto *streamTypeRow = new QHBoxLayout();
    streamTypeRow->addWidget(new QLabel("Тип потока:"));
    m_streamTypeCombo = new QComboBox(netBox);
    m_streamTypeCombo->addItem("HTTP", "http");
    m_streamTypeCombo->addItem("HLS", "hls");
    m_streamTypeCombo->addItem("HLS4", "hls4");
    m_streamTypeCombo->addItem("HLS2", "hls2");
    streamTypeRow->addWidget(m_streamTypeCombo, 1);
    netLayout->addLayout(streamTypeRow);
    connect(m_streamTypeCombo, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onStreamTypeChanged);

    dlgLayout->addWidget(netBox);

    auto *closeBtn = new QPushButton("Закрыть", m_settingsDialog);
    dlgLayout->addWidget(closeBtn);
    connect(closeBtn, &QPushButton::clicked, m_settingsDialog, &QDialog::hide);
}

void MainWindow::applyStartupSettings()
{
    m_proxyEdit->setText(m_settings->proxyUrl());
    applyProxy(m_settings->proxyUrl());

    m_bufferSpin->setValue(m_settings->bufferSeconds());
    m_mpv->setBufferSeconds(m_settings->bufferSeconds());

    m_dumpCheck->setChecked(m_settings->dumpEnabled());

    int idx = m_streamTypeCombo->findData(m_settings->streamType());
    m_streamTypeCombo->setCurrentIndex(idx >= 0 ? idx : 2); // фолбэк на hls4 (индекс 2), если сохранённое значение не распозналось
}

// ================= авторизация =================

void MainWindow::onLoginClicked()
{
    QString id = m_clientIdEdit->text().trimmed();
    QString secret = m_clientSecretEdit->text().trimmed();
    if (id.isEmpty() || secret.isEmpty()) {
        m_statusLabel->setText("укажи client_id и client_secret");
        m_statusLabel->setStyleSheet("color: #ff6b6b;");
        return;
    }
    m_auth->setClientCredentials(id, secret);

    if (m_auth->hasValidToken()) {
        m_auth->tryAutoLogin();
        return;
    }

    auto *dialog = new DeviceAuthDialog(m_auth, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    m_auth->startDeviceFlow();
    dialog->exec();
}

void MainWindow::onAuthorized()
{
    m_api->setToken(m_auth->accessToken());
    m_statusLabel->setText("авторизован");
    m_statusLabel->setStyleSheet("color: #ffb238;");
    m_searchEdit->setEnabled(true);
    m_searchBtn->setEnabled(true);

    m_connStatusLabel->setText("● Готово");
    m_connStatusLabel->setStyleSheet("color: #6bcb6b;");

    m_api->fetchHistory();
}

void MainWindow::onAuthFailed(const QString &error)
{
    m_statusLabel->setText("не авторизован: " + error);
    m_statusLabel->setStyleSheet("color: #888;");

    m_connStatusLabel->setText("⚠ " + error);
    m_connStatusLabel->setStyleSheet("color: #ff6b6b;");
}

// ================= поиск/список =================

void MainWindow::onSearchClicked()
{
    QString q = m_searchEdit->text().trimmed();
    if (q.size() < 3) {
        statusBar()->showMessage("минимум 3 символа", 3000);
        return;
    }
    m_resultsList->clear();
    m_api->search(q);
}

void MainWindow::onSearchResults(const QJsonArray &items)
{
    m_resultsList->clear();
    for (const QJsonValue &v : items) {
        QJsonObject it = v.toObject();
        QString label = QString("%1 (%2) — %3")
                            .arg(it.value("title").toString())
                            .arg(it.value("year").toInt())
                            .arg(it.value("type").toString());
        auto *item = new QListWidgetItem(label, m_resultsList);
        item->setData(Qt::UserRole, it.value("id").toInt());
    }
    if (items.isEmpty())
        statusBar()->showMessage("ничего не найдено", 3000);
}

void MainWindow::onHistoryLoaded(const QJsonArray &entries, const QJsonObject &pagination)
{
    Q_UNUSED(pagination)

    qDebug().noquote() << "[api] /v1/history сырой JSON:";
    qDebug().noquote() << QJsonDocument(entries).toJson(QJsonDocument::Indented);

    m_historyList->clear();
    for (const QJsonValue &ev : entries) {
        QJsonObject e = ev.toObject();
        QJsonObject itemObj = e.value("item").toObject();
        QJsonObject mediaObj = e.value("media").toObject();

        int itemId = itemObj.value("id").toInt(-1);
        if (itemId < 0) continue;

        QString title = itemObj.value("title").toString();
        QString mediaTitle = mediaObj.value("title").toString();
        double pos = e.value("time").toDouble();

        // подтверждено реальным ответом /v1/history: сезон — snumber, эпизод — number
        // (у фильмов оба поля 0, отдельно фильм от сериала не отличаем — 0 трактуется
        // как "нет сезона" в playVideoObject/onItemLoaded)
        int seasonNum = mediaObj.value("snumber").toInt(-1);
        int videoNum = mediaObj.value("number").toInt(-1);

        QString label = title;
        if (!mediaTitle.isEmpty()) label += " · " + mediaTitle;
        label += QString("  (%1)").arg(formatTime(pos));

        auto *item = new QListWidgetItem(label, m_historyList);
        item->setData(Qt::UserRole, itemId);
        item->setData(Qt::UserRole + 1, seasonNum);
        item->setData(Qt::UserRole + 2, videoNum);
    }
}

void MainWindow::onHistoryItemActivated(QListWidgetItem *item)
{
    if (!item) return;
    saveCurrentProgress();
    int itemId = item->data(Qt::UserRole).toInt();
    m_currentItemId = itemId;
    m_pendingResumeSeason = item->data(Qt::UserRole + 1).toInt();
    m_pendingResumeVideoNumber = item->data(Qt::UserRole + 2).toInt();
    m_episodesList->clear();
    m_flatEpisodes = {};
    statusBar()->showMessage("загрузка...", 2000);
    m_api->itemDetails(itemId);
}

void MainWindow::onResultActivated(QListWidgetItem *item)
{
    if (!item) return;
    saveCurrentProgress(); // сохраняем прогресс того, что играло до этого
    int id = item->data(Qt::UserRole).toInt();
    m_currentItemId = id;
    m_pendingResumeSeason = -1;     // обычный клик по результату поиска — не resume из истории
    m_pendingResumeVideoNumber = -1;
    m_episodesList->clear();
    m_flatEpisodes = {};
    statusBar()->showMessage("загрузка...", 2000);
    m_api->itemDetails(id);
}

void MainWindow::onItemLoaded(const QJsonObject &item)
{
    QString title = item.value("title").toString();
    m_pendingSeriesTitle = title;

    if (item.contains("videos")) {
        QJsonArray videos = item.value("videos").toArray();
        if (!videos.isEmpty())
            playVideoObject(videos.first().toObject(), title, QString(), /*videoNumber=*/1, /*seasonNumber=*/-1);
        m_pendingResumeSeason = -1;
        m_pendingResumeVideoNumber = -1;
        return;
    }

    if (item.contains("seasons")) {
        QJsonArray seasons = item.value("seasons").toArray();
        m_flatEpisodes = {};
        m_episodesList->clear();
        int matchedFlatIdx = -1;
        for (const QJsonValue &sv : seasons) {
            QJsonObject season = sv.toObject();
            int seasonNum = season.value("number").toInt();
            QJsonArray episodes = season.value("episodes").toArray();
            for (int i = 0; i < episodes.size(); ++i) {
                QJsonObject ep = episodes[i].toObject();
                QString epTitle = ep.value("title").toString();
                if (epTitle.isEmpty()) epTitle = QString("Серия %1").arg(i + 1);
                QString label = QString("S%1E%2 — %3").arg(seasonNum).arg(i + 1).arg(epTitle);
                auto *listItem = new QListWidgetItem(label, m_episodesList);
                listItem->setData(Qt::UserRole, m_flatEpisodes.size());
                listItem->setData(Qt::UserRole + 1, QString("S%1E%2").arg(seasonNum).arg(i + 1, 2, 10, QChar('0')));
                listItem->setData(Qt::UserRole + 2, seasonNum);
                listItem->setData(Qt::UserRole + 3, i + 1); // "video" номер в рамках сезона, 1-based

                if (m_pendingResumeSeason == seasonNum && m_pendingResumeVideoNumber == i + 1)
                    matchedFlatIdx = m_flatEpisodes.size();

                m_flatEpisodes.append(ep);
            }
        }
        statusBar()->showMessage(QString("загружено серий: %1").arg(m_flatEpisodes.size()), 3000);

        // пришли сюда из "Недавно смотрели" — сразу открываем ту самую серию
        if (matchedFlatIdx >= 0) {
            QJsonObject ep = m_flatEpisodes[matchedFlatIdx].toObject();
            QString label = m_episodesList->item(matchedFlatIdx)->text();
            playVideoObject(ep, title, label, m_pendingResumeVideoNumber, m_pendingResumeSeason);
        }
        m_pendingResumeSeason = -1;
        m_pendingResumeVideoNumber = -1;
    }
}

void MainWindow::onEpisodeActivated(QListWidgetItem *item)
{
    if (!item) return;
    saveCurrentProgress(); // сохраняем позицию того, что играло до переключения на другую серию
    int idx = item->data(Qt::UserRole).toInt();
    if (idx < 0 || idx >= m_flatEpisodes.size()) return;
    QString episodeLabel = item->data(Qt::UserRole + 1).toString();
    int seasonNum = item->data(Qt::UserRole + 2).toInt();
    int videoNum = item->data(Qt::UserRole + 3).toInt();
    playVideoObject(m_flatEpisodes[idx].toObject(), m_pendingSeriesTitle, episodeLabel, videoNum, seasonNum);
}

void MainWindow::onRequestFailed(const QString &context, const QString &error)
{
    statusBar()->showMessage(QString("[%1] %2").arg(context, error), 6000);
    m_connStatusLabel->setText("⚠ Ошибка сети (" + context + ")");
    m_connStatusLabel->setStyleSheet("color: #ff6b6b;");
}

void MainWindow::onApiRequestStarted(const QString &context)
{
    ++m_pendingRequests;
    m_connStatusLabel->setText("⏳ Подключение... (" + context + ")");
    m_connStatusLabel->setStyleSheet("color: #ffb238;");
}

void MainWindow::onApiRequestFinished(const QString &context)
{
    Q_UNUSED(context)
    if (m_pendingRequests > 0) --m_pendingRequests;
    if (m_pendingRequests == 0) {
        m_connStatusLabel->setText("● Готово");
        m_connStatusLabel->setStyleSheet("color: #6bcb6b;");
    }
}

// ================= проигрывание =================

QString MainWindow::pickStreamUrl(const QJsonObject &file, const QString &streamType) const
{
    // все четыре варианта (http/hls/hls4/hls2) уже готовыми ссылками лежат прямо в ответе
    // /items/<id> -> files[].url, никаких подмен путей/догадок не нужно
    QJsonObject urls = file.value("url").toObject();
    return urls.value(streamType).toString();
}

QString MainWindow::sanitizeFileName(const QString &name)
{
    QString cleaned = name;
    cleaned.replace(QRegularExpression("[\\\\/:*?\"<>|]"), "_");
    cleaned = cleaned.trimmed();
    return cleaned.isEmpty() ? "untitled" : cleaned;
}

QString MainWindow::buildDumpPath(const QString &seriesTitle, const QString &episodeLabel, const QString &sampleUrl) const
{
    QString ext = QFileInfo(QUrl(sampleUrl).path()).suffix();
    if (ext.isEmpty()) ext = "mp4";

    QString dir = QDir::homePath() + "/.cache/kinopub/" + sanitizeFileName(seriesTitle);
    QDir().mkpath(dir);

    QString fileBase = episodeLabel.isEmpty() ? sanitizeFileName(seriesTitle) : sanitizeFileName(episodeLabel);
    return dir + "/" + fileBase + "." + ext;
}

void MainWindow::playVideoObject(const QJsonObject &video, const QString &seriesTitle, const QString &episodeLabel,
                                  int videoNumber, int seasonNumber)
{
    m_currentFiles = video.value("files").toArray();
    m_currentSubtitles = video.value("subtitles").toArray();
    m_currentSeriesTitle = seriesTitle;
    m_currentEpisodeLabel = episodeLabel;
    m_currentAudios = video.value("audios").toArray();
    m_currentVideoNumber = videoNumber;
    m_currentSeasonNumber = seasonNumber;

    // резюм-позиция — прямо из ответа API (video.watching.time), без отдельного запроса.
    // Не подставляем, если досмотрено почти до конца (>=95%) — тогда логичнее начать заново.
    QJsonObject watching = video.value("watching").toObject();
    double watchedTime = watching.value("time").toDouble(0);
    double totalDuration = video.value("duration").toDouble(0);
    m_resumePosition = -1;
    if (watchedTime > 5.0 && (totalDuration <= 0 || watchedTime < totalDuration * 0.95))
        m_resumePosition = watchedTime;

    qDebug().noquote() << "[api] audios[] в ответе API, штук:" << m_currentAudios.size();
    for (const QJsonValue &av : m_currentAudios) {
        QJsonObject a = av.toObject();
        qDebug().noquote() << "  -" << a.value("lang").toString()
                            << a.value("type").toObject().value("short_title").toString()
                            << a.value("author").toObject().value("title").toString();
    }

    if (m_currentFiles.isEmpty()) {
        statusBar()->showMessage("нет доступных файлов для этого видео", 4000);
        return;
    }

    m_curTitleLabel->setText(episodeLabel.isEmpty() ? seriesTitle : seriesTitle + "  ·  " + episodeLabel);

    m_populatingCombos = true;
    m_qualityCombo->clear();
    for (const QJsonValue &fv : m_currentFiles)
        m_qualityCombo->addItem(fv.toObject().value("quality").toString());

    // выбираем сохранённое предпочитаемое качество (по умолчанию 1080p), если такое есть
    // среди доступных; иначе — максимальное из того что есть (последнее в списке)
    QString preferred = m_settings->preferredQuality();
    int startIdx = m_currentFiles.size() - 1;
    for (int i = 0; i < m_qualityCombo->count(); ++i) {
        if (m_qualityCombo->itemText(i).compare(preferred, Qt::CaseInsensitive) == 0) {
            startIdx = i;
            break;
        }
    }
    m_qualityCombo->setCurrentIndex(startIdx);
    m_populatingCombos = false;

    populateTrackCombosFromApi();

    // отложенный старт — только заполняем поля, реальный mpv->loadUrl по кнопке "Играть"
    m_hasStartedPlayback = false;
    m_playBtn->setEnabled(true);
    m_stopBtn->setEnabled(false);
    m_connStatusLabel->setText("● Готово");
    m_connStatusLabel->setStyleSheet("color: #6bcb6b;");
    m_playerStatusLabel->setText("");
    if (m_resumePosition > 0)
        statusBar()->showMessage(QString("Продолжить с %1 — нажми «Играть»").arg(formatTime(m_resumePosition)), 5000);
    else
        statusBar()->showMessage("Дорожки и качество выбраны — нажми «Играть»", 4000);
}

void MainWindow::populateTrackCombosFromApi()
{
    // до фактического старта воспроизведения track-list у mpv взять неоткуда (он появляется
    // только после реальной загрузки файла) — поэтому дорожки для комбобоксов берём прямо из
    // audios[]/subtitles[] в ответе API. itemData хранит lang (QString), а не mpv-id — реальный
    // id появится и применится позже, в onTracksChanged, через m_pendingAudioLang/m_pendingSubLang.
    m_populatingCombos = true;
    m_audioCombo->clear();
    m_subtitleCombo->clear();
    m_audioCombo->addItem("По умолчанию");
    m_audioCombo->setItemData(0, -1, Qt::UserRole);
    m_audioCombo->setItemData(0, QString(), Qt::UserRole + 1);
    m_subtitleCombo->addItem("Выключены");
    m_subtitleCombo->setItemData(0, -1, Qt::UserRole);
    m_subtitleCombo->setItemData(0, QString(), Qt::UserRole + 1);

    for (const QJsonValue &av : m_currentAudios) {
        QJsonObject a = av.toObject();
        QString lang = a.value("lang").toString();
        QString typeShort = a.value("type").toObject().value("short_title").toString();
        QString author = a.value("author").toObject().value("title").toString();
        QString label = lang.isEmpty() ? "?" : lang;
        if (!typeShort.isEmpty()) label += " " + typeShort;
        if (!author.isEmpty()) label += " (" + author + ")";
        m_audioCombo->addItem(label);
        int idx = m_audioCombo->count() - 1;
        m_audioCombo->setItemData(idx, -1, Qt::UserRole); // реальный mpv id узнаем только после старта
        m_audioCombo->setItemData(idx, lang, Qt::UserRole + 1);
    }

    for (const QJsonValue &sv : m_currentSubtitles) {
        QJsonObject s = sv.toObject();
        QString lang = s.value("lang").toString();
        m_subtitleCombo->addItem(lang.isEmpty() ? "?" : lang);
        int idx = m_subtitleCombo->count() - 1;
        m_subtitleCombo->setItemData(idx, -1, Qt::UserRole);
        m_subtitleCombo->setItemData(idx, lang, Qt::UserRole + 1);
    }

    // применяем ранее выбранные пользователем предпочтения языка, если они есть
    if (!m_pendingAudioLang.isEmpty()) {
        int idx = m_audioCombo->findData(m_pendingAudioLang);
        if (idx >= 0) m_audioCombo->setCurrentIndex(idx);
    }
    if (!m_pendingSubLang.isEmpty()) {
        int idx = m_subtitleCombo->findData(m_pendingSubLang);
        if (idx >= 0) m_subtitleCombo->setCurrentIndex(idx);
    }

    m_populatingCombos = false;
}

void MainWindow::onPlayButtonClicked()
{
    if (m_currentFiles.isEmpty() || m_qualityCombo->currentIndex() < 0) return;
    double start = m_resumePosition;
    m_resumePosition = -1; // разово — дальше live-позиция уже рулит (смена качества и т.п.)
    startPlaybackForCurrentQualityIndex(m_qualityCombo->currentIndex(), start);
}

void MainWindow::onStopButtonClicked()
{
    saveCurrentProgress();
    m_mpv->stop();
    m_hasStartedPlayback = false;
    m_playBtn->setEnabled(true);
    m_stopBtn->setEnabled(false);
    m_connStatusLabel->setText("● Готово");
    m_connStatusLabel->setStyleSheet("color: #6bcb6b;");
    m_playerStatusLabel->setText("");
    statusBar()->showMessage("Остановлено", 3000);
}

void MainWindow::saveCurrentProgress()
{
    if (!m_hasStartedPlayback || m_currentItemId < 0 || m_currentVideoNumber < 1) return;
    double pos = m_mpv->getProperty("time-pos").toDouble();
    if (pos <= 0) return;
    m_api->markTime(m_currentItemId, m_currentVideoNumber, pos, m_currentSeasonNumber);
}

void MainWindow::startPlaybackForCurrentQualityIndex(int index, double startSeconds)
{
    if (index < 0 || index >= m_currentFiles.size()) return;
    QJsonObject file = m_currentFiles[index].toObject();

    bool dump = m_dumpCheck->isChecked();
    // дамп всегда форсирует http — stream-record по HLS ненадёжен (сегментированный поток)
    QString streamType = dump ? "http" : m_streamTypeCombo->currentData().toString();
    QString url = pickStreamUrl(file, streamType);

    if (dump) {
        QString path = buildDumpPath(m_currentSeriesTitle, m_currentEpisodeLabel, url);
        m_mpv->setStreamRecordPath(path);
        statusBar()->showMessage("Пишем в файл: " + path, 4000);
    } else {
        m_mpv->setStreamRecordPath("");
    }

    m_hasStartedPlayback = true;
    m_playBtn->setEnabled(true); // можно переигрывать/менять качество и дальше
    m_stopBtn->setEnabled(true);

    m_audioCombo->clear();
    m_subtitleCombo->clear();
    m_mpv->loadUrl(url, startSeconds);
}

void MainWindow::handleStreamFailure(const QString &reasonLabel)
{
    if (!m_hasStartedPlayback) return; // сигнал от предыдущей/несуществующей сессии — игнорируем
    bool canReload = !m_currentFiles.isEmpty() && m_qualityCombo->currentIndex() >= 0;
    if (!canReload) return;

    ++m_stallRetryCount;
    qWarning().noquote() << "[player]" << reasonLabel << ", попытка №" << m_stallRetryCount
                          << "(тип потока:" << m_streamTypeCombo->currentData().toString() << ")";

    // без авто-переключения типа потока — просто перезапускаем тот же самый выбранный
    // пользователем вариант (http/hls/hls4/hls2) на той же позиции, и так пока не получится
    statusBar()->showMessage(reasonLabel + ", переподключаюсь...", 5000);
    m_connStatusLabel->setText("⚠ " + reasonLabel + ", переподключаюсь...");
    m_connStatusLabel->setStyleSheet("color: #ff6b6b;");

    double pos = m_mpv->getProperty("time-pos").toDouble();
    startPlaybackForCurrentQualityIndex(m_qualityCombo->currentIndex(), pos);
}

void MainWindow::onQualityChanged(int index)
{
    if (m_populatingCombos) return;
    m_settings->setPreferredQuality(m_qualityCombo->itemText(index));
    // если ещё не нажали "Играть" — просто запоминаем выбор, mpv не трогаем
    if (!m_hasStartedPlayback) return;
    double pos = m_mpv->getProperty("time-pos").toDouble();
    startPlaybackForCurrentQualityIndex(index, pos);
}

// ================= аудио/субтитры =================

void MainWindow::onTracksChanged(const QVariantList &tracks)
{
    m_populatingCombos = true;
    m_audioCombo->clear();
    m_subtitleCombo->clear();
    m_audioCombo->addItem("По умолчанию");
    m_audioCombo->setItemData(0, -1, Qt::UserRole);
    m_audioCombo->setItemData(0, QString(), Qt::UserRole + 1);
    m_subtitleCombo->addItem("Выключены");
    m_subtitleCombo->setItemData(0, -1, Qt::UserRole);
    m_subtitleCombo->setItemData(0, QString(), Qt::UserRole + 1);

    // HLS4-мастер-плейлист несёт отдельную audio-рендицию НА КАЖДОЕ качество (1080p/720p/480p),
    // поэтому mpv видит одну и ту же дорожку по 3 раза подряд — дедуплицируем по lang, оставляя
    // только первое вхождение. Если у контента реально несколько разных дорожек с одним lang
    // (разные авторы перевода) — mpv тут их не различает никак, это лучшее что можно сделать
    // без доп. эвристик.
    QStringList seenAudioLangs;
    QStringList seenSubLangs;
    int selAudioIdx = 0, selSubIdx = 0;
    for (const QVariant &tv : tracks) {
        QVariantMap t = tv.toMap();
        QString type = t.value("type").toString();
        int id = t.value("id").toInt();
        QString lang = t.value("lang").toString();
        bool selected = t.value("selected").toBool();

        if (type == "audio") {
            if (seenAudioLangs.contains(lang)) continue;
            seenAudioLangs.append(lang);

            // описание (MVO/DUB/автор) берём из audios[] в ответе API — у mpv для HLS-рендиций
            // такой информации обычно нет вообще, только сам lang
            QString label = lang.isEmpty() ? "?" : lang;
            for (const QJsonValue &av : m_currentAudios) {
                QJsonObject a = av.toObject();
                if (a.value("lang").toString() != lang) continue;
                QString typeShort = a.value("type").toObject().value("short_title").toString();
                QString author = a.value("author").toObject().value("title").toString();
                if (!typeShort.isEmpty()) label += " " + typeShort;
                if (!author.isEmpty()) label += " (" + author + ")";
                break;
            }

            m_audioCombo->addItem(label);
            int idx = m_audioCombo->count() - 1;
            m_audioCombo->setItemData(idx, id, Qt::UserRole);
            m_audioCombo->setItemData(idx, lang, Qt::UserRole + 1);
            if (selected) selAudioIdx = idx;
            if (!m_pendingAudioLang.isEmpty() && lang == m_pendingAudioLang) selAudioIdx = idx;
        } else if (type == "sub") {
            if (seenSubLangs.contains(lang)) continue; // та же дупликация HLS4 по качествам, что и с аудио
            seenSubLangs.append(lang);

            QString title = t.value("title").toString();
            QString label = QString("%1 %2").arg(lang.isEmpty() ? "?" : lang, title).trimmed();
            m_subtitleCombo->addItem(label);
            int idx = m_subtitleCombo->count() - 1;
            m_subtitleCombo->setItemData(idx, id, Qt::UserRole);
            m_subtitleCombo->setItemData(idx, lang, Qt::UserRole + 1);
            if (selected) selSubIdx = idx;
            if (!m_pendingSubLang.isEmpty() && lang == m_pendingSubLang) selSubIdx = idx;
        }
    }
    m_audioCombo->setCurrentIndex(selAudioIdx);
    m_subtitleCombo->setCurrentIndex(selSubIdx);
    m_populatingCombos = false;

    // если выбор языка был сделан заранее (до старта или на предыдущем качестве) — реально
    // переключаем mpv на него, а не просто визуально подсвечиваем пункт в комбобоксе
    if (!m_pendingAudioLang.isEmpty())
        m_mpv->setAudioTrack(m_audioCombo->itemData(selAudioIdx, Qt::UserRole).toInt());
    if (!m_pendingSubLang.isEmpty())
        m_mpv->setSubtitleTrack(m_subtitleCombo->itemData(selSubIdx, Qt::UserRole).toInt());

    // внешние субтитры из ответа API добавляем один раз после первичного наполнения track-list,
    // затем просим mpv опросить track-list заново — они появятся в комбобоксе на втором проходе
    if (!m_currentSubtitles.isEmpty()) {
        QJsonArray subs = m_currentSubtitles;
        m_currentSubtitles = {};
        for (const QJsonValue &sv : subs) {
            QJsonObject s = sv.toObject();
            m_mpv->addExternalSubtitle(s.value("url").toString(), s.value("lang").toString());
        }
        m_mpv->refreshTracks();
    }
}

void MainWindow::onAudioTrackChanged(int index)
{
    if (m_populatingCombos || index < 0) return;
    m_pendingAudioLang = m_audioCombo->itemData(index, Qt::UserRole + 1).toString();
    if (!m_hasStartedPlayback) return; // ещё не играет — просто запомнили выбор, применится в onTracksChanged
    int id = m_audioCombo->itemData(index, Qt::UserRole).toInt();
    m_mpv->setAudioTrack(id);
}

void MainWindow::onSubtitleTrackChanged(int index)
{
    if (m_populatingCombos || index < 0) return;
    m_pendingSubLang = m_subtitleCombo->itemData(index, Qt::UserRole + 1).toString();
    if (!m_hasStartedPlayback) return;
    int id = m_subtitleCombo->itemData(index, Qt::UserRole).toInt();
    m_mpv->setSubtitleTrack(id);
}

// ================= сеть/буфер/дамп =================

void MainWindow::applyProxy(const QString &proxyUrl)
{
    if (proxyUrl.isEmpty()) {
        QNetworkProxy::setApplicationProxy(QNetworkProxy::NoProxy);
        m_mpv->setHttpProxy("");
        return;
    }
    QUrl u(proxyUrl);
    bool isSocks = u.scheme().startsWith("socks");

    QNetworkProxy proxy;
    proxy.setType(isSocks ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy);
    proxy.setHostName(u.host());
    proxy.setPort(static_cast<quint16>(u.port(isSocks ? 1080 : 8080)));
    if (!u.userName().isEmpty()) proxy.setUser(u.userName());
    if (!u.password().isEmpty()) proxy.setPassword(u.password());
    QNetworkProxy::setApplicationProxy(proxy);

    m_mpv->setHttpProxy(proxyUrl);
}

void MainWindow::onProxyApplyClicked()
{
    QString url = m_proxyEdit->text().trimmed();
    applyProxy(url);
    m_settings->setProxyUrl(url);
    statusBar()->showMessage(url.isEmpty() ? "прокси отключен" : "прокси применён: " + url, 3000);
}

void MainWindow::onBufferSecondsChanged(int seconds)
{
    m_mpv->setBufferSeconds(seconds);
    m_settings->setBufferSeconds(seconds);
}

void MainWindow::onDumpToggled(bool enabled)
{
    m_settings->setDumpEnabled(enabled);
    if (!m_currentFiles.isEmpty() && m_qualityCombo->currentIndex() >= 0) {
        double pos = m_mpv->getProperty("time-pos").toDouble();
        startPlaybackForCurrentQualityIndex(m_qualityCombo->currentIndex(), pos);
    }
}

void MainWindow::onStreamTypeChanged(int index)
{
    QString type = m_streamTypeCombo->itemData(index).toString();
    m_settings->setStreamType(type);
    if (!m_currentFiles.isEmpty() && m_qualityCombo->currentIndex() >= 0) {
        double pos = m_mpv->getProperty("time-pos").toDouble();
        startPlaybackForCurrentQualityIndex(m_qualityCombo->currentIndex(), pos);
    }
}

// ================= фуллскрин =================
// Важно: тут НЕ создаётся отдельное top-level окно и MpvWidget никогда не меняет родителя —
// это фуллскринится само MainWindow (просто прячется боковая панель). GL-контекст виджета
// в этом случае вообще не пересоздаётся, поэтому вся история с чёрным экраном/hwdec не
// возникает в принципе — так же, как это устроено в самом mpv/mplayer (тот тоже просто
// разворачивает своё единственное окно, а не создаёт для фуллскрина новое).

void MainWindow::onFullscreenToggleRequested()
{
    if (m_isFullscreen)
        exitFullscreen();
    else
        enterFullscreen();
}

void MainWindow::enterFullscreen()
{
    m_isFullscreen = true;
    m_leftPanel->hide();
    m_curTitleLabel->hide();
    m_tracksBar->hide();
    statusBar()->hide(); // это отдельная от central widget'а полоса QMainWindow, чинить её margin'ами бесполезно
    m_fullscreenBtn->setText("Свернуть");
    showFullScreen();
    m_mpv->setFocus();

    m_bottomBar->show();
    m_hideControlsTimer->start();
}

void MainWindow::exitFullscreen()
{
    m_isFullscreen = false;
    m_hideControlsTimer->stop();
    showNormal();
    m_leftPanel->show();
    m_curTitleLabel->show();
    m_tracksBar->show();
    statusBar()->show();
    m_bottomBar->show(); // вне фуллскрина панель всегда видна, автоскрытие не действует
    m_fullscreenBtn->setText("Полный экран");
    m_mpv->setFocus();
}

void MainWindow::onFullscreenActivity()
{
    if (!m_isFullscreen) return;
    m_bottomBar->show();
    m_hideControlsTimer->start(); // перезапускает отсчёт 10 секунд заново
}

void MainWindow::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape && m_isFullscreen) {
        exitFullscreen();
        event->accept();
        return;
    }
    QMainWindow::keyPressEvent(event);
}

bool MainWindow::eventFilter(QObject *watched, QEvent *event)
{
    if (m_isFullscreen) {
        auto t = event->type();
        if (t == QEvent::MouseMove || t == QEvent::MouseButtonPress || t == QEvent::KeyPress)
            onFullscreenActivity();
    }
    return QMainWindow::eventFilter(watched, event);
}

// ================= позиция/громкость =================

void MainWindow::onPositionChanged(double seconds)
{
    // реальный прогресс воспроизведения — сбрасываем счётчик неудачных reload'ов
    m_stallRetryCount = 0;

    // раньше сработавшее "⚠ Зависло/Обрыв..." так и висело в статус-баре навсегда, даже когда
    // видео реально уже пошло дальше — если видим позицию, значит играет, возвращаем нормальный вид
    if (m_connStatusLabel->text().startsWith("⚠")) {
        m_connStatusLabel->setText("▶ Играет");
        m_connStatusLabel->setStyleSheet("color: #6bcb6b;");
    }

    if (m_seeking) return;
    if (m_duration > 0)
        m_seekSlider->setValue(static_cast<int>((seconds / m_duration) * 1000));
    m_timeLabel->setText(formatTime(seconds) + " / " + formatTime(m_duration));
}

void MainWindow::onDurationChanged(double seconds)
{
    m_duration = seconds;
}

void MainWindow::onVolumeChanged(double percent)
{
    m_volumeLabel->setText(QString("Громкость: %1%").arg(qRound(percent)));
}

void MainWindow::onPlaybackStateChanged(bool paused)
{
    m_playPauseBtn->setText(paused ? "▶" : "⏸");
    // тот же угловой индикатор, что и статус сети ("Готово"/"Ошибка") — во время реального
    // воспроизведения там актуальнее показывать играет/пауза, чем нейтральное "Готово"
    m_connStatusLabel->setText(paused ? "⏸ Пауза" : "▶ Играет");
    m_connStatusLabel->setStyleSheet(paused ? "color: #ffb238;" : "color: #6bcb6b;");
}

void MainWindow::onNetworkStatusChanged(const QString &status)
{
    m_playerStatusLabel->setText(status);
}

QString MainWindow::formatTime(double seconds)
{
    int total = static_cast<int>(seconds);
    int m = (total / 60) % 60;
    int h = total / 3600;
    int s = total % 60;
    if (h > 0)
        return QString("%1:%2:%3").arg(h).arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
    return QString("%1:%2").arg(m, 2, 10, QChar('0')).arg(s, 2, 10, QChar('0'));
}
