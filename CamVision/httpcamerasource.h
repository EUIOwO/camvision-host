#ifndef HTTPCAMERASOURCE_H
#define HTTPCAMERASOURCE_H

#include "icamerasource.h"
#include "fpscounter.h"

#include <QByteArray>
#include <QStringList>
#include <QTimer>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>

class QNetworkAccessManager;
class QNetworkReply;

class HttpCameraSource : public ICameraSource
{
    Q_OBJECT
public:
    explicit HttpCameraSource(QObject *parent = nullptr);

    SourceType sourceType() const override;
    QString displayName() const override;

    void setEndpoint(const QString &endpoint) override;
    QString endpoint() const override;

    void refreshEndpoints() override;
    void captureFrame() override;
    void startStream() override;
    void deactivate(DeactivateReason reason) override;

    void initInThread();

    void applySettings(const CameraSettings &settings, quint64 requestId) override;
    quint32 supportedSettings() const override;

private:
    enum class RequestMode
    {
        None,
        Capture,
        Stream
    };

    QString normalizedEndpoint(const QString &endpoint) const;
    QStringList suggestedEndpoints() const;
    QUrl urlForPath(const QString &path) const;

    void startCaptureRequest();
    void StartStreamRequest();
    void abortCurrentRequest();

    void onReplyReadyRead(QNetworkReply *reply);
    void onReplyMetaDataChanged(QNetworkReply *reply);
    void onReplyFinished(QNetworkReply *reply);

    bool readStreamBoundary(QNetworkReply *reply);
    void parseMjpegBuffer();
    void publishJpegFrame(const QByteArray &jpeg, quint32 frameId);

    void onStallTimeOut();
    void onConnectTimeout();
    void onReconnecTimeOut();
    void failStream(const QString &reason, QNetworkReply *reply = nullptr);
    void scheduleReconnect(const QString &reason);

    void updateStatus(const QString &text);

    void onSettingsReplyFinished(QNetworkReply *reply);

    QString m_endpoint;
    QString m_lastStatusText;

    QNetworkAccessManager *m_network = nullptr; //负责发送http请求
    QNetworkReply *m_reply = nullptr;
    RequestMode m_requestMode = RequestMode::None;
    QTimer *m_stallTimer = nullptr; //检测视频流是否长时间没有完整帧
    QTimer *m_connectTimeoutTimer = nullptr;
    QTimer *m_reconnectTimer = nullptr; //控制异常后的自动重连
    QByteArray m_streamBuffer;
    QByteArray m_boundary;

    QNetworkReply *m_settingReply = nullptr;
    QTimer *m_settingsTimer = nullptr;
    CameraSettings m_settingRequest;
    quint64 m_settingRequestId = 0;
    bool m_settingsPending = false;

    bool m_streaming = false;
    int m_reconnectAttempts = 0; //重连次数

    bool m_hasLastFrameId = false;
    quint32 m_lastFrameId = 0;

    /*统计成员*/
    QTimer *m_statsTimer = nullptr;//1s统计一次
    quint64 m_framesParsed = 0;       // 成功解码的视频帧数
    quint64 m_sequenceLost = 0;       // 帧号缺口累计
    quint64 m_duplicates = 0;         // 重复帧累计
    quint64 m_rebases = 0;            // 帧号回退/重置累计



    FpsCounter m_fpsCounter;
};

#endif // HTTPCAMERASOURCE_H
