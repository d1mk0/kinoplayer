#include "MpvWidget.h"

#include <QMetaObject>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QDebug>
#include <QVariantMap>
#include <cstdint>
#include <stdexcept>

namespace {
void *getProcAddressMpv(void *ctx, const char *name)
{
    Q_UNUSED(ctx)
    QOpenGLContext *glctx = QOpenGLContext::currentContext();
    if (!glctx) return nullptr;
    return reinterpret_cast<void *>(glctx->getProcAddress(QByteArray(name)));
}

// Рекурсивно превращает mpv_node (используется для track-list и т.п.) в QVariant.
QVariant nodeToVariant(const mpv_node *node)
{
    switch (node->format) {
    case MPV_FORMAT_STRING:
        return QString::fromUtf8(node->u.string);
    case MPV_FORMAT_FLAG:
        return node->u.flag != 0;
    case MPV_FORMAT_INT64:
        return static_cast<qlonglong>(node->u.int64);
    case MPV_FORMAT_DOUBLE:
        return node->u.double_;
    case MPV_FORMAT_NODE_ARRAY: {
        QVariantList list;
        for (int i = 0; i < node->u.list->num; ++i)
            list.append(nodeToVariant(&node->u.list->values[i]));
        return list;
    }
    case MPV_FORMAT_NODE_MAP: {
        QVariantMap map;
        for (int i = 0; i < node->u.list->num; ++i)
            map[QString::fromUtf8(node->u.list->keys[i])] = nodeToVariant(&node->u.list->values[i]);
        return map;
    }
    default:
        return {};
    }
}

// Пороги ручного повтора для зажатых стрелок: сначала одиночный тап на 5с,
// через HOLD_THRESHOLD_MS зажатия переходим на ускоренную перемотку RAMP_SECONDS_PER_SEC/сек.
constexpr int HOLD_THRESHOLD_MS = 400;
constexpr int HOLD_TICK_MS = 100;
constexpr double RAMP_SECONDS_PER_SEC = 60.0;
constexpr double TAP_SEEK_SECONDS = 5.0;
constexpr double VOLUME_STEP = 5.0;
constexpr double VOLUME_MAX = 200.0;
}

MpvWidget::MpvWidget(QWidget *parent)
    : QOpenGLWidget(parent)
{
    setFocusPolicy(Qt::StrongFocus);

    m_mpv = mpv_create();
    if (!m_mpv)
        throw std::runtime_error("could not create mpv context");

    mpv_set_option_string(m_mpv, "terminal", "no");
    mpv_set_option_string(m_mpv, "input-default-bindings", "no");
    mpv_set_option_string(m_mpv, "input-vo-keyboard", "no");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    // разумный таймаут на сеть — без него зависшее соединение ждётся бесконечно
    mpv_set_option_string(m_mpv, "network-timeout", "10");
    // ВАЖНО: reconnect-опции ffmpeg (stream-lavf-o=reconnect=1,...) сюда специально НЕ добавлены —
    // они прячут обрыв внутри одного blocking-вызова, который наш собственный "stop"/reload не
    // может прервать, пока ffmpeg сам не сдастся (а он в некоторых случаях не сдаётся вообще).
    // Пусть network-timeout честно роняет соединение с ошибкой — тогда наш watchdog/mpvError
    // реально успевают перезапустить поток, а не крутятся вхолостую поверх зависшего ffmpeg.
    mpv_set_option_string(m_mpv, "ytdl", "no");
    // vo=libmpv отдаёт рендеринг нам через render API вместо отдельного окна
    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "keep-open", "yes");
    // громкость можно поднимать выше "родных" 100% вплоть до 200%
    mpv_set_option_string(m_mpv, "volume-max", "200");
    mpv_set_option_string(m_mpv, "volume", "100");
    // разумный дефолт буфера, дальше регулируется из UI через setBufferSeconds()
    mpv_set_option_string(m_mpv, "demuxer-readahead-secs", "20");

    if (mpv_initialize(m_mpv) < 0)
        throw std::runtime_error("mpv failed to initialize");

    // диагностика сетевых попыток demuxer'а (переподключения/таймауты/http-ошибки) —
    // фильтруем по ключевым словам, полный verbose-лог слишком шумный
    mpv_request_log_messages(m_mpv, "v");

    mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
    // диагностика: реально ли сеть тупит (буферизация/перемотка) или проблема где-то ещё
    mpv_observe_property(m_mpv, 0, "seeking", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "paused-for-cache", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 0, "cache-buffering-state", MPV_FORMAT_INT64);

    mpv_set_wakeup_callback(m_mpv, MpvWidget::wakeup, this);

    m_holdArmTimer.setSingleShot(true);
    connect(&m_holdArmTimer, &QTimer::timeout, this, &MpvWidget::onHoldArmed);
    m_holdRepeatTimer.setInterval(HOLD_TICK_MS);
    connect(&m_holdRepeatTimer, &QTimer::timeout, this, &MpvWidget::onHoldRepeatTick);

    m_stallWatchdog.setSingleShot(true);
    connect(&m_stallWatchdog, &QTimer::timeout, this, [this]() {
        qWarning().noquote() << "[player] watchdog: тишина в seeking/paused-for-cache дольше порога — считаем что завис";
        emit stalled();
    });
}

