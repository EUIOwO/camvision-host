#include "frameparser.h"
#include <QtEndian>

namespace
{
    const QByteArray kMagic("CAM0", 4);
}
std::optional<FrameType> frameTypeFromWire(quint8 raw)
{
    for(const WireTypeEntry &e : kWireTypes)
    {
        if(e.type != FrameType::Unknown && static_cast<quint8>(e.type) == raw)
        {
            return e.type;
        }
    }
    return std::nullopt;
}

const char *frameTypeName(FrameType type)
{
    for(const WireTypeEntry &e : kWireTypes)
    {
        if(e.type == type)
        {
            return e.name;
        }
    }
    return "Invalid";
}

void FrameParser::append(const char *data, int len)
{
    if(data == nullptr || len <= 0)
    {
        return;
    }

    m_buffer.append(data, len);
    m_stats.bytesIn += static_cast<quint64>(len);

}

std::optional<CameraFrame> FrameParser::next()
{
    for(;;)
    {
        //1.对齐到帧头：找不到CAM0就只保留末尾3字节（魔数可能被切开）
        const int pos = m_buffer.indexOf(kMagic);
        if(pos < 0)
        {
            const int keep = kMagic.size() - 1;
            if(m_buffer.size() > keep)
            {
                const int drop = m_buffer.size() - keep;
                m_buffer.remove(0, drop);
                m_stats.droppedBytes += static_cast<quint64>(drop);
            }
            return std::nullopt;
        }
        if(pos > 0)
        {
            m_buffer.remove(0, pos);
            m_stats.droppedBytes += static_cast<quint64>(pos);
        }

        //2.帧头没对齐：等下一批数据
        if(m_buffer.size() < kHeaderSize)
        {
            return std::nullopt;
        }

        const auto *raw = reinterpret_cast<const uchar *>(m_buffer.constData());
        const std::optional<FrameType> type = frameTypeFromWire(raw[4]);
        const quint32 id = qFromLittleEndian<quint32>(raw + 5);
        const quint32 len = qFromLittleEndian<quint32>(raw + 9);

        //3.帧头不可信：只丢1字节重扫。丢4字节更快，但可能跨过真正的帧头；这里你宁可慢也不漏
        if(!type || len > static_cast<quint32>(kMaxFrameSize))
        {
            m_buffer.remove(0, 1);
            m_stats.droppedBytes += 1;
            m_stats.resyncCount += 1;
            continue;
        }

        //4.负载没收全:等待
        const int total = kHeaderSize + static_cast<int>(len);
        if(m_buffer.size() < total)
        {
            return std::nullopt;
        }

        CameraFrame frame;
        frame.type = *type; //此时已确定合法
        frame.frameId = id;
        frame.payload = m_buffer.mid(kHeaderSize, static_cast<int>(len));

        m_buffer.remove(0, total);
        m_stats.framesOk += 1;
        return frame;
    }
}

void FrameParser::reset()
{
    m_buffer.clear();
    //统计不清零：重连是运维事实，应该留在指标里
}



