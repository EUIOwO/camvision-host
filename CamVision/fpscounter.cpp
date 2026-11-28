#include "fpscounter.h"

#include <QDateTime>

FpsCounter::FpsCounter()
{
}

double FpsCounter::addFrame()
{
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    m_timestamps.enqueue(now);

    while (!m_timestamps.isEmpty() && (now - m_timestamps.head()) > 1000) {
        m_timestamps.dequeue();
    }

    if (m_timestamps.size() < 2) {
        m_currentFps = m_timestamps.isEmpty() ? 0.0 : 1.0;
        return m_currentFps;
    }

    const qint64 spanMs = qMax<qint64>(1, now - m_timestamps.head());
    m_currentFps = (m_timestamps.size() - 1) * 1000.0 / static_cast<double>(spanMs);
    return m_currentFps;
}

void FpsCounter::reset()
{
    m_timestamps.clear();
    m_currentFps = 0.0;
}

double FpsCounter::currentFps() const
{
    return m_currentFps;
}
