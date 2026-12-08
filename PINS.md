# Pins

The firmware scans these inputs in table order. `include/pads.h` also sets the
MIDI channel, note, and per-pad sensitivity gain; reorder that table to match
the physical layout.

| Pad | Board pin | GPIO | ADC | Default MIDI channel | Gain Q8 |
| --- | --- | --- | --- | --- | --- |
| 0 | 26 | 4 | ADC2_CH0 | 1 | 259 |
| 1 | 23 | 15 | ADC2_CH3 | 2 | 492 |
| 2 | 15 | 13 | ADC2_CH4 | 3 | 256 |
| 3 | 13 | 12 | ADC2_CH5 | 4 | 275 |
| 4 | 9 | 25 | ADC2_CH8 | 5 | 247 |
| 5 | 5 | 34 | ADC1_CH6 | 6 | 237 |
| 6 | 8 | 33 | ADC1_CH5 | 7 | 268 |
| 7 | 7 | 32 | ADC1_CH4 | 8 | 257 |

All pads use note 38 by default. Gain Q8 256 is unity; pad 1 needs 492 because
its input is about 1.9 times less sensitive. Re-measure the gains after
changing a piezo, an amplifier, or the mounting.
