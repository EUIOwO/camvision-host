#include "sequencetracker.h"

SequenceEvent SequenceTracker::observe(quint32 id)
{
    SequenceEvent event;
    ++m_received;
    if(!m_hasBaseline)
    {
        m_hasBaseline = true;
        m_lastId = id;
        event.isFirst = true;
        return event;
    }

    if(id == m_lastId)
    {
        ++m_duplicates;
        event.duplicate = true;
        return event;
    }

    //无符号减法天然处理
    const quint32 expected = m_lastId + 1;
    const quint32 gap = id - expected;
    
    if(gap <= kMaxPlausibleGap)
    {
        if(gap > 0)
        {
            ++m_gaps;
            m_lost += gap;
            event.lost = gap;
        }
        m_lastId = id;
        return event;
    }

    // 差值大到不像"丢了几帧"，只可能是设备重启或乱序到达：重新建立基准
    ++m_rebases;
    event.rebased = true;
    m_lastId = id;
    return event;
}

void SequenceTracker::reset()
{
    m_hasBaseline = false;
    m_lastId = 0;
}

void SequenceTracker::resetCounters()
{
    m_received = 0;
    m_gaps = 0;
    m_lost = 0;
    m_duplicates = 0;
    m_rebases = 0;
}
