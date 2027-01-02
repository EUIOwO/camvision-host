#include "httpcamerasource.h"

#include "logger.h"

#include <QImage>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QUrlQuery>

namespace
{
    const char kDefaultHttpEndpoint[] = "http://192.168.4.1"; // 默认摄像头http地址

    const int kConnectTimeoutMs = 5000;                   // 连接超时时间
    const qint64 kMaxFrameBytes = 1024 * 1024;            // 限制单帧图片最大大小
    const qint64 kMaxStreamBufferBytes = 2 * 1024 * 1024; // 限制视频流缓存大小
    const int kMaxPartHeaderBytes = 8192;                 // 限制视频流中单个数据部分的请求头长度
    const int kStreamStallTimeoutMs = 3500;               // 视频流长时间没有数据时触发超时处理
    const int kMaxReconnectBaseMs = 16000;                // 重连等待时间的基础上限参数

    // 用于解析MJPEG分段头
    QByteArray headerSectionValue(const QByteArray &headers, const QByteArray &name)
    {
        const QList<QByteArray> lines = headers.split('\n');

        for (const QByteArray &rawLine : lines)
        {
            const QByteArray line = rawLine.trimmed();
            const int colon = line.indexOf(':');
            if (colon <= 0)
            {
                continue;
            }

            if (line.left(colon).trimmed().compare(name, Qt::CaseInsensitive) == 0)
            {
                return line.mid(colon + 1).trimmed();
            }
        }
        return QByteArray();
    }

}
HttpCameraSource::HttpCameraSource(QObject *parent)
    : ICameraSource(parent), m_endpoint(QString::fromLatin1(kDefaultHttpEndpoint))
{
}

ICameraSource::SourceType HttpCameraSource::sourceType() const
{
    return SourceType::Http;
}

QString HttpCameraSource::displayName() const
{
    return QStringLiteral("WiFi HTTP");
}

void HttpCameraSource::setEndpoint(const QString &endpoint)
{

    const QString normalized = normalizedEndpoint(endpoint);
    if (m_endpoint == normalized)
    {
        return;
    }
    m_endpoint = normalized;
}

QString HttpCameraSource::endpoint() const
{
    return m_endpoint;
}

void HttpCameraSource::refreshEndpoints()
{
    // HTTP 链路不像串口那样能枚举设备，这里先返回“最近输入 + 常用示例”。
    // 这样 UI 切到 HTTP 时会立刻给出可编辑的样例地址，减少后续接线成本。
    emit endpointsChanged(suggestedEndpoints());
}

void HttpCameraSource::captureFrame()
{
    m_streaming = false;
    m_stallTimer->stop();
    m_reconnectTimer->stop();

    abortCurrentRequest();
    m_streamBuffer.clear();
    m_fpsCounter.reset();
    emit fpsUpdated(0.0);

    setState(SourceState::Connecting);
    updateStatus(QStringLiteral("正在获取Http图像..."));
    startCaptureRequest();
}

void HttpCameraSource::startStream()
{
    if (m_streaming && m_requestMode == RequestMode::Stream)
    {
        return;
    }

    abortCurrentRequest();
    m_stallTimer->stop();
    m_reconnectTimer->stop();

    m_streaming = true;
    m_reconnectAttempts = 0;
    m_hasLastFrameId = false;
    m_streamBuffer.clear();
    m_fpsCounter.reset();
    emit fpsUpdated(0.0);

    StartStreamRequest();
}

void HttpCameraSource::deactivate(ICameraSource::DeactivateReason reason)
{
    setState(SourceState::Stopping);

    m_streaming = false;
    m_stallTimer->stop();
    m_reconnectTimer->stop();
    abortCurrentRequest();

    m_streamBuffer.clear();
    m_boundary.clear();
    m_fpsCounter.reset();
    emit fpsUpdated(0.0);

    const bool keepSourceReady = reason == DeactivateReason::StopStreaming;

    if (keepSourceReady)
    {
        updateStatus(QStringLiteral("HTTP 视频流已停止"));
        setState(SourceState::Ready);
    }
    else
    {
        updateStatus(QStringLiteral("offline"));
        setState(SourceState::Idle);
    }

    // true表示本地 Reply 已终止并清理，不代表设备返回了应用层 ACK
    emit deactivationFinished(reason, true);
}

