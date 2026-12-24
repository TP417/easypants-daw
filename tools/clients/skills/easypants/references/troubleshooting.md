# Troubleshooting

Find the stage that causes a fault before adding a processor to hide it.

## Method

1. Fix a short range where the fault always happens. Lower the monitoring level if there may be bursts or feedback.
2. Decide what kind it is: source, edit, arrangement, level, routing, processing, automation, phase, playback or export.
3. Start at the master and move upstream through groups to tracks. Bypass one stage at a time at matched level.
4. Test one explanation. If several changes were made at once, the cause is still unknown.
5. Confirm the repair on neighbouring bars, in the full mix, in mono and in a fresh render.

Keep what you *saw*, *measured*, *heard* and *guess* apart. A familiar pattern is still a guess.

## Tone and dynamics

| Symptom | Look for |
|---|---|
| Muddy | Overlapping low mids and octaves, long reverb, sustained parts, slow releases |
| Thin | Added-up high-passes, cancelled layers, lost attack, short notes, widening |
| Harsh or tiring | Upper mids of one part, stacked boosts, saturation, limiter damage, bright reverb |
| Dull | A midrange hump hiding the top, over-fast attack, cumulative cuts |
| Hollow, phasey | Late or inverted copies, two paths carrying one source, short delays, wideners |
| Small after compression | Attack too fast, too much reduction, unmatched comparison |
| Pumping | Release too fast, lows driving the detector, stacked compressors, hidden automation |
| Never recovers | Release too slow, threshold too low |
| Buzz on low notes | Timing faster than the waveform, or clipping |
| Hiss in gaps | Make-up gain, upward or parallel compression, raised quiet takes |
| Gate chatters or eats endings | More hold and a lower closing level, filtered detector, less range |
| Loud but lifeless | Peaks removed, no section contrast |
| Image moves | Left and right compressed independently |
| Good in stereo, weak in mono | Side-heavy lows, an inverted channel, effects carrying the part |
| Reverb clouds everything | Decay and sends first, then pre-delay and return filter, then per-section rides |

## No sound

Check in order: loading finished, issues reported by the session, mute and solo elsewhere, clip present at that time, track and group routing, device that mutes or gates, automation, output device. Do not raise gains to search for signal.

## Clicks, pops and dropouts

- Same place every time, and in the render: the source or an edit. Inspect the boundary and add a short fade.
- Moves or disappears on replay: playback load, disk or driver. The render may be clean.
- At a clip's start: the first sample is not at zero, or a plug-in produced a start-up burst. Start the render a beat or two earlier.
- After a jump in automation: ramp it.

## Timing

- Compare one hit per track with a render from the original project. Compressed formats and warped clips are the usual suspects.
- Separate a late performance from latency, a delayed copy or a track offset.
- Bypassing a plug-in may leave its latency in place.
- Never move recorded audio to fix a monitoring delay.

## Automation seems ignored

Look for a second lane on the same control, a group or return moving it, a muted path, or the wrong copy of the part. A fader that snaps back is automated.

## The export is different

Compare the range, returns and master processing, sample rate, bit depth and dither, normalisation, free-running or noisy effects, unavailable plug-ins, and whether the playback app changes level or tone. Null only files that are aligned, matched in gain and expected to repeat.

## Two renders differ

- Measure the normal spread first by rendering the same thing twice.
- Reverbs, choruses, analogue noise and free-running synth oscillators change from run to run. Synths alone moved bar levels by 0.5 to 2.7 dB in one song. Treat smaller differences as unproven.
- If the difference starts at one point and stays, one plug-in diverged. Mute suspects one at a time.
- Keep a delivered render only when a second one agrees within the normal spread.
- One heavy render at a time. Two at once made a translated Intel reverb fail in every block.
- Read *every* warning a render returns. Three bad renders once went out because the check displayed only the success line.

## Files and disk

- Full stereo renders take about 23 MB per minute at 48 kHz float, for every stem. A large session with stems can fill a disk. Remove your own test renders when finished, never the artist's files.
- Measure stems from a folder that holds only stems. A summed file left there was once counted as a part.
- Keep project media in a lasting folder. Audio in a temporary folder disappears later and breaks the project.

## Before calling it fixed

The fault no longer appears under the same conditions, the test supports the cause, nothing nearby got worse, and a fresh render behaves the same way.
