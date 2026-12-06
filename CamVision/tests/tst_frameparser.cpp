#include <QtTest>
#include <QByteArray>
#include <QList>
#include <QtEndian>
#include <optional>
#include <QElapsedTimer>

#include "frameparser.h"
#include "camerasettings.h"
#include "sequencetracker.h"
#include "BoundedQueue.h"

Q_DECLARE_METATYPE(QList<QByteArray>)
Q_DECLARE_METATYPE(SettingOutcome)

namespace
{
    // 按照协议造一个合法数据包
    QByteArray makeFrame(FrameType type, quint32 frameId, const QByteArray payload)
    {
        QByteArray body;
        body.append(char(static_cast<quint8>(type)));

        char number[4];
        qToLittleEndian<quint32>(frameId, number);
        body.append(number, 4);
        qToLittleEndian<quint32>(static_cast<quint32>(payload.size()), number);
        body.append(number, 4);
        body.append(payload);

        QByteArray frame("CAM1", 4);
        frame.append(body);
        qToLittleEndian<quint16>(crc16Ccitt(body.constData(), body.size()), number);
        frame.append(number, 2);
        return frame;
    }

    // 只造帧头，载荷长度可以随意声明
    QByteArray makeHeader(FrameType type, quint32 frameId, quint32 declaredLength)
    {
        QByteArray header("CAM0", 4);
        header.append(char(static_cast<quint8>(type)));

        char number[4];
        qToLittleEndian<quint32>(frameId, number);
        header.append(number, 4);
        qToLittleEndian<quint32>(declaredLength, number);
        header.append(number, 4);
        return header;
    }

    // 按 chunkSize 切片喂入，模拟串口的任意分包；chunkSize <= 0 表示一次喂完
    QList<QByteArray> collectPayloads(FrameParser &parser, const QByteArray &wire, int chunkSize)
    {
        if (chunkSize <= 0)
        {
            parser.append(wire);
        }
        else
        {
            for (int offset = 0; offset < wire.size(); offset += chunkSize)
            {
                parser.append(wire.mid(offset, chunkSize));
            }
        }

        QList<QByteArray> payloads;
        while (auto frame = parser.next())
        {
            payloads.append(frame->payload);
        }

        return payloads;
    }

    QByteArray makeLegacyFrame(FrameType type, quint32 frameId, const QByteArray &payload)
    {
        QByteArray frame("CAM0", 4);
        frame.append(char(static_cast<quint8>(type)));

        char number[4];
        qToLittleEndian<quint32>(frameId, number);
        frame.append(number, 4);
        qToLittleEndian<quint32>(static_cast<quint32>(payload.size()), number);
        frame.append(number, 4);
        frame.append(payload);
        return frame;
    }
}

class TstFrameParser : public QObject
{
    Q_OBJECT

private slots:
    void parsesAnyChunking_data();
    void parsesAnyChunking();

    void keepsGoodFrameAfterCorruptHeader();
    void reportsFrameFields();
    void ignoresUnknownType();
    void dropsPartialFrameOnReset();
    void countsBytesAndResyncs();

    void mapsWireByteToFrameType();
    void namesEveryFrameType();

    void settingsOutcomeStateKnown_data();
    void settingsOutcomeStateKnown();

    void crc16KnownAnswer();
    void rejectsCorruptedPayload();
    void rejectsCorruptedLength();
    void acceptsLegacyFrames();

    void sequenceTracker_data();
    void sequenceDoesNotRebaseOnNormalFlow();
    void sequenceReportsLostFrames();
    void sequenceDetectsDuplicate();
    void sequenceRebasesOnRestart();
    void sequenceResetRebuildsBaseline();

    void queueKeepsFifoOrder();
    void queueDropsOldestWhenFull();
    void queueTakeTimesOut();
    void queueCloseDrainsRemaining();
    void queueRejectsAfterClose();
};

void TstFrameParser::parsesAnyChunking_data()
{
    QTest::addColumn<QByteArray>("wire");
    QTest::addColumn<int>("chunkSize");
    QTest::addColumn<QList<QByteArray>>("expected");

    const QByteArray capture = makeFrame(FrameType::Capture, 7, "JPEG-A");
    const QByteArray stream = makeFrame(FrameType::Stream, 8, "JPEG-BB");

    QList<QByteArray> two;
    two << "JPEG-A" << "JPEG-BB";

    QList<QByteArray> one;
    one << "JPEG-A";

    QList<QByteArray> ackOnly;
    ackOnly << QByteArray();

    QTest::newRow("two_frames_in_one_chunk") << (capture + stream) << 0 << two;
    QTest::newRow("byte_by_byte") << capture << 1 << one;
    QTest::newRow("four_byte_chunks") << capture << 4 << one;
    QTest::newRow("garbage_prefix") << (QByteArray("\x01\x02garbage", 9) + capture) << 0 << one;
    QTest::newRow("zero_length_control_ack") << makeFrame(FrameType::ControlAck, 42, QByteArray()) << 0 << ackOnly;
}

