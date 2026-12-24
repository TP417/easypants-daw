# Mixing craft

Detail behind the short handbook in the main skill. Diagnose first, make one move, compare at matched loudness. Values are places to start.

## Gain and balance

Name what a level change is *for*, then pick the control: clip or input gain changes how hard processing is driven, a device output evens out a chain, the fader sets the mix, a send sets the effect, the master sets the output.

- After changing gain ahead of a compressor, gate or saturator, check everything after it.
- Do not drive every track to one peak value. A snare and a pad with equal peaks are nowhere near equally loud.
- Repair overload where it happens. Lowering the master does not undo a clipped stage.
- Before boosting a buried part, see whether something else should be lower, narrower or absent. Not every part has to be heard all the time.
- A part can feel too loud because it is bright or dense. Try tone before the fader.
- Work out the balance of members inside a group before processing the group.
- Balance quietly first. If the focus and groove survive, the rest is detail.

Common traps: everything gets louder, decisions made in solo, a fader that snaps back because it is automated, and a wet/dry balance that shifts because a send is pre-fader.

## EQ

Decide which job you are doing: **remove** a fault, **rebalance** a tone, **enrich** a plain sound, or add **texture**.

- **Remove:** as few bands as possible, wide enough to follow small pitch changes, as shallow as works. Stop when the source turns papery or hollow, or when the fault only exists in solo.
- **Rebalance:** one or two broad shelves or bells. Several adjacent narrow cuts are usually a broad problem drawn badly.
- **Only on some notes:** use dynamic EQ, a ride or an edit. A static cut hurts every other note.
- A tall spectral peak is often a fundamental doing its job. Compare the notes with the key.
- Use a sweep only to locate a fault you already heard or measured. A narrow boost makes almost any frequency sound bad.
- High-pass when it removes something unwanted, then check body, and phase against other low parts.
- Two parts boosted in the same place compete. Give each its own region.
- **Mid and side:** cutting low sides steadies a mix. Boosting high sides also lifts cymbals, noise and sibilance. A mid cut touches everything in the centre, not one instrument.
- **The broad low trick:** boosting and cutting gently around the same low frequency with *different* curves gives weight with a dip above it. Identical curves would cancel.

## Saturation

Good for sounds that are plain, too clean or lost on small speakers. EQ cannot raise harmonics that are not there. Check first whether the source is already dense.

- Match output before judging. Added level passes for warmth.
- **EQ before** decides what distorts. Removing lows first keeps bass from dominating, and removing a severe resonance stops it triggering everything. **EQ after** shapes the result. Both together give the most control.
- Push one range before saturating and pull it back after, to add harmonics mostly there.
- In parallel, filter the wet path and raise it from silence. Check for combing.
- On bass, keep the fundamental steady and treat a filtered copy. On vocals, check loud phrases, consonants and room tone. On groups and the whole mix, use much less than on a track.
- Costs to look for: softer hits, low-mid build-up, harsh top, raised noise, less depth.
- Bit reduction and heavy fuzz are effects. Use a band or a parallel path if the part must stay readable.

## Compression

Say which job: **level**, **peak control**, **shape**, **density**, **glue** or **ducking**. If a clip-gain fix, a ride or an edit would do, prefer it.

1. Loop a real phrase, not one hit.
2. Lower the threshold until it responds to the events that matter.
3. Set the ratio for the amount of control.
4. Shape attack by the front of the note and release by the groove.
5. Return to the threshold, since timing changed the result.
6. Match level, compare in the mix, and check a second section.

- Fast attack restrains punch, consonants and pick noise. Slow attack keeps them and leaves the peaks.
- Fast release can pump, or buzz on low notes. Slow release keeps later notes down.
- A low threshold with a low ratio shapes the whole performance. A high threshold with a high ratio catches peaks.
- Peak detection catches short hits. RMS detection follows body.
- Two compressors in series need two named jobs, for example a fast one for peaks and a slow one for level.
- Compress then saturate for steady drive. Saturate then compress to soften peaks first.
- **Parallel:** compress a copy harder than you would an insert, then raise it until the part holds together. It also raises bleed, breath and room.
- **Multiband:** only when the behaviour differs by frequency. Crossovers and band gains change tone even when nothing is compressing.

## Transients, gates and ducking

