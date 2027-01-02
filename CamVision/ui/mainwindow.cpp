#include "mainwindow.h"
#include "ui_mainwindow.h"
#include "logger.h"
#include "icamerasource.h"
#include "serialcamerasource.h"
#include "httpcamerasource.h"
#include "peopledialog.h"
#include "ledcalibrationdialog.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QMessageBox>
#include <QCloseEvent>
#include <QTimer>
#include <QThread>
#include <QSettings>
#include <QCoreApplication>
#include <QSignalBlocker>
#include <QDesktopServices>
#include <QUrl>
#include <QStyle>
#include <QLabel>
#include <QTextCursor>
#include <QTextCharFormat>
#include <QTextStream>
#include <QScrollBar>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), ui(new Ui::MainWindow)
{
    ui->setupUi(this);
    setWindowTitle("CamVision · 智能视觉检测客户端");

    ui->btnCapture->setEnabled(false);
    ui->btnStream->setEnabled(false);
    ui->labelFpsBadge->setText("FPS 0.0");
    ui->labelResolution->setText("分辨率 --");

    // 串口源工作线程
    m_serialThread = new QThread(this);
    m_serialSource = new SerialCameraSource();
    m_serialSource->moveToThread(m_serialThread);
    connect(m_serialThread, &QThread::started, m_serialSource, &SerialCameraSource::initInThread);
    connect(m_serialThread, &QThread::finished, m_serialSource, &QObject::deleteLater);
    m_serialThread->start();

    // HTTP 源工作线程
    m_httpThread = new QThread(this);
    m_httpSource = new HttpCameraSource();
    m_httpSource->moveToThread(m_httpThread);
    connect(m_httpThread, &QThread::started, m_httpSource, &HttpCameraSource::initInThread);
    connect(m_httpThread, &QThread::finished, m_httpSource, &QObject::deleteLater);
    m_httpThread->start();

    // 相机源切换 / 分辨率
    connect(ui->comboSourceType, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::onSourceTypeChanged);

    // 分辨率仍是选中即下发；翻转/画面参数改由“应用相机参数”统一提交
    connect(ui->comboResolution, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, &MainWindow::requestSettings);

    // 开始/停止视频 单按钮
    connect(ui->btnStream, &QPushButton::clicked, this, &MainWindow::handleStreamClicked);

    // 四模式页签
    connect(ui->btnModePreview, &QPushButton::clicked, this, [this]() { switchMode(0); });
    connect(ui->btnModeFace,    &QPushButton::clicked, this, [this]() { switchMode(1); });
    connect(ui->btnModeGesture, &QPushButton::clicked, this, [this]() { switchMode(2); });
    connect(ui->btnModeLed,     &QPushButton::clicked, this, [this]() { switchMode(3); });

    // 数值标签实时跟随滑块
    connect(ui->sliderBrightness, &QSlider::valueChanged, this,
            [this](int v) { ui->labelBrightnessValue->setText(QString::number(v)); });
    connect(ui->sliderContrast, &QSlider::valueChanged, this,
            [this](int v) { ui->labelContrastValue->setText(QString::number(v)); });
    connect(ui->sliderSaturation, &QSlider::valueChanged, this,
            [this](int v) { ui->labelSaturationValue->setText(QString::number(v)); });
    connect(ui->sliderQuality, &QSlider::valueChanged, this,
            [this](int v) { ui->labelQualityValue->setText(QString::number(v)); });
    connect(ui->sliderGestureThreshold, &QSlider::valueChanged, this,
            [this](int v) { ui->labelGestureThresholdValue->setText(QString::number(v / 100.0, 'f', 2)); });

    // 预览页操作
    connect(ui->btnApplyCamera, &QPushButton::clicked, this, &MainWindow::applyCameraClicked);
    connect(ui->btnSaveOriginal, &QPushButton::clicked, this, &MainWindow::on_btnCapture_clicked);
    connect(ui->btnOpenImageDir, &QPushButton::clicked, this, &MainWindow::openImageDir);
    connect(ui->btnToggleAdvanced, &QPushButton::toggled, this, &MainWindow::toggleAdvanced);

    // 实时事件面板
    connect(ui->btnToggleEvents, &QPushButton::clicked, this, &MainWindow::toggleEventPanel);
    connect(ui->btnTitleLog,     &QPushButton::clicked, this, &MainWindow::toggleEventPanel);
    connect(ui->btnExportLog,    &QPushButton::clicked, this, &MainWindow::exportLogs);
    connect(ui->comboLogLevel, QOverload<int>::of(&QComboBox::currentIndexChanged),
            this, [this](int) { rebuildLogView(); });

    // 空壳模态框（人员管理 / LED 标定）
    connect(ui->btnManagePeople, &QPushButton::clicked, this, &MainWindow::openPeopleDialog);
    connect(ui->btnCalibrateLed, &QPushButton::clicked, this, &MainWindow::openLedCalibrationDialog);

    // UI 取帧定时器：只显示最新帧
    m_frameTimer = new QTimer(this);
    m_frameTimer->setInterval(16);
    connect(m_frameTimer, &QTimer::timeout, this, &MainWindow::pullLatestFrame);
    m_frameTimer->start();

    // 日志 -> 实时事件面板
    Logger *logger = &Logger::instance();
    connect(logger, &Logger::messageLogged, this, &MainWindow::appendLogMessage);

    loadUiSettings();

    onSourceTypeChanged(ui->comboSourceType->currentIndex());
    postToSource([](ICameraSource *s) { s->refreshEndpoints(); });
    setOfflineState();
    switchMode(m_mode);
    applyPreviewCapabilities(false);
    applyUiState(ICameraSource::SourceState::Idle);

    Logger::instance().info("客户端启动");
}

