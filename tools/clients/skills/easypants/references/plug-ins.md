# Plug-ins by job

Use what the engineer owns. This guide describes *types* of tool, so it applies whatever the maker. Product names are only signposts. Always read the real controls and ranges with `easypants_device`, and check the result with audio.

## Choosing a type

| Job | Type of tool | Familiar examples |
|---|---|---|
| Smooth levelling | Optical compressor | LA-2A style |
| Fast peaks, attitude, room crush | FET compressor | 1176 style |
| Punchy or cohesive groups | VCA bus compressor | SSL or API 2500 style |
| Broad weight, air, colour | Passive tube EQ | Pultec style |
| Exact, narrow or dynamic cuts | Parametric dynamic EQ | FabFilter Pro-Q, Dynamic EQ Pro |
| One band misbehaving | Multiband dynamics | FabFilter Pro-MB, multiband in Ozone |
| Attack and tail | Transient shaper | SPL Transient Designer style |
| Density at the same peak | Harmonic enhancer | Oxford Inflator style |
| A tuned low bump | Low resonance tool | Little Labs VOG style |
| Bright, dense ambience | Plate reverb | EMT style |
| Dark, moving repeats | Tape echo | Space Echo style |
| Steady noise under speech | Noise reduction | C-Vox style |
| Final peaks | True-peak limiter | Ozone Maximizer, Pro-L |

## Optical levelling

- The main control sets the amount and the gain control makes up level. Attack and release follow the material, so it suits vocals, bass and strings, and is too slow for drum peaks.
- Vocal: about 3–6 dB on loud phrases. Bass a little more. A gentle group setting takes 1–2 dB.
- It depends strongly on input level. Settle EQ and clip gain first, then set the amount.
- On one hardware-style unit fed at −18 dBFS, amounts of 25, 30, 40 and 55 gave about 1.2, 2.7, 7 and 11.5 dB on the loudest phrases. Use this only to see how steeply it rises.
- Pushing its gain from 30 to 50 raised distortion only from 0.37 to 0.52 %. That is warmth, not grit.
- To read its work, compare loud passages with quiet ones. Constant make-up is not compression.

## FET compression

- Input drives both compression and colour. On many of these, attack and release run *backwards*: the highest number is fastest.
- Vocal: 4:1, medium attack, fairly fast release, 5–8 dB on loud words.
- Room crush: the all-buttons ratio with fast release, blended in parallel at 30–50 %.

## Bus compression

- Drum punch: 3–10 ms attack, 0.1–0.2 s release, about 4:1, 2–4 dB.
- Whole-mix glue: 1.5:1 or 2:1, 10–30 ms attack, slow or automatic release, 1–2 dB.
- Detector filters and "thrust" controls keep lows from driving it. Choose them on purpose.
- Threshold scales vary by product. On one drum bus a threshold of −6 took 9.9 dB, and +2.5 with 3:1 and 10 ms took 2.4 dB.

## Passive tube EQ

- Boost and cut dials are usually a 0–10 scale, not decibels.
- Boosting and attenuating the same low frequency gives weight with a dip above it.
- For air without bite, choose the *highest* boost frequency with a broad bandwidth. On one classic design, 16 kHz gave +0.5 dB at 5 kHz, +2 at 10 kHz and +3.2 at 16 kHz. The 10 and 12 kHz settings reached down into 3–6 kHz.
- It often adds about a decibel of level by itself.

## Dynamic EQ and multiband

- Switch the band on. Many ignore every setting until it is enabled.
- Turn automatic threshold off if you want your own threshold to count.
- The detector may read several decibels above an averaged level. Set the threshold from observed behaviour.
- Key a masked band from a region where the trigger is clear, if the plug-in has an internal key filter.
- De-ess: 6–8 kHz, about −6 dB range, 1 ms attack, 50 ms release. Resonance: narrow, −4 to −8 dB range. Dense low mid: broad at 250 Hz, −3 dB range.

## Transients, density and low resonance

- Transient shaper: small moves. More attack raises peaks. Less sustain dries a loop or room.
- Enhancer: 30–60 % on drums or bass, 10–30 % on a mix before the limiter. It always makes things louder, so compare at matched level.
- Low resonance: tune it to the kick's or bass's fundamental and check the headroom it uses.

## Plate reverb and tape echo

- Vocal plate on a return: fully wet, 1.8–2.5 s, 20–40 ms pre-delay, low cut 150–250 Hz. Snare: 1.2–1.8 s, 0–10 ms.
- Vocal slap: 90–140 ms, one or two repeats, slightly dark. Dub throw: a musical division with 50–65 % feedback, automated by the send. At 122 BPM an eighth note is 246 ms and a dotted eighth 369 ms.
- Keep feedback well below runaway, and check the tail at the end of the song.

## Noise reduction

Made for speech. Start at 8–12 dB, threshold just above the floor. Check held notes, quiet sections and percussion before keeping it. Keep it off instruments and full mixes unless the whole passage has been compared.

## Traps met on real sessions

Findings from particular versions. Check whether they still apply before relying on one.

- **FabFilter Pro-Q 4:** gain changes are smoothed, so a duck drawn exactly on the hit landed about 50 ms late. Its automatic dynamics switch overrides the threshold.
- **FabFilter Pro-MB:** its threshold may show as a normalised value. Read the display back.
- **iZotope Ozone 12:** component modules may return no value text to the host, so use the reported range and verify by audio. Multiband modules can start with only one band active, which makes that band cover everything. In an earlier Easypants build the Equalizer ignored its bands and the Vintage Compressor its threshold. Null them before trusting them.
- **Ozone Maximizer:** on a kick-led track two of its modes kept the tops steady and four ducked them on every hit. Its fastest character kept the most kick. Compare them on your own loud section.
- **Ozone Impact:** positive settings add density and sub as well as attack.
- **FabFilter Saturn:** styles differ a lot. "Warm" can reduce harmonics that were already there.
- **UAD on Apollo or Satellite hardware:** if the hardware is off or disconnected, plug-ins may pass audio untouched with no error. Compare enabled with bypassed audio once per session. DSP is limited, so on a small unit set a part, print it, and free the DSP. UADx versions run without the hardware.
- **Waves:** older Intel-only versions run through a translation layer. A reverb there did not repeat between renders. H-Delay's Analog mode adds constant low noise, so turn it off if you need silence.
- **Polyverse Wider:** strong on mono sources. Start around 20 %.
- **Arturia instruments:** choose sounds by preset name. The Audio Unit "factory presets" may all load the same default. Free-running oscillators change level a little from render to render.
- **Ableton Live projects:** Live's own reverb, delay and echo are not all rebuilt in Easypants. Look at the issues the session reports, above all on returns. Bounce that return in Live and import it if the sound matters.
- **Any existing plug-in:** change its settings in place. Removing and adding it again loads its default sound, and AU and VST3 versions do not share saved settings.
- **Any plug-in:** the first processed moment can contain a start-up tick. Start renders a little early.

## Easypants effects

**Dynamic EQ Pro** is the optional download offered with Easypants. Use it only if `easypants_effects` lists it as ready. It has no special priority over the engineer's own tools.

| Name | Type | Notes |
|---|---|---|
| Dynamic EQ Pro | 8-band static and dynamic EQ | Enable each band. Negative Dynamic Range cuts when loud, positive boosts. Detector can be Own Band or Free with Key Low and Key High. External keys are not fed. Experimental, so verify by audio |
