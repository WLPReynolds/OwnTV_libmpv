#pragma once

#include <atomic>
#include <pthread.h>
#include <jni.h>
#include <mpv/client.h>

// struct to hold the mpv_handle and other related data
struct MPVInstance {
    mpv_handle *mpv;
    mpv_handle *shutdown_client = nullptr;
    pthread_t shutdown_thread = 0;
    JavaVM *vm;
    pthread_t event_thread_id;
    std::atomic<bool> event_thread_request_exit;

    jobject javaObject;
    jobject appCtx;
    jobject surface;
};
