# Glossary

Pronunciation: CAPITALS mark the stressed part; "said as letters" means spell it out.

| Term | Meaning |
| --- | --- |
| **ACARS** (say *AY-cars*) | Aircraft Communications Addressing and Reporting System: short text messages between airliners and the ground, sent in AM on 131.550 MHz and nearby channels. |
| **AFSK** (said as letters) | Audio frequency-shift keying: data sent as two audio tones, which are then sent over FM or AM. APRS uses it. |
| **AGC** (said as letters) | Automatic gain control: the receiver turning its own volume up for weak signals and down for strong ones. |
| **AM** (said as letters) | Amplitude modulation: the message is in how loud the carrier is. |
| **APRS** (said as letters) | Automatic Packet Reporting System: hams' position and short-message reports, FM on 144.390 MHz in North America. |
| **Baud** (say *BAWD*) | Symbols sent per second. With two tones one symbol is one bit. |
| **Carrier** | The steady radio wave that a message is put onto. |
| **CRC** (said as letters) | Cyclic redundancy check: a check value at the end of a block that reveals almost any error inside it. It detects errors; it does not fix them. |
| **dB, dBm** | Decibel: a ratio on a scale of powers of ten (10 dB = 10 times). dBm compares a power with one milliwatt. |
| **Demodulation** | Undoing the modulation to get the message back. |
| **Discriminator** (say *dis-KRIM-ih-nay-ter*) | The FM demodulator: turns changes in frequency into a voltage. Blind to changes in loudness. |
| **DMR** (said as letters) | Digital Mobile Radio: digital voice using four carrier frequencies at 4,800 symbols a second. |
| **False alarm** | A detector firing when no signal is there, usually because noise matched the pattern by luck. |
| **FIFO** (say *FY-foh*) | First in, first out: the chip's small memory that holds received samples until the MCU reads them. |
| **Flywheel clock** | A sample clock that keeps a steady pace and is nudged gently by each signal edge. |
| **FM** (said as letters) | Frequency modulation: the message is in how the carrier's frequency slides up and down. |
| **FSK** (said as letters) | Frequency-shift keying: data sent by switching between fixed frequencies. |
| **IF** (said as letters) | Intermediate frequency: the fixed lower frequency every station is moved to inside a receiver. |
| **IF tap** | On the K6, a 1-bit copy of the IF signal on the chip's GP0 pin, read directly by the MCU. Sensitive only to strong signals (about -79 dBm). |
| **kTB** (said as letters) | The thermal noise floor set by physics: about -174 dBm in each hertz of bandwidth at room temperature. |
| **MCU** (said as letters) | Microcontroller: the radio's small computer, which runs our firmware. |
| **Modulation** | Changing a carrier on purpose so it carries a message. |
| **MSK** (said as letters) | Minimum-shift keying: the FSK used by ACARS, where a changed bit is half a cycle of 1200 Hz and a repeated bit is one cycle of 2400 Hz. |
| **Noise floor** | The level of noise a receiver hears with no signal present. Signals far below it can't be detected. |
| **Parity** (say *PAIR-ih-tee*) | One extra bit per character that makes the count of 1s odd (or even). It detects a single wrong bit but can't say which one. |
| **POCSAG** (say *POCK-sag*) | A pager format: direct FSK at 512, 1,200 or 2,400 bits a second. |
| **Pre-emphasis** (say *pree-EM-fuh-sis*) | A transmitter boosting high audio tones before sending. The receiver is supposed to undo it (de-emphasis). |
| **Preamble, pre-key** | A steady pattern at the start of a transmission that lets the receiver set its level and clock. ACARS's pre-key is a steady 2400 Hz tone. |
| **RSSI** (said as letters) | Received signal strength indicator: the receiver's own meter of how strong the signal (or noise) is. |
| **Sampler** | A circuit that measures a signal at regular moments. Here, the chip's plain FSK receiver answering "going up or down?" thousands of times a second. |
| **Site noise** | Radio noise from the neighbourhood: computers, chargers, lights, power lines. |
| **Slicer** | The part that turns a smooth signal into yes-or-no answers by comparing it with a middle level. |
| **Snap clock** | A sample clock that restarts its count at every signal edge, rounding every gap on its own. |
| **SNR** (said as letters) | Signal-to-noise ratio: how far a signal is above the noise floor, in dB. |
| **Sync word** | A fixed bit pattern that marks where a message starts. |
| **Tap point** | The place in the receiver chain where a decoder takes its copy of the signal. |
| **Zero IF** | A receiver mode with the IF at 0 Hz. On the K6 chip it is the double-sideband mode, and the only way we found to get AM into the FSK receivers. |

Previous: [The detective's checklist](08-the-detectives-checklist.md) · Back to the [course](README.md)
