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
int fm1_bluetooth_configure(unsigned features);
int fm1_flash_read(uint32_t offset, void *data, size_t bytes);
int fm1_flash_write(uint32_t offset, const void *data, size_t bytes);
int fm1_flash_erase(uint32_t offset);
void fm1_led_set(unsigned key, int on);
#endif
