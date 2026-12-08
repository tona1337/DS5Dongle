//
// Created by awalol on 2026/3/4.
//

#include <cstdio>
#include "log.h"
#include "bsp/board_api.h"
#include "bt.h"
#include "button_functions.h"
#include "utils.h"
#include "resample.h"
#include "audio.h"
#include "btstack_util.h"
#include "button_remap.h"
#if ENABLE_DEBUG
#include "debug.h"
#endif
#include "wake.h"
#include "usb.h"
#include "button_shortcut.h"
#include "touchpad_mouse.h"
#include "hardware/clocks.h"
#include "hardware/vreg.h"
#include "hardware/watchdog.h"
#include "pico/cyw43_arch.h"
#if ENABLE_SERIAL
#include "pico/stdio_usb.h"
#endif
#include "config.h"
#include "cmd.h"
#include "status_gpio.h"
#include "stats.h"
#include "pico/time.h"
#if ENABLE_BATT_LED
#include "battery_led.h"
#endif

uint8_t reportSeqCounter = 0;
uint8_t packetCounter = 0;
bool spk_active = false;

USBGetStateData interrupt_in_data{};

// interrupt_in_data holds controller data the host has not been sent yet.
static bool report_dirty = false;

// Dock detection: the controller must report dock contact for 2 s in a row
// before sleep / disconnect fires. Reset on every disconnect so a reconnect
// starts a fresh 2 s window.
static bool dock_latched = false;
static uint64_t dock_start_us = 0;

// Hands the controller state to the gamepad IN endpoint when it is free.
//
// New controller data (report_dirty) goes out as soon as possible: this is
// called when a report arrives over Bluetooth, when the host has read the
// previous one, and once per main loop pass as a fallback. Waiting for the
// next loop pass instead would add up to a whole pass, which is longest while
// game audio is being processed.
//
// The fixed polling modes (0-2) also repeat the last state whenever the
// endpoint is idle, as a wired controller does; `allow_repeat` limits that to
// the main loop. Real-time mode (3) sends each controller report once.
static void __not_in_flash_func(send_input_report)(bool allow_repeat) {
    if (usb_keyboard_only || usb_reconfiguring || !tud_hid_ready()) return;
    if (!report_dirty && !(allow_repeat && get_config().polling_rate_mode != 3)) return;

    USBGetStateData report = interrupt_in_data;
    touchpad_mouse_filter_report(report);
    button_remap_apply(report);
    if (tud_hid_report(0x01, &report, sizeof(report))) {
        report_dirty = false;
        stats_usb_input_queued();
    } else {
        // report_dirty stays set, so the next call retries.
        stats_usb_input_failed();
        LOG("[USBHID] tud_hid_report error\n");
    }
}

// Invoked by TinyUSB once the host has read a report. For the gamepad
// (instance 0) this is the earliest moment the next report can be queued.
void tud_hid_report_complete_cb(uint8_t instance, uint8_t const *report, uint16_t len) {
    (void) report;
    (void) len;
    if (instance == 0 && !usb_keyboard_only) {
        stats_usb_input_complete();
        send_input_report(false);
    }
}

