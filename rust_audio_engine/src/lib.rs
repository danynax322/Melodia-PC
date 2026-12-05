use once_cell::sync::Lazy;
use rodio::{Decoder, OutputStream, Sink, Source};
use rustfft::{num_complex::Complex, FftPlanner};
use std::collections::VecDeque;
use std::ffi::CStr;
use std::fs::File;
use std::io::{self, BufReader, Cursor, Read, Seek, SeekFrom};
use std::os::raw::c_char;
use std::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::{Duration, Instant};

pub const EQ_BAND_FREQS_HZ: [f32; 10] = [
    31.25, 62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0,
];
const EQ_DEFAULT_Q: f32 = 1.4142135;
const STREAM_RING_WINDOW_BYTES: usize = 512 * 1024;
const INITIAL_PREBUFFER_BYTES: usize = 96 * 1024;
const PCM_RING_CAPACITY_SAMPLES: usize = 192_000;
const PCM_BLOCK_FRAMES: usize = 512;
const FFT_WINDOW_SIZE: usize = 2048;
const FFT_HOP_SIZE: usize = 512;
const SPECTRUM_BIN_COUNT: usize = 32;

#[derive(Clone, Copy, Debug, PartialEq)]
pub struct BiquadCoeffs {
    pub b0: f32,
    pub b1: f32,
    pub b2: f32,
    pub a1: f32,
    pub a2: f32,
}

impl BiquadCoeffs {
    pub const fn identity() -> Self {
        Self { b0: 1.0, b1: 0.0, b2: 0.0, a1: 0.0, a2: 0.0 }
    }

    pub fn peaking_eq(sample_rate: f32, freq_hz: f32, q: f32, gain_db: f32) -> Self {
        let clamped_gain = gain_db.clamp(-12.0, 12.0);
        if clamped_gain.abs() < 0.01 {
            return Self::identity();
        }
        let sr = sample_rate.max(8000.0);
        let max_freq = (sr * 0.45).max(100.0);
        let f0 = freq_hz.clamp(20.0, max_freq);
        let a = 10.0_f32.powf(clamped_gain / 40.0);
        let w0 = 2.0 * std::f32::consts::PI * f0 / sr;
        let cos_w0 = w0.cos();
        let sin_w0 = w0.sin();
        let alpha = sin_w0 / (2.0 * q.max(0.1));

        let b0 = 1.0 + alpha * a;
        let b1 = -2.0 * cos_w0;
        let b2 = 1.0 - alpha * a;
        let a0 = 1.0 + alpha / a;
        let a1 = -2.0 * cos_w0;
        let a2 = 1.0 - alpha / a;

        Self {
            b0: b0 / a0,
            b1: b1 / a0,
            b2: b2 / a0,
            a1: a1 / a0,
            a2: a2 / a0,
        }
    }
}

/// Topology-Preserving Transform State-Variable Filter (Cytomic / Andy Simper Peaking EQ) in f64.
/// Caches SVF coefficients when gain is stationary, tracks integrator states without discontinuities,
/// and guarantees bit-exact passthrough when neutral.
#[derive(Clone, Copy, Debug)]
pub struct TptPeakingBand {
    g: f64,
    inv_q: f64,
    current_gain_db: f64,
    target_gain_db: f64,
    step_db: f64,
    steps_left: u32,
    a1: f64,
    a2: f64,
    a3: f64,
    m1: f64,
    ic1eq: f64,
    ic2eq: f64,
}

impl TptPeakingBand {
    pub fn new(sample_rate: f32, freq_hz: f32, q: f32) -> Self {
        let sr = (sample_rate as f64).max(8000.0);
        let max_freq = (sr * 0.45).max(100.0);
        let f0 = (freq_hz as f64).clamp(20.0, max_freq);
        let g = (std::f64::consts::PI * f0 / sr).tan();
        let inv_q = 1.0 / (q as f64).max(0.1);
        let mut band = Self {
            g,
            inv_q,
            current_gain_db: 0.0,
            target_gain_db: 0.0,
            step_db: 0.0,
            steps_left: 0,
            a1: 0.0,
            a2: 0.0,
            a3: 0.0,
            m1: 0.0,
            ic1eq: 0.0,
            ic2eq: f64::default(),
        };
        band.recompute_coeffs();
        band
    }

    #[inline]
    fn recompute_coeffs(&mut self) {
        if self.current_gain_db.abs() < 1e-4 {
            let k = self.inv_q;
            let a1 = 1.0 / (1.0 + self.g * (self.g + k));
            let a2 = self.g * a1;
            let a3 = self.g * a2;
            self.a1 = a1;
            self.a2 = a2;
            self.a3 = a3;
            self.m1 = 0.0;
            return;
        }
        let a = 10.0_f64.powf(self.current_gain_db / 40.0);
        let k = self.inv_q / a;
        let a1 = 1.0 / (1.0 + self.g * (self.g + k));
        let a2 = self.g * a1;
        let a3 = self.g * a2;
        self.a1 = a1;
        self.a2 = a2;
        self.a3 = a3;
        self.m1 = k * (a * a - 1.0);
    }

    pub fn set_target_gain(&mut self, gain_db: f32, ramp_samples: u32) {
        let target = (gain_db.clamp(-12.0, 12.0)) as f64;
        if ramp_samples == 0 || (target - self.current_gain_db).abs() < 1e-4 {
            self.current_gain_db = target;
            self.target_gain_db = target;
            self.step_db = 0.0;
            self.steps_left = 0;
            self.recompute_coeffs();
        } else {
            self.target_gain_db = target;
            let steps = ramp_samples.max(64);
            self.step_db = (target - self.current_gain_db) / (steps as f64);
            self.steps_left = steps;
        }
    }

    #[inline]
    pub fn reset_state(&mut self) {
        self.ic1eq = 0.0;
        self.ic2eq = 0.0;
    }

    #[inline]
    pub fn is_settling(&self) -> bool {
        self.steps_left > 0 || self.current_gain_db.abs() >= 1e-4
    }

    #[inline]
    pub fn process_sample(&mut self, x: f64) -> f64 {
        if self.steps_left > 0 {
            self.current_gain_db += self.step_db;
            self.steps_left -= 1;
            if self.steps_left == 0 {
                self.current_gain_db = self.target_gain_db;
                self.step_db = 0.0;
            }
            self.recompute_coeffs();
        }

        // Update SVF integrators continuously so enabling/disabling a band never causes a state jump
        let v3 = x - self.ic2eq;
        let v1 = self.a1 * self.ic1eq + self.a2 * v3;
        let v2 = self.ic2eq + self.a2 * self.ic1eq + self.a3 * v3;
        self.ic1eq = 2.0 * v1 - self.ic1eq;
        self.ic2eq = 2.0 * v2 - self.ic2eq;

        if !self.ic1eq.is_finite() || self.ic1eq.abs() < 1e-24 {
            self.ic1eq = 0.0;
        }
        if !self.ic2eq.is_finite() || self.ic2eq.abs() < 1e-24 {
            self.ic2eq = 0.0;
        }

        if self.m1 == 0.0 {
            return x;
        }

        let y = x + self.m1 * v1;
        if y.is_finite() { y } else { 0.0 }
    }
}

