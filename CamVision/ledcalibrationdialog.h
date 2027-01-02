#ifndef LEDCALIBRATIONDIALOG_H
#define LEDCALIBRATIONDIALOG_H

#include <QDialog>

namespace Ui { class LedCalibrationDialog; }

class LedCalibrationDialog : public QDialog
{
    Q_OBJECT
public:
    explicit LedCalibrationDialog(QWidget *parent = nullptr);
    ~LedCalibrationDialog() override;

private:
    Ui::LedCalibrationDialog *ui;
};

#endif // LEDCALIBRATIONDIALOG_H
