# qmake command-line variables take precedence over the environment.
isEmpty(SMART_MONITOR_OPENCV_PRI): SMART_MONITOR_OPENCV_PRI = $$(SMART_MONITOR_OPENCV_PRI)
isEmpty(SMART_MONITOR_OPENCV_BIN): SMART_MONITOR_OPENCV_BIN = $$(SMART_MONITOR_OPENCV_BIN)
isEmpty(SMART_MONITOR_OPENCV_PRI): SMART_MONITOR_OPENCV_PRI = E:/opencv/opencv_qt6.pri
isEmpty(SMART_MONITOR_OPENCV_BIN): SMART_MONITOR_OPENCV_BIN = E:/opencv/install/x64/mingw/bin

!include("$$SMART_MONITOR_OPENCV_PRI"): error("Cannot load OpenCV configuration: $$SMART_MONITOR_OPENCV_PRI")
