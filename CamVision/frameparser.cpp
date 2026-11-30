#include "frameparser.h"
#include <QtEndian>

namespace
{
    const QByteArray kMagicPrefix("CAM", 3);
    const char kVersionLegacy = '0';     //V1：CAM0,13字节头，无校验
    const char kVersionCrc = '1';        //V2: CAM1,13字节头+2字节尾部CRC16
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
        //1.对齐到帧头CAM
        const int pos = m_buffer.indexOf(kMagicPrefix);
        if(pos < 0)
        {
            const int keep = kMagicPrefix.size() - 1;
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

        //2.第四个字节决定协议版本
        if(m_buffer.size() < kMagicPrefix.size() + 1)
        {
            return std::nullopt;
        }
        const char version = m_buffer.at(kMagicPrefix.size());
        const bool crcFrame = (version == kVersionCrc);
        if(!crcFrame && version != kVersionLegacy)
        {
            m_buffer.remove(0, 1);
            m_stats.droppedBytes += 1;
            m_stats.resyncCount += 1;
            continue;
        }

        if(m_buffer.size() < kHeaderSize)
        {
            return std::nullopt;
        }

        const auto *raw = reinterpret_cast<const uchar *>(m_buffer.constData());
        const std::optional<FrameType> type = frameTypeFromWire(raw[4]);
        const quint32 id = qFromLittleEndian<quint32>(raw + 5);
        const quint32 len = qFromLittleEndian<quint32>(raw + 9);

        if(!type || len > static_cast<quint32>(kMaxFrameSize))
        {
            m_buffer.remove(0, 1);
            m_stats.droppedBytes += 1;
            m_stats.resyncCount += 1;
            continue;
        }

        const int total = kHeaderSize + static_cast<int>(len) + (crcFrame ? kCrcSize : 0);
        if(m_buffer.size() < total)
        {
            return std::nullopt;
        }

        //3.CRC覆盖 type..payload(含长度字段本身)
        if(crcFrame)
        {
            const quint16 expected = qFromLittleEndian<quint16>(raw + kHeaderSize + len);
            const quint16 actual = crc16Ccitt(m_buffer.constData() + 4, 9 + static_cast<int>(len));
            if(expected != actual)
            {
                m_buffer.remove(0, 1);
                m_stats.droppedBytes += 1;
                m_stats.resyncCount += 1;
                m_stats.crcErrors += 1;
                continue;
            }
        }
        else
        {
            m_stats.legacyFrames += 1;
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

quint16 crc16Ccitt(const char *data, int len)
{
    quint16 crc = 0xFFFF;
    for(int i = 0; i < len; i++)
    {
        crc ^= static_cast<quint16>(static_cast<quint8>(data[i])) << 8;
        for(int bit = 0; bit < 8; bit++)
        {
            if(crc & 0x8000)
            {
                crc = static_cast<quint16>((crc << 1) ^ 0x1021);
            }
            else
            {
                crc = static_cast<quint16>(crc << 1);
            }
        }
    }
    return crc;
}
