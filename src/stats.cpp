//
// Measurement build counters, see stats.h.
//
// Everything except the speaker counters runs on core 0 in thread context:
// Bluetooth (polled CYW43) and TinyUSB callbacks are both driven from the main
// loop, so no locking is needed. Core 1 only increments its own monotonic
// counters, which core 0 turns into per-window deltas.
//

#include "stats.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "bt.h"
#include "config.h"
#include "pico.h"
#include "pico/time.h"
#include "utils.h"

extern bool spk_active;

namespace {

struct Latency {
    uint32_t count;
    uint64_t sum_us;
    uint32_t max_us;

    void add(uint32_t us) {
        count++;
        sum_us += us;
        max_us = std::max(max_us, us);
    }
};

struct Window {
    uint32_t bt_in_reports;
    uint32_t bt_in_gap_max_us;
    Latency usb_in;
    uint32_t usb_in_failures;
    uint32_t usb_out_reports;
    Latency ctl;
    Latency aud;
    uint32_t aud_gap_max_us;
    uint32_t send_queue_max;
    uint32_t send_queue_drops;
    uint32_t l2cap_errors;
    uint32_t usb_audio_frames;
    uint32_t haptic_frames;
    uint32_t haptic_drops;
    uint32_t spk_pcm_drops;
    uint32_t loops;
    uint32_t loop_max_us;
    uint32_t loops_over_1ms;
    uint32_t blocking_waits;
    uint32_t blocking_max_us;
};

Window win{};
uint64_t window_start_us = 0;

// Input latency: the arrival time of the newest controller report, and of the
// report currently waiting on the USB endpoint.
uint64_t last_bt_in_us = 0;
bool new_bt_input = false;
uint64_t usb_in_pending_us = 0;

uint64_t last_loop_us = 0;
uint64_t last_aud_sent_us = 0;

struct SectionWindow {
    uint32_t max_us;
    uint32_t over_500us;
    uint64_t total_us;
};
SectionWindow sections[STATS_SEC_COUNT]{};
uint64_t loop_window_start_us = 0;
// Link counters for report 0xFD: gaps since its last read, and the
// monotonic BtLinkInfo counters as of that read.
uint32_t loop_gaps_over_5ms = 0;
uint32_t link_mode_changes_seen = 0;
uint32_t link_role_changes_seen = 0;

// Click detection for the audio latency test, see stats_usb_audio().
uint64_t last_loud_us = 0;
uint64_t click_us = 0;
uint16_t click_count = 0;

// Haptics levels for report 0xFF, see stats_haptic_level().
struct HapticsWindow {
    uint32_t samples;
    uint32_t silent;
    uint32_t lost;
    uint32_t low;
    uint32_t mid;
    uint32_t high;
    uint32_t clipped;
    uint32_t in_peak;
    float out_peak;
    // float: the RP2350 FPU is single precision, ample for one-second windows.
    float sum;         // total level of the samples that are not silent
    float round_loss;  // part of it rounding toward zero removes
    float clip_loss;   // part of it clipping removes
};
HapticsWindow hap{};
uint64_t hap_window_start_us = 0;

// Rumble and trigger output from the host, also reported through 0xFF.
struct OutputWindow {
    uint32_t rumble_reports;
    uint32_t rumble_improved;
    uint32_t rumble_active;
    uint8_t heavy_peak;
    uint8_t light_peak;
    uint32_t trigger_reports;
};
OutputWindow output{};
uint8_t rumble_reduction = 0xFF;

// Core 1 counters: monotonic, read and differenced by core 0.
volatile uint32_t spk_frames_total = 0;
volatile uint32_t spk_drops_total = 0;
uint32_t spk_frames_seen = 0;
uint32_t spk_drops_seen = 0;

uint16_t sat16(uint64_t v) {
    return v > 0xFFFF ? 0xFFFF : (uint16_t) v;
}

uint16_t avg16(const Latency &l) {
    return l.count ? sat16(l.sum_us / l.count) : 0;
}

// Haptics packets: 0x36 (single) and 0x39 (double) carry haptics and speaker
// audio; 0x32 is haptics-only when its first block is 0x91 with 4 bytes of
// flags (update_state() and update_mic_status() also use 0x32, with 0x90 or
// one flag byte). packet[0] is the 0xA2 HID header.
bool is_audio_packet(const uint8_t *packet) {
    const uint8_t id = packet[1];
    if (id == 0x36 || id == 0x39) return true;
    return id == 0x32 && packet[3] == 0x91 && packet[4] == 4;
}

} // namespace

