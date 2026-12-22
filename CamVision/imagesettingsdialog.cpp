#include "imagesettingsdialog.h"
#include "ui_imagesettingsdialog.h"

ImageSettingsDialog::ImageSettingsDialog(QWidget *parent) : QDialog(parent),
                                                            ui(new Ui::ImageSettingsDialog)
{
    ui->setupUi(this);

    connect(ui->sliderBrightness, &QSlider::valueChanged, ui->spinBrightness, &QSpinBox::setValue);
    connect(ui->spinBrightness, QOverload<int>::of(&QSpinBox::valueChanged),
            ui->sliderBrightness, &QSlider::setValue);
    connect(ui->sliderContrast, &QSlider::valueChanged, ui->spinContrast, &QSpinBox::setValue);
    connect(ui->spinContrast, QOverload<int>::of(&QSpinBox::valueChanged),
            ui->sliderContrast, &QSlider::setValue);
    connect(ui->sliderSaturation, &QSlider::valueChanged, ui->spinSaturation, &QSpinBox::setValue);
    connect(ui->spinSaturation, QOverload<int>::of(&QSpinBox::valueChanged),
            ui->sliderSaturation, &QSlider::setValue);
    connect(ui->sliderQuality, &QSlider::valueChanged, ui->spinQuality, &QSpinBox::setValue);
    connect(ui->spinQuality, QOverload<int>::of(&QSpinBox::valueChanged),
            ui->sliderQuality, &QSlider::setValue);

    connect(ui->btnDefaults, &QPushButton::clicked, this, &ImageSettingsDialog::onRestoreDefaults);
    connect(ui->btnApply, &QPushButton::clicked, this, [this]()
            {
        emit applyRequested(values());
        accept(); });
    connect(ui->btnClose, &QPushButton::clicked, this, &QDialog::reject);
}

ImageSettingsDialog::~ImageSettingsDialog()
{
    delete ui;
}

void ImageSettingsDialog::setValues(const CameraSettings &settings)
{
    ui->spinBrightness->setValue(qBound(-2, settings.brightness, 2));
    ui->spinContrast->setValue(qBound(-2, settings.contrast, 2));
    ui->spinSaturation->setValue(qBound(-2, settings.saturation, 2));
    ui->spinQuality->setValue(qBound(0, settings.jpegQuality, 63));

    if (settings.wbMode >= 0 && settings.wbMode < ui->comboWbMode->count())
    {
        ui->comboWbMode->setCurrentIndex(settings.wbMode);
    }
    if (settings.specialEffect >= 0 && settings.specialEffect < ui->comboSpecialEffect->count())
    {
        ui->comboSpecialEffect->setCurrentIndex(settings.specialEffect);
    }

    ui->checkColorbar->setChecked(settings.colorbar);
}

CameraSettings ImageSettingsDialog::values() const
{
    CameraSettings s;
    s.brightness = ui->spinBrightness->value();
    s.contrast = ui->spinContrast->value();
    s.saturation = ui->spinSaturation->value();
    s.jpegQuality = ui->spinQuality->value();
    s.wbMode = ui->comboWbMode->currentIndex();
    s.specialEffect = ui->comboSpecialEffect->currentIndex();
    s.colorbar = ui->checkColorbar->isChecked();
    return s;
}

void ImageSettingsDialog::setCapabilities(quint32 caps)
{
    ui->sliderBrightness->setEnabled(caps & ICameraSource::CanSetBrightness);
    ui->spinBrightness->setEnabled(caps & ICameraSource::CanSetBrightness);
    ui->sliderContrast->setEnabled(caps & ICameraSource::CanSetContrast);
    ui->spinContrast->setEnabled(caps & ICameraSource::CanSetContrast);
    ui->sliderSaturation->setEnabled(caps & ICameraSource::CanSetSaturation);
    ui->spinSaturation->setEnabled(caps & ICameraSource::CanSetSaturation);

    const bool quality = (caps & ICameraSource::CanSetJpegQuality) != 0;
    ui->sliderQuality->setEnabled(quality);
    ui->spinQuality->setEnabled(quality);

    ui->comboWbMode->setEnabled(caps & ICameraSource::CanSetWbMode);
    ui->comboSpecialEffect->setEnabled(caps & ICameraSource::CanSetSpecialEffect);
    ui->checkColorbar->setEnabled(caps & ICameraSource::CanSetColorbar);
}

void ImageSettingsDialog::onRestoreDefaults()
{
    setValues(CameraSettings{});
}