void HttpCameraSource::initInThread()
{
    m_network = new QNetworkAccessManager(this);
    m_stallTimer = new QTimer(this);
    m_connectTimeoutTimer = new QTimer(this);
    m_reconnectTimer = new QTimer(this);
    m_stallTimer->setSingleShot(true);
    m_connectTimeoutTimer->setSingleShot(true);
    m_reconnectTimer->setSingleShot(true);

    connect(m_stallTimer, &QTimer::timeout, this, &HttpCameraSource::onStallTimeOut);
    connect(m_connectTimeoutTimer, QTimer::timeout, this, &HttpCameraSource::onConnectTimeout);
    connect(m_reconnectTimer, &QTimer::timeout, this, &HttpCameraSource::onReconnecTimeOut);

    m_statsTimer = new QTimer(this);
    m_statsTimer->setInterval(1000);
    connect(m_statsTimer, &QTimer::timeout, this, [this]()
            {
        if(!m_streaming)
        {
            return;
        }

        SourceStats s;
        s.framesParsed = m_framesParsed;
        s.sequenceLost = m_sequenceLost;
        s.duplicates = m_duplicates;
        s.rebases = m_rebases;
        s.fps = m_fpsCounter.currentFps();

        if (m_frameQueue)
        {
            s.queueDropped = m_frameQueue->dropped();
            s.queueSize = m_frameQueue->size();
            s.queueCapacity = m_frameQueue->capacity();
        }
        emit statsUpdated(s); });

    m_settingsTimer = new QTimer(this);
    m_settingsTimer->setSingleShot(true);
    connect(m_settingsTimer, &QTimer::timeout, this, [this](){
        if(!m_settingsPending || !m_settingReply)
        {
            return;
        }
        QNetworkReply *reply = m_settingReply;
        m_settingReply = nullptr;
        m_settingsPending = false;
        reply->abort();
        reply->deleteLater();

        SettingResult r;
        r.outcome = SettingOutcome::Timeout;
        r.reason = QStringLiteral("HTTP 设置确认超时，设备实际参数未确认");
        emit settingFinished(m_settingRequestId, r);
    });

    m_statsTimer->start();
}

void HttpCameraSource::applySettings(const CameraSettings &settings, quint64 requestId)
{
    SettingResult r;
    if (m_settingsPending)
    {
        r.outcome = SettingOutcome::Busy;
        r.reason = QStringLiteral("正在处理上一次设置请求，请稍后重试");
        emit settingFinished(requestId, r);
        return;
    }

    const QSize resolution = settings.resolution;
    const QString sizeName = resolution == QSize(160, 120) ? QStringLiteral("QQVGA")
                           : resolution == QSize(320, 240) ? QStringLiteral("QVGA")
                                                           : QStringLiteral("VGA");

    QUrl url = urlForPath(QStringLiteral("api/settings"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("size"), sizeName);
    query.addQueryItem(QStringLiteral("vflip"), settings.verticalFlip ? QStringLiteral("1") : QStringLiteral("0"));
    query.addQueryItem(QStringLiteral("hflip"), settings.horizontalFlip ? QStringLiteral("1") : QStringLiteral("0"));
    query.addQueryItem(QStringLiteral("brightness"), QString::number(settings.brightness));
    query.addQueryItem(QStringLiteral("contrast"), QString::number(settings.contrast));
    query.addQueryItem(QStringLiteral("saturation"), QString::number(settings.saturation));
    query.addQueryItem(QStringLiteral("quality"), QString::number(settings.jpegQuality));
    query.addQueryItem(QStringLiteral("wbMode"), QString::number(settings.wbMode));
    query.addQueryItem(QStringLiteral("specialEffect"), QString::number(settings.specialEffect));
    query.addQueryItem(QStringLiteral("colorbar"), settings.colorbar ? QStringLiteral("1") : QStringLiteral("0"));
    url.setQuery(query);

    m_settingRequest = settings;
    m_settingRequestId = requestId;
    m_settingsPending = true;

    QNetworkReply *reply = m_network->get(QNetworkRequest(url));
    m_settingReply = reply;
    m_settingsTimer->start(3000);
    connect(reply, &QNetworkReply::finished, this, [this, reply]()
            { onSettingsReplyFinished(reply); });
}

quint32 HttpCameraSource::supportedSettings() const
{
    return CanSetResolution | CanSetVerticalFlip | CanSetHorizontalFlip |
               CanSetBrightness | CanSetContrast | CanSetSaturation |
               CanSetJpegQuality | CanSetWbMode | CanSetSpecialEffect | CanSetColorbar;
}

// 对端点进行统一化处理
QString HttpCameraSource::normalizedEndpoint(const QString &endpoint) const
{
    const QString trimmed = endpoint.trimmed();
    if (trimmed.isEmpty())
    {
        return QString::fromLatin1(kDefaultHttpEndpoint);
    }

    return trimmed;
}

QStringList HttpCameraSource::suggestedEndpoints() const
{
    QStringList endpoints;

    const auto appendUnique = [&endpoints](const QString &value)
    {
        if (value.isEmpty())
        {
            return;
        }

        if (!endpoints.contains(value, Qt::CaseInsensitive))
        {
            endpoints << value;
        }
    };

    appendUnique(normalizedEndpoint(m_endpoint));
    appendUnique(QString::fromLatin1(kDefaultHttpEndpoint));
    return endpoints;
}

QUrl HttpCameraSource::urlForPath(const QString &path) const
{
    QUrl url(m_endpoint);
    QString basePath = url.path();

    while (basePath.size() > 1 && basePath.endsWith('/'))
    {
        basePath.chop(1);
    }

    url.setPath(basePath + QLatin1Char('/') + path);
    url.setQuery(QUrlQuery());
    url.setFragment(QString());

    return url;
}

void HttpCameraSource::startCaptureRequest()
{
    QNetworkRequest request(urlForPath(QString("capture")));
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);
    request.setRawHeader("Accept", "image/jpeg");

    m_reply = m_network->get(request);
    m_reply->setReadBufferSize(kMaxFrameBytes + 4096);
    m_requestMode = RequestMode::Capture;

    QNetworkReply *reply = m_reply;
    connect(reply, &QIODevice::readyRead, this, [this, reply]()
            { onReplyReadyRead(reply); });
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply]()
            { onReplyMetaDataChanged(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply]()
            { onReplyFinished(reply); });

    m_connectTimeoutTimer->start(kConnectTimeoutMs);

    Logger::instance().debug(QString("[HTTP 相机] GET %1").arg(request.url().toString()));
}

