//
// Timing and queue statistics for the measurement build (-DENABLE_STATS=ON).
//
// The firmware keeps running counters; tools/stats.py reads them once a second
// through feature report 0xFC and prints what happened in that window. In a
// normal build every hook below is an empty inline function and the report id
// does not exist.
//

#ifndef DS5_BRIDGE_STATS_H
#define DS5_BRIDGE_STATS_H

#include <cstdint>

#define STATS_REPORT_ID 0xFC
#define STATS_REPORT_VERSION 1

// Payload of feature report 0xFC, little-endian. Durations are in
// microseconds and saturate at 65535. "Window" values cover the time since the
// previous read. Bump STATS_REPORT_VERSION when the layout changes and update
// tools/stats.py to match.
struct __attribute__((packed)) StatsReport {
    uint8_t version;
    uint8_t flags;              // bit0 controller connected, bit1 host speaker stream open,
                                // bit2 speaker enabled, bit3 single-frame packet mode
    uint16_t window_ms;

    // Input: controller -> dongle -> host
    uint16_t bt_in_reports;     // input reports received over Bluetooth
    uint16_t bt_in_gap_max_us;  // longest gap between two of them
    uint16_t usb_in_reports;    // input reports with new data delivered to the host
    uint16_t usb_in_lat_avg_us; // Bluetooth arrival -> host read
    uint16_t usb_in_lat_max_us;
    uint16_t usb_in_failures;   // tud_hid_report() refused a report

    // Output: host -> dongle -> controller
    uint16_t usb_out_reports;   // output reports (rumble, triggers, LEDs) from the host
    uint16_t ctl_sent;          // state packets sent over Bluetooth
    uint16_t ctl_lat_avg_us;    // queued -> handed to the Bluetooth stack
    uint16_t ctl_lat_max_us;
    uint16_t aud_sent;          // haptics/speaker packets sent over Bluetooth
    uint16_t aud_lat_avg_us;
    uint16_t aud_lat_max_us;
    uint16_t aud_gap_max_us;    // longest gap between two audio packets
    uint8_t send_queue_max;     // highest send queue level (capacity 10)
    uint16_t send_queue_drops;  // packets dropped because the queue was full
    uint16_t l2cap_errors;

    // Audio
    uint32_t usb_audio_frames;  // 48 kHz frames received from the host
    uint16_t haptic_frames;     // 3 kHz haptics frames (32 samples) produced
    uint16_t haptic_drops;      // frames overwritten before they were sent
    uint16_t spk_frames;        // Opus speaker frames encoded on core 1
    uint16_t spk_drops;         // PCM or Opus frames overwritten before use

    // Main loop
    uint32_t loops;
    uint16_t loop_max_us;       // longest single pass
    uint16_t loops_over_1ms;
    uint16_t blocking_waits;    // synchronous Bluetooth control-channel waits
    uint16_t blocking_max_us;
    int8_t rssi;                // dBm, last value read
};
static_assert(sizeof(StatsReport) <= 63, "must fit the 63-byte feature report");

#if ENABLE_STATS

void stats_loop_tick();
void stats_bt_input();
void stats_usb_input_queued();
void stats_usb_input_failed();
void stats_usb_input_complete();
void stats_usb_output();
void stats_send_queued(bool queued, uint8_t level);
void stats_sent(const uint8_t *packet, uint32_t queued_us, bool ok);
void stats_usb_audio(uint32_t frames);
void stats_haptic_frame(bool dropped);
void stats_spk_pcm_drop();
void stats_spk_frame(bool dropped);     // core 1
void stats_blocking_wait(uint32_t us);
uint16_t stats_read(uint8_t *buffer, uint16_t reqlen);

#else

static inline void stats_loop_tick() {}
static inline void stats_bt_input() {}
static inline void stats_usb_input_queued() {}
static inline void stats_usb_input_failed() {}
static inline void stats_usb_input_complete() {}
static inline void stats_usb_output() {}
static inline void stats_send_queued(bool, uint8_t) {}
static inline void stats_sent(const uint8_t *, uint32_t, bool) {}
static inline void stats_usb_audio(uint32_t) {}
static inline void stats_haptic_frame(bool) {}
static inline void stats_spk_pcm_drop() {}
static inline void stats_spk_frame(bool) {}
static inline void stats_blocking_wait(uint32_t) {}

#endif

#endif //DS5_BRIDGE_STATS_H
