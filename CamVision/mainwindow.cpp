#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "logger.h"
#include "icamerasource.h"
#include "serialcamerasource.h"
#include "httpcamerasource.h"

#include <QDateTime>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QPlainTextEdit>
#include <QDebug>
#include <QMessageBox>
#include <QFileDialog>
#include <QCloseEvent>
#include <QTimer>
#include <QThread>
#include <QStatusBar>
#include <QSettings>
#include <QCoreApplication>
#include <QSizePolicy>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setWindowTitle("CamVision");

    ui->btnCapture->setEnabled(false);
    ui->btnStream->setEnabled(false);
    ui->labelFps->setText("FPS:0.0");
    ui->labelResolution->setText("Resolution:--");

    // 防止随帧缩放后的 QPixmap 撑大 QLabel 的 sizeHint，导致窗口越变越大
    ui->labelImage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);

    // ui->gridLayout->setRowStretch(1, 1);

    setupLogDock();

    loadUiSettings(); // 在logDock创建之后调用

    m_serialThread = new QThread(this);
    m_serialSource = new SerialCameraSource();
    m_serialSource->moveToThread(m_serialThread);

    connect(m_serialThread, &QThread::started, m_serialSource, &SerialCameraSource::initInThread);
    connect(m_serialThread, &QThread::finished, m_serialSource, &QObject::deleteLater);

    m_serialThread->start();

    m_httpThread = new QThread(this);
    m_httpSource = new HttpCameraSource();
    m_httpSource->moveToThread(m_httpThread);

    connect(m_httpThread, &QThread::started, m_httpSource, &HttpCameraSource::initInThread);
    connect(m_httpThread, &QThread::finished, m_httpSource, &QObject::deleteLater);

    m_httpThread->start();

    connect(ui->comboSourceType, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::onSourceTypeChanged);
    connect(ui->checkBoxVFlip, &QCheckBox::toggled, this, &MainWindow::requestSettings);
    connect(ui->checkBoxHFlip, &QCheckBox::toggled, this, &MainWindow::requestSettings);
    connect(ui->comboResolution, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MainWindow::requestSettings);

    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(16); // 取帧上限 60Hz
    connect(m_frameTimer, &QTimer::timeout, this, &MainWindow::pullLatestFrame);
    m_frameTimer->start();

    Logger *logger = &Logger::instance();
    connect(logger, &Logger::messageLogged, this, &MainWindow::appendLogMessage);

    onSourceTypeChanged(ui->comboSourceType->currentIndex());
    postToSource([](ICameraSource *s)
                 { s->refreshEndpoints(); });
    setOfflineState();

    Logger::instance().info("客户端启动");
}

MainWindow::~MainWindow()
{
    if (m_serialThread)
    {
        m_serialThread->quit();
        m_serialThread->wait(); // 线程等待避免对象在线程销毁后仍收到事件
    }

    if (m_httpThread)
    {
        m_httpThread->quit();
        m_httpThread->wait(); // 线程等待避免对象在线程销毁后仍收到事件
    }

    Logger::instance().info("客户端关闭");
    delete ui;
}

void MainWindow::on_btnConnect_clicked()
{
    const bool connected = (m_sourceState == ICameraSource::SourceState::Connecting ||
                            m_sourceState == ICameraSource::SourceState::Ready ||
                            m_sourceState == ICameraSource::SourceState::Streaming ||
                            m_sourceState == ICameraSource::SourceState::Stopping);

    if (!connected)
    {
        Logger::instance().info("用户点击连接");

        m_autoApplyPending = (m_currentSource != nullptr);

        ui->labelStatus->setText("Connecting...");
        ui->labelStatus->setStyleSheet("color:orange;");

        const QString endPoint = ui->editIp->currentText(); // 在UI线程读
        postToSource([endPoint](ICameraSource *s)
                     {
                         s->setEndpoint(endPoint); // 工作线程只用值
                     });

        postToSource([](ICameraSource *s)
                     { s->captureFrame(); });
        return;
    }

    // 已连接/连接中：同一个按钮执行断开（取消）
    Logger::instance().info("用户点击断开");

    m_currentImage = QImage();
    ui->labelImage->setPixmap(QPixmap());
    ui->labelImage->setText("No Signal");
    ui->labelFps->setText("FPS:0.0");
    ui->labelResolution->setText("Resolution:--");

    deactivateCurrentSource(ICameraSource::DeactivateReason::Disconnect);
}

