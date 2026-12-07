# Pins

The firmware scans these inputs in table order. `include/pads.h` also sets the
MIDI channel and note for each pad; reorder that table to match the physical
layout.

| Pad | Board pin | GPIO | ADC | Default MIDI channel |
| --- | --- | --- | --- | --- |
| 0 | 26 | 4 | ADC2_CH0 | 1 |
| 1 | 23 | 15 | ADC2_CH3 | 2 |
| 2 | 15 | 13 | ADC2_CH4 | 3 |
| 3 | 13 | 12 | ADC2_CH5 | 4 |
| 4 | 9 | 25 | ADC2_CH8 | 5 |
| 5 | 5 | 34 | ADC1_CH6 | 6 |
| 6 | 8 | 33 | ADC1_CH5 | 7 |
| 7 | 7 | 32 | ADC1_CH4 | 8 |

All pads use note 38 by default. GPIO4, GPIO15, GPIO13, GPIO12, and GPIO25 are
ADC2 pins and need Wi-Fi and Bluetooth to stay off.
