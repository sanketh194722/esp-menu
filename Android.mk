LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)

LOCAL_MODULE := menu

LOCAL_SRC_FILES := \
    main.cpp \
    menu.cpp \
    esp.cpp \
    aimbot.cpp \
    imgui/imgui.cpp \
    imgui/imgui_draw.cpp \
    imgui/imgui_widgets.cpp \
    imgui/imgui_tables.cpp \
    imgui/backends/imgui_impl_android.cpp \
    imgui/backends/imgui_impl_opengl3.cpp

LOCAL_C_INCLUDES := \
    $(LOCAL_PATH) \
    $(LOCAL_PATH)/imgui \
    $(LOCAL_PATH)/imgui/backends

LOCAL_LDLIBS := -llog -landroid -lEGL -lGLESv3 -ldl

LOCAL_CPPFLAGS := -std=c++17 -fexceptions -frtti

include $(BUILD_SHARED_LIBRARY)