#include "cameraclient.h"

#include <QSerialPort>
#include <QSerialPortInfo>
#include <QtEndian>
#include <QStringList>

namespace {
const QByteArray kPacketMagic("CAM0", 4);
const int kHeaderSize = 13; // 4 bytes magic + 1 byte type + 4 bytes frame id + 4 bytes length
const int kMaxFrameSize = 1024 * 1024;

const QByteArray kCaptureCommand("CAPTURE\n");
const QByteArray kStreamOnCommand("STREAM_ON\n");
const QByteArray kStreamOffCommand("STREAM_OFF\n");

const int kReconnectIntervalMs = 800;
const int kMaxReconnectAttempts = 15;
const int kDeviceBootWaitMs = 4500;
const int kReplyTimeoutMs = 5000;
}

CameraClient::CameraClient(QObject *parent)
    : QObject(parent)
{
    m_serialPort = new QSerialPort(this);
    m_timer = new QTimer(this);
    m_streamTimeoutTimer = new QTimer(this);
    m_reconnectTimer= new QTimer(this);

    connect(m_timer, &QTimer::timeout, this, &CameraClient::requestFrame);
    connect(m_serialPort, &QSerialPort::readyRead, this, &CameraClient::onSerialReadyRead);
    connect(m_serialPort, &QSerialPort::errorOccurred, this, &CameraClient::onSerialError);
    connect(m_streamTimeoutTimer, &QTimer::timeout, this, &CameraClient::onStreamTimeout);
    connect(m_reconnectTimer, &QTimer::timeout, this, &CameraClient::onReconnectTimeout);

    m_streamTimeoutTimer->setSingleShot(true);
    m_reconnectTimer->setInterval(kReconnectIntervalMs);
}

void CameraClient::setPortName(const QString &portName)
{
    m_portName = portName.trimmed();
}

void CameraClient::refreshPorts()
{
    emit portsUpdated(enumeratePorts());
}

QStringList CameraClient::enumeratePorts() const
{
    QStringList ports;
    const QList<QSerialPortInfo> infos = QSerialPortInfo::availablePorts();
    for(const QSerialPortInfo &info : infos)
    {
        ports << info.portName();
    }
    ports.sort();
    return ports;
}

bool CameraClient::portExists(const QString &portName) const
{
    const QList<QSerialPortInfo> infos = QSerialPortInfo::availablePorts();
    for(const QSerialPortInfo &info : infos)
    {
        if(info.portName().compare(portName, Qt::CaseInsensitive) == 0)
        {
            return true;
        }
    }
    return false;
}

bool CameraClient::isPortBusyError(const QString &text) const
{
    return text.contains("拒绝访问")
            || text.contains("access denied", Qt::CaseInsensitive)
            || text.contains("busy", Qt::CaseInsensitive);
}

bool CameraClient::isReconnectableError(const QString &text) const
{
    return text.contains("信号灯超时时间已到")
            || text.contains("设备不存在")
            || text.contains("timeout", Qt::CaseInsensitive)
            || text.contains("device not found", Qt::CaseInsensitive);
}

void CameraClient::updateStatus(const QString &text)
{
    if (text == m_lastStatusText) {
        return;
    }

    m_lastStatusText = text;
    emit statusChanged(text);
    Logger::instance().info(QString("[串口相机] %1").arg(text));
}

void CameraClient::resetFps()
{
    m_fpsCounter.reset();
    emit fpsUpdated(0.0);
}

void CameraClient::startReconnect(const QString &statusText)
{
    if(m_manualStop){
        return;
    }

    if(!m_reconnecting){
        m_reconnecting = true;
        m_reconnectAttempts = 0;
        m_reconnectTimer->start();
    }
    updateStatus(statusText);
}

void CameraClient::stopReconnect()
{
    m_reconnecting = false;
    m_reconnectAttempts = 0;
    m_reconnectTimer->stop();
}

void CameraClient::handleTerminalFailure(const QString &reason)
{
    if(reason == m_lastFailure){
        return;
    }

    m_lastFailure = reason;
    stopReconnect();
    closePort();
    updateStatus("offline");
    emit connectionFailed(reason);
}