pub struct StereoTenBandEq {
    _sample_rate: f32,
    bands_db: [f32; 10],
    preamp_db: f32,
    preamp_current: f64,
    preamp_target: f64,
    preamp_step: f64,
    preamp_steps_left: u32,
    has_positive_boost: bool,
    left: [TptPeakingBand; 10],
    right: [TptPeakingBand; 10],
}

impl StereoTenBandEq {
    pub fn new(sample_rate: f32) -> Self {
        let sr = sample_rate.max(8000.0);
        let left = std::array::from_fn(|i| TptPeakingBand::new(sr, EQ_BAND_FREQS_HZ[i], EQ_DEFAULT_Q));
        let right = std::array::from_fn(|i| TptPeakingBand::new(sr, EQ_BAND_FREQS_HZ[i], EQ_DEFAULT_Q));
        Self {
            _sample_rate: sr,
            bands_db: [0.0; 10],
            preamp_db: 0.0,
            preamp_current: 1.0,
            preamp_target: 1.0,
            preamp_step: 0.0,
            preamp_steps_left: 0,
            has_positive_boost: false,
            left,
            right,
        }
    }

    pub fn reset_states(&mut self) {
        for i in 0..10 {
            self.left[i].reset_state();
            self.right[i].reset_state();
        }
    }

    pub fn update_bands(&mut self, bands_db: &[f32; 10], preamp_db: f32, ramp_samples: u32) {
        self.preamp_db = preamp_db.clamp(-12.0, 12.0);
        let mut max_positive_boost = 0.0_f32;
        let mut cumulative_boost = 0.0_f32;
        let mut any_active = self.preamp_db.abs() > 0.01;

        for i in 0..10 {
            let g = bands_db[i].clamp(-12.0, 12.0);
            if g > 0.01 {
                max_positive_boost = max_positive_boost.max(g);
                cumulative_boost += g;
            }
            if g.abs() > 0.01 {
                any_active = true;
            }
            if (g - self.bands_db[i]).abs() > 0.001 || ramp_samples == 0 {
                self.bands_db[i] = g;
                self.left[i].set_target_gain(g, ramp_samples);
                self.right[i].set_target_gain(g, ramp_samples);
            }
        }

        self.has_positive_boost = max_positive_boost > 0.05 || self.preamp_db > 0.05;

        let effective_peak = max_positive_boost.max(cumulative_boost * 0.35);
        let auto_trim_db = if self.preamp_db.abs() < 0.01 && effective_peak > 2.0 {
            -((effective_peak - 2.0) * 0.55).min(7.5)
        } else {
            0.0
        };
        let effective_preamp_db = (self.preamp_db + auto_trim_db).clamp(-16.0, 12.0);
        let new_preamp_lin = if !any_active {
            1.0
        } else {
            10.0_f64.powf((effective_preamp_db as f64) / 20.0).clamp(0.1, 4.0)
        };

        if ramp_samples == 0 || (new_preamp_lin - self.preamp_current).abs() < 1e-5 {
            self.preamp_current = new_preamp_lin;
            self.preamp_target = new_preamp_lin;
            self.preamp_step = 0.0;
            self.preamp_steps_left = 0;
        } else {
            self.preamp_target = new_preamp_lin;
            let steps = ramp_samples.max(64);
            self.preamp_step = (new_preamp_lin - self.preamp_current) / (steps as f64);
            self.preamp_steps_left = steps;
        }
    }

    #[inline]
    pub fn is_currently_neutral(&self) -> bool {
        if self.preamp_steps_left > 0 || (self.preamp_current - 1.0).abs() > 1e-5 {
            return false;
        }
        !self.left.iter().any(|b| b.is_settling()) && !self.right.iter().any(|b| b.is_settling())
    }

    #[inline]
    fn step_preamp(&mut self) -> f64 {
        if self.preamp_steps_left > 0 {
            self.preamp_current += self.preamp_step;
            self.preamp_steps_left -= 1;
            if self.preamp_steps_left == 0 {
                self.preamp_current = self.preamp_target;
                self.preamp_step = 0.0;
            }
        }
        self.preamp_current
    }

    #[inline]
    fn finalize_sample(s: f64, use_soft_clip: bool) -> f32 {
        if !s.is_finite() {
            return 0.0;
        }
        if !use_soft_clip {
            return s.clamp(-1.0, 1.0) as f32;
        }
        let a = s.abs();
        if a <= 0.96 {
            s as f32
        } else {
            let over = a - 0.96;
            let limited = 0.96 + 0.04 * (over / (0.04 + over));
            (s.signum() * limited) as f32
        }
    }

    #[inline]
    pub fn process_left(&mut self, sample: f32) -> f32 {
        if !sample.is_finite() {
            return 0.0;
        }
        if self.is_currently_neutral() {
            return sample;
        }
        let gain = self.step_preamp();
        let mut s = (sample as f64) * gain;
        for b in 0..10 {
            s = self.left[b].process_sample(s);
        }
        Self::finalize_sample(s, self.has_positive_boost)
    }

    #[inline]
    pub fn process_right(&mut self, sample: f32) -> f32 {
        if !sample.is_finite() {
            return 0.0;
        }
        if self.is_currently_neutral() {
            return sample;
        }
        let mut s = (sample as f64) * self.preamp_current;
        for b in 0..10 {
            s = self.right[b].process_sample(s);
        }
        Self::finalize_sample(s, self.has_positive_boost)
    }
}

struct StreamRingInner {
    data: Vec<u8>,
    read_cursor: usize,
    ring_window: usize,
    eof: bool,
    cancelled: bool,
    error: bool,
}

pub struct StreamRingBuffer {
    inner: Mutex<StreamRingInner>,
    cv: Condvar,
}

impl StreamRingBuffer {
    pub fn new(ring_window: usize) -> Arc<Self> {
        Arc::new(Self {
            inner: Mutex::new(StreamRingInner {
                data: Vec::with_capacity(ring_window),
                read_cursor: 0,
                ring_window: ring_window.max(16 * 1024),
                eof: false,
                cancelled: false,
                error: false,
            }),
            cv: Condvar::new(),
        })
    }

    pub fn push_chunk(&self, chunk: &[u8]) -> bool {
        if chunk.is_empty() {
            return true;
        }
        let mut guard = self.inner.lock().unwrap();
        while !guard.cancelled && (guard.data.len().saturating_sub(guard.read_cursor)) >= guard.ring_window {
            guard = self.cv.wait(guard).unwrap();
        }
        if guard.cancelled {
            return false;
        }
        guard.data.extend_from_slice(chunk);
        self.cv.notify_all();
        true
    }

    pub fn mark_eof(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.eof = true;
            self.cv.notify_all();
        }
    }

    pub fn mark_error(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.error = true;
            guard.eof = true;
            self.cv.notify_all();
        }
    }

    fn failed(&self) -> bool {
        self.inner.lock().map(|state| state.error).unwrap_or(true)
    }

    pub fn cancel(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.cancelled = true;
            self.cv.notify_all();
        }
    }

    pub fn wait_for_initial_bytes(&self, min_bytes: usize, gen: u64) -> bool {
        let mut guard = self.inner.lock().unwrap();
        while !guard.cancelled
            && !guard.eof
            && guard.data.len() < min_bytes
            && PLAY_GENERATION.load(Ordering::SeqCst) == gen
        {
            let (g, _) = self.cv.wait_timeout(guard, Duration::from_millis(25)).unwrap();
            guard = g;
        }
        !guard.cancelled
            && PLAY_GENERATION.load(Ordering::SeqCst) == gen
            && (!guard.data.is_empty() && !guard.error)
    }

    pub fn snapshot_bytes(&self) -> Option<Arc<Vec<u8>>> {
        let guard = self.inner.lock().ok()?;
        if guard.eof && !guard.error && !guard.data.is_empty() {
            Some(Arc::new(guard.data.clone()))
        } else {
            None
        }
    }
}

