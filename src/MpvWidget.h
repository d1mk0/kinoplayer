#pragma once

#include <QOpenGLWidget>
#include <QOpenGLFunctions>
#include <QTimer>
#include <QVariantList>
#include <mpv/client.h>
#include <mpv/render_gl.h>

// Обёртка вокруг libmpv render API поверх QOpenGLWidget.
// Также берёт на себя хоткеи (стрелки/пробел/F) и управление громкостью/буфером/дампом,
// т.к. это всё - свойства и команды mpv, а фокус клавиатуры логично держать на самом видео.
class MpvWidget : public QOpenGLWidget, protected QOpenGLFunctions
{
    Q_OBJECT
public:
    explicit MpvWidget(QWidget *parent = nullptr);
    ~MpvWidget() override;

    void command(const QVariant &params);
    void setProperty(const QString &name, const QVariant &value);
    QVariant getProperty(const QString &name) const;

    // startSeconds >= 0 — загрузить и сразу перемотать на эту позицию (для смены качества без потери места)
    void loadUrl(const QString &url, double startSeconds = -1);
    void togglePause();
    void seekRelative(double seconds);
    void seekAbsolute(double seconds);

    void setVolume(double percent); // 0..200
    double volume() const { return m_volume; }
    void adjustVolume(double deltaPercent);

    void setBufferSeconds(int seconds);   // demuxer-readahead-secs
    void setHttpProxy(const QString &proxyUrl); // пусто — отключить прокси в mpv
    void setStreamRecordPath(const QString &path); // пусто — выключить дамп в файл

    // список дорожек текущего файла: [{id,type("audio"/"sub"/"video"),lang,title,selected}, ...]
    QVariantList trackList() const;
    void refreshTracks(); // форсировать повторный опрос track-list и эмит tracksChanged
    void setAudioTrack(int id);
    void setSubtitleTrack(int id); // id <= 0 — выключить субтитры
    void addExternalSubtitle(const QString &url, const QString &lang);

    void setFullscreenFocus(); // забрать клавиатурный фокус (вызывается при входе в фуллскрин)
    void stop(); // остановить проигрывание, не убивая mpv-контекст (для кнопки "Стоп")

    // временная диагностика: печатает в консоль текущий hwdec-бэкенд/interop
    void logHwdecState(const QString &tag) const;

signals:
    void positionChanged(double seconds);
    void durationChanged(double seconds);
    void playbackStateChanged(bool paused);
    void volumeChanged(double percent);
    void fileLoaded();
    void tracksChanged(const QVariantList &tracks);
    void mpvError(const QString &message);
    void fullscreenToggleRequested();
    // диагностика сети/буферизации: пустая строка — "всё нормально", иначе короткий статус-текст
    void networkStatusChanged(const QString &status);
    // seeking/paused-for-cache висит дольше вотчдог-таймаута без изменений — похоже на то что
    // ffmpeg застрял в молчаливом reconnect-цикле и никогда не отдаст ошибку наверх сам
    void stalled();

protected:
    void initializeGL() override;
    void paintGL() override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;

private slots:
    void onMpvEvents();
    void maybeUpdate();
    void onHoldArmed();
    void onHoldRepeatTick();

private:
    static void onUpdate(void *ctx);
    static void wakeup(void *ctx);
    void handleEvent(mpv_event *event);

    mpv_handle *m_mpv = nullptr;
    mpv_render_context *m_mpvGL = nullptr;

    double m_volume = 100.0;

    // ручной repeat для зажатых стрелок влево/вправо (не полагаемся на OS autorepeat)
    Qt::Key m_heldSeekKey = Qt::Key(0);
    QTimer m_holdArmTimer;    // singleShot: порог до начала ускоренной перемотки
    QTimer m_holdRepeatTimer; // repeating: тик ускоренной перемотки

    // диагностика буферизации/перемотки — считаем сами через observed properties и комбинируем
    // в один человекочитаемый статус, чтобы отличить "сеть тупит" от "просто ничего не рисует"
    bool m_isSeeking = false;
    bool m_isPausedForCache = false;
    int m_bufferPercent = 0;
    void updateNetworkStatus();
    QTimer m_stallWatchdog; // singleShot, рестартуется на каждое изменение — тишина N секунд = stalled

    // "loadfile url replace start=N" в четыре аргумента у этой версии mpv падает с invalid
    // parameter — вместо этого грузим без options и сикаем отдельной командой после fileLoaded
    double m_pendingSeekOnLoad = -1;
};
