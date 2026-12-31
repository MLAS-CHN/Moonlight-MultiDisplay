#pragma once

#include "identitymanager.h"
#include "nvapp.h"
#include "nvaddress.h"

#include <Limelight.h>

#include <QUrl>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QImage>
#include <QVector>

#include <exception>

class NvComputer;

// Entries travel in stream order, but saved preferences belong to a host device.
// A zero override inherits the corresponding global streaming preference.
struct NvDisplayRequest
{
    NvDisplayRequest(int device) : id(device) {}

    int id;
    int width = 0;
    int height = 0;
    int fps = 0;
    int bitrateKbps = 0;
    QString localDisplay;

    bool valid() const
    {
        auto dimension = [](int value) {
            return value == 0 || (value >= 256 && value <= 8192 && value % 2 == 0);
        };
        return id >= 0 && id < LI_MAX_VIDEO_STREAMS && dimension(width) && dimension(height) &&
               (!fps || (fps >= 10 && fps <= 9999)) &&
               (!bitrateKbps || (bitrateKbps >= 500 && bitrateKbps <= 500000));
    }

    QVariantMap settings() const
    {
        return {{"width", width}, {"height", height}, {"fps", fps}, {"bitrateKbps", bitrateKbps},
                {"localDisplay", localDisplay}};
    }

    bool load(const QVariantMap& values)
    {
        auto read = [&](const QString& key) {
            bool ok;
            int value = values.value(key, 0).toInt(&ok);
            return ok ? value : -1;
        };
        width = read("width");
        height = read("height");
        fps = read("fps");
        bitrateKbps = read("bitrateKbps");
        localDisplay = values.value("localDisplay").toString();
        return valid();
    }
};

// Only a complete v1 advertisement enables monitor selection. A zero mask
// on a v1 host means all configured devices are offline.
struct NvMonitorCapabilities
{
    int version = 0;
    int count = 1;
    int mask = 1;

    bool isAvailable(int device) const
    {
        return device >= 0 && device < count && (mask & (1 << device));
    }

    bool acceptsSelection(const QVector<NvDisplayRequest>& devices) const
    {
        if (devices.isEmpty() || devices.size() > LI_MAX_VIDEO_STREAMS) {
            return false;
        }
        int selected = 0;
        for (const auto& request : devices) {
            const int device = request.id;
            if (!request.valid() || !isAvailable(device) || (device != 0 && version != 1) || (selected & (1 << device))) {
                return false;
            }
            selected |= 1 << device;
        }
        return true;
    }

    // Resolve all inherited values before replacing the launch mode with track zero.
    bool configureDisplays(const QVector<NvDisplayRequest>& devices, STREAM_CONFIGURATION& config) const
    {
        if (!acceptsSelection(devices)) {
            return false;
        }
        const bool legacy = devices.size() == 1 && devices.first().id == 0;
        config.videoStreamCount = legacy ? 0 : int(devices.size());
        for (int i = 0; i < devices.size(); i++) {
            const auto& d = devices[i];
            config.videoStreams[i] = {d.id, d.width ? d.width : config.width, d.height ? d.height : config.height,
                                      d.fps ? d.fps : config.fps,
                                      d.fps && d.fps != config.fps ? 0 : config.clientRefreshRateX100,
                                      d.bitrateKbps ? d.bitrateKbps : config.bitrate, nullptr};
        }
        const auto& first = config.videoStreams[0];
        config.width = first.width;
        config.height = first.height;
        config.fps = first.fps;
        config.clientRefreshRateX100 = first.clientRefreshRateX100;
        if (legacy) {
            // Legacy hosts only understand the overall session budget.
            config.bitrate = qMin(config.bitrate, first.bitrateKbps);
        }
        return true;
    }

    bool operator!=(const NvMonitorCapabilities& other) const
    {
        return version != other.version || count != other.count || mask != other.mask;
    }
};

class NvDisplayMode
{
public:
    bool operator==(const NvDisplayMode& other) const
    {
        return width == other.width &&
                height == other.height &&
                refreshRate == other.refreshRate;
    }

    int width;
    int height;
    int refreshRate;
};
Q_DECLARE_TYPEINFO(NvDisplayMode, Q_PRIMITIVE_TYPE);

