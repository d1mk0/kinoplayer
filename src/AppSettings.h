#pragma once

#include <QString>

class QSettings;

// Лёгкая обёртка над QSettings для непрофильных (не-auth) настроек: прокси, буфер, дамп.
// Хранится отдельно от AuthManager, т.к. это не секреты, а обычные пользовательские настройки.
class AppSettings
{
public:
    AppSettings();
    ~AppSettings();

    QString proxyUrl() const;
    void setProxyUrl(const QString &url);

    int bufferSeconds() const;
    void setBufferSeconds(int seconds);

    bool dumpEnabled() const;
    void setDumpEnabled(bool enabled);

    QString preferredQuality() const;
    void setPreferredQuality(const QString &quality);

    // "hls" | "hls4" | "http" — тип потока для воспроизведения
    QString streamType() const;
    void setStreamType(const QString &type);

private:
    QSettings *m_settings;
};
