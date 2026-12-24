# Project and plug-in compatibility

Easypants is an independent project. Ableton and Universal Audio have no affiliation with it and do not sponsor or endorse it.

## Projects

New songs save as **.easypants** with collected audio. Use WAV export to share a stereo mix.

Experimental support for use with Ableton Live 11 lets you open an existing **.als** file and save edits to a new copy. Keep the original project and its samples. The adjacent .als.origin file records the original path for sample lookup. Keep it private and check paths and plug-in state before sharing projects. A native Easypants song cannot currently be converted to a new Set. Check the save report, then open and listen to the copy in your destination application before relying on it. Warping, automation, device playback and plug-in recall can differ. MP3 clips in a Set can play about 50 to 65 ms early compared with Live, so export those tracks as WAV first. MP3 files imported directly are not affected. Some edits cannot be represented.

The reader parses compressed XML with zlib and pugixml. The writer updates the loaded document and preserves unmodelled fields. Its XML structures reflect the file format observed in saved Sets. The implementation also draws on analysis of format schemas. Imported device names identify data in the source file. Easypants implements a subset of device behaviour with its own processors. Unsupported effects may pass audio through and instruments may be silent.

## Plug-ins

Easypants hosts locally installed Audio Units, VST3 and CLAP plug-ins. This includes compatible UAD Audio Units and VST3 plug-ins. Install and authorize them through the vendor. No vendor plug-ins, drivers or licences are included. DSP editions require supported hardware. The host checks for an audio interface and can skip a DSP plug-in when none is detected. Accelerator-only setups are unverified. Check the log for missing devices before export.

Ableton and Live are trademarks of Ableton AG. UAD and Apollo are trademarks of Universal Audio, Inc. Product names identify compatible files, software and hardware. See [third-party notices](Third-Party-Notices.txt) for included libraries.