class GfeHttpResponseException : public std::exception
{
public:
    GfeHttpResponseException(int statusCode, QString message) :
        m_StatusCode(statusCode),
        m_StatusMessage(message.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_StatusMessage.constData();
    }

    const char* getStatusMessage() const
    {
        return m_StatusMessage.constData();
    }

    int getStatusCode() const
    {
        return m_StatusCode;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_StatusMessage) + " (Error " + QString::number(m_StatusCode) + ")";
    }

private:
    int m_StatusCode;
    QByteArray m_StatusMessage;
};

class QtNetworkReplyException : public std::exception
{
public:
    QtNetworkReplyException(QNetworkReply::NetworkError error, QString errorText) :
        m_Error(error),
        m_ErrorText(errorText.toUtf8())
    {

    }

    const char* what() const throw()
    {
        return m_ErrorText.constData();
    }

    const char* getErrorText() const
    {
        return m_ErrorText.constData();
    }

    QNetworkReply::NetworkError getError() const
    {
        return m_Error;
    }

    QString toQString() const
    {
        return QString::fromUtf8(m_ErrorText) + " (Error " + QString::number(m_Error) + ")";
    }

private:
    QNetworkReply::NetworkError m_Error;
    QByteArray m_ErrorText;
};

class NvHTTP : public QObject
{
    Q_OBJECT

public:
    enum NvLogLevel {
        NVLL_NONE,
        NVLL_ERROR,
        NVLL_VERBOSE
    };

    explicit NvHTTP(NvAddress address, uint16_t httpsPort, QSslCertificate serverCert, bool useTrueUid, QNetworkAccessManager* nam = nullptr, bool preferHttps = false);

    explicit NvHTTP(NvComputer* computer, QNetworkAccessManager* nam = nullptr);

    static
    int
    getCurrentGame(QString serverInfo);

    QString
    getServerInfo(NvLogLevel logLevel, bool fastFail = false);

    static
    void
    verifyResponseStatus(QString xml);

    static
    QString
    getXmlString(QString xml,
                 QString tagName);

    static
    QByteArray
    getXmlStringFromHex(QString xml,
                        QString tagName);

    QString
    openConnectionToString(QUrl baseUrl,
                           QString command,
                           QString arguments,
                           int timeoutMs,
                           NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    QByteArray
    openConnectionToByteArray(QUrl url,
                              const QByteArray* postBody,
                              QString contentType,
                              int timeoutMs,
                              NvLogLevel logLevel = NvLogLevel::NVLL_VERBOSE);

    void setServerCert(QSslCertificate serverCert);
    void setPreferHttps(bool preferHttps);
    void setAddress(NvAddress address);
    void setHttpsPort(uint16_t port);
    void setTrueUid(bool useTrueUid);

    NvAddress address();

    QSslCertificate serverCert();

    uint16_t httpPort();

    uint16_t httpsPort();

    bool useTrueUid();

    void
    quitApp();

    void
    startApp(QString verb,
             bool isGfe,
             int appId,
             PSTREAM_CONFIGURATION streamConfig,
             bool sops,
             bool localAudio,
             int gamepadMask,
             bool persistGameControllersOnDisconnect,
             QString& rtspSessionUrl);

    QVector<NvApp>
    getAppList();

    QImage
    getBoxArt(int appId);

    static
    QVector<NvDisplayMode>
    getDisplayModeList(QString serverInfo, NvMonitorCapabilities* monitors = nullptr);

    QUrl m_BaseUrlHttp;
    QUrl m_BaseUrlHttps;
private:
    void
    handleSslErrors(QNetworkReply* reply, const QList<QSslError>& errors);

    QNetworkReply*
    openConnection(QUrl baseUrl,
                   QString command,
                   QString arguments,
                   int timeoutMs,
                   NvLogLevel logLevel);

    QNetworkReply*
    openConnection(QUrl url,
                   const QByteArray* postBody,
                   QString contentType,
                   int timeoutMs,
                   NvLogLevel logLevel);

    NvAddress m_Address;
    QNetworkAccessManager* m_Nam;
    QSslCertificate m_ServerCert;
    bool m_PreferHttps;
    bool m_UseTrueUid;
};