void TstFrameParser::parsesAnyChunking()
{
    QFETCH(QByteArray, wire);
    QFETCH(int, chunkSize);
    QFETCH(QList<QByteArray>, expected);

    FrameParser parser;
    const QList<QByteArray> actual = collectPayloads(parser, wire, chunkSize);

    QCOMPARE(actual.size(), expected.size());
    for (int i = 0; i < expected.size(); ++i)
    {
        QCOMPARE(actual.at(i), expected.at(i));
    }
}

void TstFrameParser::keepsGoodFrameAfterCorruptHeader()
{
    // 声明长度 0x7FFFFFFF，远超 1 MiB 上限，必须被判定为坏帧头
    const QByteArray corrupt = makeHeader(FrameType::Stream, 1, 0x7FFFFFFFu);
    const QByteArray good = makeFrame(FrameType::Capture, 7, "JPEG-A");

    FrameParser parser;
    const QList<QByteArray> payloads = collectPayloads(parser, corrupt + good, 0);

    QCOMPARE(payloads.size(), 1);
    QCOMPARE(payloads.first(), QByteArray("JPEG-A"));
    QVERIFY(parser.stats().resyncCount >= 1);
}

void TstFrameParser::reportsFrameFields()
{
    FrameParser parser;
    parser.append(makeFrame(FrameType::Capture, 7, "JPEG-A"));

    const std::optional<CameraFrame> frame = parser.next();
    QVERIFY(frame.has_value());
    QCOMPARE(frame->type, FrameType::Capture);
    QCOMPARE(frame->frameId, quint32(7));
    QCOMPARE(frame->payload, QByteArray("JPEG-A"));
}

void TstFrameParser::ignoresUnknownType()
{
    const QByteArray unknown = makeHeader(static_cast<FrameType>(9), 1, 0) + "x";
    const QByteArray good = makeFrame(FrameType::Capture, 7, "JPEG-A");

    FrameParser parser;
    const QList<QByteArray> payloads = collectPayloads(parser, unknown + good, 0);

    QCOMPARE(payloads.size(), 1);
    QCOMPARE(payloads.first(), QByteArray("JPEG-A"));
}

void TstFrameParser::dropsPartialFrameOnReset()
{
    const QByteArray frame = makeFrame(FrameType::Capture, 7, "JPEG-A");

    FrameParser parser;
    parser.append(frame.left(6));
    QVERIFY(!parser.next().has_value()); // 半包：没有帧，但不是错误

    parser.reset();
    parser.append(frame);

    const std::optional<CameraFrame> parsed = parser.next();
    QVERIFY(parsed.has_value());
    QCOMPARE(parsed->payload, QByteArray("JPEG-A"));
    // 统计不清零：重连是运维事实
    QCOMPARE(parser.stats().bytesIn, quint64(6 + frame.size()));
}

void TstFrameParser::countsBytesAndResyncs()
{
    FrameParser parser;
    parser.append(QByteArray("0123456789", 10)); // 没有一个 CAM0

    QVERIFY(!parser.next().has_value());
    // 只保留末尾 2字节，因此丢弃 8 字节
    QCOMPARE(parser.stats().droppedBytes, quint64(8));
    QCOMPARE(parser.stats().bytesIn, quint64(10));

    parser.append(makeFrame(FrameType::Stream, 3, "X"));
    QVERIFY(parser.next().has_value());
    QCOMPARE(parser.stats().framesOk, quint64(1));
}

void TstFrameParser::mapsWireByteToFrameType()
{
    QCOMPARE(frameTypeFromWire(1), std::optional<FrameType>(FrameType::Capture));
    QCOMPARE(frameTypeFromWire(2), std::optional<FrameType>(FrameType::Stream));
    QCOMPARE(frameTypeFromWire(3), std::optional<FrameType>(FrameType::ControlAck));
    QCOMPARE(frameTypeFromWire(4), std::optional<FrameType>(FrameType::SettingsResult));

    // Unknown 不允许来自线上；未定义类型一律拒绝
    QVERIFY(!frameTypeFromWire(0).has_value());
    QVERIFY(!frameTypeFromWire(9).has_value());
}

