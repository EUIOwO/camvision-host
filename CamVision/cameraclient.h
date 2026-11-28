#ifndef CAMERACLIENT_H
#define CAMERACLIENT_H

#include <QObject>
#include <QImage>
#include <QSerialPort>
#include <QTimer>
#include "fpscounter.h"
#include "logger.h"

class CameraClient : public QObject
{
    Q_OBJECT
public:
    explicit CameraClient(QObject *parent = nullptr);

    void setPortName(const QString &portName);
    void refreshPorts();
    void requestFrame();

    void start();
    void stop();

    void startStream();
    void stopStream();

signals:
    void imageReceived(const QImage &image);
    void connectionFailed(const QString &reason);
    void frameReceived(const QByteArray &data);

    void portsUpdated(const QStringList &ports);
    void statusChanged(const QString &text);

    void fpsUpdated(double fps);

private slots:
    void onSerialReadyRead();
    void onSerialError(QSerialPort::SerialPortError error);
    void onStreamTimeout();
    void onReconnectTimeout();
    void sendPendingCommand();

private:
    bool openPort(bool allowReconnect);
    void closePort();
    void parseFrame();

    void startReconnect(const QString &statusText);
    void stopReconnect();
    void handleTerminalFailure(const QString &reason);

    QStringList enumeratePorts() const;
    bool portExists(const QString &portName) const;
    bool isPortBusyError(const QString &text) const;
    bool isReconnectableError(const QString &text) const;
    void updateStatus(const QString &text);

    void resetFps();

private:
    QString m_portName;
    QSerialPort *m_serialPort = nullptr;

    QByteArray m_buffer;
    QByteArray m_pendingCommand;

    QTimer *m_timer = nullptr;
    QTimer *m_streamTimeoutTimer = nullptr;
    QTimer *m_reconnectTimer = nullptr;

    bool m_busy = false;
    bool m_streaming = false;
    bool m_manualStop = false;
    bool m_waitingCapture = false;
    bool m_reconnecting = false;

    int m_reconnectAttempts = 0;
    QString m_lastFailure;
    QString m_lastStatusText;

    FpsCounter m_fpsCounter;
};

#endif // CAMERACLIENT_H