pub struct StreamRingReader {
    buf: Arc<StreamRingBuffer>,
    pos: usize,
    gen: u64,
}

impl StreamRingReader {
    pub fn new(buf: Arc<StreamRingBuffer>, gen: u64) -> Self {
        Self { buf, pos: 0, gen }
    }
}

impl Read for StreamRingReader {
    fn read(&mut self, out: &mut [u8]) -> io::Result<usize> {
        if out.is_empty() {
            return Ok(0);
        }
        let mut guard = self.buf.inner.lock().unwrap();
        loop {
            if guard.cancelled || PLAY_GENERATION.load(Ordering::SeqCst) != self.gen {
                return Err(io::Error::new(io::ErrorKind::Interrupted, "generation cancelled"));
            }
            if self.pos < guard.data.len() {
                let avail = guard.data.len() - self.pos;
                let n = avail.min(out.len());
                out[..n].copy_from_slice(&guard.data[self.pos..self.pos + n]);
                self.pos += n;
                if self.pos > guard.read_cursor {
                    guard.read_cursor = self.pos;
                }
                self.buf.cv.notify_all();
                return Ok(n);
            }
            if guard.eof {
                return Ok(0);
            }
            let (g, _) = self.buf.cv.wait_timeout(guard, Duration::from_millis(20)).unwrap();
            guard = g;
        }
    }
}

impl Seek for StreamRingReader {
    fn seek(&mut self, style: SeekFrom) -> io::Result<u64> {
        let mut guard = self.buf.inner.lock().unwrap();
        let target: i64 = match style {
            SeekFrom::Start(offset) => offset as i64,
            SeekFrom::Current(delta) => (self.pos as i64) + delta,
            SeekFrom::End(delta) => {
                if !guard.eof {
                    return Err(io::Error::new(io::ErrorKind::Unsupported, "cannot seek from end while streaming"));
                }
                (guard.data.len() as i64) + delta
            }
        };

        if target < 0 {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "negative seek"));
        }
        let target_usize = target as usize;

        while !guard.cancelled
            && !guard.eof
            && target_usize > guard.data.len()
            && PLAY_GENERATION.load(Ordering::SeqCst) == self.gen
        {
            let (g, _) = self.buf.cv.wait_timeout(guard, Duration::from_millis(20)).unwrap();
            guard = g;
        }

        if guard.cancelled || PLAY_GENERATION.load(Ordering::SeqCst) != self.gen {
            return Err(io::Error::new(io::ErrorKind::Interrupted, "seek cancelled"));
        }

        self.pos = target_usize.min(guard.data.len());
        if self.pos > guard.read_cursor {
            guard.read_cursor = self.pos;
        }
        self.buf.cv.notify_all();
        Ok(self.pos as u64)
    }
}

struct PcmRingInner {
    samples: VecDeque<f32>,
    capacity: usize,
    decoder_finished: bool,
    underrun_count: u64,
}

pub struct PcmRingBuffer {
    inner: Mutex<PcmRingInner>,
    space_cv: Condvar,
}

impl PcmRingBuffer {
    pub fn new(capacity: usize) -> Arc<Self> {
        Arc::new(Self {
            inner: Mutex::new(PcmRingInner {
                samples: VecDeque::with_capacity(capacity),
                capacity,
                decoder_finished: false,
                underrun_count: 0,
            }),
            space_cv: Condvar::new(),
        })
    }

    pub fn push_samples_block(&self, block: &[f32], gen: u64) -> bool {
        if block.is_empty() {
            return true;
        }
        let mut guard = self.inner.lock().unwrap();
        while guard.samples.len() + block.len() > guard.capacity
            && PLAY_GENERATION.load(Ordering::SeqCst) == gen
        {
            let (g, _) = self.space_cv.wait_timeout(guard, Duration::from_millis(10)).unwrap();
            guard = g;
        }
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return false;
        }
        guard.samples.extend(block.iter().copied());
        true
    }

    pub fn push_sample_blocking(&self, sample: f32, gen: u64) -> bool {
        self.push_samples_block(&[sample], gen)
    }

    pub fn mark_decoder_finished(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.decoder_finished = true;
            self.space_cv.notify_all();
        }
    }

    pub fn wake_all(&self) {
        self.space_cv.notify_all();
    }

    pub fn clear_and_wake(&self) {
        if let Ok(mut guard) = self.inner.lock() {
            guard.samples.clear();
            guard.decoder_finished = true;
        }
        self.space_cv.notify_all();
    }

    /// Pops up to `max_samples` (always aligned to `channels`) into `out`.
    /// Never uses `try_lock()` sample-by-sample, preventing stereo channel swapping and false-zero clicks.
    pub fn pop_block_aligned(&self, out: &mut Vec<f32>, max_samples: usize, channels: usize, gen: u64) -> bool {
        out.clear();
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return false;
        }
        let ch = channels.max(1);
        let mut guard = self.inner.lock().unwrap();
        let avail_aligned = (guard.samples.len() / ch) * ch;
        if avail_aligned > 0 {
            let take = avail_aligned.min((max_samples / ch).max(1) * ch);
            out.reserve(take);
            for _ in 0..take {
                if let Some(s) = guard.samples.pop_front() {
                    out.push(s);
                }
            }
            if guard.samples.len() < (guard.capacity * 3) / 4 {
                self.space_cv.notify_one();
            }
            true
        } else if guard.decoder_finished {
            false
        } else {
            guard.underrun_count += 1;
            let silence_frames = 64 * ch;
            out.resize(silence_frames, 0.0);
            true
        }
    }

    pub fn pop_nonblocking(&self, gen: u64) -> Option<f32> {
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return None;
        }
        let mut guard = self.inner.lock().unwrap();
        if let Some(s) = guard.samples.pop_front() {
            if guard.samples.len() < guard.capacity / 2 {
                self.space_cv.notify_one();
            }
            Some(s)
        } else if guard.decoder_finished {
            None
        } else {
            guard.underrun_count += 1;
            Some(0.0)
        }
    }

    pub fn underruns(&self) -> u64 {
        self.inner.lock().map(|g| g.underrun_count).unwrap_or(0)
    }
}

pub struct PcmRingSource {
    ring: Arc<PcmRingBuffer>,
    local_buf: Vec<f32>,
    local_pos: usize,
    channels: u16,
    sample_rate: u32,
    total_duration: Option<Duration>,
    gen: u64,
}

impl Iterator for PcmRingSource {
    type Item = f32;

    #[inline]
    fn next(&mut self) -> Option<f32> {
        if self.local_pos >= self.local_buf.len() {
            let ch = (self.channels as usize).max(1);
            let block_len = PCM_BLOCK_FRAMES * ch;
            if !self.ring.pop_block_aligned(&mut self.local_buf, block_len, ch, self.gen) {
                return None;
            }
            self.local_pos = 0;
        }
        let s = self.local_buf[self.local_pos];
        self.local_pos += 1;
        Some(s)
    }
}

