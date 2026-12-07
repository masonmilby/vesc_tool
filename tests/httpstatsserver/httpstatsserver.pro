QT += core network testlib
QT -= gui

CONFIG += console c++11 testcase
CONFIG -= app_bundle

TEMPLATE = app
TARGET = tst_httpstatsserver

INCLUDEPATH += ../..

SOURCES += tst_httpstatsserver.cpp \
    ../../httpstatsserver.cpp \
    ../../packagertdecoder.cpp

HEADERS += ../../httpstatsserver.h \
    ../../packagertdecoder.h