MpvWidget::~MpvWidget()
{
    makeCurrent();
    if (m_mpvGL)
        mpv_render_context_free(m_mpvGL);
    mpv_terminate_destroy(m_mpv);
    doneCurrent();
}

void MpvWidget::initializeGL()
{
    initializeOpenGLFunctions();

    // при реэродителинге виджета в другое top-level окно (вход/выход из фуллскрина)
    // Qt пересоздаёt GL-контекст и снова дёргает initializeGL() — старый render-контекст
    // нужно сначала освободить, иначе mpv_render_context_create падает на втором вызове
    if (m_mpvGL) {
        mpv_render_context_free(m_mpvGL);
        m_mpvGL = nullptr;
    }

    mpv_opengl_init_params glInitParams{ getProcAddressMpv, nullptr };
    mpv_render_param params[]{
        { MPV_RENDER_PARAM_API_TYPE, const_cast<char *>(MPV_RENDER_API_TYPE_OPENGL) },
        { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInitParams },
        { MPV_RENDER_PARAM_INVALID, nullptr }
    };

    if (mpv_render_context_create(&m_mpvGL, m_mpv, params) < 0)
        throw std::runtime_error("failed to initialize mpv render context");

    mpv_render_context_set_update_callback(m_mpvGL, MpvWidget::onUpdate, this);
}

void MpvWidget::paintGL()
{
    if (!m_mpvGL) return;

    mpv_opengl_fbo mpfbo{ static_cast<int>(defaultFramebufferObject()),
                          static_cast<int>(width() * devicePixelRatioF()),
                          static_cast<int>(height() * devicePixelRatioF()),
                          0 };
    int flip_y{ 1 };

    mpv_render_param params[]{
        { MPV_RENDER_PARAM_OPENGL_FBO, &mpfbo },
        { MPV_RENDER_PARAM_FLIP_Y, &flip_y },
        { MPV_RENDER_PARAM_INVALID, nullptr }
    };
    mpv_render_context_render(m_mpvGL, params);
}

void MpvWidget::onUpdate(void *ctx)
{
    QMetaObject::invokeMethod(static_cast<MpvWidget *>(ctx), "maybeUpdate", Qt::QueuedConnection);
}

void MpvWidget::maybeUpdate()
{
    update();
}

void MpvWidget::wakeup(void *ctx)
{
    QMetaObject::invokeMethod(static_cast<MpvWidget *>(ctx), "onMpvEvents", Qt::QueuedConnection);
}

