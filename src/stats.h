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

struct SetStateData;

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

// Main loop sections timed by StatsSectionTimer, in loop order.
enum StatsSection : uint8_t {
    STATS_SEC_BT_POLL,   // cyw43_arch_poll(): Bluetooth receive and send
    STATS_SEC_USB_TASK,  // tud_task(): USB events and callbacks
    STATS_SEC_AUDIO,     // audio_loop(): mic, haptics resampling, audio packets
    STATS_SEC_INPUT,     // send_input_report()
    STATS_SEC_BUTTON,    // button_check(): BOOTSEL polling
    STATS_SEC_OTHER,     // wake, shortcuts, touchpad mouse, LEDs
    STATS_SEC_COUNT
};

#define STATS_LOOP_REPORT_ID 0xFD
#define STATS_LOOP_REPORT_VERSION 2

struct __attribute__((packed)) StatsSectionTiming {
    uint16_t max_us;      // longest single run in the window
    uint16_t over_500us;  // runs longer than 0.5 ms
    uint32_t total_us;    // time spent in the window
};

// Payload of feature report 0xFD: where the main loop spends its time, and
// the state of the Bluetooth link, since the previous read of this report.
struct __attribute__((packed)) StatsLoopReport {
    uint8_t version;
    uint8_t section_count;
    uint16_t window_ms;
    StatsSectionTiming section[STATS_SEC_COUNT];

    // Bluetooth link
    uint8_t link_role;          // 0 the dongle is central, 1 peripheral, 0xFF no link
    uint8_t link_mode;          // 0 active, 1 hold, 2 sniff
    uint16_t link_interval;     // sniff interval in 0.625 ms slots
    uint16_t link_mode_changes;
    uint16_t link_role_changes;
    uint16_t bt_in_gaps_over_5ms; // gaps between controller input reports
};
static_assert(sizeof(StatsLoopReport) <= 63, "must fit the 63-byte feature report");

#define STATS_AUDIO_REPORT_ID 0xFE
#define STATS_AUDIO_REPORT_VERSION 1

// Payload of feature report 0xFE: the last click tools/audio_latency.py
// played into the haptics channels. A click is a haptics sample of at least
// half full scale after 200 ms of quieter audio. The host turns the age into
// an arrival time on its own clock.
struct __attribute__((packed)) StatsAudioReport {
    uint8_t version;
    uint16_t click_count;   // clicks detected since boot
    uint32_t click_age_us;  // time since the last one was read from USB
};
static_assert(sizeof(StatsAudioReport) <= 63, "must fit the 63-byte feature report");

#define STATS_HAPTICS_REPORT_ID 0xFF
#define STATS_HAPTICS_REPORT_VERSION 1

// Payload of feature report 0xFF: how strong the haptics are, and what rumble
// and trigger output the host sends, since the previous read of this report.
// Haptics levels are in 8-bit steps (127 is full scale) of the 3 kHz samples
// sent to the controller, before they are rounded, so they show what the
// conversion to 8 bits loses. Haptics counts cover both channels.
struct __attribute__((packed)) StatsHapticsReport {
    uint8_t version;
    uint16_t window_ms;
    uint32_t samples;
    uint32_t silent;          // exactly zero from the host
    uint32_t lost;            // below one step: sent as zero
    uint32_t low;             // 1 to 8 steps
    uint32_t mid;             // 8 to 32 steps
    uint32_t high;            // 32 to 128 steps
    uint32_t clipped;         // over full scale, cut to 127
    uint16_t in_peak;         // highest 16-bit sample on the haptics channels from USB
    uint16_t out_peak_x100;   // highest level, in hundredths of a step
    uint16_t mean_x100;       // average level of the samples that are not silent
    uint16_t round_loss_x100; // share of the total level lost to rounding toward zero, 0.01 %
    uint16_t clip_loss_x100;  // share lost to clipping, 0.01 %

    // Output reports from the host (rumble, triggers)
    uint16_t rumble_reports;   // with a rumble emulation flag set
    uint16_t rumble_improved;  // of those, asking for the improved emulation
    uint16_t rumble_active;    // of those, with a motor value above zero
    uint8_t rumble_heavy_peak; // highest heavy (left) motor value
    uint8_t rumble_light_peak; // highest light (right) motor value
    uint16_t trigger_reports;  // setting a left or right trigger effect
    uint8_t rumble_reduction;  // last RumbleMotorPowerReduction with its allow flag, 0xFF if never
};
static_assert(sizeof(StatsHapticsReport) <= 63, "must fit the 63-byte feature report");

#if ENABLE_STATS

#include "hardware/timer.h"

void stats_loop_tick();
void stats_bt_input();
void stats_usb_input_queued();
void stats_usb_input_failed();
void stats_usb_input_complete();
void stats_usb_output(const SetStateData &state);
void stats_send_queued(bool queued, uint8_t level);
void stats_sent(const uint8_t *packet, uint32_t queued_us, bool ok);
void stats_usb_audio(const int16_t *samples, uint32_t frames, uint32_t channels);
void stats_haptic_frame(bool dropped);
void stats_haptic_level(float level);   // one 3 kHz sample, in 8-bit steps before rounding
void stats_spk_pcm_drop();
void stats_spk_frame(bool dropped);     // core 1
void stats_blocking_wait(uint32_t us);
void stats_section_end(StatsSection section, uint32_t start_us);
uint16_t stats_read(uint8_t *buffer, uint16_t reqlen);
uint16_t stats_read_loop(uint8_t *buffer, uint16_t reqlen);
uint16_t stats_read_audio(uint8_t *buffer, uint16_t reqlen);
uint16_t stats_read_haptics(uint8_t *buffer, uint16_t reqlen);

// Times one main loop section from construction to the end of its scope.
class StatsSectionTimer {
public:
    explicit StatsSectionTimer(StatsSection section) : section_(section), start_us_(time_us_32()) {}
    ~StatsSectionTimer() { stats_section_end(section_, start_us_); }
    StatsSectionTimer(const StatsSectionTimer &) = delete;
    StatsSectionTimer &operator=(const StatsSectionTimer &) = delete;

private:
    StatsSection section_;
    uint32_t start_us_;
};

#else

static inline void stats_loop_tick() {}
static inline void stats_bt_input() {}
static inline void stats_usb_input_queued() {}
static inline void stats_usb_input_failed() {}
static inline void stats_usb_input_complete() {}
static inline void stats_usb_output(const SetStateData &) {}
static inline void stats_send_queued(bool, uint8_t) {}
static inline void stats_sent(const uint8_t *, uint32_t, bool) {}
static inline void stats_usb_audio(const int16_t *, uint32_t, uint32_t) {}
static inline void stats_haptic_frame(bool) {}
static inline void stats_haptic_level(float) {}
static inline void stats_spk_pcm_drop() {}
static inline void stats_spk_frame(bool) {}
static inline void stats_blocking_wait(uint32_t) {}

class StatsSectionTimer {
public:
    explicit StatsSectionTimer(StatsSection) {}
};

#endif

#endif //DS5_BRIDGE_STATS_H
