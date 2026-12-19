//! The global keypad lock (c/common/keylock.h, docs/keylock.md; Jeff 2026-12-15): hold `*` on its
//! own for 3 s to lock the keypad on any screen, and again to unlock it, also while a RAM module
//! runs. The state machine is the shared C one (blowfang's C core, MIT); this file is the K6's
//! adapter: its clock, which key is held, what passes while locked and the note on the screen.
//!
//! While locked every keypad key is dropped (the side keys too: side key 1 reruns the last
//! module, which may transmit). PTT and the power knob are no keypad keys and always work. A
//! module's key checks (key_down, key_poll) read "no key" while locked and time the unlock
//! gesture themselves, since the main loop doesn't run under a module. The lock is in RAM only:
//! every boot starts unlocked.

use core::ptr::addr_of_mut;

use crate::device::keypad::KeyId;
use crate::hal::uptime;

/// keylock_t (c/common/keylock.h), field for field
#[repr(C)]
struct KeyLock {
    t0: u32,
    seen: u32,
    auto_ms: u32,
    hold_ms: u16,
    locked: u8,
    timing: u8,
    eat: u8,
}

extern "C" {
    fn keylock_init(k: *mut KeyLock, hold_ms: u32);
    fn keylock_poll(k: *mut KeyLock, now_ms: u32, lock_down: i32, other_down: i32) -> u32;
    fn keylock_auto(k: *mut KeyLock, now_ms: u32, ms: u32);
}

const LOCKED: u32 = 1;
const DROP: u32 = 2;
const FLIP: u32 = 4;
const AUTO: u32 = 8;

/// the K6's hold time: the shared default (the per-model hook is this number and the key below)
const HOLD_MS: u32 = 3000;
/// the K6's lock key
const LOCK_KEY: KeyId = KeyId::Asterisk;
/// how long the screen note stays up after a flip or a dropped key
const NOTE_MS: u32 = 2000;

#[derive(Clone, Copy, PartialEq, Eq)]
pub enum Note {
    None,
    Locked,
    Unlocked,
    /// a key pressed while locked: how to unlock
    Hint,
}

struct State {
    k: KeyLock,
    /// a 32-bit 100 us clock built from uptime's 16-bit one (it wraps every 6.5 s)
    last: u16,
    ticks: u32,
    note: Note,
    note_t0: u32,
    redraw: bool,
    ready: bool,
}

static mut STATE: State = State {
    k: KeyLock {
        t0: 0,
        seen: 0,
        auto_ms: 0,
        hold_ms: 0,
        locked: 0,
        timing: 0,
        eat: 0,
    },
    last: 0,
    ticks: 0,
    note: Note::None,
    note_t0: 0,
    redraw: false,
    ready: false,
};

fn state() -> &'static mut State {
    // SAFETY: the main loop and the module calls it makes run on one thread, never in an interrupt
    let s = unsafe { &mut *addr_of_mut!(STATE) };
    if !s.ready {
        unsafe { keylock_init(&mut s.k, HOLD_MS) };
        s.last = uptime::now();
        s.ready = true;
    }
    s
}

fn now_ms(s: &mut State) -> u32 {
    let t = uptime::now();
    s.ticks = s.ticks.wrapping_add(t.wrapping_sub(s.last) as u32);
    s.last = t;
    s.ticks / 10
}

/// One keypad scan's fact in, the drop decision out: `held` is the key the scan sees (the K6's
/// scan reports one key at a time, so a chord shows as whichever key it reaches first).
/// Returns true when this scan's key events are to be dropped.
pub fn poll(held: Option<KeyId>) -> bool {
    let s = state();
    let ms = now_ms(s);
    let lock_down = held == Some(LOCK_KEY);
    let other_down = held.is_some() && !lock_down;
    let r = unsafe { keylock_poll(&mut s.k, ms, lock_down as i32, other_down as i32) };
    if r & FLIP != 0 {
        let locked = r & LOCKED != 0;
        show(s, ms, if locked { Note::Locked } else { Note::Unlocked });
        rl!(
            "K6 KEYLOCK {}{}",
            if locked { "locked" } else { "unlocked" },
            if r & AUTO != 0 { " auto" } else { "" }
        );
    }
    if s.note != Note::None && ms.wrapping_sub(s.note_t0) >= NOTE_MS {
        s.note = Note::None;
        s.redraw = true;
    }
    r & DROP != 0
}

