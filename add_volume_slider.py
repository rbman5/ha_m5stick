import sys
p = sys.argv[1] if len(sys.argv) > 1 else "m5stickc3plus.yaml"
s = open(p).read()
old = "            volume: 80%\n"
assert s.count(old) == 1 and "speaker_volume" not in s and "\nnumber:" not in s, "already changed, or not the file I expected"
s = s.replace(old, "            volume: !lambda 'return id(speaker_volume).state / 100.0f;'\n")
s = s.rstrip("\n") + '''

# Speaker volume slider in Home Assistant. The stick remembers it.
number:
  - platform: template
    id: speaker_volume
    name: "Speaker Volume"
    icon: mdi:volume-high
    unit_of_measurement: "%"
    min_value: 40
    max_value: 85
    step: 1
    initial_value: 72
    restore_value: true
    optimistic: true
    on_value:
      - audio_dac.set_volume:
          id: es8311_dac
          volume: !lambda 'return x / 100.0f;'
'''
open(p, "w").write(s)
print("done")