void __not_in_flash_func(on_bt_data)(CHANNEL_TYPE channel, uint8_t *data, uint16_t len) {
    if (channel == INTERRUPT && len > 2 && data[1] == 0x31) {
        // Mic audio: controller signals mic payload via bit1 of data[2];
        // the opus-encoded mic frame starts at data+4.
        if ((data[2] >> 1) & 1) {
            if (len >= 4) {
                mic_add_queue(data + 4, len - 4);
            }
            return;
        }
        // Everything below reads up to data + 3 + sizeof(interrupt_in_data);
        // a shorter frame would read stale bytes past its end (e.g. a false
        // dock bit in data[56]).
        if (len < 3 + sizeof(interrupt_in_data)) {
            return;
        }
        stats_bt_input();
        if ((data[56] & 1) != interrupt_in_data.PluggedHeadphones) {
            set_headset(data[56] & 1);
        }
        // Keep MuteLight in sync with the controller's current mute state,
        // primarily for handling USB Audio mute commands.
        if (((data[56] >> 2) & 1) != interrupt_in_data.MicMuted) {
            const SetStateData state{
                .AllowMuteLight = 1,
                .MuteLightMode = ((data[56] >> 2) & 1) ? MuteLight::On : MuteLight::Off,
            };
            update_state(state);
        }
        // The mute button is deliberately not turned into a mic-mute command
        // here: doing so fought the game's own mute setting, and a wired DS5
        // does not toggle mute outside games either.

        // Dock: USB power without USB data (a host cable sets both); require
        // sustained dock contact for 2 seconds before triggering sleep / disconnect.
        // This prevents accidental triggers if the controller is momentarily placed
        // or adjusted in the cradle.
        const bool docked = (data[56] >> 6) & 1;
        const uint64_t now_us = time_us_64();
        if (!docked) {
            dock_latched = false;
            dock_start_us = 0;
        } else if (get_config().sleep_on_dock || get_config().disconnect_on_dock) {
            if (dock_start_us == 0) {
                dock_start_us = now_us;
            } else if (!dock_latched && (now_us - dock_start_us >= 2000000)) { // 2s continuous dock delay
                dock_latched = true;
                LOG("[BT] Dock confirmed (status1=0x%02X)\n", data[56]);
                if (get_config().sleep_on_dock) {
                    LOG("[Dock] Triggering host sleep\n");
                    trigger_host_sleep();
                }
                if (get_config().disconnect_on_dock) {
                    LOG("[Dock] Disconnecting BT\n");
                    bt_disconnect();
                }
            }
        }

        // Wake-on-PS must observe every BT input report regardless of polling
        // mode: the wake feature has its own state to maintain (button-byte
        // diff for edge detection) and short-circuiting it on non-2 polling
        // modes silently breaks wake while the host is suspended.
        wake_on_bt_input(data + 3, len - 3);
        memcpy(&interrupt_in_data, data + 3, sizeof(interrupt_in_data));
        if (!usb_keyboard_only && !usb_reconfiguring) {
            button_shortcut_tick(interrupt_in_data);
            touchpad_mouse_tick(interrupt_in_data);
        }

        report_dirty = true;
        send_input_report(false);
#if ENABLE_BATT_LED
        battery_led_note_report();
#endif
    }
}

// The input report the host sees while no controller is connected: sticks
// centred, nothing pressed or touched, no headset or dock, and the battery
// reported as fully charged rather than empty, so neither the host nor the
// low-battery LED warns about a controller that is not there.
static USBGetStateData neutral_input_report() {
    USBGetStateData report{};
    report.LeftStickX = 0x80;
    report.LeftStickY = 0x80;
    report.RightStickX = 0x80;
    report.RightStickY = 0x80;
    report.SeqNo = 0x01;
    report.DPad = None;
    report.Touch.Finger[0].NotTouching = 1;
    report.Touch.Finger[1].NotTouching = 1;
    report.Power = Complete;
    return report;
}

// Called by bt.cpp once the controller link is gone. Sends the neutral report
// so the host releases every button and stick, and lets the shortcut and
// touchpad-mouse state machines release anything they hold.
static void on_bt_disconnect() {
    interrupt_in_data = neutral_input_report();
    set_headset(false);
    dock_latched = false;
    dock_start_us = 0;
    if (!usb_keyboard_only && !usb_reconfiguring) {
        button_shortcut_tick(interrupt_in_data);
        touchpad_mouse_tick(interrupt_in_data);
    }
    report_dirty = true;
    send_input_report(false);
}

