# Easypants

**Easypants is a free, open-source DAW for Mac. Get help with the mix from GPT or Claude while you stay in creative control.**

I love making music, but I kept getting stuck when it came to mixing and mastering. Reading meters, making sense of the numbers and repeating the same edits across tracks took me out of the creative flow.

I built Easypants so I could hand off some of that work. It can measure a passage, suggest a fader move and let me hear it against the original. I decide what stays.

New in 0.4.0: give Codex or Claude the path to a track, ask **“Mix and master this track”** and Easypants does the work in the background with the plug-ins you already have. [See how](#mix-from-codex-or-claude).

My favourite part is **[Wisdom](#teach-easypants-your-sound)**. It remembers the mixing tricks you teach it in your own words and spots patterns in the choices you make across songs. You can ask it why it suggested a change, correct it or tell it to forget.

**0.4.0 preview · Apple silicon · macOS 13 or newer**

[Download for Mac](https://github.com/TP417/easypants-daw/releases/tag/v0.4.0-preview.1) · [Listen to Night Ferry, 16 seconds](media/night-ferry.m4a) · [Quick start](Quick-Start.txt) · [Send feedback](https://github.com/TP417/easypants-daw/issues/new?template=feedback.yml)

Want to make it your own? [Clone and build Easypants](BUILDING.md), change something and [send me a pull request](CONTRIBUTING.md). If you just want to make music, grab the DMG. The demo works offline without an AI account or extra plug-ins.

![The Night Ferry demo in Galaxy, with Bass selected and Studio chat open](media/galaxy.jpg)

[Inside Easypants](#inside-easypants) · [Connect GPT or Claude](#mix-from-codex-or-claude) · [Compatibility](COMPATIBILITY.md)

## Install

> **Early test build.** This download has an ad hoc signature. It has no Developer ID or Apple notarization. macOS may block it. If you trust the source, have verified the checksum and macOS only reports an unidentified developer, see [Apple’s guidance on opening Mac apps](https://support.apple.com/en-us/102445). Stop if the checksum differs or macOS reports damage or malware. Leave your Mac’s security settings enabled.

1. Open the [0.4.0 preview release](https://github.com/TP417/easypants-daw/releases/tag/v0.4.0-preview.1). Under **Assets**, download **Easypants-0.4.0-macOS-arm64-adhoc.dmg** and **SHA256SUMS.txt**. Compare the output of `shasum -a 256 Easypants-0.4.0-macOS-arm64-adhoc.dmg` with the DMG entry in the checksum file.
2. Open the disk image and double-click **Install Easypants**. Tick the assistants you use: Codex, Claude Code or Claude Desktop. It copies the app to Applications, adds the Easypants skill and its production guides, and asks once for local access. Quit Easypants before updating. The previous version goes to the Trash.
3. Open **Easypants** once from Applications. macOS may ask you to allow it separately from the installer. The eight-track *Night Ferry* demo opens. Turn down your monitor level, press **Space** and bring it up to taste.

If macOS says only that it cannot verify the developer, and the checksum matches, go to **System Settings → Privacy & Security** and choose **Open Anyway**. No assistant? Drag **Easypants** onto **Applications** instead.

**You can start without extra plug-ins.** Orbit, the built-in instrument, covers keys, bass, plucks, pads and drums. A new project starts with Orbit on Keys and Drums, plus an empty audio track.

### Which effects will the AI use?

If Easypants finds no compatible third-party effects, AI mixing suggestions default to Apple’s built-in Audio Units for EQ, compression, limiting, reverb and delay. You can always say **“Mix the vocals using Apple only.”**

Already have favourite plug-ins? Easypants can use compatible AU, VST3 and CLAP effects installed on your Mac. The assistant will invite you to name a favourite when there’s a choice. Use the exact name from **Plugins** in your request. In Classic (⌘1), open **View → Plugin Manager** to refresh the list or scan a trusted VST3 or CLAP bundle.

Studio chat suggests settings. Double-click an effect in **Plugins** to add it to the selected track. A [connected assistant](#mix-from-codex-or-claude) can add effects as part of a mix you asked for. Some third-party effects open a licence window the first time, even when Easypants is running in the background, so stay near your Mac. Easypants never answers those windows for you. You can undo an insert with ⌘Z.

The DMG installs no plug-ins. Dynamic EQ Pro is a separate VST3 download on the same release page. If you want it, get **Easypants-Dynamic-EQ-Pro-0.0.4-macOS-arm64-adhoc.zip** and follow the [EQ installation guide](Install-EQ.txt).

## Mix from Codex or Claude

Start a new local chat after installing and paste a file path:

> Mix and master this track: /path/to/song.wav

You can also give it a folder of aligned stems, an **.easypants** project or a Live 11 Set. No window opens unless you ask to see Studio or Classic.

- **It works on copies.** Your source files stay untouched. One request covers the reversible moves for that song. Removing devices, replacing automation and switching projects still need your OK.
- **It uses your plug-ins.** AU, VST3 and CLAP effects that load on your Mac, or Apple’s built-in ones.
- **It can change** levels, pan, sends, groups, sidechain ducking, plug-in settings and level, pan and send automation. **It cannot** move or trim clips, edit notes or automate plug-in settings yet.
- **It comes with production guides.** Seven guides cover mixing, mastering, arrangement, plug-ins, turning words like “warmer” into moves, troubleshooting and lessons from real mixes.
- **It measures. It does not hear.** Ask for a before and after at matched level and trust your ears.

## Try a change in 60 seconds

1. Start *Night Ferry*. The eight planets are the tracks. Select **Bass** to bring it to the centre. Switch to **Mix** to adjust level and pan.
2. In Studio chat, choose **Make a breakdown**. Click **Preview**. Bars 9–16 repeat the music without the drums. Switch to **Original** to compare, then **Keep** or **Dismiss**.
3. Press **⌘1** for Classic. Double-click the first **Keys** region. Move a chord or drag across the velocity lane to draw a ramp. **⌘Z** undoes the last edit in either view.
4. Press **⌘2** to return to Constellation. Save a copy with **⌘S**, or use **File → Export Song as WAV** to share the mix.

## Inside Easypants

![Classic showing all eight tracks and the mixer during playback](media/classic.jpg)

| I want to… | Try this |
| --- | --- |
| Start a new track | **⌘N**, then type **Make a beat** or **Add chords**. Keep the proposal to get editable MIDI. |
| Use my own audio | **⌘I** imports at the playhead. Double-click a clip to change gain or turn on **Follow tempo** before changing BPM. |
| Cut a phrase | Click for the edit cursor and press **⌘E**. Hold **⌘** while dragging to ignore snap. |
| Repeat or insert bars | Drag the ruler to select time. **⌘D** repeats over the next passage. **⇧⌘D** inserts a repeat across the song. |
| Fade or blend takes | Drag upper squares for length and circles for shape. Select adjacent clips and press **⌥⌘F** if the incoming recording extends before the cut. |
| Hear a different groove | Try **Humanize hats** in the original demo, then compare the preview against the original. |

<details>
<summary>See the 3D arrangement, breakdown preview, MIDI and audio editors</summary>

![Three-dimensional arrangement](media/space.jpg)
![Studio comparing the new drum-free eight bars](media/review.jpg)
![Piano roll and velocity editing](media/piano.jpg)
![Waveform, gain, fades and tempo controls](media/audio.jpg)
![Optional Dynamic EQ Pro editor](media/DynamicEQPro.jpg)

![Dynamic EQ Pro in Classic](media/equalizer.jpg)

</details>

## Teach Easypants your sound

Select **Bass** in *Night Ferry*. With Studio chat in local mode, type **Remember, keep this bass a little quieter.** Then type **I want to mix this track**. Easypants measures a passage and offers a small fader move. Open **Why this suggestion?**, compare it with the original and decide whether to keep it.

![Wisdom showing a remembered preference in the demo](media/wisdom.jpg)

Open **Window → Wisdom** (⌥⌘3) to add a brief under **Project**, limit a preference to this song, or isolate client work. The current request takes priority. Similar decisions across three independent projects can become a tentative preference. You can confirm, correct, pin or forget it.

Wisdom stores musical preferences and brief records of edits locally, outside project files. **Private session** suspends learning and recall. Under **Backups**, save an encrypted copy and keep the recovery phrase separately. Without the phrase, the backup cannot be opened. Restoring replaces your profile and can bring back old preferences. Optional daily backups use Keychain and a folder you choose. A synced folder sends encrypted copies to the corresponding service. Markdown and JSON exports are unencrypted.

## Two ways to use an assistant

### Inside Studio

Local commands work from launch. Mix commands like **Solo selected** act immediately. Musical variations use built-in patterns and editing tools. You can listen before you commit.

For optional AI chat, choose **Window → Connect AI** and use a compatible [Claude Code](https://code.claude.com/docs/en/setup) or [Codex CLI](https://developers.openai.com/codex/cli/) installation. Sign in with the client. Easypants asks for permission before the first send for a project and provider. Client access, charges and data handling depend on your provider and account.

Each send includes up to three earlier exchanges, tempo, selected controls and counts of tracks, regions and notes. It includes available Apple mixing effects, whether other effects are available and matches for plug-in names in your message. The full catalogue stays local. With Wisdom enabled, it can also include your project brief and up to five matching preferences. Easypants does not automatically attach audio, files, paths or track names. Your client may add context. Leave sensitive information out of messages. **Disconnect** clears in-app chat context. It leaves the client signed in.

### From another chat

![Connect Assistants and the local connection check](media/assistants.jpg)

**Install Easypants** sets this up for you. To change it later, use **Window → Connect Assistants**. Apps running under your Mac login can then inspect session details, add effects and make other supported edits, recall relevant preferences, render audio and save copies. Your provider may see track names, mix details and preferences. The bridge keeps audio on your Mac. Use **Turn off** to stop access. This setting is independent of Studio chat.

| Client | After enabling local access |
| --- | --- |
| [Claude Code](https://code.claude.com/docs/en/skills) | Choose **Set up**. Start a new chat and try **I want to mix this track**. Use `/easypants` to call the skill explicitly. |
| [Codex](https://developers.openai.com/codex/skills) | Choose **Set up**. Start a new chat. Use `$easypants` to select the skill. |
| Claude Desktop | Quit Claude, choose **Set up** and reopen Claude. Try **Use Easypants to mix this track**. |
| [ChatGPT Desktop](https://help.openai.com/en/articles/20001256-plugins-in-chatgpt) | Keep the app in Applications. Choose **Save plug-in ZIP** and import it through **Plugins → Add ZIP file** on the web where available. Mention Easypants in a local desktop thread. |

The helper starts Easypants in the background or attaches to your open song. Ask to compare a change, then show the session in Classic. **Test connection** checks the local app and available settings. Each client decides when to invoke tools. Support varies by client, plan and workspace. The local connection was tested with simulated requests, without sending a real provider prompt.

## Before you use a real session

- Make a backup. Move the whole **.easypants** package with its collected audio. Plug-ins and sample libraries must be available on the destination Mac. After an unexpected quit, try **File → Recover Draft** and save under a new name.
- A move, paste or duplicate can replace overlapping regions. The orange drag highlight shows the affected span. Turn off **Edit → Replace overlapping regions** in Classic to protect those regions. Time selections always act on the whole destination span.
- In Classic, **View → Plugin Manager** lists available effects. Choose **Scan** for an individual VST3 or CLAP bundle you trust. **Skip** keeps matching names closed across formats on future loads. **Allow** restores access. Use the searchable controls in Devices when a vendor window is unavailable or when you need shared Undo for Audio Unit or CLAP controls.
- This is an arrangement and mixing preview. Live input recording, comping and a full warp editor are outside this version. You can edit an existing Live 11 Set and save a new .als copy. Native projects save as .easypants. See [compatibility limits](COMPATIBILITY.md). Use copies. Complex playback and plug-in recall can differ.
- MP3 clips inside a Live Set can play about 50 to 65 ms early. Export WAV stems from Live instead. MP3 files you import yourself are not affected.
- Song export from the app ends at the last active region. Export a longer loop to include effect tails. Choose a fresh WAV filename each time.

## What nobody has tested yet

- A real install by someone else, on another Mac.
- A whole mix or master judged by ear.
- A mix started from a real Codex or Claude chat with this build.

The checks so far are automated, on one Apple silicon Mac. If you try any of these, you are first. Please tell me how it went.

## Tell me how it felt

What was the first change you wanted to make? Did you find it? [Send me feedback](https://github.com/TP417/easypants-daw/issues/new?template=feedback.yml) and include your Mac chip, macOS version and what you tried. Treat reports as public. Please omit personal details, profiles, recovery phrases, project files, paths, account data and private music.

## Licence

The original Easypants files in this repository, including the app, Dynamic EQ Pro, build tools and tests, are covered by the [Mozilla Public License 2.0](LICENSE) (MPL-2.0). Third-party components retain their [own licences](Third-Party-Notices.txt).

> This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, You can obtain one at http://mozilla.org/MPL/2.0/.

You can customize Easypants privately. If you distribute a build, tell recipients where to get the corresponding MPL-covered source, including your changes to covered files. The [source for this preview](https://github.com/TP417/easypants-daw/tree/v0.4.0-preview.1) is also available from the release page. See [Mozilla’s FAQ](https://www.mozilla.org/en-US/MPL/2.0/FAQ/) for examples.
