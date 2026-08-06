#include "AppSettings.h"

#include <QSettings>
#include <QCoreApplication>

AppSettings::AppSettings()
{
    m_settings = new QSettings(QSettings::IniFormat, QSettings::UserScope, "kinoplayer", "kinoplayer");
}

AppSettings::~AppSettings()
{
    delete m_settings;
}

QString AppSettings::proxyUrl() const
{
    return m_settings->value("network/proxy_url", "").toString();
}

void AppSettings::setProxyUrl(const QString &url)
{
    m_settings->setValue("network/proxy_url", url);
}

int AppSettings::bufferSeconds() const
{
    return m_settings->value("network/buffer_seconds", 20).toInt();
}

void AppSettings::setBufferSeconds(int seconds)
{
    m_settings->setValue("network/buffer_seconds", seconds);
}

bool AppSettings::dumpEnabled() const
{
    return m_settings->value("dump/enabled", false).toBool();
}

void AppSettings::setDumpEnabled(bool enabled)
{
    m_settings->setValue("dump/enabled", enabled);
}

QString AppSettings::preferredQuality() const
{
    return m_settings->value("playback/preferred_quality", "1080p").toString();
}

void AppSettings::setPreferredQuality(const QString &quality)
{
    m_settings->setValue("playback/preferred_quality", quality);
}

QString AppSettings::streamType() const
{
    return m_settings->value("playback/stream_type", "hls4").toString();
}

void AppSettings::setStreamType(const QString &type)
{
    m_settings->setValue("playback/stream_type", type);
}
