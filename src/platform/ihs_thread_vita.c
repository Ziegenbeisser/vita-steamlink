/*
 * ihslib threading backend for PS Vita, on top of vitasdk's pthread.
 *
 * Upstream only ships an SDL backend, whose mutexes are recursive. ihslib
 * relies on that (e.g. the disconnect path re-enters the base lock), so the
 * mutexes here are recursive as well.
 */
#include "ihs_thread.h"

#include <pthread.h>
#include <stdlib.h>

/* IHS_BaseLog keeps a 4 KiB buffer on the stack and the RSA path is deep. */
#define IHS_VITA_THREAD_STACK_SIZE (256 * 1024)

struct IHS_Thread {
    pthread_t handle;
    IHS_ThreadFunction *function;
    void *context;
};

struct IHS_Mutex {
    pthread_mutex_t handle;
};

struct IHS_Cond {
    pthread_cond_t handle;
};

static void *ThreadTrampoline(void *arg) {
    IHS_Thread *thread = arg;
    thread->function(thread->context);
    return NULL;
}

IHS_Thread *IHS_ThreadCreate(IHS_ThreadFunction *function, const char *name, void *context) {
    (void) name;
    IHS_Thread *thread = calloc(1, sizeof(IHS_Thread));
    if (thread == NULL) return NULL;
    thread->function = function;
    thread->context = context;
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, IHS_VITA_THREAD_STACK_SIZE);
    int ret = pthread_create(&thread->handle, &attr, ThreadTrampoline, thread);
    pthread_attr_destroy(&attr);
    if (ret != 0) {
        free(thread);
        return NULL;
    }
    return thread;
}

void IHS_ThreadJoin(IHS_Thread *thread) {
    if (thread == NULL) return;
    pthread_join(thread->handle, NULL);
    free(thread);
}

IHS_Mutex *IHS_MutexCreate() {
    IHS_Mutex *mutex = calloc(1, sizeof(IHS_Mutex));
    if (mutex == NULL) return NULL;
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&mutex->handle, &attr);
    pthread_mutexattr_destroy(&attr);
    return mutex;
}

void IHS_MutexDestroy(IHS_Mutex *mutex) {
    if (mutex == NULL) return;
    pthread_mutex_destroy(&mutex->handle);
    free(mutex);
}

bool IHS_MutexLock(IHS_Mutex *mutex) {
    return pthread_mutex_lock(&mutex->handle) == 0;
}

bool IHS_MutexUnlock(IHS_Mutex *mutex) {
    return pthread_mutex_unlock(&mutex->handle) == 0;
}

IHS_Cond *IHS_CondCreate() {
    IHS_Cond *cond = calloc(1, sizeof(IHS_Cond));
    if (cond == NULL) return NULL;
    pthread_cond_init(&cond->handle, NULL);
    return cond;
}

void IHS_CondDestroy(IHS_Cond *cond) {
    if (cond == NULL) return;
    pthread_cond_destroy(&cond->handle);
    free(cond);
}

void IHS_CondSignal(IHS_Cond *cond) {
    pthread_cond_signal(&cond->handle);
}

bool IHS_CondWait(IHS_Cond *cond, IHS_Mutex *mutex) {
    return pthread_cond_wait(&cond->handle, &mutex->handle) == 0;
}
