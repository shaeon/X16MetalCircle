/* for test_cpu.c: functions of the machine that the memory map calls (no headers: only the names matter) */
#define STUB(name) __attribute__((weak)) int name() { return 0; }
STUB(SDL_RWFromFile) STUB(SDL_RWclose) STUB(SDL_RWwrite) STUB(YM_read_status) STUB(YM_write_reg) STUB(audio_render) STUB(cartridge_read) STUB(cartridge_write)
STUB(machine_sync_devices) STUB(midi_serial_read) STUB(midi_serial_write) STUB(print_iso8859_15_char) STUB(serialcard_read) STUB(serialcard_write) STUB(stop6502)
STUB(via1_read) STUB(via1_write) STUB(via2_read) STUB(via2_write) STUB(wav_recorder_get_state) STUB(wav_recorder_set)
