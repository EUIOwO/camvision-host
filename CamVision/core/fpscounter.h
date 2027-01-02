#ifndef FPSCOUNTER_H
#define FPSCOUNTER_H

#include <QQueue>
#include <QtGlobal>

class FpsCounter
{
public:
    FpsCounter();

    double addFrame();
    void reset();
    double currentFps() const;

private:
    QQueue<qint64> m_timestamps;
    double m_currentFps = 0.0;
};

#endif // FPSCOUNTER_H
