#include "serialcamerasource.h"
#include "logger.h"
#include <QImage>
#include <QSerialPortInfo>
#include <QtEndian>

namespace
{
    const QByteArray kCaptureCommand("CAPTURE\n");
    const QByteArray kStreamOnCommand("STREAM_ON\n");
    const QByteArray kStreamOffCommand("STREAM_OFF\n");

    const int kReconnectIntervalMs = 800;
    const int kMaxReconnectAttempts = 15;
    const int kReplyTimeoutMs = 5000;

    std::optional<SettingOutcome> outcomeFromWireStatus(quint8 status)
    {
        switch (status)
        {
        case 0:
            return SettingOutcome::Applied; // Success
        case 1:
            return SettingOutcome::Rejected; // InvalidParameter
        case 2:
            return SettingOutcome::Busy; // CameraBusy
        case 3:
            return SettingOutcome::Rejected; // AppliFaild:设备明确说没成功
        }
        return std::nullopt; // 协议违约：未知状态码
    }

    SettingResult makeResult(SettingOutcome outcome, const QString &reason)
    {
        SettingResult r;
        r.outcome = outcome;
        r.reason = reason;
        return r;
    }
}

SerialCameraSource::SerialCameraSource(QObject *parent)
    : ICameraSource(parent)
{
}

ICameraSource::SourceType SerialCameraSource::sourceType() const
{
    return SourceType::Serial;
}

QString SerialCameraSource::displayName() const
{
    return QStringLiteral("USB 串口");
}

void SerialCameraSource::setEndpoint(const QString &endpoint)
{
    const QString next = endpoint.trimmed();

    // 换了端口，之前那个“连通过”的事实就不该再为这个端口背书
    if (next.compare(m_portName, Qt::CaseInsensitive) != 0)
    {
        m_everConnected = false;
    }

    m_portName = next;
}

QString SerialCameraSource::endpoint() const
{
    return m_portName;
}

void SerialCameraSource::refreshEndpoints()
{
    emit endpointsChanged(enumeratePorts());
}

QStringList SerialCameraSource::enumeratePorts() const
{
    QStringList ports;
    const QList<QSerialPortInfo> infos = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo &info : infos)
    {
        ports << info.portName();
    }
    ports.sort();
    return ports;
}