MainWindow::~MainWindow()
{
    if (m_frameTimer)
        m_frameTimer->stop();

    if (m_serialThread)
    {
        m_serialThread->quit();
        m_serialThread->wait(); // 线程等待避免对象在线程销毁后仍收到事件
    }

    if (m_httpThread)
    {
        m_httpThread->quit();
        m_httpThread->wait();
    }

    Logger::instance().info("客户端关闭");
    delete ui;
}

bool MainWindow::isConnectedState() const
{
    return m_lastState != ICameraSource::SourceState::Idle &&
           m_lastState != ICameraSource::SourceState::Error;
}

// 单按钮：离线 -> 连接；连接中/就绪/推流中/停止中 -> 断开
void MainWindow::on_btnConnect_clicked()
{
    if (!m_currentSource)
        return;

    if (isConnectedState())
    {
        Logger::instance().info("用户点击断开");

        m_currentImage = QImage();
        ui->videoWidget->clearFrame();
        ui->labelFpsBadge->setText("FPS 0.0");
        ui->labelResolution->setText("分辨率 --");
        ui->labelResolutionBadge->setText("—");

        deactivateCurrentSource(ICameraSource::DeactivateReason::Disconnect);
        return;
    }

    Logger::instance().info("用户点击连接");

    m_autoApplyPending = (m_currentSource != nullptr);
    setLabelState(ui->labelStatus, "warn", "● Connecting...");

    const QString endPoint = ui->editIp->currentText();
    postToSource([endPoint](ICameraSource *s) { s->setEndpoint(endPoint); });
    postToSource([](ICameraSource *s) { s->captureFrame(); });
}

// 单按钮：就绪 -> 开始视频；推流中 -> 停止视频
void MainWindow::handleStreamClicked()
{
    if (!m_currentSource)
        return;

    if (m_lastState == ICameraSource::SourceState::Streaming)
    {
        Logger::instance().info("用户点击停止视频");
        setLabelState(ui->labelStatus, "warn", "● Stopping...");
        deactivateCurrentSource(ICameraSource::DeactivateReason::StopStreaming);
        return;
    }

    if (m_lastState != ICameraSource::SourceState::Ready)
        return;

    Logger::instance().info("用户点击开始视频");
    const QString endPoint = ui->editIp->currentText();
    postToSource([endPoint](ICameraSource *s) { s->setEndpoint(endPoint); });
    postToSource([](ICameraSource *s) { s->startStream(); });
}

void MainWindow::onFrameReady(const QImage &image)
{
    showFrame(image);
}

void MainWindow::onConnectionFailed(const QString &reason)
{
    Logger::instance().error(QString("连接失败: %1").arg(reason));
    setOfflineState();
    showHintMessage(QString("连接失败：%1").arg(reason), 5000);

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
    setLabelState(ui->labelStatus, "error", "● 离线");
    ui->labelFpsBadge->setText("FPS 0.0");
    ui->labelOnline->setText("● 设备离线");
}

// 保存图片
void MainWindow::on_btnCapture_clicked()
{
    QDir dir;

    if (!dir.exists("./Image"))
        dir.mkdir("./Image");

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
    postToSource([](ICameraSource *s) { s->refreshEndpoints(); });
}

void MainWindow::bindSource(ICameraSource *source)
{
    if (m_currentSource == source)
        return;

    if (m_currentSource)
        disconnect(m_currentSource, nullptr, this, nullptr);

    m_currentSource = source;

    // 切源：丢掉上一条链路留在队列里的残帧
    QImage drop;
    while (m_frameQueue.take(drop, 0)) { }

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
    applyPreviewCapabilities(false);
    applyUiState(ICameraSource::SourceState::Idle);

    BoundedQueue<QImage> *queue = &m_frameQueue;
    postToSource([queue](ICameraSource *source) { source->setFrameQueue(queue); });
}

