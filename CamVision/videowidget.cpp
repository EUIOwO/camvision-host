#include "videowidget.h"

#include <QPainter>

VideoWidget::VideoWidget(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setMinimumSize(320, 240);
}

void VideoWidget::setFrame(const QImage &image)
{
    m_frame = image;
    update();
}

void VideoWidget::clearFrame()
{
    m_frame = QImage();
    update();
}

QRect VideoWidget::imageRect() const
{
    if (m_frame.isNull())
        return QRect();

    const QSize scaled = m_frame.size().scaled(size(), Qt::KeepAspectRatio);
    const int x = (width() - scaled.width()) / 2;
    const int y = (height() - scaled.height()) / 2;
    return QRect(x, y, scaled.width(), scaled.height());
}

void VideoWidget::paintOverlay(QPainter &, const QRect &)
{
    // 默认不画；子类或后续版本在这里画人脸框 / 手部骨架 / LED 标记
}

void VideoWidget::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), QColor("#0b1220"));

    if (m_frame.isNull())
    {
        p.setPen(QColor("#8b98ad"));
        QFont f = p.font();
        f.setPixelSize(14);
        p.setFont(f);
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("No Signal"));
        return;
    }

    const QRect target = imageRect();
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    p.drawImage(target, m_frame);
    paintOverlay(p, target);
}

QPointF VideoWidget::mapToImage(const QPointF &widgetPos) const
{
    const QRect r = imageRect();
    if (r.isEmpty() || r.width() <= 0 || r.height() <= 0)
        return QPointF();

    const qreal sx = qreal(m_frame.width()) / r.width();
    const qreal sy = qreal(m_frame.height()) / r.height();
    return QPointF((widgetPos.x() - r.x()) * sx, (widgetPos.y() - r.y()) * sy);
}

QPointF VideoWidget::mapFromImage(const QPointF &imagePos) const
{
    const QRect r = imageRect();
    if (r.isEmpty() || m_frame.width() <= 0 || m_frame.height() <= 0)
        return QPointF();

    const qreal sx = qreal(r.width()) / m_frame.width();
    const qreal sy = qreal(r.height()) / m_frame.height();
    return QPointF(r.x() + imagePos.x() * sx, r.y() + imagePos.y() * sy);
}

QSize VideoWidget::sizeHint() const
{
    return QSize(640, 480);
}

QSize VideoWidget::minimumSizeHint() const
{
    return QSize(320, 240);
}
