// Helpers for the StickS3: stopping a spoken reply, tunes and timers.
//
// Stopping a reply:
//
// ESPHome's own voice_assistant.stop does nothing once a reply is playing on a
// plain speaker, and Home Assistant keeps sending that reply until the next
// question starts. So this ends the session on the stick and throws away the
// rest of the old audio until the next question has been understood.
#pragma once
#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <utility>
#include <vector>
#include "qrcodegen.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/voice_assistant/voice_assistant.h"

namespace stick {

using esphome::speaker::Speaker;
using esphome::voice_assistant::State;
using esphome::voice_assistant::VoiceAssistant;

// Reaches the few internal parts that ESPHome doesn't offer publicly
template<typename Tag, typename Tag::type Member> struct Open {
  friend constexpr typename Tag::type part(Tag) { return Member; }
};
#define STICK_OPEN(tag, member, ...) \
  struct tag { \
    using type = __VA_ARGS__; \
    friend constexpr type part(tag); \
  }; \
  template struct Open<tag, &VoiceAssistant::member>;

STICK_OPEN(StateNow, state_, State VoiceAssistant::*)
STICK_OPEN(StateNext, desired_state_, State VoiceAssistant::*)
STICK_OPEN(Output, speaker_, Speaker *VoiceAssistant::*)
STICK_OPEN(Unplayed, speaker_buffer_size_, size_t VoiceAssistant::*)
STICK_OPEN(Waiting, wait_for_stream_end_, bool VoiceAssistant::*)
STICK_OPEN(Ended, stream_ended_, bool VoiceAssistant::*)
STICK_OPEN(SetState, set_state_, void (VoiceAssistant::*)(State, State))
STICK_OPEN(Signal, signal_stop_, void (VoiceAssistant::*)())
STICK_OPEN(Clear, clear_buffers_, void (VoiceAssistant::*)(bool))
STICK_OPEN(StopTimer, cancel_timeout, bool (esphome::Component::*)(uint32_t))
#undef STICK_OPEN

// Accepts audio and drops it
class Sink : public Speaker {
 public:
  size_t play(const uint8_t *data, size_t length) override { return length; }
  void start() override {}
  void stop() override {}
  bool has_buffered_data() const override { return false; }
};
inline Sink sink;

// Listening, thinking or speaking. False once the last word has been spoken.
inline bool busy(VoiceAssistant *va, Speaker *speaker) {
  if (!va->is_running())
    return false;
  return va->*part(StateNow{}) != State::RESPONSE_FINISHED || va->*part(Unplayed{}) > 0 || speaker->has_buffered_data();
}

// End everything now
inline void cancel(VoiceAssistant *va, Speaker *speaker) {
  va->request_stop();
  const State now = va->*part(StateNow{});
  if (now == State::STOP_MICROPHONE || now == State::STOPPING_MICROPHONE) {
    va->*part(StateNext{}) = State::IDLE;
  } else if (now != State::IDLE) {
    (va->*part(Signal{}))();
    (va->*part(SetState{}))(State::IDLE, State::IDLE);
  }
  // Timers still waiting for the old reply to end would cut off the next question
  (va->*part(StopTimer{}))(1);  // playback
  (va->*part(StopTimer{}))(2);  // speaker idle
  va->*part(Output{}) = &sink;
  speaker->stop();
  (va->*part(Clear{}))(true);
}

// A new question was understood, so audio from here on belongs to it
inline void accept_audio(VoiceAssistant *va, Speaker *speaker) {
  if (va->*part(Output{}) != &sink)
    return;
  (va->*part(Clear{}))(false);
  va->*part(Waiting{}) = false;
  va->*part(Ended{}) = false;
  va->*part(Output{}) = speaker;
}

// The button was let go: tell Home Assistant the question is complete. (ESPHome's
// own voice_assistant.stop would make it throw the question away.)
inline bool listening(VoiceAssistant *va) { return va->*part(StateNow{}) == State::STREAMING_MICROPHONE; }
inline void finish_question(VoiceAssistant *va) {
  auto *api = va->get_api_connection();
  if (!listening(va) || api == nullptr)
    return;
  esphome::api::VoiceAssistantAudio end;
  end.end = true;
  api->send_message(end);
  (va->*part(SetState{}))(State::STOP_MICROPHONE, State::AWAITING_RESPONSE);
}

// A short tune: pairs of pitch (0 = silence) and length in milliseconds
inline std::vector<uint8_t> tune(std::initializer_list<std::pair<int, int>> notes) {
  std::vector<uint8_t> out;
  for (const auto &note : notes) {
    const int count = note.second * 16;
    for (int i = 0; i < count; i++) {
      // Fade each end a little, so notes don't click
      const float fade = std::min(1.0f, std::min(i, count - i) / 80.0f);
      const float wave = note.first ? sinf(2.0f * 3.14159265f * note.first * i / 16000.0f) : 0.0f;
      const int16_t v = (int16_t) (wave * fade * 11000.0f);
      out.push_back(v & 0xFF);
      out.push_back((v >> 8) & 0xFF);
    }
  }
  return out;
}

inline void sound(Speaker *speaker, const std::vector<uint8_t> &audio) { speaker->play(audio.data(), audio.size()); }

// The running timer that ends first, or nullptr. Ones at zero are over.
inline const esphome::voice_assistant::Timer *next_timer(VoiceAssistant *va) {
  const esphome::voice_assistant::Timer *best = nullptr;
  for (const auto &t : va->get_timers()) {
    if (t.seconds_left > 0 && (best == nullptr || t.seconds_left < best->seconds_left))
      best = &t;
  }
  return best;
}

// The pages behind the second button. Home Assistant fills them in.
struct Page {
  const char *id, *title;
  std::string big, side, lines[4];
  uint32_t loaded = 0;
};
inline Page pages[] = {{"home", "Ready"}, {"weather", "Weather"}, {"scores", "Scores"}, {"markets", "Markets"}, {"lights", "Lights"}, {"network", "Network"}, {"timers", "Timers"}};
inline constexpr int PAGES = 7, TIMERS = 6;

// Wi-Fi networks to show as QR codes, sent by Home Assistant. Kept in memory only
// while they're on screen, and never written to the log.
struct Wifi {
  std::vector<std::string> names, codes;
  std::vector<bool> dots;
  int now = -1, size = 0;  // now = -1: nothing showing
  uint32_t since = 0;
};
inline Wifi wifi;
inline void hide_wifi() { wifi = Wifi(); }
// Works out the code for one network. The buffers are too big for the stack.
inline void pick_wifi(int which) {
  wifi.now = which;
  wifi.size = 0;
  wifi.since = esphome::millis();
  auto work = std::make_unique<uint8_t[]>(qrcodegen_BUFFER_LEN_MAX), qr = std::make_unique<uint8_t[]>(qrcodegen_BUFFER_LEN_MAX);
  if (!qrcodegen_encodeText(wifi.codes[which].c_str(), work.get(), qr.get(), qrcodegen_Ecc_LOW, qrcodegen_VERSION_MIN, 10, qrcodegen_Mask_AUTO, true))
    return;
  wifi.size = qrcodegen_getSize(qr.get());
  wifi.dots.assign(wifi.size * wifi.size, false);
  for (int i = 0; i < wifi.size * wifi.size; i++) wifi.dots[i] = qrcodegen_getModule(qr.get(), i % wifi.size, i / wifi.size);
}

// Pick up to turn on. Sets the BMI270 motion sensor to signal the M5PM1 power
// chip when it moves, and keeps only those two powered. Register values follow
// Bosch's BMI270 driver and M5Stack's M5PM1 driver.
template<typename Chip> bool put(Chip *chip, uint8_t reg, uint8_t clear, uint8_t set) {
  for (int i = 0; i < 3; i++) {
    uint8_t now;
    if (chip->read_bytes(reg, &now, 1) && chip->write_byte(reg, (now & ~clear) | set))
      return true;
    esphome::delay(5);
  }
  return false;
}
// True when it's picked up while dozing: a firm move, or a new angle since it
// started. Call it often, and with restart = true when the doze begins.
template<typename Imu> bool picked_up(Imu *imu, bool restart = false) {
  static uint32_t last = 0;
  static int16_t first[3], before[3];
  static int samples = 0, firm = 0;
  if (restart) { samples = firm = 0; return false; }
  const uint32_t now = esphome::millis();
  if (now - last < 150) return false;
  last = now;
  uint8_t raw[6];
  if (imu->is_failed() || !imu->read_bytes(0x0C, raw, 6)) return false;
  bool moved = false, turned = false;
  for (int i = 0; i < 3; i++) {
    const int16_t v = (int16_t) (raw[2 * i] | (raw[2 * i + 1] << 8));
    if (samples == 0) first[i] = before[i] = v;
    if (abs(v - before[i]) > 650) moved = true;    // about 80 mg
    if (abs(v - first[i]) > 1640) turned = true;   // about 12 degrees
    before[i] = v;
  }
  samples++;
  firm = moved || turned ? firm + 1 : 0;
  return firm >= 3;  // one knock isn't a pick-up
}

// Which way up it is, as the screen's rotation in degrees: 90 = on its side with
// the main button on the right, 270 = button on the left, 0 = upright with the
// button below the screen, 180 = button above. -1 = can't say (flat, halfway
// between two or being swung about).
template<typename Imu> int facing(Imu *imu) {
  uint8_t raw[6];
  if (imu->is_failed() || !imu->read_bytes(0x0C, raw, 6)) return -1;
  int32_t v[3];
  for (int i = 0; i < 3; i++) v[i] = (int16_t) (raw[2 * i] | (raw[2 * i + 1] << 8));
  const int32_t total = v[0] * v[0] / 64 + v[1] * v[1] / 64 + v[2] * v[2] / 64;  // 8192 is 1 g
  if (total < 5734 * 5734 / 64 || total > 10650 * 10650 / 64) return -1;  // not 0.7 to 1.3 g
  const int32_t x = abs(v[0]), y = abs(v[1]);
  if (std::max(x, y) < 3460) return -1;  // tipped up less than 25 degrees
  if (y * 4 > x * 5) return v[1] > 0 ? 90 : 270;
  if (x * 4 > y * 5) return v[0] < 0 ? 0 : 180;
  return -1;
}

// The side the screen should be on, or -1 to leave it
template<typename Imu> int screen_side(Imu *imu, const std::string &choice) {
  if (choice == "Sideways") return 90;
  if (choice == "Sideways, flipped") return 270;
  if (choice == "Upright") return 0;
  const int side = facing(imu);
  return choice == "Automatic, sideways only" && side % 180 == 0 ? -1 : side;
}

// True once it has lain still for three seconds. Call it often.
template<typename Imu> bool is_still(Imu *imu) {
  static uint32_t last = 0;
  static int16_t before[3];
  static int calm = 0;
  const uint32_t now = esphome::millis();
  if (now - last > 1000) calm = -1;  // starting over
  else if (now - last < 200) return calm >= 15;
  last = now;
  uint8_t raw[6];
  if (imu->is_failed() || !imu->read_bytes(0x0C, raw, 6)) return false;
  bool moved = false;
  for (int i = 0; i < 3; i++) {
    const int16_t v = (int16_t) (raw[2 * i] | (raw[2 * i + 1] << 8));
    if (abs(v - before[i]) > 330) moved = true;  // about 40 mg
    before[i] = v;
  }
  calm = moved || calm < 0 ? 0 : calm + 1;
  return calm >= 15;
}
template<typename Imu, typename Power> bool wake_on_motion(Imu *imu, Power *power, bool on) {
  // Off first: GPIO4 wakes nothing, and the sensor isn't powered while off
  bool ok = put(power, 0x18, 1 << 4, 0) && put(power, 0x07, 1 << 5, 0);
  if (!on || imu->is_failed())
    return ok && !on;
  uint8_t f[16];
  ok = ok && imu->write_byte(0x7C, 0x00);  // full power while changing settings
  esphome::delay(2);
  ok = ok && imu->write_byte(0x2F, 1) && imu->read_bytes(0x30, f, 16);
  if (!ok)
    return false;
  const uint16_t how_long = 10 | 0xE000;  // 200 ms, on any axis
  const uint16_t how_hard = ((f[14] | (f[15] << 8)) & 0x7800) | 0xA0 | 0x8000;  // about 80 mg, enabled
  f[12] = how_long & 0xFF; f[13] = how_long >> 8;
  f[14] = how_hard & 0xFF; f[15] = how_hard >> 8;
  ok = imu->write_bytes(0x30, f, 16);
  ok = ok && imu->write_byte(0x40, 0x17) && imu->write_byte(0x7D, 0x04);  // accelerometer only, low power
  ok = ok && imu->write_byte(0x53, 0x08) && imu->write_byte(0x55, 0x00) && imu->write_byte(0x56, 0x40);  // pulse INT1 low
  ok = ok && imu->write_byte(0x7C, 0x01);
  esphome::delay(400);  // let it settle, so the change itself doesn't count as motion
  ok = ok && put(power, 0x17, 0x03, 0) && put(power, 0x10, 1 << 4, 0);   // GPIO4 is a plain input
  ok = ok && put(power, 0x19, 1 << 4, 0) && put(power, 0x06, 0, 0x14);   // falling edge, 3.3 V rail on
  return ok && put(power, 0x07, 0, 1 << 5) && put(power, 0x18, 1 << 3, 1 << 4);  // keep the rail, allow the wake
}

}  // namespace stick
