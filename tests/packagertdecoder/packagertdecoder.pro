QT += core testlib
QT -= gui

CONFIG += console c++11 testcase
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_packagertdecoder

INCLUDEPATH += ../..

SOURCES += tst_packagertdecoder.cpp \
    ../../packagertdecoder.cpp

HEADERS += ../../packagertdecoder.h