void HttpCameraSource::StartStreamRequest()
{
    if (!m_streaming)
    {
        return;
    }

    abortCurrentRequest();

    m_streamBuffer.clear();
    m_boundary.clear();

    QNetworkRequest request(urlForPath(QStringLiteral("stream")));
    request.setAttribute(QNetworkRequest::FollowRedirectsAttribute, true);

    m_reply = m_network->get(request);
    m_reply->setReadBufferSize(kMaxStreamBufferBytes);
    m_requestMode = RequestMode::Stream;

    QNetworkReply *reply = m_reply;
    connect(reply, &QIODevice::readyRead, this, [this, reply]()
            { onReplyReadyRead(reply); });
    connect(reply, &QNetworkReply::metaDataChanged, this, [this, reply]()
            { onReplyMetaDataChanged(reply); });
    connect(reply, &QNetworkReply::finished, this, [this, reply]()
            { onReplyFinished(reply); });

    setState(SourceState::Connecting);
    updateStatus(QStringLiteral("正在连接 HTTP 视频流..."));
    m_stallTimer->start(kStreamStallTimeoutMs);

    Logger::instance().debug(QString("[HTTP 相机] GET %1").arg(request.url().toString()));
}

// 中止当前请求
void HttpCameraSource::abortCurrentRequest()
{
    m_connectTimeoutTimer->stop();

    if (!m_reply)
    {
        m_requestMode = RequestMode::None;
        return;
    }

    QNetworkReply *reply = m_reply;
    m_reply = nullptr;
    m_requestMode = RequestMode::None;

    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
}

void HttpCameraSource::onReplyReadyRead(QNetworkReply *reply)
{
    if (reply != m_reply)
    {
        return;
    }

    if (m_requestMode == RequestMode::Capture)
    {
        // 单帧响应在 finished 中一次性读取，最大读取量由 Reply 限制
        return;
    }

    if (m_requestMode != RequestMode::Stream)
    {
        return;
    }

    onReplyMetaDataChanged(reply);
    if (reply != m_reply || m_boundary.isEmpty())
    {
        return;
    }

    // 读取网络数据
    const QByteArray incoming = reply->readAll();
    if (incoming.isEmpty())
    {
        return;
    }

    m_streamBuffer += incoming; // 将读来的数据追加进缓冲区
    if (m_streamBuffer.size() > kMaxStreamBufferBytes)
    {
        failStream(QStringLiteral("MJPEG 接收缓冲超限"), reply);
        return;
    }

    parseMjpegBuffer();
}

