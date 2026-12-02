// Mocap by video, MC1: a lock for the camera and link threads (header only; include after winsock2.h in units that
// use sockets).
#ifndef TLENDER_MOCAP_OS_H
#define TLENDER_MOCAP_OS_H

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef SRWLOCK MocapLock;
#define MOCAP_LOCK_INIT(l) InitializeSRWLock(l)
#define MOCAP_LOCK(l) AcquireSRWLockExclusive(l)
#define MOCAP_UNLOCK(l) ReleaseSRWLockExclusive(l)
#define MOCAP_LOCK_FREE(l) ((void)(l))
#else
#include <pthread.h>
typedef pthread_mutex_t MocapLock;
#define MOCAP_LOCK_INIT(l) pthread_mutex_init(l, NULL)
#define MOCAP_LOCK(l) pthread_mutex_lock(l)
#define MOCAP_UNLOCK(l) pthread_mutex_unlock(l)
#define MOCAP_LOCK_FREE(l) pthread_mutex_destroy(l)
#endif

#endif
