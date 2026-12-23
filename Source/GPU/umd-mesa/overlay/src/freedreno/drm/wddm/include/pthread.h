/* pthread mutex/cond subset for freedreno/turnip on Windows (SRW locks via fd_wddm.c). */
#ifndef _TOPAZGPU_PTHREAD_H_
#define _TOPAZGPU_PTHREAD_H_
#include <time.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef void *pthread_t;
typedef struct { void *p; } pthread_mutex_t;
typedef struct { void *p; } pthread_cond_t;
typedef int pthread_mutexattr_t;
typedef int pthread_condattr_t;
#define PTHREAD_MUTEX_INITIALIZER { 0 }
#define PTHREAD_COND_INITIALIZER { 0 }
int fd_wddm_mutex_lock(pthread_mutex_t *m);
int fd_wddm_mutex_unlock(pthread_mutex_t *m);
int fd_wddm_cond_wait(pthread_cond_t *c, pthread_mutex_t *m);
int fd_wddm_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *ts);
int fd_wddm_cond_broadcast(pthread_cond_t *c);
#define pthread_mutex_lock(m) fd_wddm_mutex_lock(m)
#define pthread_mutex_unlock(m) fd_wddm_mutex_unlock(m)
#define pthread_cond_wait(c, m) fd_wddm_cond_wait(c, m)
#define pthread_cond_timedwait(c, m, ts) fd_wddm_cond_timedwait(c, m, ts)
#define pthread_cond_broadcast(c) fd_wddm_cond_broadcast(c)
#define pthread_cond_signal(c) fd_wddm_cond_broadcast(c)
static inline int pthread_mutex_init(pthread_mutex_t *m, const pthread_mutexattr_t *a) { (void)a; if (m) m->p = 0; return 0; }
static inline int pthread_mutex_destroy(pthread_mutex_t *m) { (void)m; return 0; }
static inline int pthread_condattr_init(pthread_condattr_t *a) { if (a) *a = 0; return 0; }
static inline int pthread_condattr_destroy(pthread_condattr_t *a) { (void)a; return 0; }
static inline int pthread_condattr_setclock(pthread_condattr_t *a, int clk) { (void)a; (void)clk; return 0; }
static inline int pthread_cond_init(pthread_cond_t *c, const pthread_condattr_t *a) { (void)a; if (c) c->p = 0; return 0; }
static inline int pthread_cond_destroy(pthread_cond_t *c) { (void)c; return 0; }
#ifdef __cplusplus
}
#endif
#endif
