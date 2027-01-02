#include "toggleswitch.h"

#include <QPainter>

ToggleSwitch::ToggleSwitch(QWidget *parent) : QCheckBox(parent)
{
    setCursor(Qt::PointingHandCursor);
    setFixedSize(36, 20);
    connect(this, &QCheckBox::toggled, this, [this](){
        update();
    });
}

QSize ToggleSwitch::sizeHint() const
{
    return QSize(36,20);
}

void ToggleSwitch::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setOpacity(isEnabled() ? 1.0 : 0.45);

    const bool on = isChecked();
    p.setPen(Qt::NoPen);
    p.setBrush(on ? QColor("#2563eb") : QColor("#cbd4e0"));
    p.drawRoundedRect(rect(), 10, 10);

    const qreal konbX = on ? width() - 18.0 : 2.0;
    p.setBrush(Qt::white);
    p.drawEllipse(QRectF(konbX, 2.0, 16.0, 16.0));
}
