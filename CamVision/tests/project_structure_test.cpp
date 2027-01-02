#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QtTest>

namespace {
QString readUtf8File(const QString &filePath)
{
    QFile file(filePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qFatal("无法打开文件: %s", qPrintable(filePath));
    }
    return QString::fromUtf8(file.readAll());
}

QString projectRoot()
{
    return QDir::current().absoluteFilePath("..");
}
}

class ProjectStructureTest : public QObject
{
    Q_OBJECT

private slots:
    void mainWindowUi_hasSourceSelector();
    void proFile_includesHttpCameraSource();
    void taskList_marksUnifiedCameraSourceDone();
};

void ProjectStructureTest::mainWindowUi_hasSourceSelector()
{
    const QString uiText = readUtf8File(projectRoot() + "/ui/mainwindow.ui");

    QVERIFY2(uiText.contains("name=\"comboSourceType\""),
             "mainwindow.ui 还没有链路类型下拉框 comboSourceType");
}

void ProjectStructureTest::proFile_includesHttpCameraSource()
{
    const QString proText = readUtf8File(projectRoot() + "/CamVision.pro");

    QVERIFY2(proText.contains("httpcamerasource.cpp"),
             "CamVision.pro 还没有把 httpcamerasource.cpp 加入 SOURCES");
    QVERIFY2(proText.contains("httpcamerasource.h"),
             "CamVision.pro 还没有把 httpcamerasource.h 加入 HEADERS");
}

void ProjectStructureTest::taskList_marksUnifiedCameraSourceDone()
{
    const QString taskListPath = projectRoot() + "/../docs/项目任务清单.xml";
    const QString xmlText = readUtf8File(taskListPath);

    const QRegularExpression completedSheet(
                "<Worksheet ss:Name=\"已完成\">([\\s\\S]*?)</Worksheet>");
    const QRegularExpression unfinishedSheet(
                "<Worksheet ss:Name=\"未完成\">([\\s\\S]*?)</Worksheet>");

    const QRegularExpressionMatch completedMatch = completedSheet.match(xmlText);
    const QRegularExpressionMatch unfinishedMatch = unfinishedSheet.match(xmlText);

    QVERIFY2(completedMatch.hasMatch(), "没有找到“已完成”工作表");
    QVERIFY2(unfinishedMatch.hasMatch(), "没有找到“未完成”工作表");

    const QString completedText = completedMatch.captured(1);
    const QString unfinishedText = unfinishedMatch.captured(1);

    QVERIFY2(completedText.contains("抽象统一相机源接口"),
             "阶段2任务“抽象统一相机源接口”还没有移动到已完成区域");
    QVERIFY2(!unfinishedText.contains("抽象统一相机源接口"),
             "阶段2任务“抽象统一相机源接口”仍然留在未完成区域");
}

QTEST_APPLESS_MAIN(ProjectStructureTest)

#include "project_structure_test.moc"