// Invoked when received GET_REPORT control request
// Application must fill buffer report's content and return its length.
// Return zero will cause the stack to STALL request
uint16_t tud_hid_get_report_cb(uint8_t itf, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen) {
#ifdef ENABLE_WAKE_HID
    if (itf == usb_keyboard_instance()) {
        if (reqlen >= 8) {
            memset(buffer, 0, 8);
            return 8;
        }
        return 0;
    }
    if (usb_keyboard_only) return 0;
#endif
    (void) itf;
    (void) report_id;
    (void) report_type;
    (void) buffer;
    (void) reqlen;

#if ENABLE_STATS
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == STATS_REPORT_ID) {
        return stats_read(buffer, reqlen);
    }
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == STATS_LOOP_REPORT_ID) {
        return stats_read_loop(buffer, reqlen);
    }
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == STATS_AUDIO_REPORT_ID) {
        return stats_read_audio(buffer, reqlen);
    }
    if (report_type == HID_REPORT_TYPE_FEATURE && report_id == STATS_HAPTICS_REPORT_ID) {
        return stats_read_haptics(buffer, reqlen);
    }
#endif

    if (is_pico_cmd(report_id)) {
        return pico_cmd_get(report_id, buffer, reqlen);
    }

    // Reports that must mirror the controller's live state: the DSE profile
    // slots (0x70-0x7B) and the test-command result (0x81). Hold the USB
    // control transfer while the BT GET is in flight; get_feature_data_live()
    // pumps the BT stack (not tud_task()) until the 0xA3 reply arrives or the
    // timeout expires, then falls back to the last cached body.
    if (report_id == 0x81 || (report_id >= 0x70 && report_id <= 0x7B)) {
        std::vector<uint8_t> live = get_feature_data_live(report_id, 250);
        if (live.empty()) return 0;
        const uint16_t n = live.size() < reqlen ? (uint16_t) live.size() : reqlen;
        memcpy(buffer, live.data(), n);
        return n;
    }

    std::vector<uint8_t> feature_data = get_feature_data(report_id, reqlen);
    if (feature_data.empty()) return 0;
    const uint16_t n = feature_data.size() < reqlen ? (uint16_t) feature_data.size() : reqlen;
    memcpy(buffer, feature_data.data(), n);
    return n;
}

bool tud_audio_set_itf_cb(uint8_t rhport, tusb_control_request_t const *p_request) {
    (void) rhport;
    uint8_t const itf = tu_u16_low(p_request->wIndex); // wInterface
    uint8_t const alt = tu_u16_low(p_request->wValue); // bAlternateSetting

    if (itf == 1) {
        LOG("[AUDIO] Set interface Speaker to alternate setting %d\n", alt);
        spk_active = alt;
    }
    if (itf == 2) { // ITF_NUM_AUDIO_STREAMING_IN (microphone)
        LOG("[AUDIO] Set interface Microphone to alternate setting %d\n", alt);
        set_mic_active(alt);
    }

    return true;
}