- For more attack, let the hit through and compress what follows, or use a transient tool. For tighter tails, reduce sustain instead of adding attack.
- Transient tools raise peaks. Check the headroom into the limiter.
- For a few bad hits, edit them.
- Gates: different open and close levels plus some hold prevent chatter. Partial reduction sounds more natural than silence. Filter the detector so that only the wanted sound opens it.
- Before ducking kick against bass, check arrangement, note length, polarity and frequency. Duck only as much as separation needs, unless pumping is the sound.
- In Easypants, use the native duck in `easypants_routing`. External sidechain inputs on plug-ins are not fed in this version.

## Depth, reverb and delay

Pick the job: place, unify, separate, sustain, rhythm, transition or effect.

- Nearer means more direct sound, attack and top. Further means more wet, softer attack and darker. Width alone does not add distance.
- Reverb order: turn it up too far, set pre-delay, size and early reflections, set decay to clear before the next important event, filter, then set width. Bring it down until you miss it when muted. Listen to the whole tail in a gap.
- Filter *into* the reverb to stop lows and sibilance from exciting it. Filter *after* to shape the tail.
- One or two shared spaces come before many unrelated ones. Leave contrast between dry and wet parts.
- A filtered delay often gives depth with less masking than a reverb. Duck it under the source if words suffer.
- Throws: automate the send for chosen words or hits. Muting the *input* of an effect lets its tail continue.
- Analogue-style delays can add constant noise. Check quiet passages and the ending.
- Short left and right delays widen, and comb in mono.

## Stereo and phase

- Width from different performances or panned parts survives mono better than width made from a copy.
- **Polarity** is a flip. **Phase** also depends on time and frequency. A polarity switch only repairs the first.
- When mono loses something, bypass wideners, modulation, short delays and stereo reverbs one at a time, then look for a late duplicate path. When mono gets *louder* and crowded, suspect overlapping parts in the centre.
- Width controls above 100 % exaggerate the difference that already exists. They do not create stereo.
- Put bass in mono only as high as the actual problem reaches. Upper harmonics can stay wide.
- Align only sources that capture the same event. Test several hits. Keep intended room delay.
- Check left and right balance per section. A song can average centred and still lean in the verse.

## Groups and the mix bus

- Give each group one reason: shared level, movement, colour or an effect. A group adds nothing by existing.
- Check what really feeds it. A track with its own routing can skip the group it seems to sit in.
- Watch the loudest member. It often drives the whole group's compressor.
- A mix bus improves a mix that already works. If only one part causes the issue, treat that part.
- Judge bus processing on several sections. The loudest chorus should not decide alone.
- Keep monitoring correction and temporary loudness limiting out of the printed mix.

## Automation

1. Section level and tone.
2. Lead phrases and handovers.
3. Throws, mutes and transitions.
4. Single words, notes and hits.
5. Fades and the ending.

- Use as few points as describe the move, and play through its entry and exit.
- Moving the backing around a lead can sound more natural than lifting the lead again and again.
- Fix isolated clip faults at the clip before drawing long curves around them.

## By instrument

Questions to start from. The song and the recording decide.

- **Drums:** which is missing: peak control, attack, body or sustain? Overheads or room often define the kit, so set them before the close mics. Check polarity between close and distant mics. Keep useful velocity differences.
- **Bass:** steady fundamental, definition above it. Settle note length and level before heavy compression. Check every note.
- **Guitars:** size comes from different performances. Thin the lows only as far as the bass covers them. Give up some upper mids while the vocal is in.
- **Keys and synths:** wide patches fill a mix quickly. Narrow or filter the supporting ones, and check mono before relying on one.
- **Strings and acoustic instruments:** tone changes with every note, so use broad, gentle moves. Keep bow, finger and breath noise. Protect the dynamics.
- **Lead vocal:** repair, ride, tone, compress, sibilance, space. Watch breaths, phrase endings and room tone as compression brings them up.
- **Backing vocals:** timing and sibilance first, thinner lows, behind the lead in level, width and ambience.

## Listening passes

One question per pass: hierarchy, lead, low end, dynamics, space, stereo and mono, then technical faults. Take breaks. Check quietly, on headphones and on something small. One bad playback system shows a translation issue, not which repair it needs.
