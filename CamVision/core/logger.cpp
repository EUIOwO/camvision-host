#include "logger.h"

#include <QDateTime>
#include <QDebug>

Logger::Logger(QObject *parent) : QObject(parent)
{
}

void Logger::log(Logger::Level level, const QString &message)
{
    const QString timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd hh:mm:ss.zzz");
    const QString levelText = levelToString(level);
    const QString fullText = QString("[%1] [%2] %3").arg(timestamp, levelText, message);

    // 控制台落地交给 Qt 日志系统，Logger 只负责格式化与通知 UI
    switch (level) {
    case DebugLevel:
        qDebug().noquote() << fullText;
        break;
    case InfoLevel:
        qInfo().noquote() << fullText;
        break;
    case WarningLevel:
        qWarning().noquote() << fullText;
        break;
    case ErrorLevel:
        qCritical().noquote() << fullText;
        break;
    }

    emit messageLogged(timestamp, levelText, message);
}

QString Logger::levelToString(Logger::Level level) const
{
    switch (level) {
    case DebugLevel:
        return "DEBUG";
    case InfoLevel:
        return "INFO";
    case WarningLevel:
        return "WARNING";
    case ErrorLevel:
        return "ERROR";
    }
    return "INFO";
}

Logger &Logger::instance()
{
    static Logger logger;
    return logger;
}

void Logger::debug(const QString &message)
{
    log(DebugLevel, message);
}

void Logger::info(const QString &message)
{
    log(InfoLevel, message);
}

void Logger::warning(const QString &message)
{
    log(WarningLevel, message);
}

void Logger::error(const QString &message)
{
    log(ErrorLevel, message);
}

