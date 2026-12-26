LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := injector
LOCAL_SRC_FILES := injector.cpp antiban.cpp
LOCAL_LDLIBS := -llog
APP_CPPFLAGS := -O2 -fvisibility=hidden
include $(BUILD_SHARED_LIBRARY)