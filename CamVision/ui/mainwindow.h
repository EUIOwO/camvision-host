#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QTime>
#include <QVector>
#include <functional>
#include "icamerasource.h"
#include "camerasettings.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class SerialCameraSource;
class HttpCameraSource;
class QCloseEvent;
class QThread;
class QTimer;
class QLabel;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

private slots:
    // 下面三个由 uic 的 connectSlotsByName 自动连接
    void on_btnConnect_clicked();        // 单按钮：连接 / 断开
    void on_btnCapture_clicked();
    void on_btnRefreshPorts_clicked();

    void onConnectionFailed(const QString &reason);
    void onFrameReady(const QImage &image);
    void onEndpointsChanged(const QStringList &ports);
    void onSourceTypeChanged(int index);
    void onStatusChanged(const QString &text);
    void onFpsUpdated(double fps);
    void onSourceDeactivationFinished(ICameraSource::DeactivateReason reason, bool confirmed);
    void onSourceStateChanged(ICameraSource::SourceState state);
    void appendLogMessage(const QString &timestamp, const QString &levelText, const QString &message);
    void onSettingFinished(quint64 requestId, const SettingResult &result);
    void onStatsUpdated(const SourceStats &stats);
    void requestSettings();
    void pullLatestFrame();

    // 新界面交互（构造函数里显式 connect）
    void handleStreamClicked();          // 单按钮：开始视频 / 停止视频
    void switchMode(int index);
    void toggleEventPanel();
    void exportLogs();
    void rebuildLogView();
    void applyCameraClicked();
    void openImageDir();
    void toggleAdvanced(bool checked);
    void openPeopleDialog();
    void openLedCalibrationDialog();

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    struct LogEntry
    {
        QString time;
        QString level;
        QString message;
    };

    Ui::MainWindow *ui;
    QImage m_currentImage;
    SerialCameraSource *m_serialSource = nullptr;
    HttpCameraSource *m_httpSource = nullptr;
    ICameraSource *m_currentSource = nullptr;
    ICameraSource *m_pendingSourceTarget = nullptr;
    QThread *m_serialThread = nullptr;
    QThread *m_httpThread = nullptr;
    QTimer *m_frameTimer = nullptr;

    ICameraSource::SourceState m_lastState = ICameraSource::SourceState::Idle;
    int m_mode = 0; // 0 预览 1 人脸 2 手势 3 LED
    QVector<LogEntry> m_logEntries;

    void bindSource(ICameraSource *source);
    void updateEndpointLabel();
    void setOfflineState();
    void updateResolutionLabel(const QSize &size);
    void deactivateCurrentSource(ICameraSource::DeactivateReason reason);
    void applyUiState(ICameraSource::SourceState state);
    void syncSettingControls(const CameraSettings &settings);
    void applyPreviewCapabilities(bool online);
    void updateModeAvailability();
    void showFrame(const QImage &image);

    void loadUiSettings();
    void saveUiSettings();

    void postToSource(const std::function<void(ICameraSource *)> &fn);

    void repolish(QWidget *w);
    void setLabelState(QLabel *label, const QString &state, const QString &text);
    void appendLogLine(const LogEntry &entry);
    void showHintMessage(const QString &message, int ms);
    bool isConnectedState() const;

    bool m_closePending = false;
    bool m_allowClose = false;
    bool m_autoApplyPending = false;
    CameraSettings m_appliedSettings;
    CameraSettings m_imageSettings;
    quint64 m_settingRequestId = 0;

    BoundedQueue<QImage> m_frameQueue{3};
};

#endif // MAINWINDOW_H