void MpvWidget::onMpvEvents()
{
    while (m_mpv) {
        mpv_event *event = mpv_wait_event(m_mpv, 0);
        if (event->event_id == MPV_EVENT_NONE) break;
        handleEvent(event);
    }
}

void MpvWidget::handleEvent(mpv_event *event)
{
    switch (event->event_id) {
    case MPV_EVENT_PROPERTY_CHANGE: {
        auto *prop = static_cast<mpv_event_property *>(event->data);
        QString name(prop->name);
        if (name == "time-pos" && prop->format == MPV_FORMAT_DOUBLE) {
            emit positionChanged(*static_cast<double *>(prop->data));
        } else if (name == "duration" && prop->format == MPV_FORMAT_DOUBLE) {
            emit durationChanged(*static_cast<double *>(prop->data));
        } else if (name == "pause" && prop->format == MPV_FORMAT_FLAG) {
            emit playbackStateChanged(*static_cast<int *>(prop->data) != 0);
        } else if (name == "seeking" && prop->format == MPV_FORMAT_FLAG) {
            m_isSeeking = *static_cast<int *>(prop->data) != 0;
            qDebug().noquote() << "[player] seeking =" << m_isSeeking;
            updateNetworkStatus();
        } else if (name == "paused-for-cache" && prop->format == MPV_FORMAT_FLAG) {
            m_isPausedForCache = *static_cast<int *>(prop->data) != 0;
            qDebug().noquote() << "[player] paused-for-cache =" << m_isPausedForCache;
            updateNetworkStatus();
        } else if (name == "cache-buffering-state" && prop->format == MPV_FORMAT_INT64) {
            m_bufferPercent = static_cast<int>(*static_cast<int64_t *>(prop->data));
            updateNetworkStatus();
        }
        break;
    }
    case MPV_EVENT_FILE_LOADED:
        emit fileLoaded();
        refreshTracks();
        if (m_pendingSeekOnLoad >= 0) {
            seekAbsolute(m_pendingSeekOnLoad);
            m_pendingSeekOnLoad = -1;
        }
        break;
    case MPV_EVENT_END_FILE: {
        auto *ef = static_cast<mpv_event_end_file *>(event->data);
        if (ef->error < 0)
            emit mpvError(QString::fromUtf8(mpv_error_string(ef->error)));
        break;
    }
    case MPV_EVENT_LOG_MESSAGE: {
        auto *msg = static_cast<mpv_event_log_message *>(event->data);
        QString text = QString::fromUtf8(msg->text).trimmed();
        // только сетевые/demuxer-события — переподключения, таймауты, http-ошибки
        static const QStringList keywords = {
            "http", "tcp", "tls", "ssl", "reconnect", "timeout", "timed out",
            "connection", "refused", "reset", "dns", "resolve", "retry", "failed to open"
        };
        for (const QString &kw : keywords) {
            if (text.contains(kw, Qt::CaseInsensitive)) {
                qDebug().noquote() << "[mpv-net/" + QString::fromUtf8(msg->prefix) + "]" << text;
                break;
            }
        }
        break;
    }
    default:
        break;
    }
}

void MpvWidget::command(const QVariant &params)
{
    QStringList args = params.toStringList();
    QVector<QByteArray> byteArgs;
    QVector<const char *> cArgs;
    for (const QString &a : args) byteArgs.append(a.toUtf8());
    for (auto &b : byteArgs) cArgs.append(b.constData());
    cArgs.append(nullptr);

    int err = mpv_command(m_mpv, cArgs.data());
    if (err < 0) {
        qWarning().noquote() << "[mpv-cmd] ошибка" << mpv_error_string(err)
                              << "для команды:" << args.join(' ');
    } else {
        qDebug().noquote() << "[mpv-cmd] ok:" << args.join(' ');
    }
}

