#ifndef ICAMERASOURCE_H
#define ICAMERASOURCE_H

#include <QObject>
#include <QImage>
#include <QStringList>
#include <camerasettings.h>

#include "BoundedQueue.h"

// 跨线程信号要用的值类型
// 全局结构体，给UI看的数据统计快照
struct SourceStats
{
    quint64 framesParsed = 0; // 解析成功帧数
    quint64 sequenceLost = 0; // 序号缺口累计丢帧
    quint64 duplicates = 0;   // 重复帧数量
    quint64 rebases = 0;      // 设备重启/乱序导致的基准重建
    quint64 crcErrors = 0;    // 链路误码
    quint64 resyncCount = 0;  // 字节流错位次数
    quint64 queueDropped = 0; // 因队列满累计被挤掉的最旧帧
    int queueSize = 0;        // 队列大小
    int queueCapacity = 0;    // 队列容量
    double fps = 0.0;         // 帧率
};
Q_DECLARE_METATYPE(SourceStats)

class ICameraSource : public QObject
{
    Q_OBJECT

public:
    enum class SourceType
    {
        Serial,
        Http,
        Uvc
    };
    Q_ENUM(SourceType)

    enum class DeactivateReason
    {
        StopStreaming,
        Disconnect,
        SwitchSource,
        AppShutdown
    };
    Q_ENUM(DeactivateReason)

    enum class SourceState
    {
        Idle,
        Connecting,
        Ready,
        Streaming,
        Stopping,
        Error
    };
    Q_ENUM(SourceState)

    // 能力位：这个源能设置哪些参数（0 = 不支持画面设置）
    enum CameraSettingBit
    {
        CanSetResolution = 1 << 0,
        CanSetVerticalFlip = 1 << 1,
        CanSetHorizontalFlip = 1 << 2,
        CanSetBrightness = 1 << 3,
        CanSetContrast = 1 << 4,
        CanSetSaturation = 1 << 5,
        CanSetJpegQuality = 1 << 6,
        CanSetWbMode = 1 << 7,
        CanSetSpecialEffect = 1 << 8,
        CanSetColorbar = 1 << 9
    };
    Q_ENUM(CameraSettingBit);

    virtual quint32 supportedSettings() const {return 0;}

    explicit ICameraSource(QObject *parent = nullptr) : QObject(parent)
    {
    }

    virtual ~ICameraSource() = default;

    virtual SourceType sourceType() const = 0;
    virtual QString displayName() const = 0;

    virtual void setEndpoint(const QString &endpoint) = 0;
    virtual QString endpoint() const = 0;

    virtual void refreshEndpoints() = 0;
    virtual void captureFrame() = 0;
    virtual void startStream() = 0;

    virtual void deactivate(DeactivateReason reason) = 0;
    virtual SourceState state() const
    {
        return m_state;
    }
    virtual void stopStream()
    {
        deactivate(DeactivateReason::StopStreaming);
    }

    virtual void stop()
    {
        deactivate(DeactivateReason::Disconnect);
    }

    void setFrameQueue(BoundedQueue<QImage> *queue) 
    {
        m_frameQueue = queue;
    }
public slots:
    // 统一接收设置请求，未配置的源明确拒绝，不能静默假装成功。
    virtual void applySettings(const CameraSettings &settings, quint64 requestId)
    {
        Q_UNUSED(settings);
        SettingResult r;
        r.outcome = SettingOutcome::NotSupported;
        r.reason = QStringLiteral("当前相机源尚未支持相机设置");
        emit settingFinished(requestId, r);
    }

signals:
    void frameReady(const QImage &image);
    void connectionFailed(const QString &reason);
    void endpointsChanged(const QStringList &endpoints);
    void statusChanged(const QString &text);
    void fpsUpdated(double fps);
    void stateChanged(SourceState state);

    // 用请求编号过滤过期结果：成功时 actual 是确认应用的参数，失败时 actual 不作为可信状态，UI 保留上一次确认值并显示 reason。
    void settingFinished(quint64 requestId, const SettingResult &result);

    // 异步完成信号
    // confirmed = false 表示超时或连接不可用，停用流程已结束但设备未确认
    void deactivationFinished(DeactivateReason reason, bool confirmed);

    void statsUpdated(const SourceStats &stats);

protected:
    void setState(SourceState state)
    {
        if (m_state == state)
        {
            return;
        }
        m_state = state;
        emit stateChanged(state);
    }

    void deliverFrame(const QImage &image)
    {
        if(m_frameQueue)
        {
            m_frameQueue->push(image);
        }
        else
        {
            emit frameReady(image);
        }
    }
    

protected:
    SourceState m_state = SourceState::Idle;
    BoundedQueue<QImage> *m_frameQueue = nullptr;//UI持有，只读指针
};
// 注册跨线程队列要排队的类型
Q_DECLARE_METATYPE(ICameraSource::DeactivateReason)
Q_DECLARE_METATYPE(ICameraSource::SourceState)

#endif // ICAMERASOURCE_H
