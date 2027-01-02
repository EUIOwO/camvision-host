#include "ledcalibrationdialog.h"
#include "ui_ledcalibrationdialog.h"

LedCalibrationDialog::LedCalibrationDialog(QWidget *parent)
    : QDialog(parent), ui(new Ui::LedCalibrationDialog)
{
    ui->setupUi(this);

    // 空壳：只接关闭；冻结图像 / ROI 拖动 / 检测参数在 W10-12 补
    connect(ui->btnDialogClose, &QPushButton::clicked, this, &QDialog::reject);
    connect(ui->btnCancelLed, &QPushButton::clicked, this, &QDialog::reject);

    ui->btnToggleMask->setEnabled(false);
    ui->btnPreviewLed->setEnabled(false);
    ui->btnRestoreLed->setEnabled(false);
    ui->btnSaveLedTemplate->setEnabled(false);
}

LedCalibrationDialog::~LedCalibrationDialog()
{
    delete ui;
}