// Output report 0x02 (SetStateData, without the report id) from the host,
// sent to the controller as BT output report 0x31.
static void forward_output_report(uint8_t const *data, uint16_t len) {
    // An output report with no body has nothing to forward.
    if (len == 0) {
        return;
    }
    uint8_t outputData[78]{};
    outputData[0] = 0x31;
    outputData[1] = reportSeqCounter << 4;
    reportSeqCounter = (reportSeqCounter + 1) & 0x0F;
    outputData[2] = 0x10;
    SetStateData state{};
    // A short report fills only what it carries; the rest stays zero
    // instead of being read from past the end of the transfer.
    const uint16_t n = len < sizeof(SetStateData) ? len : (uint16_t) sizeof(SetStateData);
    memcpy(&state, data, n);
    stats_usb_output(state); // as the host sent it, before the settings below

    const auto &config = get_config();
    if (config.trigger_reduce > 0) {
        state.AllowMotorPowerLevel = 1;
        state.TriggerMotorPowerReduction = config.trigger_reduce;
    }
    if (config.speaker_gain > 0) {
        state.AllowAudioControl2 = 1;
        state.SpeakerCompPreGain = config.speaker_gain;
    }
    if (config.mic_select != 0) {
        state.AllowAudioControl = 1;
        state.MicSelect = config.mic_select;
        state.NoiseCancelEnable = 1;
    }
    // Linux hid-playstation sends AudioControl 0 / 0x30 on every headset
    // plug/unplug; with NoiseCancelEnable cleared the speaker is attenuated
    // (#263), so keep it set here too.
    if (state.AllowAudioControl) {
        state.NoiseCancelEnable = 1;
    }
    if (config.lock_volume == 1) {
        state.AllowHeadphoneVolume = 0;
        state.AllowMicVolume = 0;
        state.AllowSpeakerVolume = 0;
        state.AllowAudioMute = 0;
        state.AllowMuteLight = 0;
    }

    memcpy(outputData + 3, &state, sizeof(SetStateData));
    bt_write(outputData, sizeof(outputData));
#if ENABLE_VERBOSE
    printf_hexdump(outputData,sizeof(outputData));
#endif
}

// Invoked when received SET_REPORT control request or
// received data on OUT endpoint ( Report ID = 0, Type = 0 )
void tud_hid_set_report_cb(uint8_t itf, uint8_t report_id, hid_report_type_t report_type, uint8_t const *buffer,
                           uint16_t bufsize) {
#ifdef ENABLE_WAKE_HID
    if (itf == usb_keyboard_instance()) {
        // Drop keyboard SET_REPORT (host LED state).
        return;
    }
#endif
    (void) itf;
    (void) report_id;
    (void) report_type;
    (void) buffer;
    (void) bufsize;

    if (is_pico_cmd(report_id)) {
        // TinyUSB owns this buffer. USB printf() may re-enter tud_task() and reuse it,
        // so copy the entire command before printing or processing it.
        uint8_t buf_copy[CFG_TUD_HID_EP_BUFSIZE];
        const uint16_t n = bufsize < sizeof(buf_copy) ? bufsize : (uint16_t) sizeof(buf_copy);
        memcpy(buf_copy, buffer, n);

#if ENABLE_VERBOSE
        LOG("[HID] Receive 0x%02X setting config, funcid:0x%02X\n", report_id, buf_copy[0]);
#endif

        pico_cmd_set(report_id, buf_copy, n);
        return;
    }

    // Feature reports written by the host must reach the controller: 0x80 is
    // the test command / DSE unlock, 0x60-0x62 are profile blocks.
    // set_feature_data() adds the 0x53 BT wrapper and recomputes the CRC that
    // the USB path leaves as zero (USB does not validate it, BT does).
    if (report_type == HID_REPORT_TYPE_FEATURE &&
        (report_id == 0x80 || (report_id >= 0x60 && report_id <= 0x62))) {
        // TinyUSB owns this buffer and the BT pump can re-enter USB printf,
        // so copy it before touching anything else.
        uint8_t buf_copy[CFG_TUD_HID_EP_BUFSIZE];
        const uint16_t n = bufsize < sizeof(buf_copy) ? bufsize : (uint16_t) sizeof(buf_copy);
        memcpy(buf_copy, buffer, n);
        set_feature_data(report_id, buf_copy, n);
        return;
    }

    // Output report 0x02 arrives on the interrupt OUT endpoint (report_id 0,
    // the id in buffer[0]) or, e.g. from HidD_SetOutputReport, as SET_REPORT
    // on the control pipe (report_id 2, TinyUSB has stripped the id).
    if (report_id == 0 && bufsize > 0 && buffer[0] == 0x02) {
        forward_output_report(buffer + 1, bufsize - 1);
    } else if (report_type == HID_REPORT_TYPE_OUTPUT && report_id == 0x02) {
        forward_output_report(buffer, bufsize);
    }
}