void MainWindow::updateEndpointLabel()
{
    if (!m_currentSource)
        return;

    const bool serial = (m_currentSource->sourceType() == ICameraSource::SourceType::Serial);
    ui->labelIp->setText(serial ? QStringLiteral("串口号") : QStringLiteral("设备地址"));
    ui->btnRefreshPorts->setVisible(serial);
    ui->labelSourceBadge->setText(serial ? QStringLiteral("USB SERIAL") : QStringLiteral("HTTP MJPEG"));

    ui->editIp->blockSignals(true);
    ui->editIp->clear();
    const QString current = m_currentSource->endpoint(); // 跨线程读 m_portName / m_endpoint
    if (!current.isEmpty())
    {
        ui->editIp->addItem(current);
        ui->editIp->setCurrentText(current);
    }
    ui->editIp->blockSignals(false);

    ui->labelFooterSource->setText(
        QString("%1 · %2").arg(serial ? "SERIAL" : "HTTP", current.isEmpty() ? "—" : current));
}

void MainWindow::onSourceTypeChanged(int index)
{
    ICameraSource *target = (index == 1) ? static_cast<ICameraSource *>(m_httpSource)
                                         : static_cast<ICameraSource *>(m_serialSource);
    if (m_currentSource == target)
        return;

    if (m_currentSource)
    {
        m_pendingSourceTarget = target;
        ui->comboSourceType->setEnabled(false);
        deactivateCurrentSource(ICameraSource::DeactivateReason::SwitchSource);
        return;
    }

    bindSource(target);
    postToSource([](ICameraSource *s) { s->refreshEndpoints(); });
    Logger::instance().info(QString("切换链路：%1").arg(m_currentSource->displayName()));
}

void MainWindow::onEndpointsChanged(const QStringList &ports)
{
    if (!m_currentSource)
        return;

    QString currentText = ui->editIp->currentText().trimmed();

    ui->editIp->blockSignals(true);
    ui->editIp->clear();

    for (const QString &port : ports)
        ui->editIp->addItem(port);

    if (!currentText.isEmpty() && ui->editIp->findText(currentText) < 0)
        ui->editIp->addItem(currentText);

    if (!currentText.isEmpty())
        ui->editIp->setCurrentText(currentText);
    else if (!ports.isEmpty())
        ui->editIp->setCurrentIndex(0);

    ui->editIp->blockSignals(false);
}

void MainWindow::onStatusChanged(const QString &text)
{
    QString state = "error";
    if (text == "Online" || text == "Streaming")
        state = "ok";
    else if (text.contains("等待") || text.contains("Connecting") ||
             text.contains("重连") || text.contains("抓取") || text.contains("启动"))
        state = "warn";

    setLabelState(ui->labelStatus, state, QString("● %1").arg(text));
    showHintMessage(text, 3000);
    ui->labelOnline->setText(state == "ok" ? "● 设备在线" : "● 设备离线");
}

void MainWindow::onFpsUpdated(double fps)
{
    ui->labelFpsBadge->setText(QString("FPS %1").arg(fps, 0, 'f', 1));
}

