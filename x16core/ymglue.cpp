#include "ymglue.h"
#include "ymfm_opm.h"
#include <cstdint>

class ym2151_interface : public ymfm::ymfm_interface {
	public:
		ym2151_interface():
			m_chip(*this),
			m_timers{0, 0},
			m_busy_timer{ 0 },
			m_irq_status{ false }
		{ }
		~ym2151_interface() { }

		virtual void ymfm_sync_mode_write(uint8_t data) override {
			m_engine->engine_mode_write(data);
		}

		virtual void ymfm_sync_check_interrupts() override {
			m_engine->engine_check_interrupts();
		}

		virtual void ymfm_set_timer(uint32_t tnum, int32_t duration_in_clocks) override {
			if (tnum >= 2) return;
			m_timers[tnum] = duration_in_clocks;
		}

		virtual void ymfm_set_busy_end(uint32_t clocks) override {
			m_busy_timer = clocks;
		}

		virtual bool ymfm_is_busy() override {
			return m_busy_timer > 0;
		}

		virtual void ymfm_update_irq(bool asserted) override {
			m_irq_status = asserted;
		}

		void update_clocks(int cycles) {
			m_busy_timer = std::max(0, m_busy_timer - (64 * cycles));
			for (int i = 0; i < 2; ++i) {
				/* [x16metal] what is left over counts for the next period: the rate of the
				 * timer does not depend on how often we come here */
				int left = 64 * cycles;
				while (left > 0 && m_timers[i] > 0) {
					const int n = std::min(left, m_timers[i]);
					left -= n;
					m_timers[i] -= n;
					if (m_timers[i] == 0) {
						m_engine->engine_timer_expired(i);
					}
				}
			}	
		}

		/* 'accepted': the machine core has already seen that the chip was not busy */
		bool write(uint8_t addr, uint8_t value, bool accepted) {
			if (accepted || !ymfm_is_busy()) {
				if (addr == 0x08) {               /* key on/off: track it for the idle detection */
					if (value & 0x78) {
						m_silent_run = 0;         /* a key-on: the chip must really run again */
						m_keyed_ops |= 1u << (value & 7);
					} else {
						m_keyed_ops &= ~(1u << (value & 7));
					}
				}
				m_chip.write_address(addr);
				m_chip.write_data(value);
				return true;
			}
			return false;
		}

		void generate(int16_t* output, uint32_t numsamples) {
			int s = 0;
			int ls, rs;
			update_clocks(numsamples);
			if (m_silent_run >= SILENT_SAMPLES && !m_keyed_ops) {
				/* Idle: every channel is keyed off and the output has been exactly 0 for a long
				 * time, so nothing can change until the next key-on.  Skip the synthesis (the
				 * timers and the busy flag above still advance); this saves CPU and heat. */
				for (uint32_t i = 0; i < numsamples * 2; i++) output[i] = 0;
				return;
			}
			for (uint32_t i = 0; i < numsamples; i++) {
				m_chip.generate(&opm_out);
				ls = opm_out.data[0];
				rs = opm_out.data[1];
				if (ls < -32768) ls = -32768;
				if (ls > 32767) ls = 32767;
				if (rs < -32768) rs = -32768;
				if (rs > 32767) rs = 32767;
				output[s++] = ls;
				output[s++] = rs;
				if ((ls | rs) == 0) {
					if (m_silent_run < SILENT_SAMPLES) m_silent_run++;
				} else {
					m_silent_run = 0;
				}
			}
		}

		uint8_t read_status() {
			return m_chip.read_status();
		}

		bool irq() {
			return m_irq_status;
		}

	private:
		ymfm::ym2151 m_chip;
		int32_t m_timers[2];
		int32_t m_busy_timer;
		bool m_irq_status;
#ifdef YM_NOSKIP                                             /* host test: reference without the skip */
		static constexpr uint32_t SILENT_SAMPLES = 0x7fffffffu;
#else
		static constexpr uint32_t SILENT_SAMPLES = 16384;   /* about 0.3 s of exact silence */
#endif
		uint32_t m_silent_run = 0;
		uint32_t m_keyed_ops = 0;                            /* bit per channel with a key-on */

		ymfm::ym2151::output_data opm_out;
};

namespace {
	ym2151_interface sound;           /* sound core: makes the samples */
	ym2151_interface model;           /* machine core: only its timers, IRQ and busy flag */
	bool initialized = false;
}

extern "C" {
	#include "sound_model.h"

	void YM_Create(int clock) {
		// clock is fixed at 3.579545MHz
	}

	void YM_init(int sample_rate, int frame_rate) {
		// args are ignored
		initialized = true;
	}

	void YM_stream_update(uint16_t* output, uint32_t numsamples) {
		if (initialized) sound.generate((int16_t*)output, numsamples);
	}

	void snd_ym_write(uint8_t reg, uint8_t val) {
		if (initialized) sound.write(reg, val, true);
	}

	void ym_model_step(uint32_t samples) {
		model.update_clocks((int)samples);
	}

	void YM_write_reg(uint8_t reg, uint8_t val) {
		if (initialized && model.write(reg, val, false)) sound_journal_ym(reg, val);
	}

	uint8_t YM_read_status() {
		if (initialized)
			return model.read_status();
		else
			return 0x00; // prevent programs that wait for the busy flag to clear from locking up (emulator compromise)
	}

	bool YM_irq() {
		if (initialized)
			return model.irq();
		else
			return false;
	}
}
