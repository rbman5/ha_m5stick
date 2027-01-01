// Lets the button stop a reply that is being spoken.
//
// ESPHome's own voice_assistant.stop does nothing once a reply is playing on a
// plain speaker, and Home Assistant keeps sending that reply until the next
// question starts. So this ends the session on the stick and throws away the
// rest of the old audio until the next question has been understood.
#pragma once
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

}  // namespace stick