void TstFrameParser::namesEveryFrameType()
{
    QCOMPARE(QString(frameTypeName(FrameType::Unknown)), QString("Unknown"));
    QCOMPARE(QString(frameTypeName(FrameType::Capture)), QString("Capture"));
    QCOMPARE(QString(frameTypeName(FrameType::Stream)), QString("Stream"));
    QCOMPARE(QString(frameTypeName(FrameType::ControlAck)), QString("ControlAck"));
    QCOMPARE(QString(frameTypeName(FrameType::SettingsResult)), QString("SettingsResult"));
}

void TstFrameParser::settingsOutcomeStateKnown_data()
{
    QTest::addColumn<SettingOutcome>("outcome");
    QTest::addColumn<bool>("stateKnown");
    QTest::addColumn<bool>("needsRollback");

    QTest::newRow("applied") << SettingOutcome::Applied << true << false;
    QTest::newRow("rejected") << SettingOutcome::Rejected << true << true;
    QTest::newRow("busy") << SettingOutcome::Busy << true << true;
    QTest::newRow("not_supported") << SettingOutcome::NotSupported << true << true;
    QTest::newRow("timeout") << SettingOutcome::Timeout << false << false;
    QTest::newRow("transport_error") << SettingOutcome::TransportError << false << false;
}

void TstFrameParser::settingsOutcomeStateKnown()
{
    QFETCH(SettingOutcome, outcome);
    QFETCH(bool, stateKnown);
    QFETCH(bool, needsRollback);

    SettingResult result;
    result.outcome = outcome;

    QCOMPARE(result.stateKnown(), stateKnown);
    QCOMPARE(result.needRollBack(), needsRollback);
}

void TstFrameParser::crc16KnownAnswer()
{
    // 来自 CRC-16/CCITT-FALSE 规范的标准检查值，不是自己算的值自证
    QCOMPARE(crc16Ccitt("123456789", 9), quint16(0x29B1));
    QCOMPARE(crc16Ccitt("", 0), quint16(0xFFFF));
}

void TstFrameParser::rejectsCorruptedPayload()
{
    QByteArray wire = makeFrame(FrameType::Stream, 8, "JPEG-BB");
    wire[wire.size() - 3] = char(wire.at(wire.size() - 3) ^ 0x01); // 翻载荷里的一个 bit

    FrameParser parser;
    const QList<QByteArray> payloads = collectPayloads(parser, wire, 0);

    QVERIFY(payloads.isEmpty());
    QCOMPARE(parser.stats().crcErrors, quint64(1));
}

void TstFrameParser::rejectsCorruptedLength()
{
    // 长度被改小 1 字节：帧看起来仍然"完整"，只有 CRC 能发现
    QByteArray wire = makeFrame(FrameType::Stream, 8, "ABCDEFGH");
    wire[9] = char(wire.at(9) - 1);

    FrameParser parser;
    const QList<QByteArray> payloads = collectPayloads(parser, wire, 0);

    QVERIFY(payloads.isEmpty());
    QCOMPARE(parser.stats().crcErrors, quint64(1));
}

void TstFrameParser::acceptsLegacyFrames()
{
    FrameParser parser;
    const QList<QByteArray> payloads =
        collectPayloads(parser, makeLegacyFrame(FrameType::Capture, 11, "OLD"), 0);

    QCOMPARE(payloads.size(), 1);
    QCOMPARE(payloads.first(), QByteArray("OLD"));
    QCOMPARE(parser.stats().legacyFrames, quint64(1));
}

void TstFrameParser::sequenceTracker_data()
{
    QTest::addColumn<int>("step");          // 第几步
    QTest::addColumn<bool>("expectRebased");
}

void TstFrameParser::sequenceDoesNotRebaseOnNormalFlow()
{
    SequenceTracker t;
    t.observe(1); t.observe(2); t.observe(3);

    QCOMPARE(t.received(),   quint64(3));
    QCOMPARE(t.gaps(),       quint64(0));
    QCOMPARE(t.lostFrames(), quint64(0));
    QCOMPARE(t.rebases(),    quint64(0));   // ← 抓出"每帧都 rebase"的 bug
}

