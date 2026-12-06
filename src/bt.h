//
// Created by awalol on 2026/3/4.
//

#ifndef DS5_BRIDGE_BT_H
#define DS5_BRIDGE_BT_H

#include <cstdint>
#include <vector>

enum CHANNEL_TYPE {
    INTERRUPT,
    CONTROL
};

typedef void (*bt_data_callback_t)(CHANNEL_TYPE channel, uint8_t *data, uint16_t len);
typedef void (*bt_disconnect_callback_t)();

struct SetStateData;

int bt_init();
void bt_register_data_callback(bt_data_callback_t callback);
// Called after the controller's ACL link is gone and the HID channels are closed.
void bt_register_disconnect_callback(bt_disconnect_callback_t callback);
bool bt_disconnect();
bool bt_is_connected();

struct BtLinkInfo {
    uint8_t role;          // 0 the dongle is central, 1 peripheral, 0xFF no link
    uint8_t mode;          // HCI mode: 0 active, 1 hold, 2 sniff
    uint16_t interval;     // sniff/hold interval in 0.625 ms slots
    uint32_t mode_changes; // since boot
    uint32_t role_changes; // since boot
};
void bt_get_link_info(BtLinkInfo *info);
void bt_write(const uint8_t *data, uint16_t len);
void bt_get_signal_strength(int8_t *rssi);
std::vector<uint8_t> get_feature_data(uint8_t reportId, uint16_t len);

// Issue a GET_REPORT (0x43 <id>) over the HID control channel and pump the BT
// stack until the matching 0xA3 response arrives, or until timeout_ms expires.
// Returns the cached/just-received report body (without the report id byte).
// Must be called from the main context (e.g. the USB GET_REPORT callback): it
// drives cyw43_arch_poll() itself and never calls tud_task().
std::vector<uint8_t> get_feature_data_live(uint8_t reportId, uint16_t timeout_ms);

void init_feature();
void set_feature_data(uint8_t reportId, uint8_t* data,uint16_t len);
void bt_inquiring_led();
// BOOTSEL button actions, dispatched from button_functions.cpp.
void bt_bootsel_click_action();
void bt_bootsel_hold_action();
void bt_blacklist_persist_if_dirty();
void update_state(const SetStateData& state);

#endif //DS5_BRIDGE_BT_H
