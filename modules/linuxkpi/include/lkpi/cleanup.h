/* SPDX-License-Identifier: GPL-2.0 */
/* linux/cleanup.h's classes and guards (scope-based locking), as Linux
 * defines them, for the locks of lkpi/kernel.h. */
#ifndef _LKPI_CLEANUP_H
#define _LKPI_CLEANUP_H

#define DEFINE_CLASS(_name, _type, _exit, _init, _init_args...)                          \
    typedef _type class_##_name##_t;                                                     \
    static inline void class_##_name##_destructor(_type* p) { _type _T = *p; _exit; }    \
    static inline _type class_##_name##_constructor(_init_args) { _type t = _init; return t; }
#define EXTEND_CLASS(_name, ext, _init, _init_args...)                                   \
    typedef class_##_name##_t class_##_name##ext##_t;                                    \
    static inline void class_##_name##ext##_destructor(class_##_name##_t* p) { class_##_name##_destructor(p); } \
    static inline class_##_name##_t class_##_name##ext##_constructor(_init_args) {       \
        class_##_name##_t t = _init; return t; }
#define CLASS(_name, var)                                                                \
    class_##_name##_t var __cleanup(class_##_name##_destructor) = class_##_name##_constructor

#define DEFINE_GUARD(_name, _type, _lock, _unlock)                                       \
    DEFINE_CLASS(_name, _type, if (_T) { _unlock; }, ({ _lock; _T; }), _type _T);        \
    static inline void* class_##_name##_lock_ptr(class_##_name##_t* _T) { return (void*)(unsigned long)*_T; }
#define DEFINE_GUARD_COND(_name, _ext, _condlock)                                        \
    EXTEND_CLASS(_name, _ext, ({ void* _t = _T; if (_T && !(_condlock)) _t = NULL; _t; }), \
                 class_##_name##_t _T)                                                   \
    static inline void* class_##_name##_ext##_lock_ptr(class_##_name##_t* _T) {         \
        return class_##_name##_lock_ptr(_T); }

#define guard(_name) CLASS(_name, __UNIQUE_ID(guard))
#define __guard_ptr(_name) class_##_name##_lock_ptr
#define scoped_guard(_name, args...)                                                     \
    for (CLASS(_name, scope)(args), *_lkpi_done = NULL; __guard_ptr(_name)(&scope) && !_lkpi_done; \
         _lkpi_done = (void*)1)
#define scoped_cond_guard(_name, _fail, args...)                                         \
    for (CLASS(_name, scope)(args), *_lkpi_done = NULL; !_lkpi_done; _lkpi_done = (void*)1) \
        if (!__guard_ptr(_name)(&scope)) _fail; else

#define __DEFINE_UNLOCK_GUARD(_name, _type, _unlock, ...)                               \
    typedef struct { _type* lock; __VA_ARGS__; } class_##_name##_t;                      \
    static inline void class_##_name##_destructor(class_##_name##_t* _T) {              \
        if (_T->lock) { _unlock; } }                                                     \
    static inline void* class_##_name##_lock_ptr(class_##_name##_t* _T) { return _T->lock; }
#define __DEFINE_LOCK_GUARD_1(_name, _type, _lock)                                       \
    static inline class_##_name##_t class_##_name##_constructor(_type* l) {             \
        class_##_name##_t _t = { .lock = l }, *_T = &_t; _lock; return _t; }
#define __DEFINE_LOCK_GUARD_0(_name, _lock)                                              \
    static inline class_##_name##_t class_##_name##_constructor(void) {                 \
        class_##_name##_t _t = { .lock = (void*)1 }, *_T __maybe_unused = &_t; _lock; return _t; }
#define DEFINE_LOCK_GUARD_1(_name, _type, _lock, _unlock, ...)                           \
    __DEFINE_UNLOCK_GUARD(_name, _type, _unlock, __VA_ARGS__)                            \
    __DEFINE_LOCK_GUARD_1(_name, _type, _lock)
#define DEFINE_LOCK_GUARD_0(_name, _lock, _unlock, ...)                                  \
    __DEFINE_UNLOCK_GUARD(_name, void, _unlock, __VA_ARGS__)                             \
    __DEFINE_LOCK_GUARD_0(_name, _lock)

DEFINE_GUARD(mutex, struct mutex*, mutex_lock(_T), mutex_unlock(_T))
DEFINE_LOCK_GUARD_1(spinlock, spinlock_t, spin_lock(_T->lock), spin_unlock(_T->lock))
DEFINE_LOCK_GUARD_1(spinlock_bh, spinlock_t, spin_lock_bh(_T->lock), spin_unlock_bh(_T->lock))
DEFINE_LOCK_GUARD_1(spinlock_irq, spinlock_t, spin_lock_irq(_T->lock), spin_unlock_irq(_T->lock))
DEFINE_LOCK_GUARD_1(spinlock_irqsave, spinlock_t, spin_lock_irqsave(_T->lock, _T->flags),
                    spin_unlock_irqrestore(_T->lock, _T->flags), unsigned long flags)
DEFINE_LOCK_GUARD_0(rcu, rcu_read_lock(), rcu_read_unlock())
DEFINE_LOCK_GUARD_0(preempt, (void)0, (void)0)
DEFINE_LOCK_GUARD_0(irq, (void)0, (void)0)
DEFINE_LOCK_GUARD_0(bh, local_bh_disable(), local_bh_enable())
#endif
