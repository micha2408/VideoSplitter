QT       += widgets network

CONFIG   += c++17
TEMPLATE = app
TARGET   = VideoConverter

SOURCES += \
    Label.cpp \
    RangeSlider.cpp \
    StepSlider.cpp \
    main.cpp \
    VideoWidget.cpp \
    ComfyBgRemover.cpp \
    VideoExporter.cpp \
    FrameExtractor.cpp \
    FrameDrag.cpp \
    SpriteImportDialog.cpp

HEADERS += \
    Label.h \
    RangeSlider.h \
    StepSlider.h \
    VideoWidget.h \
    ComfyBgRemover.h \
    VideoExporter.h \
    FrameExtractor.h \
    FrameDrag.h \
    SpriteImportDialog.h

win32:RC_ICONS = VideoConverter.ico