void __not_in_flash_func(stats_loop_tick)() {
    const uint64_t now = time_us_64();
    if (last_loop_us != 0) {
        const uint32_t dt = (uint32_t) std::min<uint64_t>(now - last_loop_us, UINT32_MAX);
        win.loop_max_us = std::max(win.loop_max_us, dt);
        if (dt > 1000) win.loops_over_1ms++;
    }
    win.loops++;
    last_loop_us = now;
}

void __not_in_flash_func(stats_bt_input)() {
    const uint64_t now = time_us_64();
    if (last_bt_in_us != 0) {
        const uint32_t gap = (uint32_t) std::min<uint64_t>(now - last_bt_in_us, UINT32_MAX);
        win.bt_in_gap_max_us = std::max(win.bt_in_gap_max_us, gap);
        if (gap > 5000) loop_gaps_over_5ms++;
    }
    win.bt_in_reports++;
    last_bt_in_us = now;
    new_bt_input = true;
}

void __not_in_flash_func(stats_usb_input_queued)() {
    // Only the first report carrying a new controller report is timed; in the
    // fixed polling modes the same data is sent again until the next one.
    usb_in_pending_us = new_bt_input ? last_bt_in_us : 0;
    new_bt_input = false;
}

void __not_in_flash_func(stats_usb_input_failed)() {
    win.usb_in_failures++;
}

void __not_in_flash_func(stats_usb_input_complete)() {
    if (usb_in_pending_us == 0) return;
    win.usb_in.add((uint32_t) std::min<uint64_t>(time_us_64() - usb_in_pending_us, UINT32_MAX));
    usb_in_pending_us = 0;
}

void __not_in_flash_func(stats_usb_output)(const SetStateData &state) {
    win.usb_out_reports++;
    if (state.EnableRumbleEmulation || state.EnableImprovedRumbleEmulation) {
        // Copies: std::max cannot bind references to packed fields.
        const uint8_t heavy = state.RumbleEmulationLeft;
        const uint8_t light = state.RumbleEmulationRight;
        output.rumble_reports++;
        if (state.EnableImprovedRumbleEmulation) output.rumble_improved++;
        if (heavy || light) output.rumble_active++;
        output.heavy_peak = std::max(output.heavy_peak, heavy);
        output.light_peak = std::max(output.light_peak, light);
    }
    if (state.AllowLeftTriggerFFB || state.AllowRightTriggerFFB) output.trigger_reports++;
    if (state.AllowMotorPowerLevel) rumble_reduction = state.RumbleMotorPowerReduction;
}

void __not_in_flash_func(stats_send_queued)(bool queued, uint8_t level) {
    if (!queued) {
        win.send_queue_drops++;
        return;
    }
    win.send_queue_max = std::max<uint32_t>(win.send_queue_max, level);
}

void __not_in_flash_func(stats_sent)(const uint8_t *packet, uint32_t queued_us, bool ok) {
    const uint64_t now = time_us_64();
    if (!ok) {
        win.l2cap_errors++;
        return;
    }
    const uint32_t lat = (uint32_t) now - queued_us; // time_us_32() based, wraps safely
    if (is_audio_packet(packet)) {
        win.aud.add(lat);
        if (last_aud_sent_us != 0) {
            win.aud_gap_max_us = std::max(win.aud_gap_max_us,
                                          (uint32_t) std::min<uint64_t>(now - last_aud_sent_us, UINT32_MAX));
        }
        last_aud_sent_us = now;
    } else {
        win.ctl.add(lat);
    }
}

void __not_in_flash_func(stats_usb_audio)(const int16_t *samples, uint32_t frames, uint32_t channels) {
    win.usb_audio_frames += frames;

    // Haptics are the last two channels.
    for (uint32_t i = 0; i < frames; i++) {
        const int16_t *frame = samples + i * channels;
        for (uint32_t c = channels - 2; c < channels; c++) {
            const uint32_t level = (uint32_t) std::abs((int32_t) frame[c]);
            hap.in_peak = std::max(hap.in_peak, level);
        }
    }

    // Click detection for tools/audio_latency.py on the haptics channels
    // (the last two). The first loud sample after a quiet gap is a click;
    // the rest of its burst only extends the gap.
    constexpr int16_t threshold = 16384;
    constexpr uint64_t quiet_gap_us = 200000;
    bool loud = false;
    for (uint32_t i = 0; i < frames && !loud; i++) {
        const int16_t *frame = samples + i * channels;
        for (uint32_t c = channels - 2; c < channels; c++) {
            if (frame[c] >= threshold || frame[c] <= -threshold) {
                loud = true;
                break;
            }
        }
    }
    if (!loud) return;
    const uint64_t now = time_us_64();
    if (last_loud_us == 0 || now - last_loud_us > quiet_gap_us) {
        click_us = now;
        click_count++;
    }
    last_loud_us = now;
}