impl Source for PcmRingSource {
    fn current_frame_len(&self) -> Option<usize> { None }
    fn channels(&self) -> u16 { self.channels }
    fn sample_rate(&self) -> u32 { self.sample_rate }
    fn total_duration(&self) -> Option<Duration> { self.total_duration }
}

pub struct EngineState {
    sink: Option<Sink>,
    active_stream_ring: Option<Arc<StreamRingBuffer>>,
    active_pcm_ring: Option<Arc<PcmRingBuffer>>,
    cached_bytes: Option<Arc<Vec<u8>>>,
    active_source_path: Option<String>,
    volume: f32,
    bass_gain: f32,
    mid_gain: f32,
    treble_gain: f32,
    eq_bands_db: [f32; 10],
    preamp_db: f32,
}

static STATE: Lazy<Arc<Mutex<EngineState>>> = Lazy::new(|| {
    Arc::new(Mutex::new(EngineState {
        sink: None,
        active_stream_ring: None,
        active_pcm_ring: None,
        cached_bytes: None,
        active_source_path: None,
        volume: 0.8,
        bass_gain: 1.0,
        mid_gain: 1.0,
        treble_gain: 1.0,
        eq_bands_db: [0.0; 10],
        preamp_db: 0.0,
    }))
});

static SPECTRUM_BINS: Lazy<Mutex<[f32; SPECTRUM_BIN_COUNT]>> =
    Lazy::new(|| Mutex::new([0.0; SPECTRUM_BIN_COUNT]));

static EQ_REVISION: AtomicU64 = AtomicU64::new(1);
static IS_PLAYING: AtomicBool = AtomicBool::new(false);
static POSITION_MS: AtomicU64 = AtomicU64::new(0);
static DURATION_MS: AtomicU64 = AtomicU64::new(0);
static LAST_STARTUP_LATENCY_MS: AtomicU64 = AtomicU64::new(0);
static PLAYBACK_STATE: AtomicU32 = AtomicU32::new(0);
static PLAY_GENERATION: AtomicU64 = AtomicU64::new(0);
// 0 = None, 1 = Pending, 2 = Confirmed, 3 = Failed
static SEEK_STATUS: AtomicU32 = AtomicU32::new(0);

fn estimate_duration_ms(decoder_dur: Option<Duration>, byte_len: usize) -> u64 {
    if let Some(d) = decoder_dur {
        let ms = d.as_millis() as u64;
        if ms > 0 {
            return ms;
        }
    }
    if byte_len > 4096 {
        ((byte_len as u64) * 1000) / 24000
    } else {
        0
    }
}

pub fn compute_logarithmic_spectrum_bins(
    fft: &std::sync::Arc<dyn rustfft::Fft<f32>>,
    hann_window: &[f32; FFT_WINDOW_SIZE],
    mono_buf: &[f32; FFT_WINDOW_SIZE],
    sample_rate: f32,
) -> [f32; SPECTRUM_BIN_COUNT] {
    // Remove DC offset before windowing so 0 Hz energy never leaks into the lowest bass bars
    let mean: f32 = mono_buf.iter().copied().sum::<f32>() / (FFT_WINDOW_SIZE as f32);
    let mut complex_buf: [Complex<f32>; FFT_WINDOW_SIZE] = std::array::from_fn(|i| {
        let s = (mono_buf[i] - mean) * hann_window[i];
        Complex::new(if s.is_finite() { s } else { 0.0 }, 0.0)
    });
    fft.process(&mut complex_buf);

    let sr = sample_rate.max(8000.0);
    let nyquist = (sr * 0.52).max(4000.0);
    let min_hz = 35.0_f32;
    let max_hz = 16000.0_f32.min(nyquist * 0.95);
    let ratio = (max_hz / min_hz).max(2.0);
    let half_n = FFT_WINDOW_SIZE / 2;
    // Hann window coherent gain compensation (2.0 * 2.0 / N)
    let norm_scale = 4.0 / (FFT_WINDOW_SIZE as f32);

    let mut mags = [0.0_f32; FFT_WINDOW_SIZE / 2];
    for k in 1..half_n {
        let m = complex_buf[k].norm() * norm_scale;
        mags[k] = if m.is_finite() { m } else { 0.0 };
    }

    let mut computed = [0.0_f32; SPECTRUM_BIN_COUNT];
    for i in 0..SPECTRUM_BIN_COUNT {
        let t0 = (i as f32) / (SPECTRUM_BIN_COUNT as f32);
        let t1 = ((i + 1) as f32) / (SPECTRUM_BIN_COUNT as f32);
        let f_lo = min_hz * ratio.powf(t0);
        let f_hi = min_hz * ratio.powf(t1);
        let center_hz = (f_lo * f_hi).sqrt();

        let exact_lo = f_lo * (FFT_WINDOW_SIZE as f32) / sr;
        let exact_hi = f_hi * (FFT_WINDOW_SIZE as f32) / sr;

        let energy = if exact_hi - exact_lo < 1.25 {
            // Fractional bin interpolation for narrow low-frequency bands (35..180 Hz)
            let center_bin = ((exact_lo + exact_hi) * 0.52).clamp(1.0, (half_n - 2) as f32);
            let idx0 = center_bin.floor() as usize;
            let frac = center_bin - (idx0 as f32);
            mags[idx0] * (1.0 - frac) + mags[idx0 + 1] * frac
        } else {
            let bin_lo = (exact_lo.floor() as usize).clamp(1, half_n - 2);
            let bin_hi = (exact_hi.ceil() as usize).clamp(bin_lo + 1, half_n - 1);
            let mut peak_mag = 0.0_f32;
            let mut sum_sq = 0.0_f32;
            for b in bin_lo..=bin_hi {
                let m = mags[b];
                if m > peak_mag {
                    peak_mag = m;
                }
                sum_sq += m * m;
            }
            let count = ((bin_hi - bin_lo + 1) as f32).max(1.0);
            let rms_mag = (sum_sq / count).sqrt();
            peak_mag * 0.72 + rms_mag * 0.28
        };

        // Perceptual pink-noise tilt (+3.2 dB/octave above 160 Hz) so mid & high bars stay active
        let octaves_above_ref = (center_hz / 160.0).max(0.25).log2();
        let tilt_db = (octaves_above_ref * 3.2).clamp(-3.0, 18.0);
        let amp_db = 20.0 * (energy.max(1e-7)).log10() + tilt_db;

        // Map [-52 dB .. -4 dB] into [0.0 .. 1.0]
        let norm_db = ((amp_db + 52.0) / 48.0).clamp(0.0, 1.0);
        computed[i] = norm_db.powf(1.15).clamp(0.0, 1.0);
    }
    computed
}

fn update_spectrum_from_pcm(
    fft: &std::sync::Arc<dyn rustfft::Fft<f32>>,
    hann_window: &[f32; FFT_WINDOW_SIZE],
    mono_buf: &[f32; FFT_WINDOW_SIZE],
    sample_rate: f32,
) {
    let computed = compute_logarithmic_spectrum_bins(fft, hann_window, mono_buf, sample_rate);
    if let Ok(mut bins) = SPECTRUM_BINS.try_lock() {
        for i in 0..SPECTRUM_BIN_COUNT {
            let target = computed[i];
            let coeff = if target > bins[i] { 0.62 } else { 0.30 };
            bins[i] = bins[i] * (1.0 - coeff) + target * coeff;
        }
    }
}