void MainWindow::onSourceDeactivationFinished(ICameraSource::DeactivateReason reason, bool confirmed)
{
    m_closePending = false;

    if (!confirmed)
        Logger::instance().warning("停流未收到设备确认，设备端会在心跳租约超时后停止");

    if (reason == ICameraSource::DeactivateReason::SwitchSource)
    {
        ICameraSource *target = m_pendingSourceTarget;
        m_pendingSourceTarget = nullptr;

        if (target)
        {
            bindSource(target);
            postToSource([](ICameraSource *s) { s->refreshEndpoints(); });
            Logger::instance().info(QString("切换链路：%1").arg(m_currentSource->displayName()));
        }

        ui->comboSourceType->setEnabled(true);
        setOfflineState();
        return;
    }

    if (reason == ICameraSource::DeactivateReason::Disconnect)
    {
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
        QTimer::singleShot(0, this, [this]() { close(); });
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
    LogEntry entry{timestamp, levelText, message};
    m_logEntries.append(entry);
    if (m_logEntries.size() > 1000)
        m_logEntries.removeFirst();

    const int filter = ui->comboLogLevel->currentIndex(); // 0 全部 1 INFO 2 WARNING 3 ERROR
    const bool match = (filter == 0) ||
                       (filter == 1 && levelText == "INFO") ||
                       (filter == 2 && levelText == "WARNING") ||
                       (filter == 3 && levelText == "ERROR");
    if (match)
        appendLogLine(entry);

    if (levelText == "WARNING" || levelText == "ERROR")
        showHintMessage(message, 5000);
}

void MainWindow::requestSettings()
{
    if (!m_currentSource)
        return;

    // 在 UI 线程把控件读成“值”，再整体传给工作线程
    CameraSettings wanted = m_imageSettings;

    const int index = ui->comboResolution->currentIndex();
    wanted.resolution = index == 0 ? QSize(160, 120)
                        : index == 1 ? QSize(320, 240)
                                     : QSize(640, 480);
    wanted.verticalFlip   = ui->checkBoxVFlip->isChecked();
    wanted.horizontalFlip = ui->checkBoxHFlip->isChecked();

    wanted.brightness    = ui->sliderBrightness->value();
    wanted.contrast      = ui->sliderContrast->value();
    wanted.saturation    = ui->sliderSaturation->value();
    wanted.jpegQuality   = ui->sliderQuality->value();
    wanted.wbMode        = ui->comboWbMode->currentIndex();
    wanted.specialEffect = ui->comboSpecialEffect->currentIndex();
    wanted.colorbar      = ui->checkColorbar->isChecked();

    m_imageSettings = wanted; // 当前期望值，确定失败时回滚到 m_appliedSettings

    const quint64 id = ++m_settingRequestId;
    postToSource([wanted, id](ICameraSource *s) { s->applySettings(wanted, id); });
}

void MainWindow::onSettingFinished(quint64 requestId, const SettingResult &result)
{
    if (requestId != m_settingRequestId)
        return;

    if (result.applied())
    {
        m_appliedSettings = result.actual;
        syncSettingControls(result.actual); // 以设备确认值回填
        showHintMessage("设置已生效", 2000);
    }
    else if (result.needRollBack())
    {
        syncSettingControls(m_appliedSettings); // 确定没生效，控件回到上次确认值
        showHintMessage(QString("设置失败：%1").arg(result.reason), 5000);
    }
    else
    {
        showHintMessage(QString("设置结果未知：%1").arg(result.reason), 5000);
    }

    Logger::instance().info(QString("[设置] id=%1 outcome=%2 %3")
                                .arg(requestId)
                                .arg(static_cast<int>(result.outcome))
                                .arg(result.reason));
}

void MainWindow::onStatsUpdated(const SourceStats &s)
{
    ui->labelStats->setText(
        QString("队列 %1/%2 · 弃帧 %3 · 丢 %4 · CRC %5")
            .arg(s.queueSize)
            .arg(s.queueCapacity)
            .arg(s.queueDropped)
            .arg(s.sequenceLost)
            .arg(s.crcErrors));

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

    // 有异常就标红（QSS 通过动态属性控制颜色）
    const bool bad = s.sequenceLost > 0 || s.crcErrors > 0 ||
                     s.duplicates > 0 || s.queueDropped > 0;
    ui->labelStats->setProperty("alert", bad);
    repolish(ui->labelStats);
}

void MainWindow::updateResolutionLabel(const QSize &size)
{
    if (!size.isValid())
    {
        ui->labelResolution->setText("分辨率 --");
        ui->labelResolutionBadge->setText("—");
        return;
    }

    ui->labelResolution->setText(QString("分辨率 %1×%2").arg(size.width()).arg(size.height()));
    ui->labelResolutionBadge->setText(QString("%1 × %2").arg(size.width()).arg(size.height()));
}

void MainWindow::deactivateCurrentSource(ICameraSource::DeactivateReason reason)
{
    if (!m_currentSource)
        return;

    // 所有相机停用动作的唯一出口，UI 不再自己组合 stopStream/stop
    postToSource([reason](ICameraSource *s) { s->deactivate(reason); });
}

// 把所有按钮可用性集中到一处
void MainWindow::applyUiState(ICameraSource::SourceState state)
{
    m_lastState = state;

    const bool idle       = (state == ICameraSource::SourceState::Idle ||
                             state == ICameraSource::SourceState::Error);
    const bool connecting = (state == ICameraSource::SourceState::Connecting);
    const bool ready      = (state == ICameraSource::SourceState::Ready);
    const bool streaming  = (state == ICameraSource::SourceState::Streaming);
    const bool stopping   = (state == ICameraSource::SourceState::Stopping);
    const bool active     = connecting || ready || streaming || stopping;

    // 单按钮：连接 / 断开
    ui->btnConnect->setText(active ? "断开" : "连接");
    ui->btnConnect->setEnabled(!stopping);

    // 单按钮：开始视频 / 停止视频
    ui->btnStream->setEnabled(ready || streaming);
    ui->btnStream->setText(streaming ? "停止视频" : "开始视频");
    ui->btnStream->setProperty("variant", streaming ? "primary" : "default");
    repolish(ui->btnStream);

    ui->btnCapture->setEnabled(ready || streaming);
    applyPreviewCapabilities(ready || streaming);

    ui->labelOnline->setText((ready || streaming) ? "● 设备在线" : "● 设备离线");

    if (idle)
        setOfflineState();

    // 非推流状态不统计
    if (!streaming)
    {
        ui->labelStats->setText("统计：--");
        ui->labelStats->setProperty("alert", false);
        repolish(ui->labelStats);
    }
}

void MainWindow::applyPreviewCapabilities(bool online)
{
    const quint32 caps = m_currentSource ? m_currentSource->supportedSettings() : 0;

    ui->sliderBrightness->setEnabled(online && (caps & ICameraSource::CanSetBrightness));
    ui->sliderContrast->setEnabled(online && (caps & ICameraSource::CanSetContrast));
    ui->sliderSaturation->setEnabled(online && (caps & ICameraSource::CanSetSaturation));
    ui->sliderQuality->setEnabled(online && (caps & ICameraSource::CanSetJpegQuality));
    ui->comboWbMode->setEnabled(online && (caps & ICameraSource::CanSetWbMode));
    ui->comboSpecialEffect->setEnabled(online && (caps & ICameraSource::CanSetSpecialEffect));
    ui->checkColorbar->setEnabled(online && (caps & ICameraSource::CanSetColorbar));
    ui->checkBoxHFlip->setEnabled(online && (caps & ICameraSource::CanSetHorizontalFlip));
    ui->checkBoxVFlip->setEnabled(online && (caps & ICameraSource::CanSetVerticalFlip));
    ui->comboResolution->setEnabled(online && (caps & ICameraSource::CanSetResolution));
    ui->btnApplyCamera->setEnabled(online);
}

void MainWindow::syncSettingControls(const CameraSettings &settings)
{
    // 回填必须屏蔽信号，否则 setChecked/setValue 会再次触发请求
    const QSignalBlocker bV(ui->checkBoxVFlip);
    const QSignalBlocker bH(ui->checkBoxHFlip);
    const QSignalBlocker bR(ui->comboResolution);
    const QSignalBlocker bB(ui->sliderBrightness);
    const QSignalBlocker bC(ui->sliderContrast);
    const QSignalBlocker bS(ui->sliderSaturation);
    const QSignalBlocker bQ(ui->sliderQuality);
    const QSignalBlocker bW(ui->comboWbMode);
    const QSignalBlocker bE(ui->comboSpecialEffect);
    const QSignalBlocker bCol(ui->checkColorbar);

    ui->checkBoxVFlip->setChecked(settings.verticalFlip);
    ui->checkBoxHFlip->setChecked(settings.horizontalFlip);
    ui->comboResolution->setCurrentIndex(settings.resolution == QSize(160, 120)   ? 0
                                         : settings.resolution == QSize(320, 240) ? 1
                                                                                  : 2);

    ui->sliderBrightness->setValue(qBound(-2, settings.brightness, 2));
    ui->sliderContrast->setValue(qBound(-2, settings.contrast, 2));
    ui->sliderSaturation->setValue(qBound(-2, settings.saturation, 2));
    ui->sliderQuality->setValue(qBound(0, settings.jpegQuality, 63));

    ui->comboWbMode->setCurrentIndex(qBound(0, settings.wbMode, ui->comboWbMode->count() - 1));
    ui->comboSpecialEffect->setCurrentIndex(qBound(0, settings.specialEffect,
                                                   ui->comboSpecialEffect->count() - 1));
    ui->checkColorbar->setChecked(settings.colorbar);

    // 信号被屏蔽，数值标签手动刷新
    ui->labelBrightnessValue->setText(QString::number(ui->sliderBrightness->value()));
    ui->labelContrastValue->setText(QString::number(ui->sliderContrast->value()));
    ui->labelSaturationValue->setText(QString::number(ui->sliderSaturation->value()));
    ui->labelQualityValue->setText(QString::number(ui->sliderQuality->value()));

    m_imageSettings = settings; // 设备确认值同步回“当前期望值”
}

void MainWindow::showFrame(const QImage &image)
{
    m_currentImage = image;
    ui->videoWidget->setFrame(image); // 不再每帧生成 QPixmap::scaled
    updateResolutionLabel(image.size());
    setLabelState(ui->labelStatus, "ok", "● Online");
    updateModeAvailability();
}

void MainWindow::loadUiSettings()
{
    QSettings settings(QCoreApplication::applicationDirPath() + "/CamVision.ini", QSettings::IniFormat);

    const QByteArray geometry = settings.value("window/geometry").toByteArray();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);

    // 上次选的链路
    {
        const QSignalBlocker blocker(ui->comboSourceType);
        const int index = settings.value("link/sourceType", 0).toInt();
        if (index >= 0 && index < ui->comboSourceType->count())
            ui->comboSourceType->setCurrentIndex(index);
    }

    // 上次的相机设置参数，只恢复控件，真正下发给设备要等 Ready
    {
        const QSignalBlocker bRes(ui->comboResolution);
        const QSignalBlocker bV(ui->checkBoxVFlip);
        const QSignalBlocker bH(ui->checkBoxHFlip);
        const QSignalBlocker bB(ui->sliderBrightness);
        const QSignalBlocker bC(ui->sliderContrast);
        const QSignalBlocker bS(ui->sliderSaturation);
        const QSignalBlocker bQ(ui->sliderQuality);
        const QSignalBlocker bW(ui->comboWbMode);
        const QSignalBlocker bE(ui->comboSpecialEffect);
        const QSignalBlocker bCol(ui->checkColorbar);

        const int resIndex = qBound(0, settings.value("camera/resolutionIndex", 0).toInt(),
                                    ui->comboResolution->count() - 1);
        ui->comboResolution->setCurrentIndex(resIndex);
        ui->checkBoxVFlip->setChecked(settings.value("camera/vflip", false).toBool());
        ui->checkBoxHFlip->setChecked(settings.value("camera/hflip", false).toBool());

        ui->sliderBrightness->setValue(qBound(-2, settings.value("camera/brightness", 0).toInt(), 2));
        ui->sliderContrast->setValue(qBound(-2, settings.value("camera/contrast", 0).toInt(), 2));
        ui->sliderSaturation->setValue(qBound(-2, settings.value("camera/saturation", 0).toInt(), 2));
        ui->sliderQuality->setValue(qBound(0, settings.value("camera/jpegQuality", 15).toInt(), 63));
        ui->comboWbMode->setCurrentIndex(qBound(0, settings.value("camera/wbMode", 0).toInt(),
                                                ui->comboWbMode->count() - 1));
        ui->comboSpecialEffect->setCurrentIndex(qBound(0, settings.value("camera/specialEffect", 0).toInt(),
                                                       ui->comboSpecialEffect->count() - 1));
        ui->checkColorbar->setChecked(settings.value("camera/colorbar", false).toBool());

        ui->labelBrightnessValue->setText(QString::number(ui->sliderBrightness->value()));
        ui->labelContrastValue->setText(QString::number(ui->sliderContrast->value()));
        ui->labelSaturationValue->setText(QString::number(ui->sliderSaturation->value()));
        ui->labelQualityValue->setText(QString::number(ui->sliderQuality->value()));

        m_imageSettings = CameraSettings{};
        m_imageSettings.resolution = resIndex == 0 ? QSize(160, 120)
                                   : resIndex == 1 ? QSize(320, 240) : QSize(640, 480);
        m_imageSettings.verticalFlip = ui->checkBoxVFlip->isChecked();
        m_imageSettings.horizontalFlip = ui->checkBoxHFlip->isChecked();
        m_imageSettings.brightness = ui->sliderBrightness->value();
        m_imageSettings.contrast = ui->sliderContrast->value();
        m_imageSettings.saturation = ui->sliderSaturation->value();
        m_imageSettings.jpegQuality = ui->sliderQuality->value();
        m_imageSettings.wbMode = ui->comboWbMode->currentIndex();
        m_imageSettings.specialEffect = ui->comboSpecialEffect->currentIndex();
        m_imageSettings.colorbar = ui->checkColorbar->isChecked();
    }

    m_mode = qBound(0, settings.value("ui/mode", 0).toInt(), 3);
    switchMode(m_mode);

    ui->btnToggleAdvanced->setChecked(settings.value("ui/advancedExpanded", false).toBool());
    toggleAdvanced(ui->btnToggleAdvanced->isChecked());

    if (settings.value("ui/eventsCollapsed", false).toBool())
    {
        ui->logView->setVisible(false);
        ui->eventPanel->setMaximumHeight(36);
        ui->btnToggleEvents->setText("展开");
    }

    const int level = qBound(0, settings.value("ui/eventLevel", 0).toInt(),
                             ui->comboLogLevel->count() - 1);
    ui->comboLogLevel->setCurrentIndex(level);
}