bool CameraClient::openPort(bool allowReconnect)
{
    if (m_portName.isEmpty()) {
        emit connectionFailed("串口号为空");
        return false;
    }

    refreshPorts();

    if (m_serialPort->isOpen()) {
        if (m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0) {
            return true;
        }
        closePort();
    }

    if(!portExists(m_portName)){
        if(allowReconnect){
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

    if (!m_serialPort->open(QIODevice::ReadWrite)) {
        const QString errorText = m_serialPort->errorString();

        if(isPortBusyError(errorText)){
            handleTerminalFailure(QString("%1 被其他程序占用").arg(m_portName));
            return false;
        }

        if(allowReconnect && isReconnectableError(errorText)){
            startReconnect(QString("%1 打开超时，等待设备重新枚举...").arg(m_portName));
            return false;
        }

        handleTerminalFailure(QString("打开串口失败：%1").arg(errorText));
        return false;
    }

    m_serialPort->clear();
    m_buffer.clear();
    m_lastFailure.clear();

    stopReconnect();
    resetFps();
    updateStatus(QString("已打开 %1，等待设备就绪...").arg(m_portName));
    QTimer::singleShot(kDeviceBootWaitMs, this, &CameraClient::sendPendingCommand);
    return true;
}

void CameraClient::closePort()
{
    m_streamTimeoutTimer->stop();

    m_busy = false;
    m_streaming = false;
    m_waitingCapture = false;
    m_buffer.clear();
    resetFps();

    if (m_serialPort->isOpen()) {
        m_serialPort->close();
    }
}


void CameraClient::requestFrame()
{
    if(m_reconnecting){
        updateStatus("正在等待设备恢复后抓拍...");
        return;
    }

    if (m_busy) {
        return;
    }

    m_manualStop = false;
    m_pendingCommand = kCaptureCommand;

    if(m_serialPort->isOpen()
            && m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0){
        sendPendingCommand();
        return;
    }
    openPort(true);
}

void CameraClient::start()
{
    m_timer->start(100);
}

void CameraClient::stop()
{
    m_manualStop = true;
    stopReconnect();
    m_timer->stop();
    m_pendingCommand.clear();
    if(m_serialPort->isOpen() && m_streaming){
        m_serialPort->write(kStreamOffCommand);
    }

    closePort();
    updateStatus("offline");
}

void CameraClient::startStream()
{
    m_manualStop = false;
    m_pendingCommand = kStreamOnCommand;

    if(m_reconnecting){
        updateStatus("正在等待设备恢复后重新启动视频流");
        return;
    }

    if(m_serialPort->isOpen()
            &&m_serialPort->portName().compare(m_portName, Qt::CaseInsensitive) == 0){
         sendPendingCommand();
         return;
    }
    openPort(true);
}

void CameraClient::stopStream()
{
    m_manualStop = true;
    m_streaming = false;
    m_streamTimeoutTimer->stop();
    resetFps();

    if (m_serialPort->isOpen()) {
        m_serialPort->write(kStreamOffCommand);
    }
    updateStatus(m_serialPort->isOpen() ? "串口已连接" : "offline");
}

void CameraClient::sendPendingCommand()
{
    if(!m_serialPort->isOpen()){
        return;
    }

    if(m_pendingCommand.isEmpty()){
        Logger::instance().debug("[串口相机] sendPendingCommand: no pending command");
        return;
    }

    QByteArray command = m_pendingCommand;

    if(command == kCaptureCommand){
        m_busy = true;
        m_waitingCapture = true;
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
        updateStatus("正在抓取图像...");
    }else if(command == kStreamOnCommand){
        m_streaming = true;
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
        updateStatus("正在启动视频流...");
    }
    Logger::instance().debug(
                QString("[串口相机] 发送命令: %1")
                .arg(QString::fromLatin1(command).trimmed()));

    const qint64 written = m_serialPort->write(command);
    if(written != command.size()){
        if(command == kCaptureCommand){
            m_busy = false;
            m_waitingCapture = false;
        }
        if(command == kStreamOnCommand){
            m_streaming = false;
        }

        m_pendingCommand = command;
        closePort();

        startReconnect("命令发送失败，等待设备恢复后自动重试...");
        return;
    }

    m_pendingCommand.clear();
}

void CameraClient::onSerialReadyRead()
{
    const QByteArray data = m_serialPort->readAll();
    if (data.isEmpty()) {
        return;
    }

    m_buffer += data;

    if (m_waitingCapture || m_streaming) {
        m_streamTimeoutTimer->start(kReplyTimeoutMs);
    }

    if (m_buffer.size() > kMaxFrameSize + kHeaderSize + 256) {
        const int magicPos = m_buffer.lastIndexOf(kPacketMagic);
        if (magicPos >= 0) {
            m_buffer = m_buffer.mid(magicPos);
        } else {
            m_buffer.clear();
        }
    }

    parseFrame();
}

void CameraClient::onSerialError(QSerialPort::SerialPortError error)
{
    if (error == QSerialPort::NoError) {
        return;
    }

    if (m_manualStop) {
        return;
    }
    const QString errorText = m_serialPort->errorString();

    if(isPortBusyError(errorText)){
        handleTerminalFailure(QString("%1 被其他程序占用，请检查后重试").arg(m_portName));
        return;
    }
    if(isReconnectableError(errorText)){
        if(m_waitingCapture){
            m_pendingCommand = kCaptureCommand;
        }else if(m_streaming){
            m_pendingCommand = kStreamOnCommand;
        }

        closePort();
        startReconnect(QString("%1短暂断开，正在自动重连...").arg(m_portName));
        return;
    }
    handleTerminalFailure(QString("串口错误：%1").arg(errorText));
}

void CameraClient::onStreamTimeout()
{
    if(m_waitingCapture){
        m_busy = false;
        m_waitingCapture = false;

        m_pendingCommand = kCaptureCommand;
        closePort();

        startReconnect("等待首帧超时，正在自动重连...");
        return;
    }

    if(m_streaming){
        m_pendingCommand = kStreamOnCommand;
        closePort();

        startReconnect("视频流超时，正在自动重连");
        return;
    }

    handleTerminalFailure("串口通信超时");
}

void CameraClient::onReconnectTimeout()
{
    if (m_manualStop) {
        stopReconnect();
        return;
    }

    ++m_reconnectAttempts;
    refreshPorts();

    if (portExists(m_portName)) {
        updateStatus(QString("发现 %1，正在重连...").arg(m_portName));
        if (openPort(true)) {
            return;
        }
    } else {
        updateStatus(QString("等待 %1 重新枚举... (%2/%3)")
                     .arg(m_portName)
                     .arg(m_reconnectAttempts)
                     .arg(kMaxReconnectAttempts));
    }

    if (m_reconnectAttempts >= kMaxReconnectAttempts) {
        handleTerminalFailure(QString("自动重连失败，请确认 %1 已接入且未被占用").arg(m_portName));
    }
}

void CameraClient::parseFrame()
{
    while (true) {
        const int magicPos = m_buffer.indexOf(kPacketMagic);
        if (magicPos < 0) {
            if (m_buffer.size() > kPacketMagic.size() - 1) {
                m_buffer = m_buffer.right(kPacketMagic.size() - 1);
            }
            return;
        }

        if (magicPos > 0) {
            m_buffer.remove(0, magicPos);
        }

        if (m_buffer.size() < kHeaderSize) {
            return;
        }

        const quint8 packetType = static_cast<quint8>(m_buffer.at(4));
        const quint32 frameId = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(m_buffer.constData() + 5));
        const quint32 payloadLength = qFromLittleEndian<quint32>(reinterpret_cast<const uchar *>(m_buffer.constData() + 9));

        if (payloadLength == 0 || payloadLength > static_cast<quint32>(kMaxFrameSize)) {
            m_buffer.remove(0, kPacketMagic.size());
            continue;
        }

        if (m_buffer.size() < kHeaderSize + static_cast<int>(payloadLength)) {
            return;
        }

        const QByteArray frame = m_buffer.mid(kHeaderSize, payloadLength);
        m_buffer.remove(0, kHeaderSize + payloadLength);

        if (packetType == 1) {
            QImage image;
            if (image.loadFromData(frame, "JPG")) {
                emit imageReceived(image);
                emit fpsUpdated(m_fpsCounter.addFrame());
                updateStatus("Online");
            } else {
                emit connectionFailed("收到的数据不是有效图像");
            }
            m_busy = false;
            m_waitingCapture = false;
            m_streamTimeoutTimer->stop();
            Logger::instance().debug(
                        QString("[串口相机] 收到抓拍帧 id=%1 bytes=%2")
                        .arg(frameId)
                        .arg(frame.size()));
            continue;
        }

        if (packetType == 2) {
            emit frameReceived(frame);
            emit fpsUpdated(m_fpsCounter.addFrame());
            updateStatus("Streaming");
            Logger::instance().debug(
                        QString("[串口相机] 收到视频帧 id=%1 bytes=%2")
                        .arg(frameId)
                        .arg(frame.size()));
            continue;
        }
    }
}

