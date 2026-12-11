/* SPDX-License-Identifier: GPL-2.0 */
/* Bit locks under the big kernel lock: the bit is set and cleared, never waited for. */
#ifndef _LKPI_BIT_SPINLOCK_H
#define _LKPI_BIT_SPINLOCK_H
#include <lkpi/lkpi.h>
static inline void bit_spin_lock(int bitnum, unsigned long* addr) { set_bit(bitnum, addr); }
static inline int bit_spin_trylock(int bitnum, unsigned long* addr) { return !test_and_set_bit(bitnum, addr); }
static inline void bit_spin_unlock(int bitnum, unsigned long* addr) { clear_bit(bitnum, addr); }
static inline void __bit_spin_unlock(int bitnum, unsigned long* addr) { clear_bit(bitnum, addr); }
static inline int bit_spin_is_locked(int bitnum, unsigned long* addr) { return test_bit(bitnum, addr); }
#endif
