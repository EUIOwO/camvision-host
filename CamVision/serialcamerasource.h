#ifndef SERIALCAMERASOURCE_H
#define SERIALCAMERASOURCE_H

#include "icamerasource.h"
#include "fpscounter.h"
#include "frameparser.h"
#include "sequencetracker.h"

#include <QSerialPort>
#include <QTimer>

class SerialCameraSource : public ICameraSource
{
    Q_OBJECT
public:
    explicit SerialCameraSource(QObject *parent = nullptr);

    SourceType sourceType() const override;
    QString displayName() const override;

    void setEndpoint(const QString &endpoint) override;
    QString endpoint() const override;

    void refreshEndpoints() override;
    void captureFrame() override;
    void startStream() override;
    
    void deactivate(DeactivateReason reason) override;

    quint32 supportedSettings() const override;

public slots:
    //线程初始化入口，由主窗口在moveToThread之后通过线程的 started信号调用
    void initInThread();

private slots:
    void onSerialReadyRead();
    void onSerialError(QSerialPort::SerialPortError error);
    void onStreamTimeout();
    void onReconnectTimeout();
    void sendPendingCommand();
    //增加定时器
    void onStopAckTimeout();
    void sendStreamKeepAlive();

    //校验整组参数并发送，写入成功不等于设备应用成功
    void applySettings(const CameraSettings &settings, quint64 requestId) override;

    void probeDevicesReady(); //探测设备就绪状态

private:
    bool openPort(bool allowReconnect);
    void closePort();
    void dispatchFrame(const CameraFrame &frame);
    void publishFrame(const QByteArray &frameData, quint32 frameId, bool streamingFrame);

    void startReconnect(const QString &statusText);
    void stopReconnect();
    void handleTerminalFailure(const QString &reason);
    bool sendStopCommand();
    void finishDeactivation(bool confirmed);

    QStringList enumeratePorts() const;
    bool portExists(const QString &portName) const;
    bool isPortBusyError(const QString &text) const;
    bool isReconnectableError(const QString &text) const;
    void updateStatus(const QString &text);
    void resetFps();

    //所有设置结束结果统一收尾，确保清理状态后再通知UI
    void finishSettings(const SettingResult &result);

    void setFrameQueue(BoundedQueue<QImage> *queue) override;

    bool m_initialized = false;

    QString m_portName;
    QSerialPort *m_serialPort = nullptr;
    FrameParser m_parser;
    QByteArray m_pendingCommand;
    QByteArray m_readyProbe; //握手时期原始字节

    QTimer *m_streamTimeoutTimer = nullptr;
    QTimer *m_reconnectTimer = nullptr;
    QTimer *m_stopAckTimer = nullptr;
    QTimer *m_keepAliveTimer = nullptr;
    QTimer *m_settingsTimer = nullptr; //设置确认倒计时
    QTimer *m_probeTimer = nullptr; //探测计时器
    QTimer *m_statsTimer = nullptr;//每秒上报一次运行统计

    bool m_busy = false; //抓拍忙碌状态
    bool m_streaming = false; //视频流状态
    bool m_manualStop = false; //手动停止
    bool m_waitingCapture = false; //等待抓拍结果
    bool m_reconnecting = false; //重连
    bool m_deactivationPending = false; //等待停流确认
    bool m_settingsPending = false; //同一源只允许一个待确认设置，避免结果与请求错配
    bool m_awaitingReady = false;
    bool m_everConnected = false;   //是否曾经握手成功过

    int m_probeAttempts = 0;
    int m_reconnectAttempts = 0;
    int m_streamRetryCount = 0; //本轮视频流的原地重发次数
    quint32 m_nextStopRequestId = 1;
    quint32 m_pendingStopRequestId = 0;

    quint64 m_settingsRequestId = 0; //UI请求编号，完成时原样回传
    
    //线上的编号独立于UI编号，匹配固件的32位帧头
    quint32 m_settingWireId = 0; 
    quint32 m_nextSettingWireId = 1;

    QString m_lastFailure;
    QString m_lastStatusText;

    //分开记录请求值和成功确认值，不把发送成功当作应用成功
    CameraSettings m_requestSettings; //请求值
    CameraSettings m_appliedSettings; //成功确认值

    FpsCounter m_fpsCounter;
    DeactivateReason m_deactivateReason = DeactivateReason::Disconnect;

    SequenceTracker m_frameSequence;

    BoundedQueue<QImage> *m_frameQueue = nullptr;//UI持有，只读指针
};

#endif // SERIALCAMERASOURCE_H