void MainWindow::on_btnStream_clicked()
{
    if (m_sourceState == ICameraSource::SourceState::Streaming)
    {
        Logger::instance().info("用户点击停止视频");
        ui->labelStatus->setText("Stopping...");
        ui->btnStream->setEnabled(false);
        deactivateCurrentSource(ICameraSource::DeactivateReason::StopStreaming);
        return;
    }

    if (m_sourceState != ICameraSource::SourceState::Ready)
    {
        return; // 只有设备就绪才允许开始视频
    }

    Logger::instance().info("用户点击开始视频");
    const QString endPoint = ui->editIp->currentText(); // 在UI线程读
    postToSource([endPoint](ICameraSource *s)
                 {
                     s->setEndpoint(endPoint); // 工作线程只用值
                 });
    postToSource([](ICameraSource *s)
                 { s->startStream(); });

    ui->btnStream->setEnabled(false); // 等状态回到 Streaming 再恢复
}

void MainWindow::onFrameReady(const QImage &image)
{
    showFrame(image);
}

void MainWindow::onConnectionFailed(const QString &reason)
{
    Logger::instance().error(QString("连接失败: %1").arg(reason));
    setOfflineState();

    statusBar()->showMessage(QString("连接失败：%1").arg(reason), 5000);
    ui->labelStatus->setText("Offline");
    ui->labelStatus->setStyleSheet("color:red;");

    if (reason.contains("占用") || reason.contains("拒绝访问"))
    {
        QMessageBox::warning(this, "连接失败", reason);
        return;
    }

    if (reason.contains("自动重连失败") ||
        reason.contains("打开串口失败") ||
        reason.contains("未找到串口"))
    {
        QMessageBox::warning(this, "连接失败", reason);
    }
}

void MainWindow::setOfflineState()
{
    ui->labelStatus->setText("Offline");
    ui->labelStatus->setStyleSheet("color:red;");
    ui->labelFps->setText("FPS:0.0");
    applyUiState(ICameraSource::SourceState::Idle);
}

// 日志栏
void MainWindow::setupLogDock()
{
    if (m_logDock)
    {
        m_logDock->show();
        return;
    }

    m_logDock = new QDockWidget("运行日志", this);
    m_logDock->setObjectName("logDock");

    m_logView = new QPlainTextEdit(m_logDock);
    m_logView->setReadOnly(true);
    m_logView->setMaximumBlockCount(500);

    m_logDock->setWidget(m_logView);
    m_logDock->setAllowedAreas(Qt::BottomDockWidgetArea | Qt::RightDockWidgetArea);

    addDockWidget(Qt::BottomDockWidgetArea, m_logDock);

    connect(m_logDock, &QDockWidget::visibilityChanged, this, [this](bool visible)
            { ui->showLogs->setEnabled(!visible); });
}

