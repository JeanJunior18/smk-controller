/* Stub do SDK para testes no PC. */
#ifndef FM1_H
#define FM1_H
#include <stddef.h>
#include <stdint.h>
enum { FM1_MIDI_DIN, FM1_MIDI_USB, FM1_MIDI_BLE };
#define FM1_FLASH_SECTOR_BYTES 4096U
int fm1_midi_send_port(unsigned port, const uint8_t *message, size_t bytes);
uint32_t fm1_millis(void);
void fm1_control_request(void);
unsigned fm1_midi_ready_ports(void);
unsigned fm1_midi_input_source(void);
enum { FM1_BT_AUDIO = 1, FM1_BT_MIDI = 2 };
int fm1_bluetooth_configure(unsigned features);
enum fm1_ble_state { FM1_BLE_OFF, FM1_BLE_IDLE, FM1_BLE_ADVERTISING, FM1_BLE_SCANNING,
    FM1_BLE_CONNECTING, FM1_BLE_DISCOVERING, FM1_BLE_CONNECTED, FM1_BLE_READY, FM1_BLE_DISCONNECTING };
struct fm1_ble_status { uint8_t role, state, count, error, pending; };
void fm1_ble_get_status(struct fm1_ble_status *status);
int fm1_ble_forget_bonds(void);
int fm1_flash_read(uint32_t offset, void *data, size_t bytes);
int fm1_flash_write(uint32_t offset, const void *data, size_t bytes);
int fm1_flash_erase(uint32_t offset);
void fm1_led_set(unsigned key, int on);
#endif