void HttpCameraSource::onReplyMetaDataChanged(QNetworkReply *reply)
{
    if (reply != m_reply || m_requestMode != RequestMode::Stream)
    {
        return;
    }

    const QVariant statusValue = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
    if (!statusValue.isValid())
    {
        return;
    }

    /*200：请求成功
      301：永久重定向
      302：临时重定向
      400：请求错误
      404：资源不存在
      500：服务器内部错误*/
    const int statusCode = statusValue.toInt();
    if (statusCode != 200)
    {
        failStream(QStringLiteral("HTTP 视频返回状态码 %1").arg(statusCode), reply);
        return;
    }

    if (!readStreamBoundary(reply))
    {
        failStream(QStringLiteral("HTTP 响应缺少有效的MJPEG boundary"), reply);
    }
}

void HttpCameraSource::onReplyFinished(QNetworkReply *reply)
{
    // 返回的请求不是当前请求直接销毁
    if (reply != m_reply)
    {
        reply->deleteLater(); // 安排对象在后续事件循环中销毁
        return;
    }

    const RequestMode mode = m_requestMode; // 保存当前请求模式

    // 如果是stream模式，先处理剩余数据
    if (mode == RequestMode::Stream)
    {
        onReplyReadyRead(reply);
        if (reply != m_reply)
        {
            return;
        }
    }

    const QNetworkReply::NetworkError networkError = reply->error();                           // Qt网络错误代码
    const QString errorText = reply->errorString();                                            // 网络错误描述
    const int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(); // HTTP状态码

    if (mode == RequestMode::Capture)
    {
        const QByteArray jpeg = reply->readAll(); // 一次性获取图片内容，并保存到jpeg中

        // 清理请求状态
        m_reply = nullptr;                 // 清理当前Reply指针
        m_requestMode = RequestMode::None; // 将请求模式重置为空闲状态
        m_connectTimeoutTimer->stop();     // 停止当前连接超时计时器
        reply->deleteLater();              // 安排Reply对象延迟销毁

        // 判断网络是否出错，如果网络错误不等于NoError，就认为抓拍失败
        if (networkError != QNetworkReply::NoError)
        {
            m_fpsCounter.reset();
            setState(SourceState::Error);
            updateStatus(QStringLiteral("HTTP 抓拍失败"));
            emit fpsUpdated(0.0);
            emit connectionFailed(QStringLiteral("HTTP 抓拍网络错误：%1（错误码 %2）").arg(errorText).arg(static_cast<int>(networkError)));

            return;
        }

        // 检查图片大小
        if (jpeg.isEmpty() || jpeg.size() > kMaxFrameBytes)
        {
            m_fpsCounter.reset();
            setState(SourceState::Error);
            updateStatus(QStringLiteral("HTTP 图像数据无效"));
            emit fpsUpdated(0.0);
            emit connectionFailed(QStringLiteral("HTTP 图像数据为空或超出大小限制"));
            return;
        }

        // JPEG图片解码
        QImage image;
        if (!image.loadFromData(jpeg, "JPEG")) // 将 jpeg 中的原始字节数据解码成一张图片，图片格式指定为 JPG。
        {
            m_fpsCounter.reset();
            setState(SourceState::Error);
            updateStatus("HTTP 图像解码失败");
            emit fpsUpdated(0.0);
            emit connectionFailed(QStringLiteral("HTTP 返回的数据不是有效 JPEG"));
            return;
        }

        setState(SourceState::Ready);
        updateStatus(QStringLiteral("Online"));
        deliverFrame(image);
        emit fpsUpdated(m_fpsCounter.addFrame());
        return;
    }

    // 清理视频流资源
    if (mode == RequestMode::Stream)
    {
        m_reply = nullptr;
        m_requestMode = RequestMode::None;
        reply->deleteLater();
        m_stallTimer->stop();
        m_streamBuffer.clear();
        m_boundary.clear();

        if (m_streaming)
        {
            const QString reason = networkError == QNetworkReply::NoError ? QStringLiteral("HTTP 视频流已结束") : QStringLiteral("HTTP 视频流中断：%1").arg(errorText);
            scheduleReconnect(reason);
        }
        return;
    }

    m_reply = nullptr;
    m_requestMode = RequestMode::None;
    reply->deleteLater();
}