int main() {
    // A clock above 150 MHz (and its 1.20 V core voltage) is set by the SDK at
    // startup, before main(); see DS5_SYS_CLOCK_KHZ in CMakeLists.txt.
#if SYS_CLOCK_KHZ == 150000
    vreg_set_voltage(VREG_VOLTAGE_DEFAULT); // the VREG keeps 1.20 V from older firmware until a power cycle
#endif

    board_init();
    config_load();
#if !ENABLE_SERIAL
    usb_keyboard_only = get_config().enable_wake;
#endif
    tusb_rhport_init_t dev_init = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_FULL
    };
    tusb_init(BOARD_TUD_RHPORT, &dev_init);
#if !ENABLE_SERIAL
    if (!usb_keyboard_only) {
        sleep_ms(150);
        tud_disconnect();
    }
#endif
    board_init_after_tusb();
#if ENABLE_SERIAL
    stdio_usb_init();
    while (!stdio_usb_connected()) {
        tud_task();
    }
    sleep_ms(150);
#endif

    if (cyw43_arch_init()) {
        // Returning here hangs the board (the watchdog isn't armed yet) until
        // it is unplugged; reboot instead so the next boot retries.
        LOG("Failed to initialize CYW43, rebooting\n");
        sleep_ms(500);
        watchdog_reboot(0, 0, 0);
        while (true) {
            tight_loop_contents();
        }
    }
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, false);

#ifdef CYW43_WL_GPIO_SMPS_PIN
    cyw43_arch_gpio_put(CYW43_WL_GPIO_SMPS_PIN, true);
#endif

#if ENABLE_BATT_LED
    battery_led_init();
#endif

#if !ENABLE_SERIAL
    if (watchdog_caused_reboot()) {
        LOG("Rebooted by Watchdog!\n");
        // After a crash reboot, flash the LED three times.
        for (int i = 0; i < 6; i++) {
            if (i % 2 == 0) {
                cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, true);
            } else {
                cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, false);
            }
            sleep_ms(500);
        }
    } else {
        LOG("Clean boot\n");
    }
#endif

    wake_init();

    gpio_on_disconnect();

    bt_init();
    bt_register_data_callback(on_bt_data);
    bt_register_disconnect_callback(on_bt_disconnect);

    audio_init();

#if !ENABLE_SERIAL
    watchdog_enable(1000, true);
#endif

    // Each block is timed in the measurement build (StatsSectionTimer is empty
    // otherwise).
    while (1) {
        stats_loop_tick();
#if !ENABLE_SERIAL
        watchdog_update();
#endif
        {
            StatsSectionTimer timer(STATS_SEC_BT_POLL);
            cyw43_arch_poll();
        }
        {
            StatsSectionTimer timer(STATS_SEC_USB_TASK);
            tud_task();
        }
        {
            StatsSectionTimer timer(STATS_SEC_OTHER);
            wake_task();
            button_shortcut_task();
            touchpad_mouse_task();
        }
        {
            StatsSectionTimer timer(STATS_SEC_AUDIO);
            audio_loop();
        }
        {
            // Second Bluetooth check per pass: input that arrived during the
            // audio work above reaches the host now instead of a whole pass
            // later. It costs next to nothing when no data is waiting: the
            // poll only does bus work once the radio has signalled new data.
            StatsSectionTimer timer(STATS_SEC_BT_POLL);
            cyw43_arch_poll();
        }
#if ENABLE_DEBUG
        debug_log_core1_stack_usage();
#endif
        {
            StatsSectionTimer timer(STATS_SEC_INPUT);
            send_input_report(true);
        }
        {
            StatsSectionTimer timer(STATS_SEC_BUTTON);
            button_check();
        }
        {
            StatsSectionTimer timer(STATS_SEC_OTHER);
#if ENABLE_BATT_LED
            battery_led_tick();
#endif
            bt_inquiring_led();
        }
    }
}