void TstFrameParser::sequenceReportsLostFrames()
{
    SequenceTracker t;
    t.observe(1); t.observe(2);
    const SequenceEvent ev = t.observe(5);  // 缺 3、4

    QVERIFY(ev.lost == 2);
    QCOMPARE(t.gaps(),       quint64(1));
    QCOMPARE(t.lostFrames(), quint64(2));
}

void TstFrameParser::sequenceDetectsDuplicate()
{
    SequenceTracker t;
    t.observe(7);
    const SequenceEvent ev = t.observe(7);

    QVERIFY(ev.duplicate);
    QCOMPARE(t.duplicates(), quint64(1));
    QCOMPARE(t.lostFrames(), quint64(0));
}

void TstFrameParser::sequenceRebasesOnRestart()
{
    SequenceTracker t;
    t.observe(5000);                        // 重启前
    const SequenceEvent ev = t.observe(1);  // 设备重启，计数归零

    QVERIFY(ev.rebased);
    QCOMPARE(t.rebases(),    quint64(1));
    QCOMPARE(t.lostFrames(), quint64(0));   // 重启不是丢帧
}

void TstFrameParser::sequenceResetRebuildsBaseline()
{
    SequenceTracker t;
    t.observe(100); t.observe(101);
    t.reset();

    const SequenceEvent ev = t.observe(5000);   // 新基准，不应报缺口
    QVERIFY(ev.isFirst);
    QCOMPARE(t.gaps(), quint64(0));
}

void TstFrameParser::queueKeepsFifoOrder()
{
    BoundedQueue<int> queue(4);

    QCOMPARE(queue.push(1), PushResult::Accepted);
    QCOMPARE(queue.push(2), PushResult::Accepted);
    QCOMPARE(queue.push(3), PushResult::Accepted);

    QCOMPARE(queue.size(), 3);
    QCOMPARE(queue.dropped(), quint64(0));

    int value = 0;
    QVERIFY(queue.take(value, 0));      // 0 = 不等待，有就取
    QCOMPARE(value, 1);
    QVERIFY(queue.take(value, 0));
    QCOMPARE(value, 2);
    QVERIFY(queue.take(value, 0));
    QCOMPARE(value, 3);

    QVERIFY(!queue.take(value, 10));    // 取完了
}

void TstFrameParser::queueDropsOldestWhenFull()
{
    BoundedQueue<int> queue(2);

    QCOMPARE(queue.push(1), PushResult::Accepted);
    QCOMPARE(queue.push(2), PushResult::Accepted);
    QCOMPARE(queue.push(3), PushResult::DroppedOldest);
    QCOMPARE(queue.push(4), PushResult::DroppedOldest);

    // 容量 2，塞了 4 条，丢了最早的 2 条
    QCOMPARE(queue.dropped(), quint64(2));
    QCOMPARE(queue.size(), 2);

    int value = 0;
    QVERIFY(queue.take(value, 0));
    QCOMPARE(value, 3);                 // 留下的必须是最新的两条
    QVERIFY(queue.take(value, 0));
    QCOMPARE(value, 4);
}

void TstFrameParser::queueTakeTimesOut()
{
    BoundedQueue<int> queue(2);
    int value = 0;

    QElapsedTimer timer;
    timer.start();
    QVERIFY(!queue.take(value, 50));    // 空队列：超时返回 false，而不是挂死
    QVERIFY(timer.elapsed() >= 40);     // 确认它真的等过，不是立刻返回

    queue.push(7);
    QVERIFY(queue.take(value, 0));      // 有数据时不等
    QCOMPARE(value, 7);
}

void TstFrameParser::queueCloseDrainsRemaining()
{
    BoundedQueue<int> queue(4);
    queue.push(1);
    queue.push(2);
    queue.close();

    QVERIFY(queue.isClosed());

    int value = 0;
    QVERIFY(queue.take(value, 0));      // 关闭后仍能把剩余元素取完（优雅退出）
    QCOMPARE(value, 1);
    QVERIFY(queue.take(value, 0));
    QCOMPARE(value, 2);

    QVERIFY(!queue.take(value, 10));    // 排空后立即失败，不会挂住
}

void TstFrameParser::queueRejectsAfterClose()
{
    BoundedQueue<int> queue(2);
    QCOMPARE(queue.push(1), PushResult::Accepted);
    queue.close();

    QCOMPARE(queue.push(2), PushResult::Rejected);
    QCOMPARE(queue.size(), 1);          // 拒收之后队列内容不能被改动
}

QTEST_MAIN(TstFrameParser)
#include "tst_frameparser.moc"