uint16_t stats_read_audio(uint8_t *buffer, uint16_t reqlen) {
    StatsAudioReport r{};
    r.version = STATS_AUDIO_REPORT_VERSION;
    r.click_count = click_count;
    r.click_age_us = click_us ? (uint32_t) std::min<uint64_t>(time_us_64() - click_us, UINT32_MAX) : 0;
    const uint16_t n = std::min<uint16_t>(sizeof(r), reqlen);
    memcpy(buffer, &r, n);
    return n;
}

void __not_in_flash_func(stats_haptic_frame)(bool dropped) {
    win.haptic_frames++;
    if (dropped) win.haptic_drops++;
}

void __not_in_flash_func(stats_haptic_level)(float level) {
    const float a = std::fabs(level);
    hap.samples++;
    if (a == 0.0f) {
        hap.silent++;
        return;
    }
    hap.out_peak = std::max(hap.out_peak, a);
    hap.sum += a;
    // The same conversion as audio.cpp: truncate, then clamp to -128..127.
    const int sent = static_cast<int>(level);
    if (sent > 127 || sent < -128) {
        hap.clipped++;
        hap.clip_loss += a - (sent > 0 ? 127.0f : 128.0f);
        return;
    }
    hap.round_loss += a - (float) std::abs(sent);
    if (a < 1.0f) hap.lost++;
    else if (a < 8.0f) hap.low++;
    else if (a < 32.0f) hap.mid++;
    else hap.high++;
}

uint16_t stats_read_haptics(uint8_t *buffer, uint16_t reqlen) {
    const uint64_t now = time_us_64();
    const auto share_x100 = [](float part, float whole) {
        return whole > 0 ? sat16((uint64_t) (part / whole * 10000.0f + 0.5f)) : (uint16_t) 0;
    };
    StatsHapticsReport r{};
    r.version = STATS_HAPTICS_REPORT_VERSION;
    r.window_ms = hap_window_start_us ? sat16((now - hap_window_start_us) / 1000) : 0;
    r.samples = hap.samples;
    r.silent = hap.silent;
    r.lost = hap.lost;
    r.low = hap.low;
    r.mid = hap.mid;
    r.high = hap.high;
    r.clipped = hap.clipped;
    r.in_peak = sat16(hap.in_peak);
    r.out_peak_x100 = sat16((uint64_t) (hap.out_peak * 100.0f + 0.5f));
    const uint32_t active = hap.samples - hap.silent;
    r.mean_x100 = active ? sat16((uint64_t) (hap.sum / (float) active * 100.0f + 0.5f)) : 0;
    r.round_loss_x100 = share_x100(hap.round_loss, hap.sum);
    r.clip_loss_x100 = share_x100(hap.clip_loss, hap.sum);
    r.rumble_reports = sat16(output.rumble_reports);
    r.rumble_improved = sat16(output.rumble_improved);
    r.rumble_active = sat16(output.rumble_active);
    r.rumble_heavy_peak = output.heavy_peak;
    r.rumble_light_peak = output.light_peak;
    r.trigger_reports = sat16(output.trigger_reports);
    r.rumble_reduction = rumble_reduction;
    hap = HapticsWindow{};
    output = OutputWindow{};
    hap_window_start_us = now;

    const uint16_t n = std::min<uint16_t>(sizeof(r), reqlen);
    memcpy(buffer, &r, n);
    return n;
}

void __not_in_flash_func(stats_spk_pcm_drop)() {
    win.spk_pcm_drops++;
}

void __not_in_flash_func(stats_spk_frame)(bool dropped) {
    spk_frames_total = spk_frames_total + 1;
    if (dropped) spk_drops_total = spk_drops_total + 1;
}

void __not_in_flash_func(stats_blocking_wait)(uint32_t us) {
    win.blocking_waits++;
    win.blocking_max_us = std::max(win.blocking_max_us, us);
}

void __not_in_flash_func(stats_section_end)(StatsSection section, uint32_t start_us) {
    const uint32_t us = time_us_32() - start_us;
    SectionWindow &s = sections[section];
    s.max_us = std::max(s.max_us, us);
    if (us > 500) s.over_500us++;
    s.total_us += us;
}

