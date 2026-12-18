//! The permanent watchdog (c/common/wdog.h, docs/watchdog.md; Jeff 2026-12-17: "I prefer the
//! permanent watchdog included in base firmware for all radios"). The supervisor's state machine
//! is the shared C one (blowfang's C core, MIT); this file is the K6's adapter: the IWDG, the
//! clock and where the K6 checks in.
//!
//! - The IWDG starts at boot and never stops (only a reset stops it): LSI (~40 kHz) / 256,
//!   reload 4095, about 26 s (17-35 s over the LSI's spread). It is the net for a CPU that runs
//!   nothing at all: a fault at rest drops into the bootloader's HardFault `b .`, which froze the
//!   radio until a battery pull (2026-12-16, 12-17 13:02Z).
//! - Only `service` feeds it, and only when the supervisor says every check-in is fresh. The
//!   check-ins: the main loops going round, a keypad scan, a cable frame, and while a RAM module
//!   runs, every base API call but the clock reads and waits (ms, ticks, delay_us). A module
//!   that goes 13 s without one is a greedy module or a failure (Jeff 2026-12-17): the radio
//!   notes it and reboots at once. So does a base loop quiet for 13 s, or a key-up or coded
//!   session past the time it declared (`busy`).
//! - `service` runs from uptime::now (at most every 200 ms, thread mode only, never from an
//!   interrupt), so a loop that reads the clock and does nothing else is caught too; the clock
//!   read never feeds on its own.
//! - After any reset the bootloader runs with the IWDG stopped (only the app starts it), so a
//!   flash through the bootloader's UPDATE window is never cut short.
//! - Not in the `lean` images (the one-time codebook installers): no room, no modules.

#![cfg_attr(feature = "lean", allow(dead_code))]

#[cfg(not(feature = "lean"))]
use core::ptr::addr_of_mut;
#[cfg(not(feature = "lean"))]
use core::sync::atomic::{AtomicU32, Ordering};

/// wdog_t (c/common/wdog.h), field for field
#[repr(C)]
struct Wdog {
    at: u32,
    busy_until: u32,
    late_ms: u32,
    win_ms: [u16; 2],
    who: u8,
    seen: u8,
    busy: u8,
    late: u8,
}

#[cfg(not(feature = "lean"))]
extern "C" {
    fn wdog_init(w: *mut Wdog, now_ms: u32, base_ms: u32, mod_ms: u32);
    fn wdog_who(w: *mut Wdog, now_ms: u32, who: u32);
    fn wdog_busy(w: *mut Wdog, now_ms: u32, ms: u32) -> u32;
    fn wdog_busy_end(w: *mut Wdog, now_ms: u32, token: u32);
    fn wdog_service(w: *mut Wdog, now_ms: u32) -> u32;
}

const WDOG_BASE: u32 = 0;
const WDOG_MOD: u32 = 1;

const IWDG_KR: u32 = 0x4000_3000;
const IWDG_PR: u32 = 0x4000_3004;
const IWDG_RLR: u32 = 0x4000_3008;
const RCC_CSR: u32 = 0x4002_1024;
/// RCC_CSR RMVF: clear the reset flags
const CSR_RMVF: u32 = 1 << 24;
/// IWDG_PR 6: LSI / 256
const PR_DIV256: u32 = 6;
/// how often uptime::now asks the supervisor (100 us ticks): 200 ms
const SERVICE_TICKS: u16 = 2000;

#[cfg(not(feature = "lean"))]
static mut W: Wdog = Wdog {
    at: 0,
    busy_until: 0,
    late_ms: 0,
    win_ms: [0; 2],
    who: 0,
    seen: 0,
    busy: 0,
    late: 0,
};
/// 1 once `start` ran: nothing feeds or checks before it
#[cfg(not(feature = "lean"))]
static mut LIVE: bool = false;
/// uptime's 16-bit ticks at the last service, and the 32-bit sum of them
#[cfg(not(feature = "lean"))]
static mut LAST: u16 = 0;
#[cfg(not(feature = "lean"))]
static mut TICKS: u32 = 0;
/// RCC_CSR as the boot found it (the reset flags), for the boot report
#[cfg(not(feature = "lean"))]
static BOOT_CSR: AtomicU32 = AtomicU32::new(0);
/// the boot's allowance (`start` to `booted`)
#[cfg(not(feature = "lean"))]
const BOOT_MS: u32 = 60_000;
#[cfg(not(feature = "lean"))]
static mut BOOT_TOKEN: u32 = 0;
#[cfg(not(feature = "lean"))]
static mut BOOTING: bool = false;
/// the base's key-up as a busy operation: its token, 0 = none
#[cfg(not(feature = "lean"))]
static mut TX_TOKEN: u32 = 0;
#[cfg(not(feature = "lean"))]
static mut TX_BUSY: bool = false;

fn wr(a: u32, v: u32) {
    unsafe { core::ptr::write_volatile(a as *mut u32, v) }
}
fn rd(a: u32) -> u32 {
    unsafe { core::ptr::read_volatile(a as *const u32) }
}

#[cfg(not(feature = "lean"))]
fn w() -> *mut Wdog {
    addr_of_mut!(W)
}

/// Thread mode (IPSR 0): an interrupt never services or feeds
#[cfg(not(feature = "lean"))]
#[inline(always)]
fn thread_mode() -> bool {
    let ipsr: u32;
    unsafe { core::arch::asm!("mrs {}, IPSR", out(reg) ipsr, options(nomem, nostack, preserves_flags)) };
    ipsr & 0x3F == 0
}

