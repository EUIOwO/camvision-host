#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QMainWindow>
#include <QPlainTextEdit>
#include <QSignalBlocker>
#include <QTime>
#include "icamerasource.h"
#include "camerasettings.h"
#include "imagesettingsdialog.h"

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class QDockWidget;
class SerialCameraSource;
class HttpCameraSource;
class QCloseEvent;
class QThread;

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

private slots:
    void on_btnConnect_clicked();          // 单按钮：连接/断开
    void onConnectionFailed(const QString &reason);

    void on_btnCapture_clicked();
    void on_btnStream_clicked();          // 单按钮：开始视频/停止视频
    void on_btnRefreshPorts_clicked();

    void onFrameReady(const QImage &image);
    void onEndpointsChanged(const QStringList &ports);
    void onSourceTypeChanged(int index);
    void onStatusChanged(const QString &text);
    void onFpsUpdated(double fps);
    void onSourceDeactivationFinished(ICameraSource::DeactivateReason reason, bool confirmed);
    void onSourceStateChanged(ICameraSource::SourceState state);

    void appendLogMessage(const QString &timestamp, const QString &levelText, const QString &message);
    void requestSettings();
    void onSettingFinished(quint64 requestId, const SettingResult &result);

    void onStatsUpdated(const SourceStats &stats);

    void on_showLogs_clicked();

    void pullLatestFrame();
    void on_btnImageSettings_clicked();

    

protected:
    void closeEvent(QCloseEvent *event) override;

private:
    Ui::MainWindow *ui;
    QImage m_currentImage;
    SerialCameraSource *m_serialSource = nullptr;
    HttpCameraSource *m_httpSource = nullptr;
    ICameraSource *m_currentSource = nullptr;
    ICameraSource *m_pendingSourceTarget = nullptr;
    QDockWidget *m_logDock = nullptr;
    QPlainTextEdit *m_logView = nullptr;
    QThread *m_serialThread = nullptr;
    QThread *m_httpThread = nullptr;
    QTimer *m_frameTimer = nullptr;

    void bindSource(ICameraSource *source);
    void updateEndpointLabel();
    void setOfflineState();
    void setupLogDock();
    void updateResolutionLabel(const QSize &size);
    void deactivateCurrentSource(ICameraSource::DeactivateReason reason);
    void applyUiState(ICameraSource::SourceState state);
    void syncSettingControls(const CameraSettings &settings);   //回填控件

    void showFrame(const QImage &image);

    void loadUiSettings();//加载UI设置
    void saveUiSettings();//保存UI设置

    //把一次源操作投递到源所在线程执行，UI线程不负责工作线程对象
    void postToSource(const std::function<void(ICameraSource *)> &fn);

    ICameraSource::SourceState m_sourceState = ICameraSource::SourceState::Idle; // 最近一次源状态，供单按钮切换用
    bool m_closePending = false;
    bool m_allowClose = false;
    bool m_autoApplyPending = false;//连接成功后，等设备Ready时把保存的参数下发一次
    CameraSettings m_appliedSettings;   //最近一次设备确认值
    CameraSettings m_imageSettings; //画面参数

    quint64 m_settingRequestId = 0; //每次请求一个新Id,用来识别迟到的回复

    BoundedQueue<QImage> m_frameQueue{3};//UI线程拥有，工作线程只通过指针写

};

#endif // MAINWINDOW_H