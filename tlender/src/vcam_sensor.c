// The phone's orientation for the virtual camera (vcam_sensor.h).
#include "vcam_sensor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/looper.h>
#include <math.h>
#include <android/sensor.h>
#include <pthread.h>
#include <time.h>
#include <unistd.h>

#include "../android/tl_android.h"

#ifndef ASENSOR_TYPE_GAME_ROTATION_VECTOR
#define ASENSOR_TYPE_GAME_ROTATION_VECTOR 15
#endif
#ifndef ASENSOR_TYPE_ROTATION_VECTOR
#define ASENSOR_TYPE_ROTATION_VECTOR 11
#endif

struct VcamSensor {
    pthread_t thread;
    volatile int quit;
    volatile int started; // 1 running, -1 failed
    pthread_mutex_t lock;
    float q[4];
    double t;
    bool has;
    int type;
    char name[96];
};

static void* sensor_main(void* arg) {
    VcamSensor* s = arg;
    ASensorManager* mgr = ASensorManager_getInstanceForPackage("com.tlender.mobile");
    const ASensor* sen = mgr ? ASensorManager_getDefaultSensor(mgr, ASENSOR_TYPE_GAME_ROTATION_VECTOR) : NULL;
    int type = ASENSOR_TYPE_GAME_ROTATION_VECTOR;
    if (!sen && mgr) {
        sen = ASensorManager_getDefaultSensor(mgr, ASENSOR_TYPE_ROTATION_VECTOR);
        type = ASENSOR_TYPE_ROTATION_VECTOR;
    }
    ALooper* looper = ALooper_prepare(0);
    ASensorEventQueue* queue = sen ? ASensorManager_createEventQueue(mgr, looper, 1, NULL, NULL) : NULL;
    if (!queue || ASensorEventQueue_enableSensor(queue, sen) < 0) {
        if (queue) ASensorManager_destroyEventQueue(mgr, queue);
        s->started = -1;
        return NULL;
    }
    int min_us = ASensor_getMinDelay(sen);
    ASensorEventQueue_setEventRate(queue, sen, min_us > 10000 ? min_us : 10000); // ~100 Hz
    pthread_mutex_lock(&s->lock);
    s->type = type;
    snprintf(s->name, sizeof s->name, "%s", ASensor_getName(sen) ? ASensor_getName(sen) : "");
    pthread_mutex_unlock(&s->lock);
    s->started = 1;
    while (!s->quit) {
        ALooper_pollOnce(50, NULL, NULL, NULL);
        ASensorEvent ev[16];
        ssize_t n;
        while ((n = ASensorEventQueue_getEvents(queue, ev, 16)) > 0) {
            const ASensorEvent* e = &ev[n - 1]; // the newest
            float x = e->data[0], y = e->data[1], z = e->data[2], w = e->data[3];
            float l2 = x * x + y * y + z * z;
            if (w == 0.0f && l2 < 1.0f) w = sqrtf(1.0f - l2); // old sensors leave w out
            pthread_mutex_lock(&s->lock);
            s->q[0] = w;
            s->q[1] = x;
            s->q[2] = y;
            s->q[3] = z;
            s->t = (double)e->timestamp * 1e-9;
            s->has = true;
            pthread_mutex_unlock(&s->lock);
        }
    }
    ASensorEventQueue_disableSensor(queue, sen);
    ASensorManager_destroyEventQueue(mgr, queue);
    return NULL;
}

VcamSensor* vcam_sensor_open(char* err, int err_cap) {
    VcamSensor* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    pthread_mutex_init(&s->lock, NULL);
    if (pthread_create(&s->thread, NULL, sensor_main, s) != 0) {
        pthread_mutex_destroy(&s->lock);
        free(s);
        if (err && err_cap) snprintf(err, (size_t)err_cap, "thread");
        return NULL;
    }
    for (int i = 0; i < 200 && !s->started; i++) usleep(5000); // up to 1 s for the sensor to answer
    if (s->started != 1) {
        s->quit = 1;
        pthread_join(s->thread, NULL);
        pthread_mutex_destroy(&s->lock);
        free(s);
        if (err && err_cap) snprintf(err, (size_t)err_cap, "sensor");
        return NULL;
    }
    return s;
}

void vcam_sensor_close(VcamSensor* s) {
    if (!s) return;
    s->quit = 1;
    pthread_join(s->thread, NULL);
    pthread_mutex_destroy(&s->lock);
    free(s);
}

bool vcam_sensor_read(VcamSensor* s, float q[4], double* time) {
    if (!s) return false;
    pthread_mutex_lock(&s->lock);
    bool has = s->has;
    if (has) {
        memcpy(q, s->q, sizeof s->q);
        if (time) *time = s->t;
    }
    pthread_mutex_unlock(&s->lock);
    return has;
}

const char* vcam_sensor_name(const VcamSensor* s) { return s ? s->name : ""; }

int vcam_display_rotation(void) {
    JNIEnv* env = tl_android_env();
    jobject act = tl_android_activity();
    if (!env || !act) return 0;
    int rot = 0;
    jclass ac = (*env)->GetObjectClass(env, act);
    jmethodID gwm = ac ? (*env)->GetMethodID(env, ac, "getWindowManager", "()Landroid/view/WindowManager;") : NULL;
    jobject wm = gwm ? (*env)->CallObjectMethod(env, act, gwm) : NULL;
    if (wm) {
        jclass wc = (*env)->GetObjectClass(env, wm);
        jmethodID gd = wc ? (*env)->GetMethodID(env, wc, "getDefaultDisplay", "()Landroid/view/Display;") : NULL;
        jobject d = gd ? (*env)->CallObjectMethod(env, wm, gd) : NULL;
        if (d) {
            jclass dc = (*env)->GetObjectClass(env, d);
            jmethodID gr = dc ? (*env)->GetMethodID(env, dc, "getRotation", "()I") : NULL;
            if (gr) rot = (*env)->CallIntMethod(env, d, gr);
            if (dc) (*env)->DeleteLocalRef(env, dc);
            (*env)->DeleteLocalRef(env, d);
        }
        if (wc) (*env)->DeleteLocalRef(env, wc);
        (*env)->DeleteLocalRef(env, wm);
    }
    if (ac) (*env)->DeleteLocalRef(env, ac);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    return (rot & 3) * 90;
}

#else // the PC: no rotation sensor

struct VcamSensor {
    int unused;
};
VcamSensor* vcam_sensor_open(char* err, int err_cap) {
    if (err && err_cap) snprintf(err, (size_t)err_cap, "none");
    return NULL;
}
void vcam_sensor_close(VcamSensor* s) { free(s); }
bool vcam_sensor_read(VcamSensor* s, float q[4], double* time) {
    (void)s;
    (void)q;
    (void)time;
    return false;
}
const char* vcam_sensor_name(const VcamSensor* s) {
    (void)s;
    return "";
}
int vcam_display_rotation(void) { return 0; }

#endif
