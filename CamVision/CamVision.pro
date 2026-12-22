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

SOURCES += \
    fpscounter.cpp \
    frameparser.cpp \
    httpcamerasource.cpp \
    imageprocessor.cpp \
    imagesettingsdialog.cpp \
    logger.cpp \
    main.cpp \
    mainwindow.cpp \
    sequencetracker.cpp \
    serialcamerasource.cpp \
    voiceplayer.cpp

HEADERS += \
    BoundedQueue.h \
    camerasettings.h \
    fpscounter.h \
    frameparser.h \
    httpcamerasource.h \
    icamerasource.h \
    imageprocessor.h \
    imagesettingsdialog.h \
    logger.h \
    mainwindow.h \
    sequencetracker.h \
    serialcamerasource.h \
    voiceplayer.h

FORMS += \
    imagesettingsdialog.ui \
    mainwindow.ui

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    Resources.qrc
