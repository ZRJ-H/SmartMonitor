QT += core testlib
CONFIG += testcase console c++17
TEMPLATE = app
TARGET = detection_postprocess_tests
include($$PWD/../opencv_config.pri)
SOURCES += tst_detection_postprocess.cpp
HEADERS += ../service/detectionworker.h ../service/ortgpusession.h