/// The supervisor's clock: uptime's 16-bit ticks summed (a gap over 6.5 s between looks counts
/// short, which only ever makes it later to complain; the IWDG is the net under that)
#[cfg(not(feature = "lean"))]
fn now_ms(t: u16) -> u32 {
    unsafe {
        TICKS = TICKS.wrapping_add(t.wrapping_sub(LAST) as u32);
        LAST = t;
        TICKS / 10
    }
}

/// Start the IWDG and the supervisor: first thing in main
#[cfg(not(feature = "lean"))]
pub fn start() {
    BOOT_CSR.store(rd(RCC_CSR), Ordering::Relaxed);
    wr(RCC_CSR, rd(RCC_CSR) | CSR_RMVF);
    wr(IWDG_KR, 0xCCCC); // start (the LSI comes on with it)
    wr(IWDG_KR, 0x5555); // PR and RLR writable
    wr(IWDG_PR, PR_DIV256);
    wr(IWDG_RLR, 0xFFF);
    wr(IWDG_KR, 0xAAAA);
    let t = crate::hal::uptime::raw();
    unsafe {
        LAST = t;
        TICKS = 0;
        wdog_init(w(), 0, 0, 0);
        // the boot itself (the screen, the SPI codebook checks, the App) has no loop to check in
        // from: up to BOOT_MS, then `booted` hands over to the main loop's check-ins
        BOOT_TOKEN = wdog_busy(w(), 0, BOOT_MS);
        BOOTING = true;
        LIVE = true;
    }
}

/// The main loop starts: the boot's allowance ends
pub fn booted() {
    #[cfg(not(feature = "lean"))]
    unsafe {
        if BOOTING {
            BOOTING = false;
            busy_end(BOOT_TOKEN);
        }
    }
}
#[cfg(feature = "lean")]
pub fn start() {}

/// The running context made progress (the base's loops, or a module's base API call): one store,
/// behind one call (30-odd callers)
#[inline(never)]
pub fn seen() {
    #[cfg(not(feature = "lean"))]
    unsafe {
        (*w()).seen = 1
    };
}

/// A check-in from a loop that doesn't read the clock (the cable session): seen, then the
/// supervisor if its time has come
#[inline(never)]
pub fn alive() {
    seen();
    tick(crate::hal::uptime::raw());
}

/// From uptime::now: the supervisor every SERVICE_TICKS
#[inline(always)]
pub fn tick(t: u16) {
    #[cfg(not(feature = "lean"))]
    if t.wrapping_sub(unsafe { LAST }) >= SERVICE_TICKS {
        service(t);
    }
    #[cfg(feature = "lean")]
    let _ = t;
}

/// The one place the IWDG is fed: only when the supervisor says so
#[cfg(not(feature = "lean"))]
#[inline(never)]
fn service(t: u16) {
    if !unsafe { LIVE } || !thread_mode() {
        return;
    }
    let ms = now_ms(t);
    let late = unsafe { wdog_service(w(), ms) };
    if late == 0 {
        wr(IWDG_KR, 0xAAAA);
        return;
    }
    let quiet = unsafe { (*w()).late_ms };
    crate::hal::txdog::dog_late(late, quiet)
}

/// A RAM module starts (true) or the base takes over again (false)
pub fn module(on: bool) {
    #[cfg(not(feature = "lean"))]
    unsafe {
        if LIVE {
            let ms = now_ms(crate::hal::uptime::raw());
            wdog_who(w(), ms, if on { WDOG_MOD } else { WDOG_BASE });
        }
    }
    #[cfg(feature = "lean")]
    let _ = on;
}

/// The base starts something that may run `ms` with no check-ins (a coded session); returns the
/// token for `busy_end`
pub fn busy(ms: u32) -> u32 {
    #[cfg(not(feature = "lean"))]
    unsafe {
        if LIVE {
            return wdog_busy(w(), now_ms(crate::hal::uptime::raw()), ms);
        }
    }
    let _ = ms;
    0
}

pub fn busy_end(token: u32) {
    #[cfg(not(feature = "lean"))]
    unsafe {
        if LIVE {
            wdog_busy_end(w(), now_ms(crate::hal::uptime::raw()), token);
        }
    }
    let _ = token;
}

/// A key-up (hal::txdog keyed*): busy for its limit and a little more (txdog's own clock ends an
/// overlong key-up first); `unkeyed` ends it. Once per key-up, however often the limit changes
#[cfg(not(feature = "lean"))]
pub fn keyed(limit_ms: u32) {
    unsafe {
        if LIVE && !TX_BUSY {
            TX_TOKEN = busy(limit_ms.saturating_add(10_000));
            TX_BUSY = true;
        }
    }
}

#[cfg(not(feature = "lean"))]
pub fn unkeyed() {
    unsafe {
        if TX_BUSY {
            TX_BUSY = false;
            busy_end(TX_TOKEN);
        }
    }
}

/// The boot report's line: `K6 WDOG on csr=` (RCC_CSR's reset flags as the boot found them:
/// bit 29 IWDGRSTF is the IWDG's reset, bit 28 SFTRSTF a software one)
pub fn report() {
    #[cfg(not(feature = "lean"))]
    {
        let csr = BOOT_CSR.load(Ordering::Relaxed);
        let on = if unsafe { LIVE } { "on" } else { "OFF" };
        rl!("K6 WDOG {} csr={:08x}{}", on, csr, if csr & (1 << 29) != 0 { " iwdg-reset" } else { "" });
    }
}
