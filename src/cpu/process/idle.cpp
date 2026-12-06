#include <drivers/usb/ohci.hpp>
#include <drivers/hid/i2c_hid.hpp>
#include <interrupts/keyboard.hpp>
#include <cpu/klock.hpp>
#include <cpu/process/sched_lock.hpp>
#include <cpu/percpu.hpp>
#include <time/tsc_timer.hpp>

// Each CPU's idle process. It is entered fresh by a context switch made while
// holding the big kernel lock, so it starts by dropping it: an idle CPU sits in
// hlt without the lock and retakes it for each interrupt (irqHandler).
void isrResetKernelFpuDepth();

extern "C" void idleLoop() {
    // Entered by a switch: let go of the scheduler's lock it handed on.
    SchedLock::unlockAll();
    isrResetKernelFpuDepth();
    KernelLock::releaseAll();
    const bool bootCpu = getPerCPU()->cpuIndex == 0;
    while (true) {
        // Input devices are polled from the boot CPU only (their IRQs are
        // routed there as well); other CPUs just wait for work. Skipped while
        // another CPU holds the lock: the next wake-up polls again.
        // Only when there is something to poll: each look took the lock.
        if (bootCpu && (USBInput::get().needsPoll() || I2CHIDController::get().needsPoll() ||
                        Keyboard::get().needsService(time_get_uptime_ms()))) {
            asm volatile("cli");
            if (KernelLock::tryEnter(KernelLock::kSiteIdlePoll)) {
                USBInput::get().poll();
                I2CHIDController::get().poll();
                Keyboard::get().servicePendingInput();
                KernelLock::leave();
            }
        }
        asm volatile("sti; hlt");
    }
}