/// A key event the lock dropped: a new press while locked shows how to unlock
pub fn dropped(press: bool) {
    let s = state();
    if press && s.k.locked != 0 && s.k.eat == 0 {
        let ms = s.ticks / 10;
        show(s, ms, Note::Hint);
    }
}

fn show(s: &mut State, ms: u32, n: Note) {
    s.note = n;
    s.note_t0 = ms;
    s.redraw = true;
}

/// One scan's gate, for every loop that polls the keypad (the main loop, a message playing, the
/// help viewer): call it after `keypad.poll` with the held key; true = drop this scan's events.
/// A flip's last Release is dropped too (the scan that sees every key up)
pub fn gate(held: Option<KeyId>) -> bool {
    let was = dropping();
    poll(held) || was
}

/// A module's key check (key_down, key_poll), which the main loop doesn't see: the lock runs
/// here too (the hold toggles it and the auto-lock locks it under a module as on any screen),
/// and while the keypad is locked the module reads "no key". `scan` is the full keypad scan
/// (~60 us), made only while a key is down. None: the module reads the keys as they are
pub fn module_check(any: bool, scan: impl FnOnce() -> Option<KeyId>) -> Option<bool> {
    let held = if any { scan() } else { None };
    if poll(held) {
        Some(false)
    } else {
        None
    }
}

// ---- the auto-lock (level 18; Jeff 2026-12-18/19): no key for its time while unlocked locks
// the keypad. Its seconds live in Aura's settings record, byte 4 (Settings::key_auto_lock,
// Aura's keyAutoLock, which no pager image used): 0 = never chosen, the default 10 s
// (Jeff: "automatically lock the keypad again ten seconds later"); 255 = off; else seconds.

/// the longest auto-lock the setting takes, s
pub const AUTO_MAX_S: u32 = 120;
const AUTO_DEFAULT_S: u32 = 10;
const AUTO_OFF: u8 = 255;

/// The saved byte's seconds (0: off)
/// level 19: is the keypad locked now (a module's key_locked)
pub fn locked() -> bool {
    state().k.locked != 0
}

pub fn auto_secs(code: u8) -> u32 {
    match code {
        0 => AUTO_DEFAULT_S,
        AUTO_OFF => 0,
        c => (c as u32).min(AUTO_MAX_S),
    }
}

/// Seconds (0 off) to the saved byte
pub fn auto_code(secs: u32) -> u8 {
    if secs == 0 {
        AUTO_OFF
    } else {
        secs.min(AUTO_MAX_S) as u8
    }
}

/// The auto-lock's time (0 off), counted from now: the saved setting at boot, the SETTINGS
/// module's choice
pub fn set_auto(secs: u32) {
    let s = state();
    let ms = now_ms(s);
    unsafe { keylock_auto(&mut s.k, ms, secs.min(AUTO_MAX_S) * 1000) };
}

/// The note to draw over the top row, if any
pub fn note() -> Note {
    state().note
}

/// True once after the note changed: the screen needs drawing again
pub fn take_redraw() -> bool {
    let s = state();
    core::mem::replace(&mut s.redraw, false)
}

/// For a module's key checks: whether the keypad is locked (or a flip's keys are still down),
/// in which case the caller scans for the lock key and reports "no key"
pub fn dropping() -> bool {
    let s = state();
    s.k.locked != 0 || s.k.eat != 0
}

/// The note's text, in the 5x7 font's caps
pub fn note_text(n: Note) -> &'static str {
    match n {
        Note::Locked => "KEYS LOCKED",
        Note::Unlocked => "KEYS UNLOCKED",
        Note::Hint => "LOCKED: HOLD * 3 S",
        Note::None => "",
    }
}