void MpvWidget::setProperty(const QString &name, const QVariant &value)
{
    QByteArray val = value.toString().toUtf8();
    mpv_set_property_string(m_mpv, name.toUtf8().constData(), val.constData());
}

QVariant MpvWidget::getProperty(const QString &name) const
{
    char *result = mpv_get_property_string(m_mpv, name.toUtf8().constData());
    if (!result) return {};
    QString s = QString::fromUtf8(result);
    mpv_free(result);
    return s;
}

void MpvWidget::loadUrl(const QString &url, double startSeconds)
{
    // раньше тут был четвёртый аргумент "start=N" прямо в команде loadfile — у этой версии
    // mpv такая форма падает с "invalid parameter" (диагностировано вместе с пользователем).
    // Вместо этого запоминаем позицию и сикаем отдельной командой сразу после MPV_EVENT_FILE_LOADED —
    // именно такая форма (plain "seek N absolute") уже проверенно работает.
    m_pendingSeekOnLoad = startSeconds;

    // явный stop перед loadfile — чтобы гарантированно порвать предыдущий decode/hwdec
    // пайплайн, а не полагаться на неявный teardown внутри "loadfile ... replace"
    command(QStringList{ "stop" });
    command(QStringList{ "loadfile", url, "replace" });
}

void MpvWidget::togglePause()
{
    if (m_isSeeking || m_isPausedForCache) {
        // юзер сам ткнул play/pause, пока висим в перемотке/буферизации — не ждём 10с вотчдога,
        // считаем это явным запросом на немедленное переподключение
        m_stallWatchdog.stop();
        qWarning().noquote() << "[player] play/pause во время seeking/paused-for-cache — форсируем reconnect сразу";
        emit stalled();
        return;
    }
    bool paused = getProperty("pause").toString() == "yes";
    setProperty("pause", paused ? "no" : "yes");
}

void MpvWidget::seekRelative(double seconds)
{
    command(QStringList{ "seek", QString::number(seconds), "relative" });
}

void MpvWidget::seekAbsolute(double seconds)
{
    command(QStringList{ "seek", QString::number(seconds), "absolute" });
}

void MpvWidget::setVolume(double percent)
{
    m_volume = qBound(0.0, percent, VOLUME_MAX);
    setProperty("volume", QString::number(m_volume));
    emit volumeChanged(m_volume);
}

void MpvWidget::adjustVolume(double deltaPercent)
{
    setVolume(m_volume + deltaPercent);
}

void MpvWidget::setBufferSeconds(int seconds)
{
    setProperty("demuxer-readahead-secs", QString::number(qMax(1, seconds)));
}

void MpvWidget::setHttpProxy(const QString &proxyUrl)
{
    // пустая строка - валидное значение для mpv, полностью отключает прокси
    setProperty("http-proxy", proxyUrl);
}

void MpvWidget::setStreamRecordPath(const QString &path)
{
    setProperty("stream-record", path);
}

QVariantList MpvWidget::trackList() const
{
    mpv_node node;
    if (mpv_get_property(m_mpv, "track-list", MPV_FORMAT_NODE, &node) < 0)
        return {};
    QVariant v = nodeToVariant(&node);
    mpv_free_node_contents(&node);
    return v.toList();
}

void MpvWidget::refreshTracks()
{
    emit tracksChanged(trackList());
}

void MpvWidget::setAudioTrack(int id)
{
    setProperty("aid", QString::number(id));
}

void MpvWidget::setSubtitleTrack(int id)
{
    setProperty("sid", id > 0 ? QString::number(id) : QString("no"));
}

void MpvWidget::addExternalSubtitle(const QString &url, const QString &lang)
{
    // sub-add <url> <flags> <title> <lang> — "auto" не переключает автоматически, просто добавляет дорожку
    command(QStringList{ "sub-add", url, "auto", "", lang });
}

