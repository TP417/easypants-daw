# Mastering

A procedure that reached approval in fewer rounds. Read "What the limiter really does" and "Verdicts against numbers" in the Lessons guide with it. The song and the artist decide the targets.

## Before the first version

1. **Ask:** the section map in bars, dynamic or competitive loudness, each reference's job, the destination and the file format. If there is no answer, assume dynamic and say so.
2. **Inventory the chain.** Read every device's saved settings, including switches, filters, automatic modes and mix controls. Check what the artist says is there against what is saved.
3. **Rule out the source.** Look for flat tops in the stems and in the mix with the master chain bypassed. Runs of *identical* samples at the extreme mean clipping. Many samples near the peak do not, because any low sine has them.
4. **Profile the references and the premaster:** integrated and short-term loudness, loudness range, peak to loudness, broad tone and width, on comparable sections.
5. **Write targets per section** before touching a control: loudness, maximum peak loss, and what must not change.

## Find the stage that causes the fault

Measure the same bars with one stage bypassed at a time. Two numbers find most culprits:

- **Peak loss per bar.** Peak-to-average level with the stage bypassed, minus the same with it on. This finds shaving that a gain-reduction meter averages away.
- **Added top end.** Energy above about 5 kHz relative to the mids, on against off. This finds new harmonics.

In Easypants, call `easypants_analyze` over a section with `timelineBins` equal to the number of bars, at most 128. Every bin reports `peak`, `rms` and `bands`. Peak minus RMS is that bar's peak-to-average level. Run it with the limiter enabled, bypass it with `easypants_effect`, run it again, and subtract. Keep ramps out of the bars you compare, because a level change inside a bar looks like a change in peaks.

Gates that matched one artist's ears on a dynamic song: up to about 1.5–2 dB of peak loss per bar outside the loudest section, 2–3.5 dB inside it, and under about 0.2 dB of added top end. Club music tolerates more. Replace these with your artist's verdicts as they arrive.

## Judge kick punch without ears

- **Hit contrast:** the level during each kick minus the level between kicks, in several bands. The low band shows weight. The bands above 1.5 kHz show whether the kick is pulling the tops down.
- Compare it only at matched loudness. At a fixed limiter drive, anything that adds level looks worse.
- Turn off one stage at a time and read contrast and peak again. Do this before tuning settings.

## Choose the tool by the job

| Job | Starting point |
|---|---|
| A steady sub drives the limiter | A multiband band over the sub, ahead of the limiter. Threshold between the kick's level and the sub's steady level, high ratio, small knee, limited range |
| Quiet detail is lost behind the leads | A gentle mid band, for example 0.5–5 kHz, 2.7:1, 30 dB knee, 5 dB range. Threshold set per section |
| Edge on loud notes | Dynamic cuts on the source groups at each group's own bump. On the master only if the mix cannot be opened |
| The kick is buried in a stereo mix | Upward dynamic EQ keyed from the kick's attack region, short release. Try a rebalanced premaster first |
| Dark mix | A broad shelf first, then gentle excitement on the top band only. Stop when noise starts to rise |
| Wide lows | Reduce the sides below about 120–150 Hz. Check the mono sum |
| A few loud bars fail the gate | A local ride of about 1 dB, eased over two bars in and out |
| Too little lift into the drop | Lower what comes before it |
| Whole-mix movement | Light bus compression with slow attack. Choose the detector filter by whether the lows should drive it |

Place the final limiter last. Anything after it can break the ceiling.

## A chain that was approved

One club master, listed to show the thinking and not as a preset. Each stage solved a named problem and was checked against bypass.

| Stage | Settings on that track |
|---|---|
| 1. Corrective tone | 85 Hz bell +1.5 (kick knock), 420 Hz −1.5, 1 kHz −2, 2.5 kHz −4.5, 4 kHz −1.5, 6.5 kHz shelf +4 |
| 2. Build repair | 70 Hz low shelf, −2 to −3.5 dB, automated only in the crowded build bars |
| 3. Dynamic EQ, upward | 95 Hz Q4 and 490 Hz Q3, +4 dB, both keyed from 85–105 Hz. 1.7 kHz +5 dB, opening on peaks only |
| 4. Broad colour EQ | 45 Hz boosted and cut together, 12 kHz broad boost |
| 5. Glue | 1.5:1, 30 ms attack, 150 ms release, detector high-pass 100 Hz |
| 6. Low-band impact | A moderate positive setting below 160 Hz, with its added sub taken back in the EQ |
| 7. Excitement | Tape style, light at 2–4.5 kHz and stronger above 4.5 kHz |
| 8. Width | Below 140 Hz 0 %, to 2 kHz +10 %, to 10 kHz +50 %, above +40 % |
| 9. Limiter | +4.2 dB drive with 0.4–0.8 dB dips in the builds, ceiling −1.0 dBTP |

Result: −11.0 LUFS, 10.1 dB peak to loudness.

## Sections and rides

- Give each section its own level *into* the limiter when they behave like different songs.
- **In Easypants,** chat automation covers level, pan and sends. To ride into the limiter, route the mix through one group and automate that group's level. Per-section plug-in settings, such as a threshold, have to be automated in the artist's own DAW. Say so instead of approximating silently.
- Ease rides over at least two bars inside a section. At a boundary, follow the music's own transition.
- After any ride, check that each drop still arrives at or above what follows it, and that bars outside the ride are unchanged.
- Fade a noisy tail at the end if the music has finished. Keep the reverb.

## Mastering from stems

1. Rebuild the premaster first. Set stem levels so their sum matches it, then save that state.
2. Decide which stem owns the problem.
3. To duck a stem from the kick without a sidechain, automate an EQ band from the kick's hit times. Allow for the plug-in's smoothing by starting 20–40 ms early.
4. Check each stem change after the limiter, at matched loudness.
5. Compare every bar with the previous version. Fills, breaks and breakdowns are where stem processing causes damage.

## Final file checks

- **Resampling raises peaks.** Going to 44.1 kHz added 0.3 to 0.6 dB of true peak. Leave room in the ceiling, or trim afterwards, then measure the *final* file.
- Dither once, at the last reduction to 16 or 24 bits. Easypants exports 32-bit float, so convert afterwards with a tool that dithers.
- Check integrated loudness, loudness range, true peak, the first 100 ms, the loudest section and the whole tail on the delivered file.
- Render the saved project again and compare it with the checked master. Some plug-ins do not repeat exactly. Learn their normal spread first.
- A preview proves nothing until the *saved* project renders the same way. Edits once reached the file and not the preview.
- If two variants render identically, there is no choice to offer. Find out why.
- Keep the premaster and a live, editable master chain with the project.