void MainWindow::saveUiSettings()
{
    QSettings settings(QCoreApplication::applicationDirPath() + "/CamVision.ini", QSettings::IniFormat);

    settings.setValue("window/geometry", saveGeometry());
    settings.setValue("link/sourceType", ui->comboSourceType->currentIndex());
    settings.setValue("camera/resolutionIndex", ui->comboResolution->currentIndex());
    settings.setValue("camera/vflip", ui->checkBoxVFlip->isChecked());
    settings.setValue("camera/hflip", ui->checkBoxHFlip->isChecked());
    settings.setValue("camera/brightness", ui->sliderBrightness->value());
    settings.setValue("camera/contrast", ui->sliderContrast->value());
    settings.setValue("camera/saturation", ui->sliderSaturation->value());
    settings.setValue("camera/jpegQuality", ui->sliderQuality->value());
    settings.setValue("camera/wbMode", ui->comboWbMode->currentIndex());
    settings.setValue("camera/specialEffect", ui->comboSpecialEffect->currentIndex());
    settings.setValue("camera/colorbar", ui->checkColorbar->isChecked());

    settings.setValue("ui/mode", m_mode);
    settings.setValue("ui/eventsCollapsed", !ui->logView->isVisible());
    settings.setValue("ui/eventLevel", ui->comboLogLevel->currentIndex());
    settings.setValue("ui/advancedExpanded", ui->btnToggleAdvanced->isChecked());

    settings.sync(); // 立刻落盘，避免程序被强杀时丢
}

