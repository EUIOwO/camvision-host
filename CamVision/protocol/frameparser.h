#ifndef FRAMEPARSER_H
#define FRAMEPARSER_H

#include <QByteArray>
#include <QMetaType>
#include <optional>

// 帧类型白名单。加新类型时 frameTypeName() 的 switch 会因 -Wswitch 提醒你补分支
enum class FrameType : quint8
{
    Unknown        = 0,
    Capture        = 1,
    Stream         = 2,
    ControlAck     = 3,
    SettingsResult = 4,
    Count                      // 必须是最后一个；新增类型放在它前面
};

namespace {

struct WireTypeEntry
{
    FrameType   type;
    const char *name;
};

constexpr WireTypeEntry kWireTypes[] = {
    { FrameType::Unknown,        "Unknown"        },
    { FrameType::Capture,        "Capture"        },
    { FrameType::Stream,         "Stream"         },
    { FrameType::ControlAck,     "ControlAck"     },
    { FrameType::SettingsResult, "SettingsResult" },
};

// 少写一条就编译失败，不用指望任何人记得
static_assert(sizeof(kWireTypes) / sizeof(kWireTypes[0])
                  == static_cast<std::size_t>(FrameType::Count),
              "新增 FrameType 时必须同步 kWireTypes 表");

}

//一个已经通过帧头校验的完整帧，值语义，可以随便拷贝/在线程间插队
struct CameraFrame
{
    FrameType type      = FrameType::Unknown; //成功组装的帧类型
    quint32 frameId     = 0; //设备端自增序号
    QByteArray payload; //JPEG 字节，或ACK帧的空载荷
};

//解析过程的运行统计：丢帧必须能被统计和上报，而不是静默丢弃
struct FrameParserStats
{
    quint64 framesOk        = 0; //成功组装的帧数
    quint64 bytesIn         = 0; //累计喂入字节
    quint64 resyncCount     = 0; //帧头不可信导致重新同步次数
    quint64 droppedBytes    = 0; //重同步/丢垃圾时丢弃的字节数

    quint64 crcErrors       = 0; //v2帧CRC校验失败次数
    quint64 legacyFrames    = 0; //仍按v1（CAM0）解析成功的帧数，灰度期观察用

};

// struct SettingResultPyload
// {
//     enum class Status : quint8
//     {
//         Success          = 0,
//         InvalidParameter = 1,
//         CameraBusy        = 2,
//         ApplyFailed      = 3
//     };

//     Status status       = Status::Success;
//     quint8 size         = 0;
//     quint8 vFlip        = 0;
//     quint8 hMirror      = 0;

//     static std::optional<SettingResultPyload> fromPayLoad(const QByteArray &payload);
// };

// 线上字节 → 枚举；不在白名单内返回 nullopt，解析器据此重同步   
std::optional<FrameType> frameTypeFromWire(quint8 raw);

//日志/断言用的刻度名字，不依赖moc
const char *frameTypeName(FrameType type);

// CRC-16/CCITT-FALSE：poly 0x1021, init 0xFFFF, 不反射, 无 xorout
// 标准检查值 crc16Ccitt("123456789") == 0x29B1
quint16 crc16Ccitt(const char *data, int len);

// 纯流式解析器：不持有 IO、不依赖事件循环、不发射信号，因此可以纯内存测试。
class FrameParser
{
public:
    static constexpr int kHeaderSize = 13; // v1/v2共用 CAM0 + type + id + length
    static constexpr int kCrcSize = 2;  // 仅v2：载荷之后的尾部校验
    static constexpr int kMaxFrameSize = 1024 * 1024;   //单帧上限1MiB

    //喂任意切分的数据：串口的半包、粘包都由内部缓冲消化
    void append(const char *data, int len);
    void append(const QByteArray &chunk)
    {
        append(chunk.constData(), chunk.size());
    }

    //取出下一帧；缓冲里还没有完整帧时返回 nullopt（注意：不是错误）
    std::optional<CameraFrame> next();

    //链路断开/重连时必须调用，否则上一轮的半帧会污染下一轮
    void reset();

    const FrameParserStats &stats() const
    {
        return m_stats;
    }

private:
    QByteArray m_buffer;
    FrameParserStats m_stats;
};

Q_DECLARE_METATYPE(CameraFrame);
Q_DECLARE_METATYPE(FrameType);

#endif // FRAMEPARSER_H
