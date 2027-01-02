#ifndef VIDEOWIDGET_H
#define VIDEOWIDGET_H

#include <QImage>
#include <QWidget>

// 替换原 labelImage：黑底 + KeepAspectRatio 居中留黑，不再每帧生成 QPixmap
// 后续人脸框 / 手势骨架 / LED 标记通过 paintOverlay 绘制
class VideoWidget : public QWidget
{
    Q_OBJECT
public:
    explicit VideoWidget(QWidget *parent = nullptr);

    void setFrame(const QImage &image);
    void clearFrame();
    bool hasFrame() const { return !m_frame.isNull(); }
    const QImage &frame() const { return m_frame; }

    // 坐标映射：控件坐标 <-> 原始图像像素坐标（叠加层 / 鼠标取点用）
    QPointF mapToImage(const QPointF &widgetPos) const;
    QPointF mapFromImage(const QPointF &imagePos) const;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    QRect imageRect() const;                    // 当前帧在控件内的绘制区域
    virtual void paintOverlay(QPainter &painter, const QRect &imageRect); // 预留叠加层

private:
    QImage m_frame;
};

#endif // VIDEOWIDGET_H