bool HttpCameraSource::readStreamBoundary(QNetworkReply *reply)
{
    const QString contentType = reply->header(QNetworkRequest::ContentTypeHeader).toString();
    const QStringList parameters = contentType.split(';');

    for (int i = 0; i < parameters.size(); i++)
    {
        QString parameter = parameters.at(i).trimmed();
        if (!parameter.startsWith(QStringLiteral("boundary="), Qt::CaseInsensitive))
        {
            continue;
        }

        QString boundary = parameter.mid(QStringLiteral("boundary=").size()).trimmed();

        if (boundary.size() >= 2 && boundary.startsWith('"') && boundary.endsWith('"'))
        {
            boundary = boundary.mid(1, boundary.size() - 2);
        }

        if (boundary.isEmpty())
        {
            return false;
        }

        m_boundary = QByteArray("--") + boundary.toUtf8();
        return true;
    }

    return false;
}

// 从接收缓冲区中拆出一帧完整的JPEG
void HttpCameraSource::parseMjpegBuffer()
{
    while (m_streaming && !m_streamBuffer.isEmpty() && !m_boundary.isEmpty())
    {
        const int boundaryPosition = m_streamBuffer.indexOf(m_boundary);

        if (boundaryPosition < 0)
        {
            const int keepBytes = m_boundary.size() + 4;
            if (m_streamBuffer.size() > keepBytes)
            {
                m_streamBuffer = m_streamBuffer.right(keepBytes);
            }
            return;
        }

        if (boundaryPosition > 0)
        {
            m_streamBuffer.remove(0, boundaryPosition);
        }

        const int afterBoundary = m_boundary.size();
        if (m_streamBuffer.size() < afterBoundary + 2)
        {
            return;
        }

        if (m_streamBuffer.mid(afterBoundary, 2) == "--")
        {
            m_streamBuffer.remove(0, afterBoundary + 2);
            return;
        }

        // 可以发现设备端与PC端的协议不一致
        if (m_streamBuffer.mid(afterBoundary, 2) != "\r\n")
        {
            failStream(QStringLiteral("MJPEG Boundary 后缺少 CRLF"));
            return;
        }

        const int headerStart = afterBoundary + 2;                             // HTTP分段头开始的标志
        const int headerEnd = m_streamBuffer.indexOf("\r\n\r\n", headerStart); // HTTP分段头结束的标志
        if (headerEnd < 0)
        {
            if (m_streamBuffer.size() - headerStart > kMaxPartHeaderBytes)
            {
                failStream(QStringLiteral("MJPEG 分段头超出大小限制"));
            }
            return;
        }

        if (headerEnd - headerStart > kMaxPartHeaderBytes)
        {
            failStream(QStringLiteral("MJPEG 分段头超出大小限制"));
            return;
        }

        const QByteArray headers = m_streamBuffer.mid(headerStart, headerEnd - headerStart); // 提取分段头
        /*
            分段头内容就是：
            Content-Type: image/jpeg
            Content-Length: 10240
            X-Frame-Id: 1
        */
        const QByteArray lengthHeader = headerSectionValue(headers, "Content-Length");

        bool lengthOk = false;
        const qlonglong frameLength = lengthHeader.toLongLong(&lengthOk);
        if (!lengthOk || frameLength <= 0 || frameLength > kMaxFrameBytes)
        {
            failStream(QString("MJPEG 分段 Content-Length 无效"));
            return;
        }

        // 确保已经收到设备发送的完整JPEG
        const int bodyStart = headerEnd + 4;                  // 就是JPEG消息体的开始
        const qint64 requiredBytes = bodyStart + frameLength; // 计算当前完整JPEG数据结束所需的缓冲区长度
        // 判断JPEG是否接收完整
        if (m_streamBuffer.size() < requiredBytes)
        {
            return; // 如果接收不完整就直接返回，等待后续数据
        }

        const QByteArray frameData = m_streamBuffer.mid(bodyStart, static_cast<int>(frameLength)); // 提取完整的JPEG数据
        const QByteArray frameIdHeader = headerSectionValue(headers, "X-Frame-Id");

        bool frameIdOk = false;

        // 检查frameIdHeader的数值是否大于UINT32_MAX
        const qulonglong frameIdValue = frameIdHeader.toULongLong(&frameIdOk);
        if (!frameIdOk || frameIdValue > static_cast<qulonglong>(UINT32_MAX))
        {
            failStream(QStringLiteral("MJPEG X-Frame-Id 无效"));
            return;
        }
        const quint32 frameId = static_cast<quint32>(frameIdValue);

        // 删除已经解析的数据（把已经解析的分段头和图片数据从缓冲区删除）
        m_streamBuffer.remove(0, static_cast<int>(requiredBytes));
        // 如果缓冲区开头有额外的CRLF，就把它删除，这样就可以让下一轮循环从下一帧的boundary开始解析
        if (m_streamBuffer.startsWith("\r\n"))
        {
            m_streamBuffer.remove(0, 2);
        }

        publishJpegFrame(frameData, frameId);
    }
}

