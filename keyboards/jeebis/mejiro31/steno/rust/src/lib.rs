#![no_std]

use core::{cell::UnsafeCell, panic::PanicInfo};
use mejiro_engine::{
    DelayDisposition, DelayedStrokes, Error, Mode, Session, State, StrokeDelay, Translation,
    delay_disposition,
    ffi::{CEvent, CRule, CTranslation},
    translate_with_rules,
};

// QMK calls this from its single keyboard event loop. Never call it from an ISR.
struct Engine(UnsafeCell<Session<20>>);
unsafe impl Sync for Engine {}
static ENGINE: Engine = Engine(UnsafeCell::new(Session::new()));
struct Delay(UnsafeCell<(StrokeDelay, u8)>);
unsafe impl Sync for Delay {}
static DELAY: Delay = Delay(UnsafeCell::new((StrokeDelay::new(), 0)));

unsafe extern "C" {
    fn mejiro_engine_emit_stroke(raw: *const u8, len: u8);
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_route_stroke(raw: *const u8, len: u8) {
    let Ok(raw) = core::str::from_utf8(unsafe { core::slice::from_raw_parts(raw, len.into()) })
    else {
        return;
    };
    let (ready, releases) = {
        let session = unsafe { &*ENGINE.0.get() };
        let (delay, mask) = unsafe { &mut *DELAY.0.get() };
        let translate = |raw: &str, state| translate_with_rules(raw, state, true, session.rules());
        let releases = *mask != 0
            && delay.depth() != 0
            && delay
                .pending()
                .try_fold(session.state(), |state, pending| {
                    translate(pending, state).map(|t| t.next)
                })
                .and_then(|state| {
                    translate(raw, state).map(|t| {
                        delay_disposition(raw, state, &t) == DelayDisposition::Text
                            && punctuation(&t, *mask)
                    })
                })
                .unwrap_or(false);
        let ready = if releases {
            Ok(delay.flush())
        } else {
            delay.accept(raw, session.state(), translate)
        };
        (ready, releases)
    };
    if let Ok(ready) = ready {
        emit_strokes(ready);
        if releases {
            unsafe { mejiro_engine_emit_stroke(raw.as_ptr(), len) };
        }
    }
}

fn punctuation(translation: &mejiro_engine::Translation, mask: u8) -> bool {
    let mut chars = translation.output.text.as_str().chars().rev();
    let bit = match chars.next() {
        Some(',' | '、' | '，' | '､') => 1,
        Some('.' | '。' | '．' | '｡') => 2,
        Some('!' | '！') => 4,
        Some('?' | '？') => 8,
        _ => return false,
    };
    mask & bit != 0 && (bit > 2 || !chars.next().is_some_and(char::is_numeric))
}

fn emit_strokes(ready: DelayedStrokes) {
    for raw in ready.iter() {
        unsafe { mejiro_engine_emit_stroke(raw.as_ptr(), raw.len() as u8) };
    }
    if ready.flushed_by_enter() {
        unsafe { &mut *ENGINE.0.get() }.break_postfix();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_flush_strokes() {
    let ready = unsafe { &mut *DELAY.0.get() }.0.flush();
    emit_strokes(ready);
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_set_stroke_delay(depth: u8) {
    let (delay, _) = unsafe { &mut *DELAY.0.get() };
    if depth != delay.depth() && delay.set_depth(depth).is_ok() {
        unsafe { &mut *ENGINE.0.get() }.break_postfix();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_set_release_symbols(mask: u8) {
    unsafe { &mut *DELAY.0.get() }.1 = mask;
}

// Copy a flash-resident template directly into the engine. Constructing a
// Session on the stack also needs a second large temporary inside Session::new;
// together those frames exceed the RP2040's 32 KiB process stack at boot.
static INITIAL_SESSION: Session<20> = Session::new();

#[panic_handler]
fn panic(_: &PanicInfo<'_>) -> ! {
    loop {
        core::hint::spin_loop();
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_init() {
    unsafe { *DELAY.0.get() = (StrokeDelay::new(), 0) };
    unsafe { core::ptr::copy_nonoverlapping(&INITIAL_SESSION, ENGINE.0.get(), 1) };
    let session = unsafe { &mut *ENGINE.0.get() };
    session.set_typing_mode(Mode::Romaji).unwrap();
    session.process("#-*").unwrap();
    session.set_postfix(true);
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_set_immediate_sokuon(enabled: bool) {
    unsafe { &mut *ENGINE.0.get() }.set_eager_romaji_sokuon(enabled);
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_set_output_jis(jis: bool) -> bool {
    // SAFETY: The QMK event loop calls this only after stroke processing returns.
    let session = unsafe { &mut *ENGINE.0.get() };
    let mode = if jis { Mode::Jis } else { Mode::Romaji };
    if session.set_typing_mode(mode).is_err() {
        return false;
    }
    session.reset();
    true
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_reset() {
    unsafe { &mut *DELAY.0.get() }.0.clear();
    // Input context boundaries preserve recording; stopping is explicit.
    unsafe { &mut *ENGINE.0.get() }.reset();
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_record_external(
    events: *const mejiro_engine::HidEvent,
    count: usize,
) -> i32 {
    unsafe {
        mejiro_engine::ffi::mejiro_core_session_record_external(
            ENGINE.0.get().cast(),
            events,
            count,
        )
    }
}
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_replayed_external(
    output: *mut mejiro_engine::RecordedEvent,
    capacity: usize,
) -> i32 {
    mejiro_engine::ffi::mejiro_core_session_replayed_external(
        ENGINE.0.get().cast(),
        output,
        capacity,
    )
}
#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_abort_recordings() {
    unsafe { &mut *ENGINE.0.get() }.abort_recordings();
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_process(
    stroke: *const u8,
    len: usize,
    event: *mut CEvent,
) -> i32 {
    let status = unsafe {
        mejiro_engine::ffi::mejiro_core_session_process(ENGINE.0.get().cast(), stroke, len, event)
    };
    if status == 0 {
        let session = unsafe { &mut *ENGINE.0.get() };
        // Commit opposite-hand fallback even for #-*, but keep the IME bridge
        // in the configured output mode. #n in left-hand mode is not a toggle.
        if session.state().mode == Mode::Kana {
            session.process("#-*").unwrap();
        }
    }
    status
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_ack(ticket: u64, units: u32) -> i32 {
    unsafe { &mut *ENGINE.0.get() }
        .acknowledge(ticket, units)
        .map_or(-1, |_| 0)
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_pending_sokuon() -> bool {
    unsafe { &*ENGINE.0.get() }.state().pending_sokuon()
}

// A kana preview supplies the host's deletion metric without changing the
// committed Romaji session. It is only a hint until the adapter emits keys.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_preview_kana(
    stroke: *const u8,
    len: usize,
    output: *mut CTranslation,
) -> i32 {
    if stroke.is_null() || output.is_null() {
        return -1;
    }
    let bytes = unsafe { core::slice::from_raw_parts(stroke, len) };
    let raw = match core::str::from_utf8(bytes) {
        Ok(raw) => raw,
        Err(_) => return -1,
    };
    let mut state: State = unsafe { &*ENGINE.0.get() }.state();
    state.mode = Mode::Kana;
    let result: Translation =
        match translate_with_rules(raw, state, true, unsafe { &*ENGINE.0.get() }.rules()) {
            Ok(value) => value,
            Err(Error::Capacity) => return -2,
            Err(_) => return -1,
        };
    unsafe { output.write(result.into()) };
    0
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_preview(
    stroke: *const u8,
    len: usize,
    output: *mut CTranslation,
) -> i32 {
    if stroke.is_null() || output.is_null() {
        return -1;
    }
    let bytes = unsafe { core::slice::from_raw_parts(stroke, len) };
    let raw = match core::str::from_utf8(bytes) {
        Ok(raw) => raw,
        Err(_) => return -1,
    };
    let result: Translation = match unsafe { &*ENGINE.0.get() }.preview(raw, true) {
        Ok(value) => value,
        Err(Error::Capacity) => return -2,
        Err(_) => return -1,
    };
    unsafe { output.write(result.into()) };
    0
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_is_recording(index: usize) -> bool {
    unsafe { &*ENGINE.0.get() }
        .recording(index)
        .unwrap_or(false)
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_rule_set(rule: *const CRule) -> i32 {
    unsafe { mejiro_engine::ffi::mejiro_core_session_rule_set(ENGINE.0.get().cast(), rule) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_rule_hide(kind: u8, key: *const u8, len: usize) -> i32 {
    unsafe {
        mejiro_engine::ffi::mejiro_core_session_rule_hide(ENGINE.0.get().cast(), kind, key, len)
    }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_rule_clear(kind: u8, key: *const u8, len: usize) -> i32 {
    unsafe {
        mejiro_engine::ffi::mejiro_core_session_rule_clear(ENGINE.0.get().cast(), kind, key, len)
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_rule_count() -> i32 {
    unsafe { mejiro_engine::ffi::mejiro_core_session_rule_count(ENGINE.0.get().cast()) }
}

#[unsafe(no_mangle)]
pub unsafe extern "C" fn mejiro_qmk_rule_get(index: usize, output: *mut CRule) -> i32 {
    unsafe {
        mejiro_engine::ffi::mejiro_core_session_rule_get(ENGINE.0.get().cast(), index, output)
    }
}

#[unsafe(no_mangle)]
pub extern "C" fn mejiro_qmk_rule_clear_all() -> i32 {
    unsafe { mejiro_engine::ffi::mejiro_core_session_rule_clear_all(ENGINE.0.get().cast()) }
}
