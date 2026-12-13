#ifndef BOUNDEDQUEUE_H
#define BOUNDEDQUEUE_H

#include <QQueue>
#include <QMutex>
#include <QMutexLocker>
#include <QWaitCondition>
#include <QElapsedTimer>
#include <QtGlobal>
#include <utility>

//push 的结果：调用方必须区分“收下了”和“丢了旧的”，否则丢帧就是静默的
enum class PushResult
{
    Accepted,   //正常入队
    DroppedOldest,  //队列已满，丢掉最旧的一条入队
    Rejected,   //队列已关闭，拒绝接收
};

//线程安全的有界队列：生产者在IO线程，消费者在工作线程
//有界+丢最旧，是为了让延迟有上界，避免内存无界增长
template <typename T>
class BoundedQueue
{
public:
    explicit BoundedQueue(int capacity = 8);
    
    PushResult push(T value);

    // 取出数据
    // timeoutMs < 0：一直等待
    // timeoutMs = 0：不等待，立即尝试
    // timeoutMs > 0：最多等待指定毫秒
    bool take(T &out, int timeoutMs);

    //关闭后不再接收新的push，但已有元素仍可被取完
    void close();

    //查询接口
    int size() const;
    int capacity() const;
    quint64 dropped() const;
    bool isClosed() const;

    //禁止拷贝
    BoundedQueue(const BoundedQueue &) = delete;
    BoundedQueue &operator=(const BoundedQueue &) = delete;

private:
    mutable QMutex m_mutex;
    QWaitCondition m_notEmpty;
    QQueue<T> m_items;
    const int m_capacity;
    quint64 m_dropped = 0;
    bool m_closed = false;

};

template <typename T>
BoundedQueue<T>::BoundedQueue(int capacity) : m_capacity(capacity > 0 ? capacity : 1)
{
}

template <typename T>
PushResult BoundedQueue<T>::push(T value)
{
    QMutexLocker locker(&m_mutex);

    if(m_closed)
    {
        return PushResult::Rejected;
    }

    PushResult result = PushResult::Accepted;
    while(m_items.size() >= m_capacity)
    {
        m_items.dequeue();
        m_dropped++;
        result = PushResult::DroppedOldest;
    }

    m_items.enqueue(std::move(value));
    m_notEmpty.wakeOne();
    return result;
}

template <typename T>
bool BoundedQueue<T>::take(T &out, int timeoutMs)
{
    QMutexLocker loker(&m_mutex);

    //不限时等待
    if(timeoutMs < 0)
    {
        while(m_items.isEmpty() && !m_closed)
        {
            m_notEmpty.wait(&m_mutex);
        }

    }
    else
    {
        QElapsedTimer timer;
        timer.start();
        while(m_items.isEmpty() && !m_closed)
        {
            const qint64 remaining = static_cast<qint64>(timeoutMs) - timer.elapsed();

            if(remaining <= 0)
            {
                break;
            }

            m_notEmpty.wait(&m_mutex, static_cast<unsigned long>(remaining));
        }
    }

    //超时，或者队列已关闭且已排空
    if(m_items.isEmpty())
    {
        return false;
    }

    //取出队首元素
    out = std::move(m_items.dequeue());
    return true;
}

template <typename T>
void BoundedQueue<T>::close()
{
    QMutexLocker locker(&m_mutex);
    m_closed = true;
    m_notEmpty.wakeAll();
}

template <typename T>
int BoundedQueue<T>::size() const
{
    QMutexLocker locker(&m_mutex);
    return m_items.size();
}

template <typename T>
int BoundedQueue<T>::capacity() const
{
    QMutexLocker locker(&m_mutex);
    return m_capacity;
}

template <typename T>
quint64 BoundedQueue<T>::dropped() const
{
    QMutexLocker locker(&m_mutex);
    return m_dropped;
}

template <typename T>
bool BoundedQueue<T>::isClosed() const
{
    QMutexLocker locker(&m_mutex);
    return m_closed;
}

#endif // BOUNDEDQUEUE_H