void MainWindow::postToSource(const std::function<void(ICameraSource *)> &fn)
{
    ICameraSource *source = m_currentSource;
    if (!source)
        return;

    QMetaObject::invokeMethod(source, [source, fn]() { fn(source); }, Qt::QueuedConnection);
}

void MainWindow::pullLatestFrame()
{
    QImage frame;
    QImage latest;
    bool got = false;

    // timeout = 0 非阻塞，取完当前所有帧，只显最后一帧，中间的自然丢弃
    while (m_frameQueue.take(frame, 0))
    {
        latest = frame;
        got = true;
    }

    if (got)
        showFrame(latest);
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
        return;

    m_closePending = true;

    QTimer::singleShot(3000, this, [this]()
                       {
        if (!m_allowClose)
        {
            Logger::instance().warning("停用超时，强制关闭窗口");
            m_allowClose = true;
            close();
        } });

    if (!m_currentSource)
    {
        m_allowClose = true;
        QTimer::singleShot(0, this, [this]() { close(); });
        return;
    }
    deactivateCurrentSource(ICameraSource::DeactivateReason::AppShutdown);
}

// ======================= 新界面交互 =======================

void MainWindow::switchMode(int index)
{
    index = qBound(0, index, 3);
    m_mode = index;

    ui->controlStack->setCurrentIndex(index);
    ui->btnModePreview->setChecked(index == 0);
    ui->btnModeFace->setChecked(index == 1);
    ui->btnModeGesture->setChecked(index == 2);
    ui->btnModeLed->setChecked(index == 3);

    switch (index)
    {
    case 0:
        ui->labelStageTitle->setText("实时视频预览");
        ui->labelStageHint->setText("预览队列 3 帧 · 始终显示最新图像");
        ui->labelModelStatus->setText("模型：未启用");
        break;
    case 1:
        ui->labelStageTitle->setText("人脸识别与标定");
        ui->labelStageHint->setText("连续 5 帧确认身份 · 10 秒内不重复播报");
        ui->labelModelStatus->setText("模型：未接入");
        break;
    case 2:
        ui->labelStageTitle->setText("手势检测与识别");
        ui->labelStageHint->setText("21 点手部骨架 · 连续 8 帧确认手势");
        ui->labelModelStatus->setText("模型：未接入");
        break;
    case 3:
        ui->labelStageTitle->setText("LED 光点检测");
        ui->labelStageHint->setText("固定位置模板 · 光点数量与坐标双重校验");
        ui->labelModelStatus->setText("算法：未接入");
        break;
    }

    updateModeAvailability();
}