void MpvWidget::updateNetworkStatus()
{
    QString status;
    if (m_isSeeking)
        status = "Перемотка...";
    else if (m_isPausedForCache)
        status = QString("Буферизация %1%").arg(m_bufferPercent);

    if (m_isSeeking || m_isPausedForCache) {
        // рестартуем на каждое изменение (в т.ч. рост процента буфера) — сработает, только
        // если состояние не менялось вообще ни разу за весь период вотчдога (10с)
        m_stallWatchdog.start(10000);
    } else {
        m_stallWatchdog.stop();
    }

    emit networkStatusChanged(status);
}

void MpvWidget::setFullscreenFocus()
{
    setFocus(Qt::OtherFocusReason);
}

void MpvWidget::stop()
{
    command(QStringList{ "stop" });
}

void MpvWidget::logHwdecState(const QString &tag) const
{
    QVariant current = getProperty("hwdec-current");
    QVariant interop = getProperty("hwdec-interop");
    qDebug().noquote() << QString("[hwdec %1] current=%2 interop=%3")
                               .arg(tag, current.toString(), interop.toString());
}

void MpvWidget::mousePressEvent(QMouseEvent *event)
{
    setFocus(Qt::MouseFocusReason);
    QOpenGLWidget::mousePressEvent(event);
}

void MpvWidget::mouseDoubleClickEvent(QMouseEvent *event)
{
    // и вход, и выход из фуллскрина — один и тот же toggle-сигнал, MainWindow сам решает,
    // что сейчас нужно (enterFullscreen/exitFullscreen)
    emit fullscreenToggleRequested();
    event->accept();
}

void MpvWidget::wheelEvent(QWheelEvent *event)
{
    // крутим вверх (от себя) — громче, вниз (к себе, как пролистать документ) — тише.
    // одна "нотка" стандартного колеса = 120 в angleDelta
    int notches = event->angleDelta().y() / 120;
    if (notches != 0)
        adjustVolume(notches * VOLUME_STEP);
    event->accept();
}

void MpvWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->isAutoRepeat()) {
        // ускорение зажатых стрелок делаем сами таймерами, OS autorepeat игнорируем
        event->accept();
        return;
    }

    switch (event->key()) {
    case Qt::Key_Left:
    case Qt::Key_Right: {
        m_heldSeekKey = static_cast<Qt::Key>(event->key());
        double dir = (event->key() == Qt::Key_Left) ? -1.0 : 1.0;
        seekRelative(dir * TAP_SEEK_SECONDS);
        m_holdArmTimer.start(HOLD_THRESHOLD_MS);
        event->accept();
        return;
    }
    case Qt::Key_Up:
        adjustVolume(VOLUME_STEP);
        event->accept();
        return;
    case Qt::Key_Down:
        adjustVolume(-VOLUME_STEP);
        event->accept();
        return;
    case Qt::Key_Space:
        togglePause();
        event->accept();
        return;
    case Qt::Key_F:
        emit fullscreenToggleRequested();
        event->accept();
        return;
    default:
        break;
    }
    QOpenGLWidget::keyPressEvent(event);
}

void MpvWidget::keyReleaseEvent(QKeyEvent *event)
{
    if (event->isAutoRepeat()) {
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right) {
        if (m_heldSeekKey == event->key()) {
            m_holdArmTimer.stop();
            m_holdRepeatTimer.stop();
            m_heldSeekKey = Qt::Key(0);
        }
        event->accept();
        return;
    }
    QOpenGLWidget::keyReleaseEvent(event);
}

void MpvWidget::onHoldArmed()
{
    if (m_heldSeekKey == Qt::Key_Left || m_heldSeekKey == Qt::Key_Right)
        m_holdRepeatTimer.start();
}

void MpvWidget::onHoldRepeatTick()
{
    double dir = (m_heldSeekKey == Qt::Key_Left) ? -1.0 : 1.0;
    seekRelative(dir * RAMP_SECONDS_PER_SEC * (HOLD_TICK_MS / 1000.0));
}
