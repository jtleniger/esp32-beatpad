# Pins

The firmware scans these inputs in table order. `include/pads.h` also sets the
MIDI note and per-pad sensitivity gain; reorder that table to match the
physical layout.

All pads play on MIDI channel 10, the General MIDI percussion channel. Each pad
uses a different GM drum key, so the notes select the drum sound:

| Pad | Board pin | GPIO | ADC | GM note | Drum sound | Gain Q8 |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 26 | 4 | ADC2_CH0 | 36 | Bass Drum 1 | 259 |
| 1 | 23 | 15 | ADC2_CH3 | 38 | Acoustic Snare | 492 |
| 2 | 15 | 13 | ADC2_CH4 | 42 | Closed Hi-Hat | 256 |
| 3 | 13 | 12 | ADC2_CH5 | 46 | Open Hi-Hat | 275 |
| 4 | 9 | 25 | ADC2_CH8 | 45 | Low Tom | 247 |
| 5 | 5 | 34 | ADC1_CH6 | 47 | Low-Mid Tom | 237 |
| 6 | 8 | 33 | ADC1_CH5 | 50 | High Tom | 268 |
| 7 | 7 | 32 | ADC1_CH4 | 49 | Crash Cymbal 1 | 257 |

The default map is a starting point, not a claim about the physical pad order.
Change the notes in `include/pads.h` to match how you mounted the pads. The GM
percussion range is 35 to 81; the names of the common notes and some
alternatives are in that header.

GPIO4, GPIO15, GPIO13, GPIO12, and GPIO25 are ADC2 pins. ADC2 reads fail when
Wi-Fi or Bluetooth is active, so this firmware keeps both radios off. Gain Q8
256 is unity; pad 1 needs 492 because its input is about 1.9 times less
sensitive. Re-measure the gains after changing a piezo, an amplifier, or the
mounting.
