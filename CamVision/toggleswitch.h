#ifndef TOGGLESWITCH_H
#define TOGGLESWITCH_H

#include <QCheckBox>

// 滑动开关
class ToggleSwitch : public QCheckBox
{
    Q_OBJECT
public:
    explicit ToggleSwitch(QWidget *parent = nullptr);

    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
};

#endif // TOGGLESWITCH_H
