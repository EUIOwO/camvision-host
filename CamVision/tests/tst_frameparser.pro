QT += testlib
QT -= gui

CONFIG += c++17 console
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_frameparser

INCLUDEPATH += ..

SOURCES += \
    tst_frameparser.cpp \
    ../frameparser.cpp \
    ../sequencetracker.cpp

HEADERS += \
    ../frameparser.h \
    ../camerasettings.h \
    ../sequencetracker.h \
    ../boundedqueue.h
