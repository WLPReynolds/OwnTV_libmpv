#include <jni.h>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <ctime>
#include <clocale>
#include <atomic>

#include <mpv/client.h>

#include <pthread.h>

extern "C" {
    #include <libavcodec/jni.h>
}

#include "log.h"
#include "jni_utils.h"
#include "event.h"
#include "globals.h"

#define ARRAYLEN(a) (sizeof(a)/sizeof(a[0]))

// Update the JNI functions to accept a jlong parameter, which will be a
// pointer to the MPVInstance
extern "C" {
    jni_func(jlong, nativeCreate, jobject thiz, jobject appctx);
    jni_func(void, nativeInit, jlong instance);
    jni_func(void, nativeRequestShutdown, jlong instance);
    jni_func(void, nativeDestroy, jlong instance);
    jni_func(jlong, nativeCommand, jlong instance, jobjectArray jarray);
};

static void prepare_environment(JNIEnv *env, MPVInstance* instance) {
    setlocale(LC_NUMERIC, "C");

    if (env->GetJavaVM(&instance->vm) == JNI_OK && instance->vm)
        av_jni_set_java_vm(instance->vm, nullptr);

    if (instance->appCtx)
        av_jni_set_android_app_ctx(instance->appCtx, nullptr);

    init_methods_cache(env);
}

jni_func(jlong, nativeCreate, jobject thiz, jobject appctx) {
    auto instance = new MPVInstance();
    instance->event_thread_id = 0;
    instance->event_thread_request_exit = false;
    instance->javaObject = env->NewGlobalRef(thiz);
    instance->appCtx = env->NewGlobalRef(appctx);
    prepare_environment(env, instance);

    instance->mpv = mpv_create();
    if (!instance->mpv) {
        env->DeleteGlobalRef(instance->appCtx);
        env->DeleteGlobalRef(instance->javaObject);
        delete instance;
        return 0;
    }

    mpv_request_log_messages(instance->mpv, "terminal-default"); // OwnTV: follow the app's msg-level, not always verbose
    return reinterpret_cast<jlong>(instance);
}

jni_func(void, nativeInit, jlong instance) {
    auto mpv_instance = reinterpret_cast<MPVInstance*>(instance);
    if (!mpv_instance->mpv) {
        die(env, "mpv is not created");
        return;
    }

    if (mpv_initialize(mpv_instance->mpv) < 0) {
        die(env, "mpv init failed");
        return;
    }

    // Create this while the core is responsive. Opening another client during a stall can block.
    mpv_instance->shutdown_client = mpv_create_client(mpv_instance->mpv, nullptr);
    if (!mpv_instance->shutdown_client) {
        die(env, "mpv shutdown client creation failed");
        return;
    }
    mpv_instance->event_thread_request_exit = false;
    if (pthread_create(&mpv_instance->event_thread_id, nullptr, event_thread, mpv_instance) != 0) {
        die(env, "thread create failed");
        return;
    }
    pthread_setname_np(mpv_instance->event_thread_id, "event_thread");
}

static void *terminate_client(void *handle) {
    mpv_terminate_destroy(static_cast<mpv_handle *>(handle));
    return nullptr;
}

jni_func(void, nativeRequestShutdown, jlong instance) {
    auto player = reinterpret_cast<MPVInstance*>(instance);
    if (!player->shutdown_client) return;
    pthread_t worker;
    if (pthread_create(&worker, nullptr, terminate_client, player->shutdown_client) != 0) {
        ALOGE("Unable to start mpv shutdown thread");
        return;
    }
    player->shutdown_thread = worker;
    player->shutdown_client = nullptr;
}

jni_func(void, nativeDestroy, jlong instance) {
    auto mpv_instance = reinterpret_cast<MPVInstance*>(instance);
    if (!mpv_instance->mpv) {
        ALOGV("Cannot destroy mpv: mpv is not initialized");
        return;
    }

    mpv_instance->event_thread_request_exit = true;
    mpv_wakeup(mpv_instance->mpv);

    if (mpv_instance->event_thread_id != 0) {
        pthread_join(mpv_instance->event_thread_id, nullptr);
        mpv_instance->event_thread_id = 0;
    }

    if (mpv_instance->shutdown_thread) {
        // terminate_destroy waits for other strong handles. Release ours before joining it.
        mpv_destroy(mpv_instance->mpv);
        pthread_join(mpv_instance->shutdown_thread, nullptr);
    } else {
        if (mpv_instance->shutdown_client) mpv_destroy(mpv_instance->shutdown_client);
        mpv_terminate_destroy(mpv_instance->mpv);
    }
    if (mpv_instance->surface) {
        env->DeleteGlobalRef(mpv_instance->surface);
        mpv_instance->surface = nullptr;
    }
    env->DeleteGlobalRef(mpv_instance->appCtx);
    env->DeleteGlobalRef(mpv_instance->javaObject);
    delete mpv_instance;
}

jni_func(jlong, nativeCommand, jlong instance, jobjectArray jarray) {
    auto mpv_instance = reinterpret_cast<MPVInstance*>(instance);
    if (!mpv_instance->mpv) {
        ALOGE("Cannot run command: mpv is not initialized");
        return MPV_ERROR_UNINITIALIZED;
    }

    const char *arguments[128] = { nullptr };
    jstring stringRefs[128] = { nullptr };

    int len = env->GetArrayLength(jarray);

    if (len >= ARRAYLEN(arguments)) {
        ALOGE("Cannot run command: too many arguments");
        return MPV_ERROR_INVALID_PARAMETER;
    }

    for (int i = 0; i < len; ++i) {
        stringRefs[i] = (jstring)env->GetObjectArrayElement(jarray, i);
        arguments[i] = env->GetStringUTFChars(stringRefs[i], nullptr);
    }

    jlong status;
    if (len > 0 && !strcmp(arguments[0], "loadfile")) {
        mpv_node result{};
        status = mpv_command_ret(mpv_instance->mpv, arguments, &result);
        if (status >= 0) {
            if (result.format == MPV_FORMAT_NODE_MAP) {
                auto map = result.u.list;
                for (int i = 0; i < map->num; ++i) {
                    if (!strcmp(map->keys[i], "playlist_entry_id") && map->values[i].format == MPV_FORMAT_INT64)
                        status = map->values[i].u.int64;
                }
            }
            mpv_free_node_contents(&result);
        }
    } else {
        status = mpv_command(mpv_instance->mpv, arguments);
    }

    for (int i = 0; i < len; ++i) {
        if (stringRefs[i]) {
            env->ReleaseStringUTFChars(stringRefs[i], arguments[i]);
            env->DeleteLocalRef(stringRefs[i]);
        }
    }
    return status;
}
