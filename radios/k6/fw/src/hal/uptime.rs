use crate::hal::clock::SYSCLK_HZ;

const TICK_HZ: u32 = 10_000;
const PSC: u16 = ((SYSCLK_HZ + TICK_HZ / 2) / TICK_HZ - 1) as u16;

pub fn init() {
    let tim = unsafe { &*kd32f328_pac::Tim14::ptr() };
    tim.cr1().write(|w| w.cen().clear_bit());
    tim.psc().write(|w| unsafe { w.bits(PSC.into()) });
    tim.arr().write(|w| unsafe { w.bits(0xFFFF) });
    tim.egr().write(|w| w.ug().set_bit());
    tim.cr1().write(|w| w.cen().set_bit());
}

/// Current tick count, in units of 100us. Wraps every 6.5536s. Every few hundred ms it also asks
/// the watchdog's supervisor (hal::dog), which feeds the IWDG only if the running context has
/// checked in: a clock read never feeds on its own. Not inlined: one copy of the look, not one
/// at every caller.
#[inline(never)]
pub fn now() -> u16 {
    let t = raw();
    crate::hal::dog::tick(t);
    t
}

/// The same count, with no look at the watchdog (hal::dog's own reads)
#[inline(always)]
pub fn raw() -> u16 {
    let tim = unsafe { &*kd32f328_pac::Tim14::ptr() };
    tim.cnt().read().bits() as u16
}
