#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstddef>
#include <cstdint>
extern "C" {
    bool audio_init();
    bool audio_play(const char* url_or_path);
    bool audio_seek_ms(uint64_t target_ms);
    bool audio_toggle_pause();
    void audio_stop();
    void audio_set_volume(float vol);
    void audio_set_eq(float bass, float mid, float treble);
    void audio_set_eq_10band(const float* bands_db, float preamp_db);
    void audio_get_spectrum(float* out_bins, size_t count);
    bool audio_is_playing();
    uint64_t audio_get_position_ms();
    uint64_t audio_get_duration_ms();
    uint64_t audio_get_startup_latency_ms();
    uint32_t audio_get_state();
    // 0 = None, 1 = Pending, 2 = Confirmed, 3 = Failed
    uint32_t audio_get_seek_status();
}