uint16_t stats_read_loop(uint8_t *buffer, uint16_t reqlen) {
    const uint64_t now = time_us_64();
    StatsLoopReport r{};
    r.version = STATS_LOOP_REPORT_VERSION;
    r.section_count = STATS_SEC_COUNT;
    r.window_ms = loop_window_start_us ? sat16((now - loop_window_start_us) / 1000) : 0;
    for (uint8_t i = 0; i < STATS_SEC_COUNT; i++) {
        r.section[i].max_us = sat16(sections[i].max_us);
        r.section[i].over_500us = sat16(sections[i].over_500us);
        r.section[i].total_us = (uint32_t) std::min<uint64_t>(sections[i].total_us, UINT32_MAX);
        sections[i] = SectionWindow{};
    }
    loop_window_start_us = now;

    BtLinkInfo link{};
    bt_get_link_info(&link);
    r.link_role = link.role;
    r.link_mode = link.mode;
    r.link_interval = link.interval;
    r.link_mode_changes = sat16(link.mode_changes - link_mode_changes_seen);
    r.link_role_changes = sat16(link.role_changes - link_role_changes_seen);
    link_mode_changes_seen = link.mode_changes;
    link_role_changes_seen = link.role_changes;
    r.bt_in_gaps_over_5ms = sat16(loop_gaps_over_5ms);
    loop_gaps_over_5ms = 0;

    const uint16_t n = std::min<uint16_t>(sizeof(r), reqlen);
    memcpy(buffer, &r, n);
    return n;
}

uint16_t stats_read(uint8_t *buffer, uint16_t reqlen) {
    const uint64_t now = time_us_64();
    const Config_body &cfg = get_config();

    StatsReport r{};
    r.version = STATS_REPORT_VERSION;
    r.flags = (bt_is_connected() ? 0x01 : 0) |
              (spk_active ? 0x02 : 0) |
              (cfg.speaker_select != 3 ? 0x04 : 0) |
              (cfg.packet_mode == 1 ? 0x08 : 0);
    r.window_ms = window_start_us ? sat16((now - window_start_us) / 1000) : 0;

    r.bt_in_reports = sat16(win.bt_in_reports);
    r.bt_in_gap_max_us = sat16(win.bt_in_gap_max_us);
    r.usb_in_reports = sat16(win.usb_in.count);
    r.usb_in_lat_avg_us = avg16(win.usb_in);
    r.usb_in_lat_max_us = sat16(win.usb_in.max_us);
    r.usb_in_failures = sat16(win.usb_in_failures);

    r.usb_out_reports = sat16(win.usb_out_reports);
    r.ctl_sent = sat16(win.ctl.count);
    r.ctl_lat_avg_us = avg16(win.ctl);
    r.ctl_lat_max_us = sat16(win.ctl.max_us);
    r.aud_sent = sat16(win.aud.count);
    r.aud_lat_avg_us = avg16(win.aud);
    r.aud_lat_max_us = sat16(win.aud.max_us);
    r.aud_gap_max_us = sat16(win.aud_gap_max_us);
    r.send_queue_max = (uint8_t) std::min<uint32_t>(win.send_queue_max, 0xFF);
    r.send_queue_drops = sat16(win.send_queue_drops);
    r.l2cap_errors = sat16(win.l2cap_errors);

    const uint32_t spk_frames = spk_frames_total;
    const uint32_t spk_drops = spk_drops_total;
    r.usb_audio_frames = win.usb_audio_frames;
    r.haptic_frames = sat16(win.haptic_frames);
    r.haptic_drops = sat16(win.haptic_drops);
    r.spk_frames = sat16(spk_frames - spk_frames_seen);
    r.spk_drops = sat16(win.spk_pcm_drops + (spk_drops - spk_drops_seen));
    spk_frames_seen = spk_frames;
    spk_drops_seen = spk_drops;

    r.loops = win.loops;
    r.loop_max_us = sat16(win.loop_max_us);
    r.loops_over_1ms = sat16(win.loops_over_1ms);
    r.blocking_waits = sat16(win.blocking_waits);
    r.blocking_max_us = sat16(win.blocking_max_us);

    int8_t rssi = 0;
    bt_get_signal_strength(&rssi);
    r.rssi = rssi;

    win = Window{};
    window_start_us = now;
    // The pass that serves this read is cut short by the reset; start timing
    // the next pass from here.
    last_loop_us = now;

    const uint16_t n = std::min<uint16_t>(sizeof(r), reqlen);
    memcpy(buffer, &r, n);
    return n;
}