// 保存图片
void MainWindow::on_btnCapture_clicked()
{
    QDir dir;

    if (!dir.exists("./Image"))
    {
        dir.mkdir("./Image");
    }

    if (m_currentImage.isNull())
    {
        Logger::instance().warning("保存图片失败:当前无图片显示");
        QMessageBox::warning(this, "保存失败", "当前无图片显示");
        return;
    }

    QString fileName =
        QString("./Image/%1.jpg")
            .arg(QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss"));

    bool ret = m_currentImage.save(fileName);
    QString filePath = QDir::toNativeSeparators(QFileInfo(fileName).absoluteFilePath());

    if (ret)
    {
        Logger::instance().info(QString("图片保存成功: %1").arg(filePath));
        QMessageBox::information(this, "提示", QString("图片已保存至：%1").arg(filePath));
    }
    else
    {
        Logger::instance().error("图片保存失败");
        QMessageBox::warning(this, "提示", "图片保存失败");
    }
}

void MainWindow::on_btnRefreshPorts_clicked()
{
    Logger::instance().debug("用户点击刷新串口");
    postToSource([](ICameraSource *s)
                 { s->refreshEndpoints(); });
}

void MainWindow::bindSource(ICameraSource *source)
{
    if (m_currentSource == source)
    {
        return;
    }

    if (m_currentSource)
    {
        disconnect(m_currentSource, nullptr, this, nullptr);
    }

    m_currentSource = source;

    // 切源：丢掉上一条链路留在队列里的残帧
    QImage drop;
    while (m_frameQueue.take(drop, 0)) { }

    const quint32 caps = source ? source->supportedSettings() : 0;
    ui->btnImageSettings->setEnabled(
        (caps & (ICameraSource::CanSetBrightness | ICameraSource::CanSetContrast |
                 ICameraSource::CanSetSaturation | ICameraSource::CanSetJpegQuality |
                 ICameraSource::CanSetWbMode | ICameraSource::CanSetSpecialEffect |
                 ICameraSource::CanSetColorbar)) != 0);

    if (m_currentSource)
    {
        connect(m_currentSource, &ICameraSource::frameReady, this, &MainWindow::onFrameReady);
        connect(m_currentSource, &ICameraSource::connectionFailed, this, &MainWindow::onConnectionFailed);
        connect(m_currentSource, &ICameraSource::endpointsChanged, this, &MainWindow::onEndpointsChanged);
        connect(m_currentSource, &ICameraSource::statusChanged, this, &MainWindow::onStatusChanged);
        connect(m_currentSource, &ICameraSource::fpsUpdated, this, &MainWindow::onFpsUpdated);
        connect(m_currentSource, &ICameraSource::deactivationFinished, this, &MainWindow::onSourceDeactivationFinished);
        connect(m_currentSource, &ICameraSource::stateChanged, this, &MainWindow::onSourceStateChanged);
        connect(m_currentSource, &ICameraSource::settingFinished, this, &MainWindow::onSettingFinished);
        connect(m_currentSource, &ICameraSource::statsUpdated, this, &MainWindow::onStatsUpdated);
    }

    updateEndpointLabel();
    applyUiState(ICameraSource::SourceState::Idle);

    BoundedQueue<QImage> *queue = &m_frameQueue;
    postToSource([queue](ICameraSource *source)
                 { source->setFrameQueue(queue); });
}

void MainWindow::updateEndpointLabel()
{
    if (!m_currentSource)
    {
        return;
    }

    const bool serial = (m_currentSource->sourceType() == ICameraSource::SourceType::Serial);
    ui->labelIp->setText(serial ? QStringLiteral("串口号:") : QStringLiteral("地址:"));
    ui->btnRefreshPorts->setEnabled(serial);

    ui->editIp->blockSignals(true);
    ui->editIp->clear();
    const QString current = m_currentSource->endpoint(); // 跨线程读m_portName
    if (!current.isEmpty())
    {
        ui->editIp->addItem(current);
        ui->editIp->setCurrentText(current);
    }
    ui->editIp->blockSignals(false);
}

void MainWindow::onSourceTypeChanged(int index)
{
    ICameraSource *target = (index == 1) ? static_cast<ICameraSource *>(m_httpSource)
                                         : static_cast<ICameraSource *>(m_serialSource);
    if (m_currentSource == target)
    {
        return;
    }

    if (m_currentSource)
    {
        m_pendingSourceTarget = target;
        ui->comboSourceType->setEnabled(false);
        deactivateCurrentSource(ICameraSource::DeactivateReason::SwitchSource);

        return;
    }

    bindSource(target);
    postToSource([](ICameraSource *s)
                 { s->refreshEndpoints(); });
    Logger::instance().info(QString("切换链路：%1").arg(m_currentSource->displayName()));
}

void MainWindow::onEndpointsChanged(const QStringList &ports)
{
    if (!m_currentSource)
    {
        return;
    }

    QString currentText = ui->editIp->currentText().trimmed();

    ui->editIp->blockSignals(true);
    ui->editIp->clear();

    for (const QString &port : ports)
    {
        ui->editIp->addItem(port);
    }

    if (!currentText.isEmpty() && ui->editIp->findText(currentText) < 0)
    {
        ui->editIp->addItem(currentText);
    }

    if (!currentText.isEmpty())
    {
        ui->editIp->setCurrentText(currentText);
    }
    else if (!ports.isEmpty())
    {
        ui->editIp->setCurrentIndex(0);
    }

    ui->editIp->blockSignals(false);
}

void MainWindow::onStatusChanged(const QString &text)
{
    ui->labelStatus->setText(text);
    statusBar()->showMessage(text, 3000);

    if (text == "Online" || text == "Streaming")
    {
        ui->labelStatus->setStyleSheet("color:green;");
        return;
    }

    if (text.contains("等待") ||
        text.contains("Connecting") ||
        text.contains("重连") ||
        text.contains("抓取") ||
        text.contains("启动"))
    {
        ui->labelStatus->setStyleSheet("color:orange;");
        return;
    }

    ui->labelStatus->setStyleSheet("color:red;");
}

void MainWindow::onFpsUpdated(double fps)
{
    ui->labelFps->setText(QString("FPS:%1").arg(fps, 0, 'f', 1));
}

void MainWindow::onSourceDeactivationFinished(ICameraSource::DeactivateReason reason, bool confirmed)
{
    m_closePending = false; // 复位待关闭标志

    if (!confirmed)
    {
        Logger::instance().warning("停流未收到设备确认，设备端会在心跳租约超时后停止");
    }

    if (reason == ICameraSource::DeactivateReason::SwitchSource)
    {
        ICameraSource *target = m_pendingSourceTarget;
        m_pendingSourceTarget = nullptr;

        if (target)
        {
            bindSource(target);
            postToSource([](ICameraSource *s)
                         { s->refreshEndpoints(); });
            Logger::instance().info(QString("切换链路：%1").arg(m_currentSource->displayName()));
        }

        ui->comboSourceType->setEnabled(true);
        setOfflineState();
        return;
    }

    if (reason == ICameraSource::DeactivateReason::Disconnect)
    {
        setOfflineState();
        applyUiState(ICameraSource::SourceState::Idle);
        return;
    }

    if (reason == ICameraSource::DeactivateReason::StopStreaming)
    {
        applyUiState(ICameraSource::SourceState::Ready);
        return;
    }

    if (reason == ICameraSource::DeactivateReason::AppShutdown)
    {
        m_allowClose = true;
        QTimer::singleShot(0, this, [this]()
                           { close(); });
    }
}

void MainWindow::onSourceStateChanged(ICameraSource::SourceState state)
{
    applyUiState(state);

    if (state == ICameraSource::SourceState::Ready && m_autoApplyPending)
    {
        m_autoApplyPending = false;
        Logger::instance().info("[设置] 设备已就绪，自动下发上次保存的相机参数");
        requestSettings();
    }
}

void MainWindow::appendLogMessage(const QString &timestamp, const QString &levelText, const QString &message)
{
    if (!m_logView)
    {
        return;
    }

    const QString line = QString("[%1] [%2] %3").arg(timestamp, levelText, message);
    m_logView->appendPlainText(line);

    if (levelText == "WARNING" || levelText == "ERROR")
    {
        statusBar()->showMessage(message, 5000);
    }
}

void MainWindow::requestSettings()
{
    if (!m_currentSource)
    {
        return;
    }

    // 在UI线程把控件读成"值"，再整体传给工作线程
    CameraSettings wanted = m_imageSettings;
    const int index = ui->comboResolution->currentIndex();
    wanted.resolution = index == 0 ? QSize(160, 120) : index == 1 ? QSize(320, 240)
                                                                  : QSize(640, 480);
    wanted.verticalFlip = ui->checkBoxVFlip->isChecked();
    wanted.horizontalFlip = ui->checkBoxHFlip->isChecked();

    const quint64 id = ++m_settingRequestId;

    postToSource([wanted, id](ICameraSource *s)
                 { s->applySettings(wanted, id); });
}

void MainWindow::onSettingFinished(quint64 requestId, const SettingResult &result)
{
    if (requestId != m_settingRequestId)
    {
        return;
    }

    if (result.applied())
    {
        m_appliedSettings = result.actual;
        syncSettingControls(result.actual); // 以设备确认值回填
        statusBar()->showMessage("设置已生效", 2000);
    }
    else if (result.needRollBack())
    {
        syncSettingControls(m_appliedSettings); // 确定没生效，控件回到上次确认值
        statusBar()->showMessage(QString("设置失败：%1").arg(result.reason), 5000);
    }
    else
    {
        statusBar()->showMessage(QString("设置结果未知：%1").arg(result.reason), 5000);
    }

    Logger::instance().info(QString("[设置] id=%1 outcome=%2 %3").arg(requestId).arg(static_cast<int>(result.outcome)).arg(result.reason));
}

void MainWindow::onStatsUpdated(const SourceStats &s)
{
    ui->labelStats->setText(
        QString("FPS %1 | 帧 %2 | 丢 %3 | 重 %4 | CRC %5 | 队列 %6/%7 弃 %8")
            .arg(s.fps, 0, 'f', 1)
            .arg(s.framesParsed)
            .arg(s.sequenceLost)
            .arg(s.duplicates)
            .arg(s.crcErrors)
            .arg(s.queueSize)
            .arg(s.queueCapacity)
            .arg(s.queueDropped));
    static int ticks = 0;
    if (++ticks % 10 == 0) // 约 10 秒一条
    {
        Logger::instance().info(QString("[统计] FPS=%1 帧=%2 丢=%3 重=%4 CRC=%5 队列弃=%6")
                                    .arg(s.fps, 0, 'f', 1)
                                    .arg(s.framesParsed)
                                    .arg(s.sequenceLost)
                                    .arg(s.duplicates)
                                    .arg(s.crcErrors)
                                    .arg(s.queueDropped));
    }
    // 有异常就标红
    const bool bad = s.sequenceLost > 0 || s.crcErrors > 0 || s.duplicates > 0 || s.queueDropped > 0;
    ui->labelStats->setStyleSheet(bad ? "color:#c00000;" : "");
}

void MainWindow::updateResolutionLabel(const QSize &size)
{
    if (!size.isValid())
    {
        ui->labelResolution->setText("Resolution:--");
        return;
    }

    ui->labelResolution->setText(
        QString("Resolution:%1x%2").arg(size.width()).arg(size.height()));
}

void MainWindow::deactivateCurrentSource(ICameraSource::DeactivateReason reason)
{
    if (!m_currentSource)
    {
        return;
    }

    // 所有相机停用动作的唯一出口，UI不再会自己组合 stopStream/stop
    postToSource([reason](ICameraSource *s)
                 { s->deactivate(reason); });
}

// 把所有按钮可用性集中到一处
void MainWindow::applyUiState(ICameraSource::SourceState state)
{
    m_sourceState = state;
    const bool idle = (state == ICameraSource::SourceState::Idle || state == ICameraSource::SourceState::Error);
    const bool connecting = (state == ICameraSource::SourceState::Connecting);
    const bool ready = (state == ICameraSource::SourceState::Ready);
    const bool streaming = (state == ICameraSource::SourceState::Streaming);
    const bool stopping = (state == ICameraSource::SourceState::Stopping);

    // 单按钮：空闲时是“连接”，其余状态是“断开”
    ui->btnConnect->setEnabled(idle || connecting || ready || streaming || stopping);
    ui->btnConnect->setText(idle ? QStringLiteral("连接") : QStringLiteral("断开"));

    // 单按钮：就绪时“开始视频”，推流时“停止视频”
    ui->btnStream->setEnabled(ready || streaming);
    if (streaming)
        ui->btnStream->setText(QStringLiteral("停止视频"));
    else if (stopping)
        ui->btnStream->setText(QStringLiteral("停止中..."));
    else
        ui->btnStream->setText(QStringLiteral("开始视频"));

    ui->btnCapture->setEnabled(ready || streaming);
    ui->groupBoxCamSetUp->setEnabled(ready || streaming);

    if (idle)
    {
        ui->labelStatus->setText("Offline");
        ui->labelStatus->setStyleSheet("color:red;");
    }

    // 非推流状态不统计
    if (!streaming)
    {
        ui->labelStats->setText("统计：--");
        ui->labelStats->setStyleSheet("");
    }
}

void MainWindow::syncSettingControls(const CameraSettings &settings)
{
    // 回填必须屏蔽信号，否则setChecked会再触发 toggled
    const QSignalBlocker blockV(ui->checkBoxVFlip);
    const QSignalBlocker blockH(ui->checkBoxHFlip);
    const QSignalBlocker blockR(ui->comboResolution);

    ui->checkBoxVFlip->setChecked(settings.verticalFlip);
    ui->checkBoxHFlip->setChecked(settings.horizontalFlip);
    ui->comboResolution->setCurrentIndex(settings.resolution == QSize(160, 120)   ? 0
                                         : settings.resolution == QSize(320, 240) ? 1
                                                                                  : 2);
    m_imageSettings = settings; // 设备确认值同步回“当前期望值”
}

void MainWindow::showFrame(const QImage &image)
{
    m_currentImage = image;
    updateResolutionLabel(image.size());

    ui->labelImage->setPixmap(QPixmap::fromImage(image).scaled(ui->labelImage->size(), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    ui->labelStatus->setText("Online");
    ui->labelStatus->setStyleSheet("color:green;");
}

void MainWindow::loadUiSettings()
{
    QSettings settings(QCoreApplication::applicationDirPath() + "/CamVision.ini", QSettings::IniFormat);

    // 窗口位置、大小、最大化状态
    const QByteArray geometry = settings.value("window/geometry").toByteArray();
    if (!geometry.isEmpty())
    {
        restoreGeometry(geometry);
    }

    // 日志窗格停靠位置
    const QByteArray state = settings.value("window/state").toByteArray();
    if (!state.isEmpty())
    {
        restoreState(state);
    }

    // 上次选的链路
    const int index = settings.value("link/sourceType", 0).toInt();
    if (index >= 0 && index < ui->comboSourceType->count())
    {
        const QSignalBlocker blocker(ui->comboSourceType);
        ui->comboSourceType->setCurrentIndex(index);
    }

    // 上次的相机设置参数，只恢复控件，真正下发给设备要等Ready
    const int resIndex = settings.value("camera/resolutionIndex", 0).toInt();
    if (resIndex >= 0 && resIndex < ui->comboResolution->count())
    {
        const QSignalBlocker blocker(ui->comboResolution);
        ui->comboResolution->setCurrentIndex(resIndex);
    }
    {
        const QSignalBlocker blockerV(ui->checkBoxVFlip);
        const QSignalBlocker blockerH(ui->checkBoxHFlip);
        ui->checkBoxVFlip->setChecked(settings.value("camera/vflip", false).toBool());
        ui->checkBoxHFlip->setChecked(settings.value("camera/hflip", false).toBool());
        // 上次的画面参数
        m_imageSettings.brightness = settings.value("camera/brightness", 0).toInt();
        m_imageSettings.contrast = settings.value("camera/contrast", 0).toInt();
        m_imageSettings.saturation = settings.value("camera/saturation", 0).toInt();
        m_imageSettings.jpegQuality = settings.value("camera/jpegQuality", 15).toInt();
        m_imageSettings.wbMode = settings.value("camera/wbMode", 0).toInt();
        m_imageSettings.specialEffect = settings.value("camera/specialEffect", 0).toInt();
        m_imageSettings.colorbar = settings.value("camera/colorbar", false).toBool();
    }
}

void MainWindow::saveUiSettings()
{
    QSettings settings(QCoreApplication::applicationDirPath() + "/CamVision.ini", QSettings::IniFormat);
    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("window/state", saveState());
    settings.setValue("link/sourceType", ui->comboSourceType->currentIndex());
    settings.setValue("camera/resolutionIndex", ui->comboResolution->currentIndex());
    settings.setValue("camera/vflip", ui->checkBoxVFlip->isChecked());
    settings.setValue("camera/hflip", ui->checkBoxHFlip->isChecked());
    settings.setValue("camera/brightness", m_imageSettings.brightness);
    settings.setValue("camera/contrast", m_imageSettings.contrast);
    settings.setValue("camera/saturation", m_imageSettings.saturation);
    settings.setValue("camera/jpegQuality", m_imageSettings.jpegQuality);
    settings.setValue("camera/wbMode", m_imageSettings.wbMode);
    settings.setValue("camera/specialEffect", m_imageSettings.specialEffect);
    settings.setValue("camera/colorbar", m_imageSettings.colorbar);
    settings.sync(); // 立刻落盘，避免程序被强杀时丢
}

void MainWindow::postToSource(const std::function<void(ICameraSource *)> &fn)
{
    ICameraSource *source = m_currentSource;
    if (!source)
    {
        return;
    }

    QMetaObject::invokeMethod(source, [source, fn]()
                              { fn(source); }, Qt::QueuedConnection);
}

void MainWindow::on_showLogs_clicked()
{
    setupLogDock();
}

void MainWindow::pullLatestFrame()
{
    QImage frame;
    QImage latest;
    bool got = false;

    // timeoout = 0 非阻塞，取完当前所有帧，只显最后一帧，中间的自然丢弃
    while (m_frameQueue.take(frame, 0))
    {
        latest = frame;
        got = true;
    }

    if (got)
    {
        showFrame(latest);
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_allowClose)
    {
        Logger::instance().info("[配置] closeEvent: 进入保存分支");
        saveUiSettings();
        event->accept();
        return;
    }

    event->ignore();

    if (m_closePending)
    {
        return;
    }

    m_closePending = true;

    QTimer::singleShot(3000, this, [this]()
                       {
        if(!m_allowClose)
        {
            Logger::instance().warning("停用超时，强制关闭窗口");
            m_allowClose = true;
            close();
        } });

    if (!m_currentSource)
    {
        m_allowClose = true;
        QTimer::singleShot(0, this, [this]()
                           { close(); });
        return;
    }
    deactivateCurrentSource(ICameraSource::DeactivateReason::AppShutdown);
}

void MainWindow::on_btnImageSettings_clicked()
{
    if(!m_currentSource)
    {
        return;
    }

    ImageSettingsDialog dialog(this);
    dialog.setValues(m_imageSettings);
    dialog.setCapabilities(m_currentSource->supportedSettings());

    connect(&dialog, &ImageSettingsDialog::applyRequested, this, [this](const CameraSettings &values)
            {
                m_imageSettings = values;
                requestSettings(); //整组下发
            });

    dialog.exec();
}
