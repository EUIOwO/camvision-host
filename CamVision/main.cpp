#include "mainwindow.h"
#include "icamerasource.h"
#include "camerasettings.h"

#include <QApplication>
#include <QMetaType>
#include <QLoggingCategory>
#include <cstdio>
#include <atomic>
#include <QSettings>
#include <QFile>
#include <QStyleFactory>

static void messageHandler(QtMsgType type, const QMessageLogContext &, const QString &msg)
{
    static std::atomic<unsigned> seq{0}; // 每条消息的到达序号
    const QByteArray bytes = msg.toLocal8Bit();

    std::fprintf(stderr, "#%u %s\n", seq.fetch_add(1) + 1, bytes.constData());
    std::fflush(stderr);

    if (type == QtFatalMsg)
        std::abort();
}

// 跨线程的queued连接要求参数类型已注册
static void registerMetaType()
{
    qRegisterMetaType<CameraSettings>("CameraSettings");
    qRegisterMetaType<SettingResult>("SettingResult");
    qRegisterMetaType<ICameraSource::DeactivateReason>("DeactivateReason");
    qRegisterMetaType<ICameraSource::SourceState>("SourceState");

    qRegisterMetaType<ICameraSource::DeactivateReason>("ICameraSource::DeactivateReason");
    qRegisterMetaType<ICameraSource::SourceState>("ICameraSource::SourceState");
    qRegisterMetaType<SourceStats>("SourceStats");
}

int main(int argc, char *argv[])
{
    qInstallMessageHandler(messageHandler);

    // 只关掉 Qt 自身那些高频调试分类；warning/error 照常输出，
    // 因为它们才是有用的（比如 Cannot queue arguments 就是 warning）
    QLoggingCategory::setFilterRules(QStringLiteral(
        "qt.qpa.*.debug=false\n"
        "qt.text.*.debug=false\n"
        "qt.accessibility.*.debug=false\n"
        "qt.widgets.gestures.*.debug=false\n"
        "qt.mime.*.debug=false"));

    QApplication a(argc, argv);
    a.setStyle(QStyleFactory::create("Fusion"));

    QFile qssFile(QStringLiteral(":/resources/style.qss"));
    if (qssFile.open(QIODevice::ReadOnly | QIODevice::Text))
    {
        a.setStyleSheet(QString::fromUtf8(qssFile.readAll()));
        qssFile.close();
    }
    else
    {
        qWarning("加载 :/resources/style.qss 失败");
    }
    registerMetaType();
    MainWindow w;
    w.show();
    return a.exec();
}