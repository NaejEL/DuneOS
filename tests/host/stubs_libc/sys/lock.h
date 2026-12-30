#pragma once
/* The names of PicoLibc's sys/lock.h and of ESP-IDF's additions to it. */
typedef struct __lock *_LOCK_T;
typedef _LOCK_T        _lock_t;
void _lock_init(_lock_t *l);
void _lock_init_recursive(_lock_t *l);
void _lock_close(_lock_t *l);
void _lock_close_recursive(_lock_t *l);
void _lock_acquire(_lock_t *l);
void _lock_acquire_recursive(_lock_t *l);
int  _lock_try_acquire(_lock_t *l);
int  _lock_try_acquire_recursive(_lock_t *l);
void _lock_release(_lock_t *l);
void _lock_release_recursive(_lock_t *l);
void __retarget_lock_init(_LOCK_T *l);
void __retarget_lock_init_recursive(_LOCK_T *l);
void __retarget_lock_close(_LOCK_T l);
void __retarget_lock_close_recursive(_LOCK_T l);
void __retarget_lock_acquire(_LOCK_T l);
void __retarget_lock_acquire_recursive(_LOCK_T l);
int  __retarget_lock_try_acquire(_LOCK_T l);
int  __retarget_lock_try_acquire_recursive(_LOCK_T l);
void __retarget_lock_release(_LOCK_T l);
void __retarget_lock_release_recursive(_LOCK_T l);