// 处理完整帧，包括刷新停滞记时、帧号检查和JPEG解码（处理一张已经完整提出出来的JPEG）
void HttpCameraSource::publishJpegFrame(const QByteArray &jpeg, quint32 frameId)
{
    // 收到完整part才刷新停滞计时，半帧数据不算流仍然健康
    m_stallTimer->start(kStreamStallTimeoutMs);

    // 帧号连续性检查
    if (m_hasLastFrameId)
    {
        const quint32 delta = frameId - m_lastFrameId;

        if (delta != 1)
        {
            if (delta > 1 && delta < 0x80000000u)
            {
                const quint32 missingFrames = delta - 1;
                m_sequenceLost += missingFrames;
                Logger::instance().warning(
                    QString("[HTTP 相机] 检测到丢帧：缺少 %1 帧，%2 -> %3")
                        .arg(missingFrames)
                        .arg(m_lastFrameId)
                        .arg(frameId));
            }
            else if (delta == 0)
            {
                ++m_duplicates;
                Logger::instance().warning(
                    QString("[HTTP 相机] 检测到重复帧：frameId=%1").arg(frameId));
            }
            else
            {
                ++m_rebases;
                Logger::instance().info(
                    QString("[HTTP 相机] 帧号回退或重置：%1 -> %2")
                        .arg(m_lastFrameId)
                        .arg(frameId));
            }
        }
    }
    // 更新帧号记录
    m_lastFrameId = frameId; // 保存当前帧号
    m_hasLastFrameId = true; // 标记已经有有效帧号记录
    m_reconnectAttempts = 0; // 将重连次数清零

    // jpeg解码
    QImage image;
    if (!image.loadFromData(jpeg, "JPG"))
    {
        Logger::instance().warning(QString("[HTTP 相机] JPEG 解码失败，帧号=%1，字节数=%2").arg(frameId).arg(jpeg.size()));
        return;
    }

    ++m_framesParsed;
    setState(SourceState::Streaming);
    updateStatus(QStringLiteral("Streaming"));
    deliverFrame(image);
    emit fpsUpdated(m_fpsCounter.addFrame());

    Logger::instance().debug(QString("[HTTP 相机] 收到视频帧 id=%1 bytes=%2").arg(frameId).arg(jpeg.size()));
}

void HttpCameraSource::onStallTimeOut()
{
    if (!m_streaming)
    {
        return;
    }

    failStream(QStringLiteral("超过规定时间未收到完整 HTTP 视频帧"));
}

void HttpCameraSource::onConnectTimeout()
{
    if(m_requestMode != RequestMode::Capture)
    {
        return;
    }

    abortCurrentRequest();

    m_fpsCounter.reset();
    setState(SourceState::Error);
    updateStatus(QStringLiteral("HTTP 连接超时"));
    emit fpsUpdated(0.0);
    emit connectionFailed(QStringLiteral("HTTP 连接超时：%1 无响应（%2 秒），请检查设备连接状态").arg(m_endpoint).arg(kConnectTimeoutMs / 1000));
}

void HttpCameraSource::onReconnecTimeOut()
{
    if (!m_streaming || m_reply)
    {
        return;
    }

    StartStreamRequest();
}

// 发生异常时中止当前视频流
void HttpCameraSource::failStream(const QString &reason, QNetworkReply *reply)
{
    if (!m_streaming)
    {
        return;
    }

    if (reply && reply != m_reply)
    {
        return;
    }

    abortCurrentRequest();
    m_stallTimer->stop();
    m_streamBuffer.clear();
    m_boundary.clear();

    scheduleReconnect(reason);
}

