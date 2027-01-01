#pragma once

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/cover/cover.h"
#include "esphome/components/remote_transmitter/remote_transmitter.h"
#include <cinttypes>
#include <cstdio>
#include <vector>

namespace esphome {
namespace simu_hz {

// Gemessene SIMU-Hz / Somfy-RTS-Timings in Mikrosekunden
static constexpr uint32_t SYMBOL_US      = 655;   // ~610-640 / ~1250-1310 µs
static constexpr uint32_t HW_SYNC_HIGH   = 2480;
static constexpr uint32_t HW_SYNC_LOW    = 2615;
static constexpr uint32_t SW_GAP_HIGH    = 4815;
static constexpr uint32_t SW_GAP_LOW     = 1310;

// Typische Kommandos (4-Bit Nibble)
static constexpr uint8_t CMD_MY_STOP = 0x1;
static constexpr uint8_t CMD_UP      = 0x2;
static constexpr uint8_t CMD_DOWN    = 0x4;
static constexpr uint8_t CMD_PROG    = 0xA;

class SimuHzCover : public cover::Cover, public Component {
 public:
  void set_transmitter(remote_transmitter::RemoteTransmitterComponent *tx) { tx_ = tx; }
  void set_address(uint32_t addr) { address_ = addr & 0x00FFFFFFU; }
  void set_rolling_code(uint16_t code) { initial_code_ = code; }
  void set_repeat(int repeat) { repeat_ = repeat; }

  void setup() override {
    char key[24];
    snprintf(key, sizeof(key), "simu_hz_%06" PRIX32, address_ & 0x00FFFFFFU);
    pref_ = global_preferences->make_preference<uint16_t>(fnv1_hash(key));

    uint16_t loaded = initial_code_;
    if (pref_.load(&loaded) && loaded > 0) {
      rolling_code_ = loaded;
    } else {
      rolling_code_ = (initial_code_ == 0) ? 1 : initial_code_;
    }
  }

  // Pairing / Programmiermodus am Motor auslösen (entspricht PROG-Taste)
  void pair_motor() { send_command(CMD_PROG, repeat_); }

  void send_custom_command(uint8_t cmd, int repeats = -1) {
    send_command(cmd, repeats < 0 ? repeat_ : repeats);
  }

  cover::CoverTraits get_traits() override {
    cover::CoverTraits traits;
    traits.set_supports_stop(true);
    return traits;
  }

 protected:
  void control(const cover::CoverCall &call) override {
    if (call.get_stop()) {
      send_command(CMD_MY_STOP, 2);
      current_operation = cover::COVER_OPERATION_IDLE;
      publish_state();
    } else if (call.get_position().has_value()) {
      float pos = *call.get_position();
      if (pos == cover::COVER_OPEN) {
        send_command(CMD_UP, repeat_);
        current_operation = cover::COVER_OPERATION_OPENING;
        position = cover::COVER_OPEN;
        publish_state();
      } else if (pos == cover::COVER_CLOSED) {
        send_command(CMD_DOWN, repeat_);
        current_operation = cover::COVER_OPERATION_CLOSING;
        position = cover::COVER_CLOSED;
        publish_state();
      }
    }
  }

 private:
  remote_transmitter::RemoteTransmitterComponent *tx_{nullptr};
  ESPPreferenceObject pref_;
  uint32_t address_{0};
  uint16_t initial_code_{1};
  uint16_t rolling_code_{1};
  int repeat_{4};

  void save_rolling_code_() { pref_.save(&rolling_code_); }

  void build_frame_(uint8_t cmd, uint16_t code, uint8_t frame[7]) {
    frame[0] = 0xA0 | (cmd & 0x0F);  // Encryption key nibble + command
    frame[1] = (code >> 8) & 0xFF;
    frame[2] = code & 0xFF;
    frame[3] = (address_ >> 16) & 0xFF;
    frame[4] = (address_ >> 8) & 0xFF;
    frame[5] = address_ & 0xFF;

    // Checksum (XOR aller Nibbles)
    uint8_t cksum = 0;
    for (int i = 0; i < 6; i++) {
      cksum ^= frame[i] ^ (frame[i] >> 4);
    }
    frame[6] = cksum & 0x0F;

    // Obfuscation (XOR mit vorherigem Byte)
    for (int i = 1; i < 7; i++) {
      frame[i] ^= frame[i - 1];
    }
  }

  void push_manchester_bit_(std::vector<int32_t> &pulses, uint8_t bit) {
    // IEEE 802.3 / Somfy-Konvention: 1 -> High->Low, 0 -> Low->High
    if (bit) {
      pulses.push_back(static_cast<int32_t>(SYMBOL_US));
      pulses.push_back(-static_cast<int32_t>(SYMBOL_US));
    } else {
      pulses.push_back(-static_cast<int32_t>(SYMBOL_US));
      pulses.push_back(static_cast<int32_t>(SYMBOL_US));
    }
  }

  void send_command(uint8_t cmd, int repeats) {
    if (tx_ == nullptr) return;

    uint8_t frame[7];
    build_frame_(cmd, rolling_code_, frame);

    std::vector<int32_t> pulses;
    pulses.reserve(450);

    // Hardware-Sync (7 kurze Frames wie im Capture)
    for (int i = 0; i < 7; i++) {
      pulses.push_back(static_cast<int32_t>(HW_SYNC_HIGH));
      pulses.push_back(-static_cast<int32_t>(HW_SYNC_LOW));
    }
    // Software-Sync
    pulses.push_back(static_cast<int32_t>(SW_GAP_HIGH));
    pulses.push_back(-static_cast<int32_t>(SW_GAP_LOW));

    // 56 Bits MSB-first
    for (int b = 0; b < 7; b++) {
      for (int bit = 7; bit >= 0; bit--) {
        push_manchester_bit_(pulses, (frame[b] >> bit) & 0x01);
      }
    }
    // Inter-frame silence
    pulses.push_back(-30415);

    auto call = tx_->transmit();
    auto *data = call.get_data();
    data->set_carrier_frequency(0);  // CC1101 erzeugt den 433,42-MHz-Träger selbst
    for (int r = 0; r < repeats; r++) {
      for (int32_t p : pulses) {
        data->item(p > 0 ? p : 0, p < 0 ? -p : 0);
      }
    }
    call.perform();

    // Rolling Code nach erfolgreichem Senden hochzählen und in NVS sichern
    rolling_code_++;
    save_rolling_code_();
  }
};

}  // namespace simu_hz
}  // namespace esphome
