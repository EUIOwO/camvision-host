#ifndef LOGGER_H
#define LOGGER_H

#include <QObject>
#include <QString>

class Logger : public QObject
{
    Q_OBJECT
public:

    enum Level{
        DebugLevel,
        InfoLevel,
        WarningLevel,
        ErrorLevel
    };
    Q_ENUM(Level)

    static Logger& instance();

    void debug(const QString &message);
    void info(const QString &message);
    void warning(const QString &message);
    void error(const QString &message);

signals:
    void messageLogged(const QString &timestamp,
                       const QString &levelText,
                       const QString &message);

private:
    explicit Logger(QObject *parent = nullptr);
    void log(Level level, const QString &message);
    QString levelToString(Level level) const;

    Q_DISABLE_COPY(Logger);

};

#endif // LOGGER_H