#[no_mangle]
pub extern "C" fn audio_init() -> bool {
    true
}

fn drained_playback_state(seek_failed: bool, playback_failed: bool, stream: Option<&StreamRingBuffer>) -> u32 {
    if seek_failed || playback_failed || stream.is_some_and(StreamRingBuffer::failed) { 5 } else { 4 }
}

fn fail_playback_generation(gen: u64) {
    // All generation changes use STATE. Publish a terminal state while holding the same lock.
    if let Ok(_state) = STATE.lock() {
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return;
        }
        IS_PLAYING.store(false, Ordering::SeqCst);
        PLAYBACK_STATE.store(5, Ordering::SeqCst);
        let _ = SEEK_STATUS.compare_exchange(1, 3, Ordering::SeqCst, Ordering::SeqCst);
    }
}

fn run_streaming_decoder_pipeline_with_pause<R: Read + Seek + Send + Sync + 'static>(
    reader: R,
    stream_ring_opt: Option<Arc<StreamRingBuffer>>,
    start_ms: u64,
    start_paused: bool,
    gen: u64,
    play_t0: Instant,
) {
    let Ok((_stream, stream_handle)) = OutputStream::try_default() else {
        fail_playback_generation(gen);
        return;
    };
    let Ok(sink) = Sink::try_new(&stream_handle) else {
        fail_playback_generation(gen);
        return;
    };

    let initial_vol = STATE.lock().map(|s| s.volume).unwrap_or(0.8);
    sink.set_volume(initial_vol.clamp(0.0, 2.0));
    if start_paused {
        sink.pause();
    }

    let Ok(decoder) = Decoder::new(reader) else {
        fail_playback_generation(gen);
        return;
    };

    let channels = decoder.channels().max(1);
    let sample_rate = decoder.sample_rate().max(8000);
    let dec_dur = decoder.total_duration();
    let dur_ms = estimate_duration_ms(dec_dur, 0);
    let pcm_ring = PcmRingBuffer::new(PCM_RING_CAPACITY_SAMPLES);
    if let Ok(mut st) = STATE.lock() {
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            sink.stop();
            return;
        }
        if dur_ms > 0 {
            DURATION_MS.store(dur_ms, Ordering::SeqCst);
        }
        st.active_pcm_ring = Some(Arc::clone(&pcm_ring));
    }

    let source = PcmRingSource {
        ring: Arc::clone(&pcm_ring),
        local_buf: Vec::with_capacity(PCM_BLOCK_FRAMES * (channels as usize)),
        local_pos: 0,
        channels,
        sample_rate,
        total_duration: dec_dur,
        gen,
    };

    let pcm_ring_dec = Arc::clone(&pcm_ring);
    let stream_ring_for_cache = stream_ring_opt.clone();
    thread::spawn(move || {
        let mut eq = StereoTenBandEq::new(sample_rate as f32);
        let mut last_eq_rev = 0u64;
        let mut ch_idx = 0usize;
        let mut mono_ring = [0.0_f32; FFT_WINDOW_SIZE];
        let mut mono_write_pos = 0usize;
        let mut hop_counter = 0usize;
        let mut pending_left = 0.0_f32;
        let mut planner = FftPlanner::<f32>::new();
        let fft_plan = planner.plan_fft_forward(FFT_WINDOW_SIZE);
        let hann_window: [f32; FFT_WINDOW_SIZE] = std::array::from_fn(|i| {
            0.52 * (1.0 - (2.0 * std::f32::consts::PI * (i as f32) / (FFT_WINDOW_SIZE as f32)).cos())
        });
        let ch_count = (channels as usize).max(1);
        let block_cap = PCM_BLOCK_FRAMES * ch_count;
        let mut pcm_out_block: Vec<f32> = Vec::with_capacity(block_cap);

        let float_iter = decoder.convert_samples::<f32>();
        let mut boxed_iter: Box<dyn Iterator<Item = f32> + Send> = if start_ms > 0 {
            Box::new(float_iter.skip_duration(Duration::from_millis(start_ms)))
        } else {
            Box::new(float_iter)
        };

        // Подтверждаем достижение целевой позиции только после получения первого пост-seek сэмпла
        let first_sample = boxed_iter.next();
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
            return;
        }
        let Some(first_raw) = first_sample else {
            fail_playback_generation(gen);
            pcm_ring_dec.mark_decoder_finished();
            return;
        };

        {
            let Ok(_state) = STATE.lock() else { return };
            if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                return;
            }
            POSITION_MS.store(start_ms, Ordering::SeqCst);
            if start_ms > 0 {
                let _ = SEEK_STATUS.compare_exchange(1, 2, Ordering::SeqCst, Ordering::SeqCst);
            }
        }

        for raw_sample in std::iter::once(first_raw).chain(boxed_iter) {
            if PLAY_GENERATION.load(Ordering::Relaxed) != gen {
                break;
            }

            let cur_eq_rev = EQ_REVISION.load(Ordering::Relaxed);
            if cur_eq_rev != last_eq_rev {
                if let Ok(st) = STATE.lock() {
                    let ramp = if last_eq_rev == 0 {
                        0
                    } else {
                        ((sample_rate as u32) / 30).clamp(512, 2048)
                    };
                    eq.update_bands(&st.eq_bands_db, st.preamp_db, ramp);
                    last_eq_rev = cur_eq_rev;
                }
            }

            let frame_slot = ch_idx % ch_count;
            let processed = if ch_count == 1 || frame_slot == 0 {
                let out = eq.process_left(raw_sample);
                pending_left = out;
                out
            } else if frame_slot == 1 {
                eq.process_right(raw_sample)
            } else {
                raw_sample.clamp(-1.0, 1.0)
            };
            ch_idx = ch_idx.wrapping_add(1);

            if frame_slot + 1 == ch_count {
                let mono_sample = if ch_count == 1 {
                    processed
                } else {
                    0.52 * (pending_left + processed)
                };
                mono_ring[mono_write_pos] = mono_sample;
                mono_write_pos = (mono_write_pos + 1) % FFT_WINDOW_SIZE;
                hop_counter += 1;
                if hop_counter >= FFT_HOP_SIZE {
                    hop_counter = 0;
                    let ordered_mono: [f32; FFT_WINDOW_SIZE] = std::array::from_fn(|k| {
                        mono_ring[(mono_write_pos + k) % FFT_WINDOW_SIZE]
                    });
                    update_spectrum_from_pcm(&fft_plan, &hann_window, &ordered_mono, sample_rate as f32);
                }
            }

            pcm_out_block.push(processed);
            if pcm_out_block.len() >= block_cap {
                if !pcm_ring_dec.push_samples_block(&pcm_out_block, gen) {
                    pcm_out_block.clear();
                    break;
                }
                pcm_out_block.clear();
            }
        }

        if !pcm_out_block.is_empty() && PLAY_GENERATION.load(Ordering::SeqCst) == gen {
            let rem = pcm_out_block.len() % ch_count;
            if rem != 0 {
                for _ in 0..(ch_count - rem) {
                    pcm_out_block.push(0.0);
                }
            }
            let _ = pcm_ring_dec.push_samples_block(&pcm_out_block, gen);
        }

        pcm_ring_dec.mark_decoder_finished();

        if let Some(sr) = stream_ring_for_cache {
            if let Some(full_buf) = sr.snapshot_bytes() {
                let est = estimate_duration_ms(dec_dur, full_buf.len());
                if est > 0 && DURATION_MS.load(Ordering::SeqCst) == 0 {
                    DURATION_MS.store(est, Ordering::SeqCst);
                }
                if let Ok(mut st) = STATE.lock() {
                    if PLAY_GENERATION.load(Ordering::SeqCst) == gen {
                        st.cached_bytes = Some(full_buf);
                    }
                }
            }
        }
    });

    sink.append(source);

    if let Ok(mut st) = STATE.lock() {
        if PLAY_GENERATION.load(Ordering::SeqCst) != gen || PLAYBACK_STATE.load(Ordering::SeqCst) == 5 {
            sink.stop();
            return;
        }
        let startup_ms = play_t0.elapsed().as_millis() as u64;
        LAST_STARTUP_LATENCY_MS.store(startup_ms, Ordering::SeqCst);
        IS_PLAYING.store(!start_paused, Ordering::SeqCst);
        PLAYBACK_STATE.store(if start_paused { 3 } else { 2 }, Ordering::SeqCst);
        sink.set_volume(st.volume.clamp(0.0, 2.0));
        st.sink = Some(sink);
    } else {
        return;
    }

    let mut last_tick = Instant::now();
    while PLAY_GENERATION.load(Ordering::SeqCst) == gen {
        thread::sleep(Duration::from_millis(16));
        let dt = last_tick.elapsed().as_millis() as u64;
        last_tick = Instant::now();

        if let Ok(mut st) = STATE.lock() {
            if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                break;
            }
            let is_paused = st.sink.as_ref().map(|s| s.is_paused()).unwrap_or(true);
            let is_empty = st.sink.as_ref().map(|s| s.empty()).unwrap_or(true);

            let seek_status = SEEK_STATUS.load(Ordering::SeqCst);
            if is_empty || seek_status == 3 {
                IS_PLAYING.store(false, Ordering::SeqCst);
                let state = drained_playback_state(seek_status == 3,
                    PLAYBACK_STATE.load(Ordering::SeqCst) == 5, stream_ring_opt.as_deref());
                PLAYBACK_STATE.store(state, Ordering::SeqCst);
                st.sink = None;
                if let Ok(mut bins) = SPECTRUM_BINS.lock() {
                    *bins = [0.0; SPECTRUM_BIN_COUNT];
                }
                break;
            }

            if !is_paused {
                IS_PLAYING.store(true, Ordering::SeqCst);
                if seek_status == 0 || seek_status == 2 {
                    PLAYBACK_STATE.store(2, Ordering::SeqCst);
                    POSITION_MS.fetch_add(dt, Ordering::SeqCst);
                }
            } else {
                IS_PLAYING.store(false, Ordering::SeqCst);
                PLAYBACK_STATE.store(3, Ordering::SeqCst);
                if let Ok(mut bins) = SPECTRUM_BINS.try_lock() {
                    for i in 0..SPECTRUM_BIN_COUNT {
                        bins[i] *= 0.82;
                    }
                }
            }
        }
    }
}

