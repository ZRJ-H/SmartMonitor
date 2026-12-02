QT += core sql testlib
CONFIG += testcase console c++17
TEMPLATE = app
TARGET = portable_setup_tests
SOURCES += tst_portable_setup.cpp ../service/backupservice.cpp
HEADERS += ../util/portablesetup.h ../service/backupservice.h
