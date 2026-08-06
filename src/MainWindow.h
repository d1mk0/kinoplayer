#pragma once

#include <QMainWindow>
#include <QJsonObject>
#include <QJsonArray>
#include <QVariantList>

class QLineEdit;
class QPushButton;
class QListWidget;
class QListWidgetItem;
class QLabel;
class QComboBox;
class QCheckBox;
class QSpinBox;
class QVBoxLayout;
class ClickableSlider;
class QKeyEvent;
class QTimer;
class MpvWidget;
class KinoApiClient;
class AuthManager;
class AppSettings;
class QCloseEvent;
class QDialog;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    void onLoginClicked();
    void onAuthorized();
    void onAuthFailed(const QString &error);

    void onSearchClicked();
    void onResultActivated(QListWidgetItem *item);
    void onEpisodeActivated(QListWidgetItem *item);

    void onSearchResults(const QJsonArray &items);
    void onItemLoaded(const QJsonObject &item);
    void onRequestFailed(const QString &context, const QString &error);

    void onPositionChanged(double seconds);
    void onDurationChanged(double seconds);
    void onVolumeChanged(double percent);
    void onPlaybackStateChanged(bool paused);
    void onNetworkStatusChanged(const QString &status);
    void onTracksChanged(const QVariantList &tracks);

    void onApiRequestStarted(const QString &context);
    void onApiRequestFinished(const QString &context);

    void onQualityChanged(int index);
    void onAudioTrackChanged(int index);
    void onSubtitleTrackChanged(int index);

    void onProxyApplyClicked();
    void onBufferSecondsChanged(int seconds);
    void onDumpToggled(bool enabled);
    void onStreamTypeChanged(int index);

    void onPlayButtonClicked();
    void onStopButtonClicked();
    void onHistoryItemActivated(QListWidgetItem *item);
    void onHistoryLoaded(const QJsonArray &entries, const QJsonObject &pagination);
    void saveCurrentProgress(); // отправляет marktime на сервер, если сейчас реально что-то играет

    void onFullscreenToggleRequested();
    void onFullscreenActivity(); // мышь двинулась/нажата клавиша — показать панель, перезапустить таймер

protected:
    void keyPressEvent(QKeyEvent *event) override; // Escape — выйти из фуллскрина
    bool eventFilter(QObject *watched, QEvent *event) override; // ловим активность для автоскрытия панели
    void closeEvent(QCloseEvent *event) override; // сохранить прогресс просмотра перед выходом