fn spawn_source_pipeline(path_str: String, start_ms: u64, start_paused: bool, gen: u64, play_t0: Instant) {
    if path_str.starts_with("http://") || path_str.starts_with("https://") {
        let stream_ring = StreamRingBuffer::new(STREAM_RING_WINDOW_BYTES);
        if let Ok(mut st) = STATE.lock() {
            if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                return;
            }
            st.active_stream_ring = Some(Arc::clone(&stream_ring));
        }

        let net_ring = Arc::clone(&stream_ring);
        let url_clone = path_str.clone();
        thread::spawn(move || {
            if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                net_ring.cancel();
                return;
            }
            let client = reqwest::blocking::Client::builder()
                .user_agent("Melodia/0.52 (Windows NT 10.0; Win64; x64)")
                .connect_timeout(Duration::from_secs(6))
                .timeout(Duration::from_secs(30))
                .build()
                .unwrap_or_else(|_| reqwest::blocking::Client::new());

            match client.get(&url_clone).send() {
                Ok(mut resp) if resp.status().is_success() => {
                    let mut chunk = [0u8; 16384];
                    loop {
                        if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                            net_ring.cancel();
                            return;
                        }
                        match resp.read(&mut chunk) {
                            Ok(0) => {
                                net_ring.mark_eof();
                                break;
                            }
                            Ok(n) => {
                                if !net_ring.push_chunk(&chunk[..n]) {
                                    break;
                                }
                            }
                            Err(_) => {
                                net_ring.mark_error();
                                break;
                            }
                        }
                    }
                }
                _ => {
                    net_ring.mark_error();
                }
            }
        });

        let dec_ring = Arc::clone(&stream_ring);
        thread::spawn(move || {
            if !dec_ring.wait_for_initial_bytes(INITIAL_PREBUFFER_BYTES, gen) {
                fail_playback_generation(gen);
                return;
            }
            let reader = StreamRingReader::new(Arc::clone(&dec_ring), gen);
            run_streaming_decoder_pipeline_with_pause(reader, Some(dec_ring), start_ms, start_paused, gen, play_t0);
        });
    } else {
        thread::spawn(move || {
            if PLAY_GENERATION.load(Ordering::SeqCst) != gen {
                return;
            }
            let Ok(file) = File::open(&path_str) else {
                fail_playback_generation(gen);
                return;
            };
            if let Ok(meta) = file.metadata() {
                let est = estimate_duration_ms(None, meta.len() as usize);
                if est > 0 && DURATION_MS.load(Ordering::SeqCst) == 0 {
                    DURATION_MS.store(est, Ordering::SeqCst);
                }
            }
            let reader = BufReader::with_capacity(65536, file);
            run_streaming_decoder_pipeline_with_pause(reader, None, start_ms, start_paused, gen, play_t0);
        });
    }
}

#[no_mangle]
pub extern "C" fn audio_play(url_or_path: *const c_char) -> bool {
    if url_or_path.is_null() {
        PLAYBACK_STATE.store(5, Ordering::SeqCst);
        return false;
    }
    let c_str = unsafe { CStr::from_ptr(url_or_path) };
    let path_str = c_str.to_string_lossy().into_owned();
    let play_t0 = Instant::now();

    audio_stop();
    let gen = if let Ok(mut st) = STATE.lock() {
        let generation = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        SEEK_STATUS.store(0, Ordering::SeqCst);
        PLAYBACK_STATE.store(1, Ordering::SeqCst);
        st.active_source_path = Some(path_str.clone());
        generation
    } else {
        return false;
    };

    spawn_source_pipeline(path_str, 0, false, gen, play_t0);
    true
}

