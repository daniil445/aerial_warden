QT       += core gui \
    network

win32:RC_ICONS = image/icons/aerialwarden_eye_v1.ico

greaterThan(QT_MAJOR_VERSION, 4): QT += core gui widgets openglwidgets

CONFIG += c++17
TRANSLATIONS += translations/aerialwarden_ru_RU.ts
APP_WINDOW_TITLE = "EOS EYE"
APP_TITLE_CONTENT = "$${LITERAL_HASH}define APP_WINDOW_TITLE \"$${APP_WINDOW_TITLE}\""
!write_file($$OUT_PWD/app_title.h, APP_TITLE_CONTENT): error(Cannot write app_title.h)
INCLUDEPATH += $$OUT_PWD
win32:LIBS += -ldwmapi
INCLUDEPATH += $$PWD/motion_controller

# You can make your code fail to compile if it uses deprecated APIs.
# In order to do so, uncomment the following line.
#DEFINES += QT_DISABLE_DEPRECATED_BEFORE=0x060000    # disables all the APIs deprecated before Qt 6.0.0

SOURCES += \
    aisettingsdialog.cpp \
    manualzoomcontroller.cpp \
    interfacelayoutcontroller.cpp \
    telemetry/scale_z_linear_v1.cpp \
    recordingplayer.cpp \
    mainwindow_playback.cpp \
    skyscandialog.cpp \
    joystickcontroller.cpp \
    conn_settings.cpp \
    main.cpp \
    mainwindow.cpp \
    motion_controller/PtzControlWidget.cpp \
    motion_controller/motion_controller.cpp \
    rtspreceiver.cpp \
    streamrecorder.cpp \
    videorecorder.cpp \
    videowidget.cpp

HEADERS += \
    digitalzoom.h \
    rangereading.h \
    mp4sampleindex.h \
    aisettingsdialog.h \
    manualzoomcontroller.h \
    interfacelayoutcontroller.h \
    telemetry/scale_z_projection.h \
    telemetry/scale_z_linear_v1.h \
    recordingtelemetry.h \
    aimetadata.h \
    telemetry/calibratedprojection.h \
    recordingplayer.h \
    skyscandialog.h \
    autozoom.h \
    collapsiblegroups.h \
    joystickcontroller.h \
    UDPReceiver.h \
    UDPSender.h \
    conn_settings.h \
    func_and_structure.h \
    mainwindow.h \
    motion_controller/PtzControlWidget.h \
    motion_controller/motion_controller.h \
    rtspreceiver.h \
    streamrecorder.h \
    videorecorder.h \
    videowidget.h

FORMS += \
    interface_settings.ui \
    conn_settings.ui \
    mainwindow.ui \
    motion_controller/motion_controller.ui

INCLUDEPATH += C:/Dev_department/gstreamer/msvc_x86_64/include/gstreamer-1.0
INCLUDEPATH += C:/Dev_department/gstreamer/msvc_x86_64/include/glib-2.0
INCLUDEPATH += C:/Dev_department/gstreamer/msvc_x86_64/lib/glib-2.0/include


LIBS += -LC:/Dev_department/gstreamer/msvc_x86_64/lib
LIBS += -LC:/Dev_department/gstreamer/msvc_x86_64/bin
#LIBS += -LC:/Dev_department/RTSP_View/RTSP_View
LIBS += -lgstreamer-1.0
LIBS += -lgstrtp-1.0
LIBS += -lgstapp-1.0
LIBS += -lglib-2.0
LIBS += -lgobject-2.0

# Default rules for deployment.
qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /opt/$${TARGET}/bin
!isEmpty(target.path): INSTALLS += target

RESOURCES += \
    telemetry/calibration.qrc \
    img.qrc