void MainWindow::updateModeAvailability()
{
    if (m_mode != 1 && m_mode != 2)
    {
        ui->stageBlocked->setVisible(false);
        return;
    }

    const bool streaming = (m_lastState == ICameraSource::SourceState::Streaming);
    const bool http = m_currentSource &&
                      m_currentSource->sourceType() == ICameraSource::SourceType::Http;
    const QSize actual = m_currentImage.size();
    const bool vga = (actual == QSize(640, 480));

    // 算法未接入阶段固定不可用；W10 接入后改成真实引擎状态
    const bool engineReady = false;

    QString reason;
    if (!engineReady)
        reason = "算法尚未接入：将在 W10 完成后开放。";
    else if (!streaming)
        reason = "视频流已停止，请先启动 HTTP 视频流。";
    else if (!http)
        reason = "当前为 USB 串口链路。实时视觉识别需要 WiFi HTTP 视频流。";
    else if (actual.isValid() && !vga)
        reason = QString("当前为 %1×%2。请将实际图像分辨率调整为 VGA 640×480。")
                     .arg(actual.width()).arg(actual.height());

    const bool ok = streaming && http && vga && engineReady;

    ui->stageBlocked->setVisible(!ok);
    ui->labelBlockedTitle->setText(m_mode == 1 ? "实时人脸模式暂不可用" : "实时手势模式暂不可用");
    ui->labelBlockedText->setText(reason);

    ui->faceWarning->setVisible(!ok);
    ui->faceWarning->setText(reason);
    ui->gestureWarning->setVisible(!ok);
    ui->gestureWarning->setText(reason);
}