#[no_mangle]
pub extern "C" fn audio_seek_ms(target_ms: u64) -> bool {
    let total = DURATION_MS.load(Ordering::SeqCst);
    let clamped_ms = if total > 500 {
        target_ms.min(total.saturating_sub(250))
    } else {
        target_ms
    };

    let (bytes_opt, source_path_opt, paused_and_gen) = if let Ok(mut st) = STATE.lock() {
        if st.cached_bytes.is_none() && st.active_source_path.is_none() {
            return false;
        }
        if st.cached_bytes.is_none() {
            if let Some(ref p) = st.active_source_path {
                if !p.starts_with("http://") && !p.starts_with("https://") && !std::path::Path::new(p).exists() {
                    return false;
                }
            }
        }

        let paused = st.sink.as_ref().map(|s| s.is_paused()).unwrap_or(false)
            || PLAYBACK_STATE.load(Ordering::SeqCst) == 3;
        let gen = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        if let Some(old_sink) = st.sink.take() {
            old_sink.pause();
            old_sink.stop();
        }
        if let Some(old_pcm) = st.active_pcm_ring.take() {
            old_pcm.clear_and_wake();
        }
        if let Some(old_sr) = st.active_stream_ring.take() {
            old_sr.cancel();
        }
        SEEK_STATUS.store(1, Ordering::SeqCst);
        PLAYBACK_STATE.store(1, Ordering::SeqCst);
        (st.cached_bytes.clone(), st.active_source_path.clone(), (paused, gen))
    } else {
        return false;
    };

    let (paused_flag, gen) = paused_and_gen;
    let play_t0 = Instant::now();

    if let Some(bytes) = bytes_opt {
        thread::spawn(move || {
            let cursor = Cursor::new((*bytes).clone());
            run_streaming_decoder_pipeline_with_pause(cursor, None, clamped_ms, paused_flag, gen, play_t0);
        });
        return true;
    }

    if let Some(src_path) = source_path_opt {
        spawn_source_pipeline(src_path, clamped_ms, paused_flag, gen, play_t0);
        return true;
    }

    false
}

#[no_mangle]
pub extern "C" fn audio_get_seek_status() -> u32 {
    SEEK_STATUS.load(Ordering::SeqCst)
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
    if let Ok(mut st) = STATE.lock() {
        PLAY_GENERATION.fetch_add(1, Ordering::SeqCst);
        IS_PLAYING.store(false, Ordering::SeqCst);
        PLAYBACK_STATE.store(0, Ordering::SeqCst);
        SEEK_STATUS.store(0, Ordering::SeqCst);
        POSITION_MS.store(0, Ordering::SeqCst);
        DURATION_MS.store(0, Ordering::SeqCst);
        if let Some(sr) = st.active_stream_ring.take() {
            sr.cancel();
        }
        if let Some(pcm) = st.active_pcm_ring.take() {
            pcm.clear_and_wake();
        }
        if let Some(sink) = st.sink.take() {
            sink.stop();
        }
        st.cached_bytes = None;
        st.active_source_path = None;
    }
    if let Ok(mut bins) = SPECTRUM_BINS.lock() {
        *bins = [0.0; SPECTRUM_BIN_COUNT];
    }
}

