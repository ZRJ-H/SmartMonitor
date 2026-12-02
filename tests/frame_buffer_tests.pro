QT += core testlib
QT -= gui
CONFIG += testcase console c++17
TEMPLATE = app
TARGET = frame_buffer_tests

include($$PWD/../opencv_config.pri)
INCLUDEPATH += $$PWD/..

SOURCES += $$PWD/tst_frame_buffer.cpp
HEADERS += $$PWD/../service/latestframebuffer.h
DESTDIR = $$OUT_PWD/bin

win32 {
    opencvDestination = $$absolute_path($$DESTDIR, $$OUT_PWD)
    opencvSource = $$absolute_path($$SMART_MONITOR_OPENCV_BIN)
    !equals(opencvSource, $$opencvDestination) {
        OPENCV_RUNTIME_DLL = $${SMART_MONITOR_OPENCV_BIN}/libopencv_world4140.dll
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_quote($$shell_path($$OPENCV_RUNTIME_DLL)) $$shell_quote($$shell_path($$DESTDIR))
    }
}
