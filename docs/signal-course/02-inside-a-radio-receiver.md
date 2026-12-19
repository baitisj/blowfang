# 2. Inside a radio receiver

A receiver is a chain of boxes, and each box can only pass on what the box before it gave it. If one box throws something away, nothing after it can get it back.

Here is the K6's chain, from the antenna to the parts that turn sound into bits:

1. **Antenna.** Picks up every signal in the air at once, plus noise.
2. **Front end.** An amplifier and a switch that picks one of two paths: one for VHF (below 300 MHz) and one for UHF (above). It makes weak signals stronger, and adds a little noise of its own.
3. **Mixer.** Shifts the chosen station down to one fixed, lower frequency called the **IF** (intermediate frequency, said as letters). Every station, wherever it was, now sits in the same place, so the boxes after this one never need retuning.
4. **Channel filter.** Lets through only a narrow slice around our station (wide or narrow setting) and throws away the neighbours.
5. **Demodulators.** The chip has two:
   - the **FM discriminator** (say *dis-KRIM-ih-nay-ter*), which turns *changes in frequency* into a voltage, and
   - the **AM detector**, which turns *changes in loudness* into a voltage.
6. **Audio out.** One of those voltages goes to the speaker. A setting inside the chip (register REG\_47, its "AF source") picks which one.
7. **The chip's two FSK receivers.** These turn audio into bits for the radio's computer (its **MCU**, microcontroller):
   - the **plain FSK receiver**, which asks one yes-or-no question over and over (is the audio going up or down right now?) and saves the answers. It can ask up to about 6,348 times a second.
   - the **tone receiver**, built for one job: telling 1200 Hz from 2400 Hz, at 1200 bits a second.

There is one more door into the MCU, the **IF tap** (the chip's GP0 pin). It is a rough, 1-bit copy of the signal at the IF, taken *before* the channel filter. The MCU can sample it millions of times a second and do all the demodulating itself in software. Lesson 4 explains why that door turned out to be nearly deaf.

## The one fact that decided everything

We found it by experiment, not in a manual: **both FSK receivers are wired to the FM discriminator, and only to it.** The AM detector's output goes to the speaker and nowhere else. The REG\_47 setting only chooses what the *speaker* gets. And the MCU cannot read the speaker audio without a hardware change, which this project does not allow.

Now apply the flashlight picture from Lesson 1. The FM discriminator is the colour meter. An AM signal is a beam being dimmed and brightened. Feed it to the colour meter and the needle barely moves. The ACARS message was in the loudness. The only boxes that could hand bits to the MCU were looking at frequency.

The picture below shows the whole chain, with the dead end marked.

![The K6 receiver chain: two doors into the MCU, and neither carries AM](figures/chain.png)

Every path into the MCU runs through the FM discriminator or the nearly deaf IF tap. The AM detector feeds only the speaker.

## Try it

1. Why does the mixer move every station to the same IF instead of building a filter for each station?
2. You change the speaker's AF source from FM to AM and an AM station suddenly sounds clear in the speaker. Does that prove the FSK receivers now hear AM too? Why or why not?
3. Name the two "doors" by which a received signal can reach the K6's computer.

<details>
<summary>Answers</summary>

1. With one fixed IF, a single set of carefully built filters and demodulators serves every station; sharp filters that retune are hard to build.
2. No. The AF source only picks what the speaker plays. You must test the FSK receivers themselves, as attempts 5 and 11 did.
3. The IF tap (GP0 pin) and the chip's FSK receivers, through their memory (FIFO).

</details>

Previous: [What is a signal?](01-what-is-a-signal.md) · Next: [Noise and the noise floor](03-noise-and-the-noise-floor.md)
