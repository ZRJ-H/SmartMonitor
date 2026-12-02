QT += core gui widgets multimedia multimediawidgets sql testlib
CONFIG += testcase console c++17
TEMPLATE = app
TARGET = local_analysis_tests
include($$PWD/../opencv_config.pri)
SOURCES += tst_local_analysis.cpp ../service/analysis/analysisservice.cpp ../service/analysis/analysisworker.cpp ../view/analysis/analysispage.cpp
HEADERS += ../service/analysis/analysisservice.h ../service/analysis/analysisworker.h ../view/analysis/analysispage.h ../service/inferencebudget.h
