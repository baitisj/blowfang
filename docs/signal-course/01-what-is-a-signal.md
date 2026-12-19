# 1. What is a signal?

A radio signal is a steady wave, the **carrier**, that someone wiggles on purpose to carry a message. The wiggle is called **modulation**. A receiver's whole job is to undo that wiggle and get the message back, which is **demodulation**.

The carrier is a sine wave millions of times a second. ACARS uses 131,550,000 cycles a second (131.550 MHz); our test channel is 440.850 MHz. You can't hear that, so the message rides on top as a slower wave you *can* hear: an audio tone of a few hundred to a few thousand cycles a second (hertz, Hz).

There are two basic ways to put audio on a carrier:

- **AM, amplitude modulation.** The carrier gets louder and softer in step with the audio. Its frequency never changes. Aircraft voice and ACARS use AM, because a pilot can still hear a weak AM station under a strong one.
- **FM, frequency modulation.** The carrier stays the same loudness, but its frequency slides up and down a few kilohertz in step with the audio. Most handheld ham radios, including the K6, are built mainly for FM.

Think of a flashlight beam. AM is dimming and brightening it. FM is keeping it equally bright but shifting its colour a little toward red and toward blue. A colour meter would read FM perfectly and see nothing of the dimming. A light meter would read AM perfectly and see nothing of the colour change. Keep that picture: it is the whole ACARS story in one sentence.

## Data as tones

To send data instead of voice, a sender switches between two (or four) fixed tones or frequencies. That is **FSK, frequency-shift keying**. Each tone stands for a bit value. How fast the sender switches is the **baud** rate (say *BAWD*): symbols per second.

The signals in this course, and how each one is built:

| Signal | Carrier wiggle | Data inside | Speed |
| --- | --- | --- | --- |
| ACARS (airliners) | AM | two audio tones, 1200 and 2400 Hz (MSK) | 2400 bits/s |
| APRS (ham positions) | FM | two audio tones, 1200 and 2200 Hz (AFSK) | 1200 bits/s |
| POCSAG (pagers) | FM, shifted directly | two carrier frequencies | 512, 1200 or 2400 bits/s |
| DMR (digital voice) | FM, shifted directly | four carrier frequencies | 4800 symbols/s |

Look at the second column. Three of the four signals are FM. One is AM. Hold that thought.

## The ACARS tones, up close

ACARS uses a scheme called **MSK** (minimum-shift keying). Every bit lasts 1/2400 of a second. During that time the audio is either:

- **one whole cycle of 2400 Hz**, which means "this bit is the same as the one before", or
- **half a cycle of 1200 Hz**, which means "this bit changed".

That half cycle is the troublemaker of Lesson 6. A half cycle of 1200 Hz lasts exactly as long as a whole cycle of 2400 Hz, so the two kinds of bit differ only in their shape inside a very short window, about 0.4 thousandths of a second.

## Try it

1. A carrier at 131.550 MHz makes how many cycles in one second?
2. ACARS sends 2400 bits per second. How long does one bit last, in microseconds (millionths of a second)?
3. In the flashlight picture, which meter would you need to read ACARS? Which would you need to read APRS?

<details>
<summary>Answers</summary>

1. 131,550,000.
2. 1/2400 of a second is about 417 microseconds.
3. ACARS is AM, so the light meter; APRS is FM, so the colour meter.

</details>

Next: [Inside a radio receiver](02-inside-a-radio-receiver.md)
