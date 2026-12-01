#ifndef SEQUENCETRACKER_H
#define SEQUENCETRACKER_H
#include <QtGlobal>

struct SequenceEvent
{
    bool isFirst = false; //本会话第一帧，已建立基准
    bool duplicate = false; //重复ID
    quint32 lost = 0; //本次跳过的帧数
    bool rebased = false; //重新建立基准
};

class SequenceTracker
{
public:
    
    SequenceEvent observe(quint32 id);
    void reset(); //只丢基准，不清统计

    void resetCounters(); //需要本次连接的独立统计时再调

    //getter方法
    bool hasBaseline() const {return m_hasBaseline;}
    quint32 lastId() const {return m_lastId;}
    quint64 received() const {return m_received;}
    quint64 gaps() const {return m_gaps;}
    quint64 lostFrames() const {return m_lost;}
    quint64 duplicates() const {return m_duplicates;}
    quint64 rebases() const {return m_rebases;}

private:
    static constexpr quint32 kMaxPlausibleGap = 1024; //允许的最大合理缺口

    bool m_hasBaseline = false; //是否已建立序号基准
    quint32 m_lastId = 0; //上一次记录的帧ID
    quint64 m_received = 0; //收到的数据包数量
    quint64 m_gaps = 0; // 发生帧号跳跃的次数
    quint64 m_lost = 0; //累计丢失的帧数
    quint64 m_duplicates = 0; //重复帧数量
    quint64 m_rebases = 0; //重新建立基准的次数
};

#endif // SEQUENCETRACKER_H