#[no_mangle]
pub extern "C" fn audio_set_volume(vol: f32) {
    let clamped = vol.clamp(0.0, 1.5);
    if let Ok(mut st) = STATE.lock() {
        st.volume = clamped;
        if let Some(ref sink) = st.sink {
            sink.set_volume(clamped);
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
        EQ_REVISION.fetch_add(1, Ordering::SeqCst);
    }
}

#[no_mangle]
pub extern "C" fn audio_get_spectrum(out_bins: *mut f32, count: usize) {
    if out_bins.is_null() || count == 0 {
        return;
    }
    if let Ok(bins) = SPECTRUM_BINS.lock() {
        let max_n = count.min(SPECTRUM_BIN_COUNT);
        unsafe {
            for i in 0..max_n {
                *out_bins.add(i) = bins[i];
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
pub extern "C" fn audio_get_duration_ms() -> u64 {
    DURATION_MS.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn audio_get_startup_latency_ms() -> u64 {
    LAST_STARTUP_LATENCY_MS.load(Ordering::SeqCst)
}

#[no_mangle]
pub extern "C" fn audio_get_state() -> u32 {
    PLAYBACK_STATE.load(Ordering::SeqCst)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn test_eq_neutral_bit_exact_and_no_artifacts_long_run() {
        for &sr in &[44100.0_f32, 48000.0_f32, 96000.0_f32] {
            let mut eq = StereoTenBandEq::new(sr);
            let flat = [0.0_f32; 10];
            eq.update_bands(&flat, 0.0, 0);

            let mut prev_l = 0.0_f32;
            for n in 0..48000 {
                let t = (n as f32) / sr;
                let x = 0.35 * (2.0 * std::f32::consts::PI * 40.0 * t).sin()
                    + 0.35 * (2.0 * std::f32::consts::PI * 440.0 * t).sin()
                    + 0.20 * (2.0 * std::f32::consts::PI * 8000.0 * t).sin();
                let yl = eq.process_left(x);
                let yr = eq.process_right(x);
                assert_eq!(yl, x, "Neutral EQ must be bit-exact passthrough on Left");
                assert_eq!(yr, x, "Neutral EQ must be bit-exact passthrough on Right");
                if n > 0 {
                    assert!((yl - prev_l).abs() < 0.25, "Unexpected jump in neutral playback");
                }
                prev_l = yl;
            }
        }
    }

    #[test]
    fn test_eq_low_frequencies_and_rapid_modulation_stability() {
        let sr = 48000.0_f32;
        let mut eq = StereoTenBandEq::new(sr);
        let mut bands = [0.0_f32; 10];
        bands[0] = 10.0;
        bands[1] = 8.0;
        bands[2] = 6.0;
        eq.update_bands(&bands, 0.0, 512);

        let mut prev_y = 0.0_f32;
        for n in 0..9600 {
            let t = (n as f32) / sr;
            let x = 0.6 * (2.0 * std::f32::consts::PI * 50.0 * t).sin();
            if n == 3200 {
                let next_bands = [-9.0, -6.0, -3.0, 0.0, 2.0, 4.0, 6.0, 8.0, 9.0, 10.0];
                eq.update_bands(&next_bands, 0.0, 512);
            } else if n == 6400 {
                eq.update_bands(&[0.0; 10], 0.0, 512);
            }
            let y = eq.process_left(x);
            assert!(y.is_finite() && y.abs() <= 1.0, "Invalid EQ output: {}", y);
            if n > 0 {
                assert!((y - prev_y).abs() < 0.15, "Transient click detected at sample {}: diff={}", n, (y - prev_y).abs());
            }
            prev_y = y;
        }
    }

    #[test]
    fn test_pcm_ring_block_stereo_alignment_under_contention() {
        let gen = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        let ring = PcmRingBuffer::new(4096);
        let mut block = Vec::with_capacity(512);
        for _ in 0..256 {
            block.push(0.52);
            block.push(-0.52);
        }
        assert!(ring.push_samples_block(&block, gen));

        let mut out = Vec::new();
        assert!(ring.pop_block_aligned(&mut out, 256, 2, gen));
        assert_eq!(out.len() % 2, 0, "Output block must be stereo-frame aligned");
        for pair in out.chunks_exact(2) {
            assert_eq!(pair[0], 0.52, "Left channel corrupted/swapped");
            assert_eq!(pair[1], -0.52, "Right channel corrupted/swapped");
        }
    }

    #[test]
    fn test_fft_2048_responds_across_low_mid_and_high_sections() {
        let sr = 48000.0_f32;
        let mut planner = FftPlanner::<f32>::new();
        let fft = planner.plan_fft_forward(FFT_WINDOW_SIZE);
        let hann: [f32; FFT_WINDOW_SIZE] = std::array::from_fn(|i| {
            0.52 * (1.0 - (2.0 * std::f32::consts::PI * (i as f32) / (FFT_WINDOW_SIZE as f32)).cos())
        });

        let silence = [0.0_f32; FFT_WINDOW_SIZE];
        let bins_silent = compute_logarithmic_spectrum_bins(&fft, &hann, &silence, sr);
        assert!(bins_silent.iter().all(|&v| v == 0.0), "Silence must yield 0.0 across all 32 bins");

        let multitone: [f32; FFT_WINDOW_SIZE] = std::array::from_fn(|n| {
            let t = (n as f32) / sr;
            0.4 * (2.0 * std::f32::consts::PI * 50.0 * t).sin()
                + 0.25 * (2.0 * std::f32::consts::PI * 1000.0 * t).sin()
                + 0.15 * (2.0 * std::f32::consts::PI * 10000.0 * t).sin()
        });
        let bins = compute_logarithmic_spectrum_bins(&fft, &hann, &multitone, sr);
        let low_max = bins[0..6].iter().copied().fold(0.0_f32, f32::max);
        let mid_max = bins[12..20].iter().copied().fold(0.0_f32, f32::max);
        let high_max = bins[24..32].iter().copied().fold(0.0_f32, f32::max);

        assert!(low_max > 0.35, "Low frequency bins did not respond: {}", low_max);
        assert!(mid_max > 0.35, "Mid frequency bins did not respond: {}", mid_max);
        assert!(high_max > 0.35, "High frequency bins did not respond: {}", high_max);
    }

    fn generate_test_wav_bytes(sample_rate: u32, duration_sec: u32) -> Vec<u8> {
        let num_channels: u16 = 2;
        let bits_per_sample: u16 = 16;
        let total_frames = sample_rate * duration_sec;
        let data_bytes = total_frames * (num_channels as u32) * 2;
        let mut wav = Vec::with_capacity((44 + data_bytes) as usize);

        wav.extend_from_slice(b"RIFF");
        wav.extend_from_slice(&(36 + data_bytes).to_le_bytes());
        wav.extend_from_slice(b"WAVEfmt ");
        wav.extend_from_slice(&16u32.to_le_bytes());
        wav.extend_from_slice(&1u16.to_le_bytes());
        wav.extend_from_slice(&num_channels.to_le_bytes());
        wav.extend_from_slice(&sample_rate.to_le_bytes());
        let byte_rate = sample_rate * (num_channels as u32) * 2;
        wav.extend_from_slice(&byte_rate.to_le_bytes());
        wav.extend_from_slice(&(num_channels * 2).to_le_bytes());
        wav.extend_from_slice(&bits_per_sample.to_le_bytes());
        wav.extend_from_slice(b"data");
        wav.extend_from_slice(&data_bytes.to_le_bytes());

        for n in 0..total_frames {
            let t = (n as f32) / (sample_rate as f32);
            let s = ((2.0 * std::f32::consts::PI * 440.0 * t).sin() * 12000.0) as i16;
            wav.extend_from_slice(&s.to_le_bytes());
            wav.extend_from_slice(&s.to_le_bytes());
        }
        wav
    }

    static TEST_ENGINE_LOCK: Lazy<Mutex<()>> = Lazy::new(|| Mutex::new(()));

    #[test]
    fn test_seek_pipeline_confirms_position_and_preserves_pause() {
        let _guard = TEST_ENGINE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let wav_bytes = generate_test_wav_bytes(44100, 4);
        let gen = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        SEEK_STATUS.store(1, Ordering::SeqCst);
        POSITION_MS.store(0, Ordering::SeqCst);

        let pipeline = thread::spawn(move || {
            let cursor = Cursor::new(wav_bytes);
            run_streaming_decoder_pipeline_with_pause(cursor, None, 1500, true, gen, Instant::now());
        });
        let deadline = Instant::now() + Duration::from_secs(5);
        while Instant::now() < deadline {
            if SEEK_STATUS.load(Ordering::SeqCst) == 2 && PLAYBACK_STATE.load(Ordering::SeqCst) == 3 {
                break;
            }
            thread::sleep(Duration::from_millis(10));
        }
        let seek_status = SEEK_STATUS.load(Ordering::SeqCst);
        let position = POSITION_MS.load(Ordering::SeqCst);
        let playback_state = PLAYBACK_STATE.load(Ordering::SeqCst);
        let is_playing = IS_PLAYING.load(Ordering::SeqCst);
        audio_stop();
        pipeline.join().unwrap();

        assert_eq!(seek_status, 2, "Seek должен быть подтверждён декодером");
        assert_eq!(position, 1500, "Позиция после Seek должна составлять 1500 мс");
        assert_eq!(playback_state, 3, "Состояние паузы должно сохраняться после Seek");
        assert!(!is_playing, "На паузе IS_PLAYING должен быть false");
    }

    #[test]
    fn test_seek_beyond_eof_fails_honestly_without_faking_position() {
        let _guard = TEST_ENGINE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        let wav_bytes = generate_test_wav_bytes(44100, 2);
        let gen = PLAY_GENERATION.fetch_add(1, Ordering::SeqCst) + 1;
        POSITION_MS.store(500, Ordering::SeqCst);
        SEEK_STATUS.store(1, Ordering::SeqCst);

        let cursor = Cursor::new(wav_bytes);
        run_streaming_decoder_pipeline_with_pause(cursor, None, 9500, false, gen, Instant::now());

        assert_eq!(SEEK_STATUS.load(Ordering::SeqCst), 3, "Seek за пределы длительности должен вернуть Failed (3)");
        assert_eq!(POSITION_MS.load(Ordering::SeqCst), 500, "POSITION_MS не должна перезаписываться недостижимой позицией");

        audio_stop();
    }

    #[test]
    fn drained_buffer_distinguishes_network_error_and_end_of_file() {
        let clean = StreamRingBuffer::new(STREAM_RING_WINDOW_BYTES);
        clean.mark_eof();
        assert_eq!(drained_playback_state(false, false, Some(&clean)), 4);

        let interrupted = StreamRingBuffer::new(STREAM_RING_WINDOW_BYTES);
        interrupted.mark_error();
        assert_eq!(drained_playback_state(false, false, Some(&interrupted)), 5);
        assert_eq!(drained_playback_state(true, false, None), 5);
    }

    #[test]
    fn terminal_error_from_previous_generation_is_ignored() {
        let _guard = TEST_ENGINE_LOCK.lock().unwrap_or_else(|e| e.into_inner());
        audio_stop();
        let old = PLAY_GENERATION.load(Ordering::SeqCst);
        audio_stop();
        let current = PLAY_GENERATION.load(Ordering::SeqCst);
        PLAYBACK_STATE.store(2, Ordering::SeqCst);
        fail_playback_generation(old);
        assert_eq!(PLAYBACK_STATE.load(Ordering::SeqCst), 2);
        fail_playback_generation(current);
        assert_eq!(PLAYBACK_STATE.load(Ordering::SeqCst), 5);
        audio_stop();
    }

}