void MainWindow::toggleEventPanel()
{
    const bool collapsed = ui->logView->isVisible();
    ui->logView->setVisible(!collapsed);
    ui->eventPanel->setMaximumHeight(collapsed ? 36 : 140);
    ui->btnToggleEvents->setText(collapsed ? "展开" : "收起");
}

void MainWindow::toggleAdvanced(bool checked)
{
    ui->widgetAdvanced->setVisible(checked);
    ui->btnToggleAdvanced->setText(checked ? "高级参数 ▾" : "高级参数 ▸");
}

void MainWindow::applyCameraClicked()
{
    requestSettings();
}

void MainWindow::openImageDir()
{
    QDir dir("./Image");
    if (!dir.exists())
        dir.mkpath(".");

    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(dir.absolutePath()).absoluteFilePath()));
}

void MainWindow::openPeopleDialog()
{
    PeopleDialog dlg(this);
    dlg.exec();
}

void MainWindow::openLedCalibrationDialog()
{
    LedCalibrationDialog dlg(this);
    dlg.exec();
}

void MainWindow::exportLogs()
{
    const QString path = QFileDialog::getSaveFileName(
        this, "导出日志",
        QString("CamVision_log_%1.txt").arg(QDateTime::currentDateTime().toString("yyyyMMdd_hhmmss")),
        "文本文件 (*.txt)");
    if (path.isEmpty())
        return;

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    {
        Logger::instance().warning(QString("日志导出失败: %1").arg(path));
        return;
    }

    QTextStream out(&file);
    out.setCodec("UTF-8");
    for (const LogEntry &e : m_logEntries)
        out << QString("[%1] [%2] %3\n").arg(e.time, e.level, e.message);

    Logger::instance().info(QString("日志已导出: %1").arg(path));
}

void MainWindow::rebuildLogView()
{
    ui->logView->clear();

    const int filter = ui->comboLogLevel->currentIndex();
    for (const LogEntry &e : m_logEntries)
    {
        const bool match = (filter == 0) ||
                           (filter == 1 && e.level == "INFO") ||
                           (filter == 2 && e.level == "WARNING") ||
                           (filter == 3 && e.level == "ERROR");
        if (match)
            appendLogLine(e);
    }
}

// ======================= 日志与样式辅助 =======================

void MainWindow::repolish(QWidget *w)
{
    if (!w)
        return;
    w->style()->unpolish(w);
    w->style()->polish(w);
    w->update();
}

void MainWindow::setLabelState(QLabel *label, const QString &state, const QString &text)
{
    if (!label)
        return;
    label->setText(text);
    label->setProperty("state", state);
    repolish(label);
}

void MainWindow::appendLogLine(const LogEntry &entry)
{
    QColor color("#526078");
    if (entry.level == "INFO")
        color = QColor("#2563eb");
    else if (entry.level == "WARNING")
        color = QColor("#d88a16");
    else if (entry.level == "ERROR")
        color = QColor("#d84c4c");

    QTextCharFormat fmt;
    fmt.setForeground(color);

    QTextCursor cursor(ui->logView->document());
    cursor.movePosition(QTextCursor::End);
    if (!ui->logView->document()->isEmpty())
        cursor.insertBlock();
    cursor.insertText(QString("[%1] [%2] %3").arg(entry.time, entry.level, entry.message), fmt);

    QScrollBar *sb = ui->logView->verticalScrollBar();
    sb->setValue(sb->maximum());
}

void MainWindow::showHintMessage(const QString &message, int ms)
{
    ui->labelStageHint->setText(message);
    // 到时恢复为当前模式默认提示
    QTimer::singleShot(ms, this, [this]() { switchMode(m_mode); });
}