bool SerialCameraSource::portExists(const QString &portName) const
{
    const QList<QSerialPortInfo> infos = QSerialPortInfo::availablePorts();
    for (const QSerialPortInfo &info : infos)
    {
        if (info.portName().compare(portName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }
    }
    return false;
}

bool SerialCameraSource::isPortBusyError(const QString &text) const
{
    return text.contains("拒绝访问") || text.contains("access denied", Qt::CaseInsensitive) || text.contains("busy", Qt::CaseInsensitive);
}

bool SerialCameraSource::isReconnectableError(const QString &text) const
{
    return text.contains("信号灯超时时间已到") || text.contains("设备不存在") || text.contains("timeout", Qt::CaseInsensitive) || text.contains("device not found", Qt::CaseInsensitive);
}

void SerialCameraSource::updateStatus(const QString &text)
{
    if (text == m_lastStatusText)
    {
        return;
    }

    m_lastStatusText = text;
    emit statusChanged(text);
    Logger::instance().info(QString("[串口相机] %1").arg(text));
}

void SerialCameraSource::resetFps()
{
    m_fpsCounter.reset();
    emit fpsUpdated(0.0);
}

/// <summary>
/// 先释放待确认状态，再发完成信号，避免信号槽重入时误判仍忙。
/// 失败不更新确认值，因为设备可能已应用但回复丢失。
/// </summary>
void SerialCameraSource::finishSettings(const SettingResult &result)
{
    if (!m_settingsPending)
    {
        return;
    }
    m_settingsTimer->stop();

    const quint64 requestId = m_settingsRequestId;
    m_settingsPending = false;

    if (result.applied())
    {
        m_appliedSettings = result.actual;
    }

    Logger::instance().info(QString("[设置] 完成 requestId=%1 outcome=%2 %3")
                                .arg(requestId)
                                .arg(static_cast<int>(result.outcome))
                                .arg(result.reason));

    emit settingFinished(requestId, result);
}

void SerialCameraSource::setFrameQueue(BoundedQueue<QImage> *queue)
{
    m_frameQueue = queue;
}

void SerialCameraSource::startReconnect(const QString &statusText)
{
    if (m_manualStop)
    {
        return;
    }

    if (!m_reconnecting)
    {
        m_reconnecting = true;
        m_reconnectAttempts = 0;
        m_reconnectTimer->start();
        setState(SourceState::Connecting);
    }
    updateStatus(statusText);
}

void SerialCameraSource::stopReconnect()
{
    m_reconnecting = false;
    m_reconnectAttempts = 0;
    m_reconnectTimer->stop();
}

void SerialCameraSource::handleTerminalFailure(const QString &reason)
{
    if (reason == m_lastFailure)
    {
        return;
    }

    m_lastFailure = reason;
    stopReconnect();
    closePort();
    updateStatus("offline");
    setState(SourceState::Idle); // 失败必须落回Idle
    emit connectionFailed(reason);
}

bool SerialCameraSource::openPort(bool allowReconnect)
{
    if (m_portName.isEmpty())
    {
        emit connectionFailed("串口号为空");
        return false;
    }

    refreshEndpoints();

    if (m_serialPort->isOpen())
    {
        if (m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }
        closePort();
    }

    if (!portExists(m_portName))
    {
        if (allowReconnect && m_everConnected)
        {
            startReconnect(QString("未发现 %1，等待设备重新枚举，可点断开取消").arg(m_portName));
            return false;
        }

        handleTerminalFailure(QString("未找到串口 %1").arg(m_portName));
        return false;
    }

    m_serialPort->setPortName(m_portName);
    m_serialPort->setBaudRate(115200);
    m_serialPort->setDataBits(QSerialPort::Data8);
    m_serialPort->setParity(QSerialPort::NoParity);
    m_serialPort->setStopBits(QSerialPort::OneStop);
    m_serialPort->setFlowControl(QSerialPort::NoFlowControl);

    if (!m_serialPort->open(QIODevice::ReadWrite))
    {
        const QString errorText = m_serialPort->errorString();

        if (isPortBusyError(errorText))
        {
            handleTerminalFailure(QString("%1 被其他程序占用").arg(m_portName));
            return false;
        }

        if (allowReconnect && isReconnectableError(errorText) && m_everConnected)
        {
            startReconnect(QString("%1 打开超时，等待设备重新枚举...").arg(m_portName));
            return false;
        }

        handleTerminalFailure(QString("打开串口失败：%1").arg(errorText));
        return false;
    }

    m_serialPort->clear();
    m_parser.reset();
    m_frameSequence.reset();
    m_lastFailure.clear();

    stopReconnect();
    resetFps();
    updateStatus(QString("已打开 %1，等待设备就绪...").arg(m_portName));
    setState(SourceState::Connecting);

    m_awaitingReady = true;
    m_readyProbe.clear();
    m_probeAttempts = 0;
    m_probeTimer->start();

    return true;
}

void SerialCameraSource::closePort()
{
    m_streamTimeoutTimer->stop();

    // 心跳停止
    m_keepAliveTimer->stop();

    m_busy = false;
    m_streaming = false;
    m_waitingCapture = false;
    m_parser.reset();
    m_streamRetryCount = 0;
    m_frameSequence.reset();
    m_probeTimer->stop();
    m_awaitingReady = false;
    m_readyProbe.clear();
    resetFps();

    if (m_serialPort->isOpen())
    {
        m_serialPort->close();
    }
}

void SerialCameraSource::captureFrame()
{
    if (m_reconnecting)
    {
        updateStatus("正在等待设备恢复后抓拍...");
        return;
    }

    if (m_busy)
    {
        return;
    }

    m_manualStop = false;
    m_pendingCommand = kCaptureCommand;

    // 握手未完成：命令先挂起，PONG到达时sengPendingCommand()会自动发出
    if (m_awaitingReady)
    {
        updateStatus(QString("等待 %1 就绪后抓拍...").arg(m_portName));
        return;
    }

    if (m_serialPort->isOpen() && m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0)
    {
        sendPendingCommand();
        return;
    }

    openPort(true);
}

void SerialCameraSource::startStream()
{
    m_manualStop = false;
    m_pendingCommand = kStreamOnCommand;

    // 握手未完成：命令先挂起，PONG到达时sengPendingCommand()会自动发出
    if (m_awaitingReady)
    {
        updateStatus(QString("等待 %1 就绪后启动视频流...").arg(m_portName));
        return;
    }

    if (m_reconnecting)
    {
        updateStatus("正在等待设备恢复后重新启动视频流");
        return;
    }

    if (m_serialPort->isOpen() && m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0)
    {
        sendPendingCommand();
        return;
    }

    openPort(true);
}

bool SerialCameraSource::sendStopCommand()
{
    if (!m_serialPort->isOpen())
    {
        return false;
    }

    m_pendingStopRequestId = m_nextStopRequestId++;

    const QByteArray command = "STREAM_OFF " + QByteArray::number(m_pendingStopRequestId) + "\n";
    Logger::instance().info(QString("[串口相机]发送停流指令 id=%1").arg(m_pendingStopRequestId));

    const qint64 written = m_serialPort->write(command);
    if (written != command.size())
    {
        Logger::instance().warning(QString("[串口相机] 停流命令写入不完整 id=%1").arg(m_pendingStopRequestId));
        return false;
    }

    m_serialPort->flush();
    return true;
}

void SerialCameraSource::finishDeactivation(bool confirmed)
{
    if (!m_deactivationPending)
    {
        return;
    }

    m_stopAckTimer->stop();
    m_keepAliveTimer->stop();

    const DeactivateReason reason = m_deactivateReason;
    m_deactivationPending = false;

    if (!confirmed)
    {
        Logger::instance().warning("[串口相机] 设备未确认停流；设备端心跳超时保护将负责停止推流");
    }

    if (reason == DeactivateReason::StopStreaming)
    {
        const bool portOpen = m_serialPort->isOpen();
        updateStatus(portOpen ? "串口已连接" : "offline");
        setState(portOpen ? SourceState::Ready : SourceState::Idle);
    }
    else
    {
        closePort();
        updateStatus("offline");
        setState(SourceState::Idle);
    }

    emit deactivationFinished(reason, confirmed);
}

void SerialCameraSource::deactivate(DeactivateReason reason)
{
    // 没在推流就没什么可停的，直接走关闭流程，避免无谓的 ACK 等待和告警
    // 契约：每次 deactivate() 调用都必须以一次 deactivationFinished() 结束，
    // 无论是有活要干（等 ACK）还是无事可做（已空闲）。否则调用方会永久等待。
    if (m_state != SourceState::Streaming && !m_deactivationPending)
    {
        m_deactivationPending = true;
        m_deactivateReason = reason;
        finishDeactivation(true);
        return;
    }

    // 停用已在等待ACK时，允许更高优先级的断开/退出原因覆盖停止视频
    if (m_deactivationPending)
    {
        if (reason != DeactivateReason::StopStreaming)
        {
            m_deactivateReason = reason;
        }
        return;
    }

    m_deactivationPending = true;
    m_deactivateReason = reason;

    setState(SourceState::Stopping);

    stopReconnect();
    m_manualStop = true;
    m_streamTimeoutTimer->stop();
    m_keepAliveTimer->stop();

    m_busy = false;
    m_waitingCapture = false;
    m_streaming = false;
    m_pendingCommand.clear();

    resetFps();
    if (!m_serialPort->isOpen())
    {
        finishDeactivation(false);
        return;
    }

    if (!sendStopCommand())
    {
        finishDeactivation(false);
        return;
    }

    m_stopAckTimer->start();
}

quint32 SerialCameraSource::supportedSettings() const
{
    return CanSetResolution | CanSetVerticalFlip | CanSetHorizontalFlip |
               CanSetBrightness | CanSetContrast | CanSetSaturation |
               CanSetJpegQuality | CanSetWbMode | CanSetSpecialEffect | CanSetColorbar;
}

void SerialCameraSource::sendPendingCommand()
{
    if (!m_serialPort->isOpen())
    {
        return;
    }

    if (m_pendingCommand.isEmpty())
    {
        Logger::instance().debug("[串口相机] sendPendingCommand: no pending command");
        return;
    }

    const QByteArray command = m_pendingCommand;

    if (command == kCaptureCommand)
    {
        m_busy = true;
        m_waitingCapture = true;
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
        setState(SourceState::Connecting);
        updateStatus("正在抓取图像...");
    }
    else if (command == kStreamOnCommand)
    {
        m_streaming = true;
        m_keepAliveTimer->start();
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
        setState(SourceState::Streaming);
        updateStatus("正在启动视频流...");
    }

    Logger::instance().debug(
        QString("[串口相机] 发送命令: %1")
            .arg(QString::fromLatin1(command).trimmed()));

    const qint64 written = m_serialPort->write(command);
    if (written != command.size())
    {
        if (command == kCaptureCommand)
        {
            m_busy = false;
            m_waitingCapture = false;
        }
        if (command == kStreamOnCommand)
        {
            m_streaming = false;
        }

        m_pendingCommand = command;
        closePort();
        startReconnect("命令发送失败，等待设备恢复后自动重试...");
        return;
    }

    m_pendingCommand.clear();
}

void SerialCameraSource::onStopAckTimeout()
{
    Logger::instance().warning(QString("[串口相机] 等待 STREAM_OFF ACK 超时 id=%1").arg(m_pendingStopRequestId));
    finishDeactivation(false);
}

// 心跳函数
void SerialCameraSource::sendStreamKeepAlive()
{
    if (!m_streaming || m_manualStop || !m_serialPort->isOpen())
    {
        return;
    }

    const QByteArray command("STREAM_KEEPALIVE\n");
    if (m_serialPort->write(command) != command.size())
    {
        Logger::instance().warning("[串口相机] 心跳写入失败");
    }
}

/// <summary>
/// requestId 原样回传 UI；独立的 32 位 wireId 用于匹配设备回复。
/// 同时只保留一个待确认请求，避免覆盖旧请求导致结果错配。
/// 不允许抓拍、启动或停用过程中插入设置，视频正常推流时可以发送，固件在两针之间处理
/// </summary>
void SerialCameraSource::applySettings(const CameraSettings &settings, quint64 requestId)
{
    // 统一处理设置拒绝原因
    const auto reject = [this, requestId](SettingOutcome outcome, const QString &reason)
    {
        const QString text = QString("[设置] 拒绝 requestId=%1: %2(outcome=%3)")
                                 .arg(requestId)
                                 .arg(reason)
                                 .arg(static_cast<int>(outcome));

        if (outcome == SettingOutcome::Busy)
        {
            Logger::instance().info(text);
        }
        else
        {
            Logger::instance().warning(text);
        }
        emit settingFinished(requestId, makeResult(outcome, reason));
    };

    QByteArray sizeName;
    if (settings.resolution == QSize(160, 120))
    {
        sizeName = "QQVGA";
    }
    else if (settings.resolution == QSize(320, 240))
    {
        sizeName = "QVGA";
    }
    else if (settings.resolution == QSize(640, 480))
    {
        sizeName = "VGA";
    }
    else
    {
        reject(SettingOutcome::Rejected, QStringLiteral("不支持该分辨率"));
        return;
    }

    if (!m_serialPort->isOpen())
    {
        reject(SettingOutcome::TransportError, QStringLiteral("串口未连接"));
        return;
    }

    if (m_reconnecting || m_deactivationPending || !m_pendingCommand.isEmpty() || m_settingsPending)
    {
        reject(SettingOutcome::Busy, QStringLiteral("正在处理其他请求，请稍后重试"));
        return;
    }

    m_settingWireId = m_nextSettingWireId++;
    if (m_settingWireId == 0)
    {
        m_settingWireId = m_nextSettingWireId++;
    }

    const quint32 wireId = m_settingWireId;
    m_settingsRequestId = requestId;
    m_requestSettings = settings;
    m_settingsPending = true;

    QByteArray command = "SETTINGS ";
    // 避免出现隐式转换
    command += QByteArray::number(wireId);
    command += ' ';
    command += sizeName;
    command += ' ';
    command += (settings.verticalFlip ? '1' : '0');
    command += ' ';
    command += (settings.horizontalFlip ? '1' : '0');
    command += ' ';
    command += QByteArray::number(settings.brightness);
    command += ' ';
    command += QByteArray::number(settings.contrast);
    command += ' ';
    command += QByteArray::number(settings.saturation);
    command += ' ';
    command += QByteArray::number(settings.jpegQuality);
    command += ' ';
    command += QByteArray::number(settings.wbMode);
    command += ' ';
    command += QByteArray::number(settings.specialEffect);
    command += ' ';
    command += (settings.colorbar ? '1' : '0');
    command += '\n';

    Logger::instance().debug(QString("[串口相机] 发送设置 id=%1 %2 v=%3 h=%4")
                                 .arg(wireId)
                                 .arg(QString::fromLatin1(sizeName))
                                 .arg(settings.verticalFlip ? 1 : 0)
                                 .arg(settings.horizontalFlip ? 1 : 0));

    if (m_serialPort->write(command) != command.size())
    {
        SettingResult result;
        result.outcome = SettingOutcome::TransportError;
        result.reason = QStringLiteral("设置命令写入不完整");
        finishSettings(result);
        return;
    }
    m_serialPort->flush();
    Logger::instance().debug(QString("[设置] 发送 requestId=%1 wireId=%2 %3 v=%4 h=%5")
                                 .arg(requestId)
                                 .arg(wireId)
                                 .arg(QString::fromLatin1(sizeName))
                                 .arg(settings.verticalFlip ? 1 : 0)
                                 .arg(settings.horizontalFlip ? 1 : 0));

    m_settingsTimer->start(); // 3秒内接收不到结果则超时
}

void SerialCameraSource::probeDevicesReady()
{
    if (!m_serialPort->isOpen())
    {
        m_probeTimer->stop();
        m_awaitingReady = false;
        return;
    }

    if (m_probeAttempts++ >= 40) // 40 * 300ms = 12s
    {
        m_probeTimer->stop();
        m_awaitingReady = false;
        handleTerminalFailure(QString("%1 未响应 PING, 请确认识别为串口摄像头").arg(m_portName));
        return;
    }

    m_serialPort->write("PING\n");
}

void SerialCameraSource::initInThread()
{
    if (m_initialized)
    {
        return;
    }
    m_initialized = true;

    m_serialPort = new QSerialPort(this);

    m_streamTimeoutTimer = new QTimer(this);
    m_streamTimeoutTimer->setSingleShot(true);

    m_reconnectTimer = new QTimer(this);
    m_reconnectTimer->setInterval(kReconnectIntervalMs);

    m_stopAckTimer = new QTimer(this);
    m_stopAckTimer->setSingleShot(true);
    m_stopAckTimer->setInterval(1500);

    m_keepAliveTimer = new QTimer(this);
    m_keepAliveTimer->setInterval(1000);

    m_settingsTimer = new QTimer(this);
    m_settingsTimer->setSingleShot(true);
    m_settingsTimer->setInterval(3000);

    m_probeTimer = new QTimer(this);
    m_probeTimer->setInterval(300);

    m_statsTimer = new QTimer(this);
    m_statsTimer->setInterval(1000);

    connect(m_serialPort, &QSerialPort::readyRead, this, &SerialCameraSource::onSerialReadyRead);
    connect(m_serialPort, &QSerialPort::errorOccurred, this, &SerialCameraSource::onSerialError);
    connect(m_streamTimeoutTimer, &QTimer::timeout, this, &SerialCameraSource::onStreamTimeout);
    connect(m_reconnectTimer, &QTimer::timeout, this, &SerialCameraSource::onReconnectTimeout);
    connect(m_stopAckTimer, &QTimer::timeout, this, &SerialCameraSource::onStopAckTimeout);
    connect(m_keepAliveTimer, &QTimer::timeout, this, &SerialCameraSource::sendStreamKeepAlive);
    connect(m_settingsTimer, &QTimer::timeout, this, [this]()
            {
        SettingResult result;
        result.outcome = SettingOutcome::Timeout;
        result.reason = QStringLiteral("设备确认超时，设备实际参数尚未确认");
        finishSettings(result); });
    connect(m_probeTimer, &QTimer::timeout, this, &SerialCameraSource::probeDevicesReady);
    //每秒做一次统计并emit
    connect(m_statsTimer, &QTimer::timeout, this, [this]() 
    {
        //只有在正式推流时才会进行统计
        if (!m_streaming)
        {
            return;
        }

        SourceStats s;
        const FrameParserStats &p = m_parser.stats();

        s.framesParsed = p.framesOk;
        s.crcErrors = p.crcErrors;
        s.resyncCount = p.resyncCount;
        
        s.sequenceLost = m_frameSequence.lostFrames();
        s.duplicates = m_frameSequence.duplicates();
        s.rebases = m_frameSequence.rebases();

        s.fps = m_fpsCounter.currentFps();

        //队列是UI所有的，但它的getter都加锁，从worker读是安全的
        if(m_frameQueue)
        {
            s.queueDropped = m_frameQueue->dropped();
            s.queueSize = m_frameQueue->size();
            s.queueCapacity = m_frameQueue->capacity();
        }

        emit statsUpdated(s);

    });

    m_statsTimer->start();
}

void SerialCameraSource::onSerialReadyRead()
{
    const QByteArray data = m_serialPort->readAll();
    if (data.isEmpty())
    {
        return;
    }

    // 握手期：只找PONG,不喂解析器
    if (m_awaitingReady)
    {
        m_readyProbe.append(data);
        if (m_readyProbe.contains("PONG"))
        {
            m_awaitingReady = false;
            m_everConnected = true;
            m_probeTimer->stop();
            m_probeAttempts = 0;
            m_readyProbe.clear();
            m_parser.reset(); // 丢掉启动残留文本
            updateStatus(QString("%1 已就绪").arg(m_portName));
            setState(SourceState::Ready); // 握手成功才代表可以发送命令了
            sendPendingCommand();         // 现在才发CAPTURE / STREAM_ON
        }
        else if (m_readyProbe.size() > 512)
        {
            m_readyProbe = m_readyProbe.right(64);
        }
        return;
    }

    m_parser.append(data);

    if (m_waitingCapture || m_streaming)
    {
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
    }

    while (auto frame = m_parser.next())
    {
        dispatchFrame(*frame);
    }
}

void SerialCameraSource::onSerialError(QSerialPort::SerialPortError error)
{
    if (m_manualStop || state() == SourceState::Stopping)
    {
        return;
    }

    if (error == QSerialPort::NoError)
    {
        return;
    }

    if (m_manualStop)
    {
        return;
    }

    const QString errorText = m_serialPort->errorString();

    if (isPortBusyError(errorText))
    {
        handleTerminalFailure(QString("%1 被其他程序占用，请检查后重试").arg(m_portName));
        return;
    }

    if (m_everConnected && isReconnectableError(errorText))
    {
        if (m_waitingCapture)
        {
            m_pendingCommand = kCaptureCommand;
        }
        else if (m_streaming)
        {
            m_pendingCommand = kStreamOnCommand;
        }

        closePort();
        startReconnect(QString("%1短暂断开，正在自动重连...").arg(m_portName));
        return;
    }

    handleTerminalFailure(QString("串口错误：%1").arg(errorText));
}

void SerialCameraSource::onStreamTimeout()
{
    // 已手动停用，不再触发重连
    if (m_manualStop || state() == SourceState::Stopping)
    {
        return;
    }

    if (m_waitingCapture)
    {
        m_busy = false;
        m_waitingCapture = false;

        m_pendingCommand = kCaptureCommand;
        closePort();
        startReconnect("等待首帧超时，正在自动重连...");
        return;
    }

    if (m_streaming)
    {
        // 一轮视频流最多原地重发两次
        if (m_streamRetryCount < 2 && m_serialPort->isOpen())
        {
            m_streamRetryCount++;
            Logger::instance().warning(QString("[串口相机] 视频流超时，第 %1 次重发 STREAM_ON").arg(m_streamRetryCount));

            m_serialPort->write(kStreamOnCommand);

            // 心跳继续跑
            m_keepAliveTimer->start();

            m_streamTimeoutTimer->start(kReplyTimeoutMs);
            return;
        }

        m_pendingCommand = kStreamOnCommand;
        closePort();
        startReconnect("视频流超时，正在自动重连");
        return;
    }

    handleTerminalFailure("串口通信超时");
}

void SerialCameraSource::onReconnectTimeout()
{
    if (m_manualStop)
    {
        stopReconnect();
        return;
    }

    ++m_reconnectAttempts;
    refreshEndpoints();

    if (portExists(m_portName))
    {
        updateStatus(QString("发现 %1，正在重连...").arg(m_portName));
        if (openPort(true))
        {
            return;
        }
    }
    else
    {
        updateStatus(QString("等待 %1 重新枚举... (%2/%3)")
                         .arg(m_portName)
                         .arg(m_reconnectAttempts)
                         .arg(kMaxReconnectAttempts));
    }

    if (m_reconnectAttempts >= kMaxReconnectAttempts)
    {
        handleTerminalFailure(QString("自动重连失败，请确认 %1 已接入且未被占用").arg(m_portName));
    }
}

void SerialCameraSource::publishFrame(const QByteArray &frameData, quint32 frameId, bool streamingFrame)
{
    // 停用过程中到达的残留视频帧一律丢弃，避免UI被拉回“像是在推流”
    if (streamingFrame && (m_manualStop || state() == SourceState::Stopping))
    {
        Logger::instance().debug(QString("[串口相机] 丢弃停用后的残留帧 id=%1").arg(frameId));
        return;
    }

    QImage image;
    if (!image.loadFromData(frameData, "JPG"))
    {
        if (streamingFrame)
        {
            Logger::instance().warning(QString("[串口相机] 视频帧解码失败 id=%1 bytes=%2").arg(frameId).arg(frameData.size()));
            return;
        }

        emit connectionFailed("收到的数据不是有效图像");
        return;
    }

    if (m_frameQueue)
    {
        // 队列满会丢弃最旧帧并计数；QImage是隐式共享的，push只增加引用计数
        m_frameQueue->push(image);
    }
    else
    {
        emit frameReady(image); // 没队列时退回老路径
    }
    emit fpsUpdated(m_fpsCounter.addFrame());

    setState(streamingFrame ? SourceState::Streaming : SourceState::Ready);
    updateStatus(streamingFrame ? "Streaming" : "Online");

    Logger::instance().debug(QString("[串口相机] 收到%1帧 id=%2 bytes=%3").arg(streamingFrame ? "视频" : "抓拍").arg(frameId).arg(frameData.size()));
}

void SerialCameraSource::dispatchFrame(const CameraFrame &frame)
{
    if (frame.type == FrameType::Capture || frame.type == FrameType::Stream)
    {
        const SequenceEvent ev = m_frameSequence.observe(frame.frameId);
        if (ev.lost > 0)
        {
            Logger::instance().warning(QString("[串口相机] 丢帧 %1 （当前id=%2）").arg(ev.lost).arg(frame.frameId));
        }
        if (ev.rebased)
        {
            Logger::instance().warning(QString("[串口相机] 序号基准重置（id=%1），设备可能重启").arg(frame.frameId));
        }
    }

    switch (frame.type)
    {
    case FrameType::ControlAck:
        if (m_deactivationPending && frame.frameId == m_pendingStopRequestId)
        {
            Logger::instance().info(QString("[串口相机] 收到停流 ACK id=%1").arg(frame.frameId));
            finishDeactivation(true);
        }
        else
        {
            Logger::instance().debug(QString("[串口相机] 忽略过期或非预期 ACK id = %1").arg(frame.frameId));
        }
        return;

    case FrameType::Capture:
        if (frame.payload.isEmpty())
        {
            Logger::instance().warning(QString("[串口相机] 空载荷抓拍帧 id=%1").arg(frame.frameId));
            return;
        }
        m_busy = false;
        m_waitingCapture = false;
        m_streamTimeoutTimer->stop();
        publishFrame(frame.payload, frame.frameId, false);
        return;

    case FrameType::Stream:
        if (frame.payload.isEmpty())
        {
            Logger::instance().warning(QString("[串口相机] 空载荷视频帧 id=%1").arg(frame.frameId));
            return;
        }
        m_streamRetryCount = 0;
        publishFrame(frame.payload, frame.frameId, true);
        return;

    case FrameType::SettingsResult:
    {
        const QByteArray &payload = frame.payload;
        if (payload.size() < 4)
        {
            Logger::instance().warning(QString("[串口相机] 设置结果载荷异常 size=%1").arg(payload.size()));
            return;
        }

        // 只接受当前那次请求的回复，已超时的请求一律丢弃
        if (!m_settingsPending || frame.frameId != m_settingWireId)
        {
            Logger::instance().debug(QString("[串口相机] 忽略过期设置结果 id=%1").arg(frame.frameId));
            return;
        }

        const quint8 status = static_cast<quint8>(payload.at(0));

        SettingResult result;
        switch (status)
        {
        // 设备已应用
        case 0:
            result.actual = m_requestSettings;   // 旧固件回包字段少时，沿用请求值
            result.outcome = SettingOutcome::Applied;
            {
                const quint8 sizeCode = static_cast<quint8>(payload.at(1));
                result.actual.resolution = sizeCode == 0 ? QSize(160, 120) : sizeCode == 1 ? QSize(320, 240)
                                                                         : sizeCode == 2   ? QSize(640, 480)
                                                                                           : m_requestSettings.resolution;
            }
            result.actual.verticalFlip = payload.at(2) == 1;
            result.actual.horizontalFlip = payload.at(3) == 1;
            if(payload.size() >= 7)
            {
                result.actual.brightness = static_cast<qint8>(payload.at(4));
                result.actual.contrast = static_cast<qint8>(payload.at(5));
                result.actual.saturation = static_cast<qint8>(payload.at(6));
            }
            if(payload.size() >= 11)
            {
                result.actual.jpegQuality = static_cast<qint8>(payload.at(7));
                result.actual.wbMode = static_cast<qint8>(payload.at(8));
                result.actual.specialEffect = static_cast<qint8>(payload.at(9));
                result.actual.colorbar = payload.at(10) != 0;
            }
            result.reason = QStringLiteral("设置已生效");
            break;
        case 1:
            result.outcome = SettingOutcome::Rejected;
            result.reason = QStringLiteral("设备拒绝：参数非法或不支持该分辨率");
            break;
        case 2:
            result.outcome = SettingOutcome::Busy;
            result.reason = QStringLiteral("设备正在通过 HTTP 推流，暂时不能改画面");
            break;

        case 3:
            result.outcome = SettingOutcome::Rejected;
            result.reason = QStringLiteral("设备应用失败，已回滚到原参数");
            break;

        default:
            result.outcome = SettingOutcome::Rejected;
            result.reason = QStringLiteral("设备返回未知结果码 %1").arg(status);
            break;
        }
        Logger::instance().info(QString("[串口相机] 设置回包 wireId=%1 status=%2").arg(frame.frameId).arg(status));
        finishSettings(result);
        return;
    }
    case FrameType::Unknown:
    case FrameType::Count:
        Logger::instance().warning(QString("[串口相机] 收到非法帧类型 %1").arg(static_cast<int>(frame.type)));
        return;
    }
}
