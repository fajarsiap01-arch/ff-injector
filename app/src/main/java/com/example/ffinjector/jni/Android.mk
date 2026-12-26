LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE := injector
LOCAL_SRC_FILES := injector.cpp antiban.cpp
LOCAL_LDLIBS := -llog -lc++_shared
LOCAL_CPPFLAGS := -std=c++17
include $(BUILD_SHARED_LIBRARY)