// 按照退避策略安排自动重连
void HttpCameraSource::scheduleReconnect(const QString &reason)
{
    // 如果视频流已经停止或者重连定时器已经启动则不执行重连
    if (!m_streaming || m_reconnectTimer->isActive())
    {
        return;
    }

    m_stallTimer->stop(); // 当前视频流已经准备重连，不需要继续判断旧连接是否停滞

    const int exponent = qMin(m_reconnectAttempts, 4);                         // 重连次数最大为4
    const int baseDelayMs = qMin(1000 * (1 << exponent), kMaxReconnectBaseMs); // 使用位左移运算符计算指数退避时间
    const int jitterMs = QRandomGenerator::global()->bounded(0, 500);          // 随机抖动，生成一个0~499之间的随机整数，用来分散连接请求
    const int delayMs = baseDelayMs + jitterMs;

    // 重连次数最多累计到100次
    if (m_reconnectAttempts < 100)
    {
        ++m_reconnectAttempts;
    }

    setState(SourceState::Connecting);
    updateStatus(QStringLiteral("%1，%2 ms 后重连").arg(reason).arg(delayMs));

    m_reconnectTimer->start(delayMs);
}

// 集中维护状态通知去重，避免每帧重复输出相同日志
void HttpCameraSource::updateStatus(const QString &text)
{
    if (text == m_lastStatusText)
    {
        return;
    }

    m_lastStatusText = text;
    emit statusChanged(text);
    Logger::instance().info(QString("[HTTP 相机] %1").arg(text));
}

void HttpCameraSource::onSettingsReplyFinished(QNetworkReply *reply)
{
    if(reply != m_settingReply)
    {
        reply->deleteLater();
        return;
    }

    m_settingReply = nullptr;
    m_settingsPending = false;
    m_settingsTimer->stop();

    SettingResult result;

    if(reply->error() != QNetworkReply::NoError)
    {
        result.outcome = SettingOutcome::TransportError;
        result.reason = QStringLiteral("HTTP 设置请求失败：%1").arg(reply->errorString());
    }
    else
    {
        QJsonParseError parseError{};
        const QJsonDocument doc = QJsonDocument::fromJson(reply->readAll(), &parseError);
        if(parseError.error != QJsonParseError::NoError || !doc.isObject())
        {
            result.outcome = SettingOutcome::Rejected;
            result.reason = QStringLiteral("HTTP 设置返回不是有效 JSON");
        }
        else
        {
            const QJsonObject o = doc.object();
            const int status = o.value(QStringLiteral("status")).toInt(-1);
            if(status == 0)
            {
                result.outcome = SettingOutcome::Applied;
                result.actual = m_settingRequest;
                const int sizeCode = o.value(QStringLiteral("size")).toInt(-1);
                if(sizeCode == 0) result.actual.resolution = QSize(160, 120);
                else if(sizeCode == 1) result.actual.resolution = QSize(320, 240);
                else if(sizeCode == 2) result.actual.resolution = QSize(610, 480);

                result.actual.verticalFlip = o.value(QStringLiteral("vflip")).toInt(m_settingRequest.verticalFlip ? 1 : 0) != 0;
                result.actual.horizontalFlip = o.value(QStringLiteral("hflip")).toInt(m_settingRequest.horizontalFlip ? 1 : 0) != 0;
                result.actual.brightness = o.value(QStringLiteral("brightness")).toInt(m_settingRequest.brightness);
                result.actual.contrast = o.value(QStringLiteral("contrast")).toInt(m_settingRequest.contrast);
                result.actual.saturation = o.value(QStringLiteral("saturation")).toInt(m_settingRequest.saturation);
                result.actual.jpegQuality = o.value(QStringLiteral("quality")).toInt(m_settingRequest.jpegQuality);
                result.actual.wbMode = o.value(QStringLiteral("wbMode")).toInt(m_settingRequest.wbMode);
                result.actual.specialEffect = o.value(QStringLiteral("specialEffect")).toInt(m_settingRequest.specialEffect);
                result.actual.colorbar = o.value(QStringLiteral("colorbar")).toInt(m_settingRequest.colorbar ? 1 : 0) != 0;
                
                result.reason = QStringLiteral("设置已生效");
            }
        }
    }
}
