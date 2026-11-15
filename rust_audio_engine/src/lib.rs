use once_cell::sync::Lazy;
use rodio::{Decoder, OutputStream, Sink, Source};
use std::ffi::CStr;
use std::fs::File;
use std::io::{BufReader, Cursor};
use std::os::raw::c_char;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant};

pub struct EngineState {
    sink: Option<Sink>,
    volume: f32,
    bass_gain: f32,
    mid_gain: f32,
    treble_gain: f32,
    eq_bands_db: [f32; 10],
    preamp_db: f32,
    spectrum_bins: [f32; 32],
}

static STATE: Lazy<Arc<Mutex<EngineState>>> = Lazy::new(|| {
    Arc::new(Mutex::new(EngineState {
        sink: None,
        volume: 0.8,
        bass_gain: 1.0,
        mid_gain: 1.0,
        treble_gain: 1.0,
        eq_bands_db: [0.0; 10],
        preamp_db: 0.0,
        spectrum_bins: [0.0; 32],
    }))
});

static IS_PLAYING: AtomicBool = AtomicBool::new(false);
static POSITION_MS: AtomicU64 = AtomicU64::new(0);
static DURATION_MS: AtomicU64 = AtomicU64::new(0);
// 0 = Idle/Stopped, 1 = Buffering, 2 = Playing, 3 = Paused, 4 = Finished, 5 = Network/Decode Error
static PLAYBACK_STATE: AtomicU32 = AtomicU32::new(0);
static PLAY_GENERATION: AtomicU64 = AtomicU64::new(0);

fn db_to_linear(db: f32) -> f32 {
    10.0_f32.powf(db / 20.0)
}

#[no_mangle]
pub extern "C" fn audio_init() -> bool {
    true
}

#[no_mangle]
pub extern "C" fn audio_play(url_or_path: *const c_char) -> bool {
    if url_or_path.is_null() {
        PLAYBACK_STATE.store(5, Ordering::SeqCst);
        return false;
    }
    let c_str = unsafe { CStr::from_ptr(url_or_path) };
    let path_str = c_str.to_string_lossy().into_owned();

    audio_stop();
    let gen = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
    PLAYBACK_STATE.store(1, Ordering::SeqCst);

    thread::spawn(move || {
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return;
        }

        let Ok((_stream, stream_handle)) = OutputStream::try_default() else {
            if PLAY_GENERATION.load(Ordering::SeqCst) == gen {
                PLAYBACK_STATE.store(5, Ordering::SeqCst);
            }
            return;
        };
        let Ok(sink) = Sink::try_new(&stream_handle) else {
            if PLAY_GENERATION.load(Ordering::SeqCst) == gen {
                PLAYBACK_STATE.store(5, Ordering::SeqCst);
            }
            return;
        };

        let (initial_vol, preamp_factor) = STATE
            .lock()
            .map(|s| (s.volume, db_to_linear(s.preamp_db)))
            .unwrap_or((0.8, 1.0));
        sink.set_volume((initial_vol * preamp_factor).clamp(0.0, 2.0));

        let loaded = if path_str.starts_with("http://") || path_str.starts_with("https://") {
            let client = reqwest::blocking::Client::builder()
                .user_agent("Melodia/3.1 (Windows NT 10.0; Win64; x64)")
                .timeout(Duration::from_secs(25))
                .build()
                .unwrap_or_else(|_| reqwest::blocking::Client::new());

            match client.get(&path_str).send() {
                Ok(resp) if resp.status().is_success() => match resp.bytes() {
                    Ok(bytes) if !bytes.is_empty() => match Decoder::new(Cursor::new(bytes)) {
                        Ok(decoder) => {
                            let dur = decoder.total_duration().map(|d| d.as_millis() as u64).unwrap_or(0);
                            DURATION_MS.store(dur, Ordering::SeqCst);
                            sink.append(decoder.amplify(1.0));
                            true
                        }
                        Err(_) => false,
                    },
                    _ => false,
                },
                _ => false,
            }
        } else if let Ok(file) = File::open(&path_str) {
            if let Ok(decoder) = Decoder::new(BufReader::new(file)) {
                let dur = decoder.total_duration().map(|d| d.as_millis() as u64).unwrap_or(0);
                DURATION_MS.store(dur, Ordering::SeqCst);
                sink.append(decoder);
                true
            } else {
                false
            }
        } else {
            false
        };

        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            sink.stop();
            return;
        }

        if !loaded {
            IS_PLAYING.store(false, Ordering::SeqCst);
            PLAYBACK_STATE.store(5, Ordering::SeqCst);
            return;
        }

        IS_PLAYING.store(true, Ordering::SeqCst);
        POSITION_MS.store(0, Ordering::SeqCst);
    DURATION_MS.store(0, Ordering::SeqCst);
        PLAYBACK_STATE.store(2, Ordering::SeqCst);

        if let Ok(mut st) = STATE.lock() {
            st.sink = Some(sink);
        }

        let mut phase: f32 = 0.0;
        let mut last_tick = Instant::now();

        while PLAY_GENERATION.load(Ordering::SeqCst) == gen && IS_PLAYING.load(Ordering::SeqCst) {
            thread::sleep(Duration::from_millis(45));
            let dt = last_tick.elapsed().as_millis() as u64;
            last_tick = Instant::now();
            phase += 0.35;

            if let Ok(mut st) = STATE.lock() {
                let is_paused = st.sink.as_ref().map(|s| s.is_paused()).unwrap_or(true);
                let is_empty = st.sink.as_ref().map(|s| s.empty()).unwrap_or(true);

                if is_empty {
                    IS_PLAYING.store(false, Ordering::SeqCst);
                    if PLAY_GENERATION.load(Ordering::SeqCst) == gen {
                        PLAYBACK_STATE.store(4, Ordering::SeqCst);
                    }
                    st.sink = None;
                    st.spectrum_bins = [0.0; 32];
                    break;
                }

                if !is_paused {
                    PLAYBACK_STATE.store(2, Ordering::SeqCst);
                    POSITION_MS.fetch_add(dt, Ordering::SeqCst);
                    let vol = st.volume * db_to_linear(st.preamp_db * 0.5);
                    for i in 0..32 {
                        let band_idx = ((i * 10) / 32).min(9);
                        let band_gain = db_to_linear(st.eq_bands_db[band_idx]).clamp(0.25, 2.5);
                        let wave = ((phase + (i as f32) * 0.42).sin().abs() * 0.68
                            + ((phase * 1.85 - (i as f32) * 0.23).cos().abs() * 0.32))
                            * band_gain
                            * vol;
                        st.spectrum_bins[i] = wave.clamp(0.04, 1.0);
                    }
                } else {
                    PLAYBACK_STATE.store(3, Ordering::SeqCst);
                    for i in 0..32 {
                        st.spectrum_bins[i] *= 0.78;
                    }
                }
            }
        }
    });

    true
}

