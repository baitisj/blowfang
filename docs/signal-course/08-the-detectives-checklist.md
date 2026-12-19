# 8. The detective's checklist

Before writing a line of decoder code, answer these questions in order. Each one is a wall we hit with ACARS, and each takes minutes to check on paper, against the days a failed decoder takes.

1. **What property of the wave carries the message?** Loudness (AM), frequency (FM, FSK), or both?
2. **Which tap points can my code reach, and what does each one measure?** Draw the receiver chain and mark where the message survives and where it is thrown away. If no tap point you can reach measures that property, stop: no decoder will help.
3. **How strong are real signals, and what is each tap point's floor?** Measure both on the actual antenna at the actual site. If real signals sit under the floor, stop or find a better tap.
4. **How many samples per bit will I get, and where do the bit edges fall?** Aim for 4 or more samples a bit, or edges that always land on whole samples. Watch for half-sample edges like ACARS's.
5. **Is the sample clock a flywheel or a snap clock, and how far can it drift?** Plan to follow the content, not a stopwatch.
6. **How often will my sync word fire on pure noise?** Work it out (samples per second divided by 2 to the number of bits). If that is more than a few times a day, add a second, independent check.
7. **Can the error checks repair what this path will get wrong?** Parity detects, it doesn't fix. A CRC rejects bad blocks. If the path gets one bit in ten wrong, no check will save you.
8. **Do I need to read it, or only know it is there?** Detection is far easier than decoding, and is often enough.

And one habit for every test: **log the noise floor in every run**, so "heard nothing" can be told apart from "could not have heard anything".

## Try it

1. Run the checklist for AM aircraft voice (not data) on the K6. Which question does it fail first? (Hint: the speaker plays it fine, but could the MCU record it?)
2. Run the checklist for NOAA weather radio alert bursts (SAME): FM, audio tones of 2083 and 1563 Hz, 520.83 bits a second. Which questions look promising, and which would you test first on the bench?

<details>
<summary>Answers</summary>

1. Question 2. The AM audio goes only to the speaker, so the K6 can play aircraft voice but its MCU can't record or analyse it.
2. Questions 1, 2 and 4 look good: it is FM, so the FSK receivers see it, and 520.83 bits a second gives about 9 samples a bit at 4,800 a second. Question 3 (real bursts are rare, only during alerts and the weekly test) and question 5 are the ones to test first. The pager work tried SAME in November 2026 and has not yet caught a header, so this is a live question.

</details>

Previous: [What worked, and why](07-what-worked-and-why.md) · Next: [Glossary](glossary.md)
