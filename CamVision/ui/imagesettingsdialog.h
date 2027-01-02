#ifndef IMAGESETTINGSDIALOG_H
#define IMAGESETTINGSDIALOG_H

#include <QDialog>

#include "camerasettings.h"
#include "icamerasource.h"

QT_BEGIN_NAMESPACE
namespace Ui {
class ImageSettingsDialog;
}
QT_END_NAMESPACE

class ImageSettingsDialog : public QDialog
{
    Q_OBJECT

public:
    explicit ImageSettingsDialog(QWidget *parent = nullptr);
    ~ImageSettingsDialog();

    void setValues(const CameraSettings &settings);
    CameraSettings values() const;
    void setCapabilities(quint32 caps);

signals:
    void applyRequested(const CameraSettings &settings);

private slots:
    void onRestoreDefaults();

private:
    Ui::ImageSettingsDialog *ui;
};

#endif // IMAGESETTINGSDIALOG_H
