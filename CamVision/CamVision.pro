QT       += core gui
QT       += network
QT       += serialport

greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

CONFIG += c++17
CONFIG += compile_commands_json
CONFIG += thread

# The following define makes your compiler emit warnings if you use
# any Qt feature that has been marked deprecated (the exact warnings
# depend on your compiler). Please consult the documentation of the
# deprecated API in order to know how to port your code away from it.
DEFINES += QT_DEPRECATED_WARNINGS

# You can also make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
# You can also select to disable deprecated APIs only up to a certain version of Qt.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

# 按功能分目录，所有头文件保持原名包含
INCLUDEPATH += \
    $$PWD/core \
    $$PWD/protocol \
    $$PWD/camera \
    $$PWD/vision \
    $$PWD/ui

SOURCES += \
    main.cpp \
    core/fpscounter.cpp \
    core/logger.cpp \
    protocol/frameparser.cpp \
    protocol/sequencetracker.cpp \
    camera/icamerasource.cpp \
    camera/serialcamerasource.cpp \
    camera/httpcamerasource.cpp \
    vision/imageprocessor.cpp \
    vision/voiceplayer.cpp \
    ui/mainwindow.cpp \
    ui/videowidget.cpp \
    ui/toggleswitch.cpp \
    ui/imagesettingsdialog.cpp \
    ui/peopledialog.cpp \
    ui/ledcalibrationdialog.cpp

HEADERS += \
    core/BoundedQueue.h \
    core/camerasettings.h \
    core/fpscounter.h \
    core/logger.h \
    protocol/frameparser.h \
    protocol/sequencetracker.h \
    camera/icamerasource.h \
    camera/serialcamerasource.h \
    camera/httpcamerasource.h \
    vision/imageprocessor.h \
    vision/voiceplayer.h \
    ui/mainwindow.h \
    ui/videowidget.h \
    ui/toggleswitch.h \
    ui/imagesettingsdialog.h \
    ui/peopledialog.h \
    ui/ledcalibrationdialog.h

FORMS += \
    ui/mainwindow.ui \
    ui/imagesettingsdialog.ui \
    ui/peopledialog.ui \
    ui/ledcalibrationdialog.ui

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    Resources.qrc
