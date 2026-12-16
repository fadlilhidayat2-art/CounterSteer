LOCAL_PATH := $(call my-dir)
include $(CLEAR_VARS)
LOCAL_MODULE     := CounterSteer
LOCAL_SRC_FILES  := main.cpp $(patsubst $(LOCAL_PATH)/%,%,$(wildcard $(LOCAL_PATH)/aml/mod/logger.cpp))
LOCAL_C_INCLUDES := $(LOCAL_PATH)/aml $(LOCAL_PATH)/aml/mod
LOCAL_CFLAGS     := -O2 -DNDEBUG
LOCAL_CPPFLAGS   := -std=c++17
LOCAL_LDLIBS     := -llog -ldl
include $(BUILD_SHARED_LIBRARY)