private:
    void buildUi();
    void buildSettingsDialog(); // client_id/secret, вход, сеть/буфер/дамп/тип потока — отдельным модальным окном
    void applyStartupSettings();
    void enterFullscreen();
    void exitFullscreen();
    void playVideoObject(const QJsonObject &video, const QString &seriesTitle, const QString &episodeLabel,
                          int videoNumber, int seasonNumber);
    void startPlaybackForCurrentQualityIndex(int index, double startSeconds);
    void handleStreamFailure(const QString &reasonLabel);
    void populateTrackCombosFromApi(); // аудио/субтитры из audios[]/subtitles[] API, без mpv
    QString pickStreamUrl(const QJsonObject &file, const QString &streamType) const;
    QString buildDumpPath(const QString &seriesTitle, const QString &episodeLabel, const QString &sampleUrl) const;
    static QString sanitizeFileName(const QString &name);
    static QString formatTime(double seconds);
    void applyProxy(const QString &proxyUrl);

    AuthManager *m_auth;
    KinoApiClient *m_api;
    AppSettings *m_settings;
    MpvWidget *m_mpv;
    bool m_isFullscreen = false;

    QWidget *m_leftPanel; // прячем целиком при входе в фуллскрин

    // ---- диалог настроек (client_id/secret, вход, сеть/буфер/дамп/тип потока) ----
    QDialog *m_settingsDialog = nullptr;
    QPushButton *m_settingsBtn;

    // ---- авторизация ----
    QLineEdit *m_clientIdEdit;
    QLineEdit *m_clientSecretEdit;
    QPushButton *m_loginBtn;
    QLabel *m_statusLabel;

    // ---- поиск ----
    QLineEdit *m_searchEdit;
    QPushButton *m_searchBtn;
    QListWidget *m_resultsList;
    QListWidget *m_episodesList;
    QListWidget *m_historyList; // "Недавно смотрели" — с сервера, /v1/history
    QPushButton *m_historyRefreshBtn; // ручное обновление списка (на случай сбоя сети/устаревших данных)

    // ---- сеть/буфер/дамп ----
    QLineEdit *m_proxyEdit;
    QPushButton *m_proxyApplyBtn;
    QSpinBox *m_bufferSpin;
    QCheckBox *m_dumpCheck;
    QComboBox *m_streamTypeCombo; // hls / hls4 / http

    // ---- плеер ----
    QVBoxLayout *m_rightLayout = nullptr;
    QLabel *m_curTitleLabel;
    QLabel *m_timeLabel;
    QLabel *m_volumeLabel;
    QLabel *m_playerStatusLabel; // "Буферизация N%" / "Перемотка..." / пусто в норме
    QPushButton *m_playPauseBtn;
    ClickableSlider *m_seekSlider;
    QComboBox *m_qualityCombo;
    QComboBox *m_audioCombo;
    QComboBox *m_subtitleCombo;
    QPushButton *m_fullscreenBtn;
    QPushButton *m_playBtn;  // "Играть" — отложенный старт после выбора дорожек/качества
    QPushButton *m_stopBtn;  // "Стоп" — вернуться в состояние "выбрано, но не играет"
    QWidget *m_tracksBar; // строка качество/аудио/субтитры — прячется в фуллскрине
    QWidget *m_bottomBar; // таймлайн + кнопки — в фуллскрине прячется по неактивности
    QTimer *m_hideControlsTimer = nullptr;
    QLabel *m_connStatusLabel; // постоянный индикатор в статус-баре: подключение/готово/ошибка
    int m_pendingRequests = 0; // сколько сетевых запросов сейчас в полёте (для "Подключение...")

    double m_duration = 0.0;
    bool m_seeking = false;

    // текущее состояние проигрывания — нужно для смены качества/дампа без потери контекста
    QJsonArray m_currentFiles;      // files[] текущего видео (для quality combo)
    QJsonArray m_currentSubtitles;  // subtitles[] текущего видео (внешние сабы из API)
    QString m_currentSeriesTitle;
    QString m_currentEpisodeLabel;
    QJsonArray m_currentAudios; // audios[] из ответа API — для описаний (MVO/DUB/автор) в комбобоксе
    bool m_populatingCombos = false; // чтобы не триггерить onQualityChanged и т.п. при программном заполнении

    // отложенный старт: выбор эпизода только заполняет поля, реальный mpv->loadUrl — по кнопке "Играть"
    bool m_hasStartedPlayback = false;
    QString m_pendingAudioLang; // выбор языка до старта (или смены качества) — применяется когда появится track-list
    QString m_pendingSubLang;

    // для сохранения позиции просмотра через /v1/watching/marktime на сервере kino.pub
    int m_currentItemId = -1;
    int m_currentVideoNumber = -1;  // 1-based "video" параметр (номер эпизода в сезоне, или 1 для фильма)
    int m_currentSeasonNumber = -1; // 1-based номер сезона, -1 для фильмов (параметр не передаётся)
    double m_resumePosition = -1;   // взято из video.watching.time в ответе API, подставляется при "Играть"
    QTimer *m_progressSaveTimer = nullptr;

    // если открыли элемент из "Недавно смотрели" — какой именно сезон/видео долистать автоматически
    int m_pendingResumeSeason = -1;
    int m_pendingResumeVideoNumber = -1;

    // текущие episodes-объекты сериала, чтобы по клику в списке достать нужный video-объект
    QJsonArray m_flatEpisodes;
    QString m_pendingSeriesTitle; // title текущего открытого item'а (для эпизодов сериала)

    // счётчик неудачных reload'ов подряд (сбрасывается при реальном прогрессе позиции) —
    // просто для диагностики в логах, без авто-переключения типа потока
    int m_stallRetryCount = 0;
};
