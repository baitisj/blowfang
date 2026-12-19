# 1. What SSB is

Most handheld radios, the Mini included, talk with **FM**. On the HF bands, and for long-distance
contacts on 2 m and 70 cm, hams use something else: **single sideband**, SSB. An SSB signal is
narrow, it puts all its power into the sound itself, and in a weak, noisy contact it's often still
understandable when FM has turned into hiss. This chapter explains what it is.

## Sound is a mix of tones

When you speak, your voice makes the air pressure wiggle. A microphone turns those wiggles into an
electrical signal that wiggles the same way. A pure whistle is one smooth wiggle at one
frequency, say 1000 times a second (1000 Hz). A voice is messier: at every moment it's a mix of
many tones at once, some loud and some soft, and the mix changes all the time as you move your
mouth.

For a radio to carry speech that people can understand, it only needs the tones from about
**300 Hz to 3000 Hz**. Telephones have used that range for a century. That's the top panel of the
figure below: a voice's tones, spread across a 2700 Hz wide slice of frequencies.

![A voice, the same voice as AM, and as SSB](figures/sidebands.png)

## A carrier, and what happens when you change its strength

A radio transmitter makes a **carrier**: one smooth wave at a very high frequency. The Mini's
carrier in this course is at 440.850 MHz, 440,850,000 wiggles a second. A carrier on its own
carries nothing. To send sound, the transmitter has to *change* the carrier in step with the
sound. That's called **modulation**.

The oldest way is **AM**, amplitude modulation: make the carrier stronger and weaker in step with
the sound. Mathematics has a surprise here. Take a carrier at frequency *C* and change its
strength in step with a 1000 Hz tone. The result is exactly the same as three steady waves added
together: one at *C*, one at *C* + 1000 Hz and one at *C* − 1000 Hz. A whole voice of tones does
the same thing tone by tone. So an AM signal is:

- the **carrier**, which never changes and carries no sound at all,
- an **upper sideband**: a copy of the voice's tones, shifted up to just above the carrier,
- a **lower sideband**: a mirror-image copy just below it.

That's the middle panel. The two sidebands carry exactly the same information; one is just the
other turned backwards.

## Throwing away what you don't need

Look at where AM spends its power. In a typical AM signal about two-thirds of the power or more is
in the carrier, which carries no sound. The rest is split equally between two sidebands that say
the same thing. Only a small part of the transmitter's work ends up as "useful" sound.

**SSB** sends just one sideband: no carrier and no mirror image (the bottom panel). Sending the
upper one is called **USB**, the lower one **LSB**. Hams on 2 m and 70 cm use USB. This has two
big benefits:

- **All the power goes into the sound.** A 5 W SSB transmitter puts its whole 5 W where the voice
  is.
- **Half the width.** AM needs about 6000 Hz of the radio dial for a 3000 Hz voice. SSB needs about
  2700 Hz. The receiver can then use a narrower filter, which lets in less noise.

Together these make SSB several times better than AM at reaching far with a weak signal. It's also
much narrower than FM: an FM voice channel on 70 cm is about 11,000 to 16,000 Hz wide.

## How the receiver gets the voice back

An SSB receiver tunes to the spot where the carrier *would* be, called the **dial frequency**, and
shifts everything down by that amount. The upper sideband, which sat 300 to 3000 Hz above the
dial, lands back at 300 to 3000 Hz: plain audio, ready for a speaker. If the receiver is tuned a
little wrong, every tone shifts by the same error, and voices sound high and squeaky or low and
grumbly ("Donald Duck"). That's why SSB operators tune carefully, and why this course cares about
frequencies to within a few hertz.

## How SSB is normally made

A normal SSB transmitter makes the voice's AM signal at a low frequency, then deletes the carrier
and one sideband with a sharp filter (the **filter method**), or cancels them with two copies of
the signal shifted a quarter wiggle apart (the **phasing method**). Either way, the chip needs to
be built for it. The Mini's BK4829 chip has neither: everything inside it is arranged for FM. The
rest of this course is about a third way, which needs only two controls: one that moves the
carrier's frequency and one that changes its strength.

## Try it

1. A voice is carried as tones from 300 to 3000 Hz. The dial is at 440.850000 MHz and the signal
   is USB. Between which two radio frequencies does it sit?
2. An AM transmitter puts 2/3 of its power into the carrier and 1/6 into each sideband. If it sends
   12 W in all, how many watts carry sound that a receiver needs, if it listens to just one
   sideband?
3. Why does a receiver hear "Donald Duck" voices when it's tuned 300 Hz too low for USB?
4. FM on 70 cm uses about 12,000 Hz of dial for one voice. About how many SSB voices would fit in
   the same space?

<details>
<summary>Answers</summary>

1. From 440.850300 to 440.853000 MHz: 300 to 3000 Hz above the dial.
2. One sideband is 1/6 of 12 W, which is 2 W. An SSB transmitter sending 12 W would put all 12 W
   there.
3. The receiver measures every tone from its own dial. With its dial 300 Hz low, every tone is
   300 Hz further above it than it should be, so it comes out 300 Hz too high. And since every tone
   moves by the same number of hertz (not the same fraction), the voice's harmonics no longer fit
   together: it sounds squeaky and strange, not just higher.
4. About 12,000 / 2,700, so 4 voices (4.4, but you can't send part of a voice).

</details>

Next: [Any signal is a spinning arrow](02-a-spinning-arrow.md)
