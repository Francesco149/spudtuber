// thread.h - threads, locks and events, as thin as possible
#pragma once
#include "base.h"
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef HANDLE Thread;
typedef SRWLOCK Mutex;
#define MUTEX_INIT SRWLOCK_INIT
static inline void mutex_lock(Mutex* m) { AcquireSRWLockExclusive(m); }
static inline void mutex_unlock(Mutex* m) { ReleaseSRWLockExclusive(m); }
typedef struct ThreadStart { void (*fn)(void*); void* arg; } ThreadStart;
static inline DWORD WINAPI thread_entry(LPVOID p) { ThreadStart s = *(ThreadStart*)p; free(p); s.fn(s.arg); return 0; }
static inline bool thread_start(Thread* t, void (*fn)(void*), void* arg) {
    ThreadStart* s = (ThreadStart*)xmalloc(sizeof *s);
    s->fn = fn; s->arg = arg;
    *t = CreateThread(NULL, 0, thread_entry, s, 0, NULL);
    if (!*t) free(s);
    return *t != NULL;
}
static inline void thread_join(Thread* t) { if (*t) { WaitForSingleObject(*t, INFINITE); CloseHandle(*t); *t = NULL; } }
static inline void sleep_ms(int ms) { Sleep((DWORD)ms); }
#else
#include <pthread.h>
#include <unistd.h>
typedef struct Thread { pthread_t t; bool on; } Thread;
typedef pthread_mutex_t Mutex;
#define MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
static inline void mutex_lock(Mutex* m) { pthread_mutex_lock(m); }
static inline void mutex_unlock(Mutex* m) { pthread_mutex_unlock(m); }
typedef struct ThreadStart { void (*fn)(void*); void* arg; } ThreadStart;
static inline void* thread_entry(void* p) { ThreadStart s = *(ThreadStart*)p; free(p); s.fn(s.arg); return NULL; }
static inline bool thread_start(Thread* t, void (*fn)(void*), void* arg) {
    ThreadStart* s = (ThreadStart*)xmalloc(sizeof *s);
    s->fn = fn; s->arg = arg;
    t->on = pthread_create(&t->t, NULL, thread_entry, s) == 0;
    if (!t->on) free(s);
    return t->on;
}
static inline void thread_join(Thread* t) { if (t->on) pthread_join(t->t, NULL); t->on = false; }
static inline void sleep_ms(int ms) { usleep((useconds_t)ms * 1000); }
#endif
