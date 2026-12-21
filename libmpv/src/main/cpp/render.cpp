#include <jni.h>

#include <mpv/client.h>

#include "jni_utils.h"
#include "log.h"
#include "globals.h"

extern "C" {
    jni_func(jboolean, nativeAttachSurface, jlong instance, jobject surface);
    jni_func(void, nativeDetachSurface, jlong instance);
}

// Returns whether mpv now renders to `surface`. False when the previous surface could not be released
// (mpv refuses `wid` on a core that is shutting down) or mpv refused the new one: the caller must not
// treat the surface as attached, or the picture stays black with nothing reporting it.
jni_func(jboolean, nativeAttachSurface, jlong instance, jobject surface) {
    auto mpv_instance = reinterpret_cast<MPVInstance*>(instance);

    if (mpv_instance->surface) {
        jni_func_name(nativeDetachSurface)(env, obj, instance);
        if (mpv_instance->surface) return JNI_FALSE;
    }
    mpv_instance->surface = env->NewGlobalRef(surface);
    if (!mpv_instance->surface) {
        die(env, "invalid surface provided");
        return JNI_FALSE;
    }

    int64_t wid = reinterpret_cast<intptr_t>(mpv_instance->surface);
    int result = mpv_set_option(mpv_instance->mpv, "wid", MPV_FORMAT_INT64, &wid);
    if (result < 0) {
        ALOGE("mpv_set_option(wid) returned error %s", mpv_error_string(result));
        env->DeleteGlobalRef(mpv_instance->surface);
        mpv_instance->surface = nullptr;
        return JNI_FALSE;
    }
    return JNI_TRUE;
}

jni_func(void, nativeDetachSurface, jlong instance) {
    auto mpv_instance = reinterpret_cast<MPVInstance*>(instance);
    int64_t wid = 0;
    int result = mpv_set_option(mpv_instance->mpv, "wid", MPV_FORMAT_INT64, &wid);
    if (result < 0) {
        ALOGE("mpv_set_option(wid) returned error %s", mpv_error_string(result));
        // The player may still use the old window until shutdown.
        return;
    }

    env->DeleteGlobalRef(mpv_instance->surface);
    mpv_instance->surface = nullptr;
}