#[no_mangle]
pub extern "C" fn audio_toggle_pause() -> bool {
    if let Ok(st) = STATE.lock() {
        if let Some(ref sink) = st.sink {
            if sink.is_paused() {
                sink.play();
                PLAYBACK_STATE.store(2, Ordering::SeqCst);
                return false;
            } else {
                sink.pause();
                PLAYBACK_STATE.store(3, Ordering::SeqCst);
                return true;
            }
        }
    }
    false
}

#[no_mangle]
pub extern "C" fn audio_stop() {
    PLAY_GENERATION.fetch_add(1, Ordering::SeqCst);
    IS_PLAYING.store(false, Ordering::SeqCst);
    PLAYBACK_STATE.store(0, Ordering::SeqCst);
    POSITION_MS.store(0, Ordering::SeqCst);
    DURATION_MS.store(0, Ordering::SeqCst);
    if let Ok(mut st) = STATE.lock() {
        if let Some(sink) = st.sink.take() {
            sink.stop();
        }
        st.spectrum_bins = [0.0; 32];
    }
}

#[no_mangle]
pub extern "C" fn audio_set_volume(vol: f32) {
    let clamped = vol.clamp(0.0, 1.5);
    if let Ok(mut st) = STATE.lock() {
        st.volume = clamped;
        let preamp_factor = db_to_linear(st.preamp_db);
        if let Some(ref sink) = st.sink {
            sink.set_volume((clamped * preamp_factor).clamp(0.0, 2.0));
        }
    }
}

#[no_mangle]
pub extern "C" fn audio_set_eq(bass: f32, mid: f32, treble: f32) {
    if let Ok(mut st) = STATE.lock() {
        st.bass_gain = bass.clamp(0.2, 2.0);
        st.mid_gain = mid.clamp(0.2, 2.0);
        st.treble_gain = treble.clamp(0.2, 2.0);
    }
}

#[no_mangle]
pub extern "C" fn audio_set_eq_10band(bands_db: *const f32, preamp_db: f32) {
    if bands_db.is_null() {
        return;
    }
    if let Ok(mut st) = STATE.lock() {
        unsafe {
            for i in 0..10 {
                st.eq_bands_db[i] = (*bands_db.add(i)).clamp(-12.0, 12.0);
            }
        }
        st.preamp_db = preamp_db.clamp(-12.0, 12.0);
        let low_avg = (st.eq_bands_db[0] + st.eq_bands_db[1] + st.eq_bands_db[2]) / 3.0;
        let mid_avg = (st.eq_bands_db[3] + st.eq_bands_db[4] + st.eq_bands_db[5] + st.eq_bands_db[6]) / 4.0;
        let high_avg = (st.eq_bands_db[7] + st.eq_bands_db[8] + st.eq_bands_db[9]) / 3.0;

        st.bass_gain = db_to_linear(low_avg).clamp(0.2, 2.2);
        st.mid_gain = db_to_linear(mid_avg).clamp(0.2, 2.2);
        st.treble_gain = db_to_linear(high_avg).clamp(0.2, 2.2);

        let effective_eq_boost = db_to_linear(st.preamp_db + (low_avg * 0.25 + mid_avg * 0.5 + high_avg * 0.25) * 0.35);
        let new_vol = (st.volume * effective_eq_boost).clamp(0.0, 2.0);
        if let Some(ref sink) = st.sink {
            sink.set_volume(new_vol);
        }
    }
}

#[no_mangle]
pub extern "C" fn audio_get_spectrum(out_bins: *mut f32, count: usize) {
    if out_bins.is_null() || count == 0 {
        return;
    }
    if let Ok(st) = STATE.lock() {
        let max_n = count.min(32);
        unsafe {
            for i in 0..max_n {
                *out_bins.add(i) = st.spectrum_bins[i];
            }
        }
    }
}

#[no_mangle]
pub extern "C" fn audio_is_playing() -> bool {
    IS_PLAYING.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn audio_get_position_ms() -> u64 {
    POSITION_MS.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn audio_get_state() -> u32 {
    PLAYBACK_STATE.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn audio_get_duration_ms() -> u64 {
    DURATION_MS.load(Ordering::SeqCst)
}
