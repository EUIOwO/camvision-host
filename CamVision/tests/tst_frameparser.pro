QT += testlib
QT -= gui

CONFIG += c++17 console
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_frameparser

INCLUDEPATH += \
    .. \
    ../core \
    ../protocol

SOURCES += \
    tst_frameparser.cpp \
    ../protocol/frameparser.cpp \
    ../protocol/sequencetracker.cpp

HEADERS += \
    ../protocol/frameparser.h \
    ../protocol/sequencetracker.h \
    ../core/camerasettings.h \
    ../core/BoundedQueue.h
