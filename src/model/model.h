// Easypants document model: the Arrangement subset of a Live 11 Set.
// Times are in beats (quarter notes) unless named *_s. Gains are linear amplitude,
// exactly as Live stores them (Volume 1.0 = 0 dB, 0.0003162 = -70 dB = off).
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace tgp {

constexpr double kBeforeSong = -63072000.0;   // first event of every Live envelope

// ---- parameters and automation ------------------------------------------------------
struct AutoPoint {
  double time = 0;        // beats
  double value = 0;
  bool curved = false;    // Live 11 Bezier segment from this point to the next
  float c1x = 0, c1y = 0, c2x = 0, c2y = 0;
};

enum class ParamKind { Float, Bool, Enum, Int };

// An automatable value. The engine reads `live` (atomic, written by UI or automation).
struct Param {
  std::string path;       // e.g. "Mixer/Volume", "Bands.0/ParameterA/Freq"
  std::string name;       // short display name
  ParamKind kind = ParamKind::Float;
  double value = 0;       // the saved Manual value
  double loaded = 0;      // value as loaded (the writer only touches values that changed)
  double min = 0, max = 1;
  int64_t automationId = -1;      // <AutomationTarget Id>
  std::vector<AutoPoint> automation;   // empty = not automated
  bool automationChanged = false; // written as the parameter's envelope on save (replacing any)
  std::atomic<float> live{0};     // current value used by the engine
  void* xml = nullptr;            // the element in the loaded document (writer patches it)
  void* cloneOf = nullptr;        // in a device copied in Easypants: the element it was copied from
  void reset() { live.store(float(value)); }
};
using ParamPtr = std::shared_ptr<Param>;

double evalAutomation(const std::vector<AutoPoint>& pts, double beat, double fallback);
double evalAutomationHeld(const std::vector<AutoPoint>& pts, double beat, double fallback);   // Bool/Enum

// ---- devices ----------------------------------------------------------------------
enum class DeviceKind { Native, Rack, AU, VST3, VST2, CLAP, MaxForLive, Unknown };

struct PluginRef {
  DeviceKind format = DeviceKind::Unknown;
  std::string name, vendor;
  // AU
  uint32_t auType = 0, auSubType = 0, auManufacturer = 0;
  // VST3
  std::array<uint8_t, 16> vst3Uid{};
  // VST2
  int32_t vst2UniqueId = 0;
  std::string vst2Path;
  bool vst2ShellClient = false;
  // CLAP (Easypants only: Live 11 Sets cannot contain CLAP)
  std::string clapId;
  std::string key() const;          // stable identity, e.g. "AU:aufx:9LAs:!UAD"
};

struct Chain;

struct Device {
  DeviceKind kind = DeviceKind::Unknown;
  std::string className;            // XML element: Eq8, AuPluginDevice, AudioEffectGroupDevice, ...
  std::string displayName;
  ParamPtr on;                      // device on/off
  std::vector<ParamPtr> params;     // every automatable value found in the device XML
  PluginRef plugin;                 // AU / VST3 / VST2
  std::vector<uint8_t> state;       // AU ClassInfo plist / VST3 processor state / VST2 chunk
  std::vector<uint8_t> state2;      // VST3 controller state
  std::vector<std::shared_ptr<Chain>> chains;   // racks
  bool isInstrument = false;
  std::map<std::string, std::string> attrs;   // plain (non-automatable) values, e.g. EQ Eight Mode
  void* xml = nullptr;              // the device element in the loaded document
  void* cloneOf = nullptr;          // added in Easypants as a copy of this loaded device element
};
using DevicePtr = std::shared_ptr<Device>;

struct Chain {
  std::string name;
  ParamPtr volume, pan, speaker, solo;
  std::vector<DevicePtr> devices;
  int receiveNote = -1, sendNote = 60;   // Drum Rack pads: the note the chain plays on, and the note it passes on
};

// ---- clips ------------------------------------------------------------------------
struct WarpMarker { double sec = 0, beat = 0; };

enum class WarpMode { Beats = 0, Tones = 1, Texture = 2, RePitch = 3, Complex = 4, Rex = 5, ComplexPro = 6 };

uint64_t newUid();

struct ClipTiming {
  uint64_t uid = newUid();          // stable identity for the engine's render cache
  double start = 0, end = 0;        // arrangement beats (CurrentStart / CurrentEnd)
  double loopStart = 0, loopEnd = 0, startRelative = 0;   // clip time (beats if warped, else seconds)
  bool loopOn = false;
  bool disabled = false;
  std::string name;
  int color = 0;
  void* xml = nullptr;              // the clip element in the loaded document
  void* cloneOf = nullptr;          // added in Easypants as a copy of this loaded clip (Save As clones it)
};

struct AudioClip {
  ClipTiming t;
  // Edits and duplicates change t.uid, but still refer to the same recording.
  // A new import, even at a reused path, gets its own source identity.
  uint64_t sourceId = t.uid;
  std::string path;                 // absolute file path (FileRef/Path), resolved
  std::string relPath;
  double fileRate = 0;              // DefaultSampleRate
  int64_t fileFrames = 0;           // DefaultDuration
  bool warped = false;
  WarpMode warpMode = WarpMode::Beats;
  std::vector<WarpMarker> warp;
  double pitchCoarse = 0, pitchFine = 0;   // semitones, cents
  double gain = 1;                  // SampleVolume (linear)
  bool fileChanged = false;         // plays a different file than the clip it was copied from (a print)
  bool fadesOn = false;            // Live's separate Session clip Fade switch
  double fadeIn = 0, fadeOut = 0;   // Live clip units: seconds unwarped, beats warped
  // Native projects only. Source offsets remain seconds even when stretching.
  double sourceBpm = 0;
  double curveIn = 0, curveOut = 0;
  double sourceStep(double secondsPerBeat) const {return sourceBpm>0?60./sourceBpm:secondsPerBeat;}
  int crossfadeIn = 0;              // state 1 links this edge to the previous clip's fade-out
  static constexpr double defaultFadeSeconds = .004;
  double fadeBeats(bool in, double bpm) const {
    double length = in ? fadeIn : fadeOut;
    return warped ? length : length * bpm / 60.;
  }
  bool hiQ = true;
  bool protectedEdges = false, edgesChanged = false;
  bool defaultFadeIn = true, defaultFadeOut = true;
};

struct MidiNote {
  double time = 0, duration = 0;    // clip-relative beats
  int key = 60;
  float velocity = 100, offVelocity = 64, probability = 1;
  bool enabled = true;
  int64_t noteId = -1;              // Live 11 NoteId (kept on save; -1 = new, given the next free id)
  void* sourceEvent = nullptr;     // immutable original MIDI event for desktop copies and expression
};

struct MidiClip {
  ClipTiming t;
  std::vector<MidiNote> notes;
  bool notesChanged = false;        // notes rewritten on save (a clip added in Easypants always is)
};

// ---- tracks -----------------------------------------------------------------------
enum class TrackType { Audio, Midi, Group, Return, Master };

struct Mixer {
  ParamPtr volume, pan, speaker, solo;   // speaker = track activator (unmuted)
  std::vector<ParamPtr> sends;           // one per return track
  ParamPtr tempo, timeSignature;         // master only
};

struct Duck {
  int source=-1; // track ID, post-fader
  double threshold=-24, depth=4, attack=2, release=100;
};
struct Track {
  Duck duck;
  int id = -1;
  TrackType type = TrackType::Audio;
  std::string name;
  int color = 0;
  int groupId = -1;                 // TrackGroupId (-1 = top level)
  std::string output;               // AudioOutputRouting/Target, e.g. "AudioOut/Master"
  Mixer mixer;
  std::vector<DevicePtr> devices;
  std::vector<AudioClip> audioClips;
  std::vector<MidiClip> midiClips;
  bool frozen = false;
  std::vector<AudioClip> frozenClips;   // FreezeSequencer: played instead of the devices
  bool folded = false;              // group folded in the UI
  void* xml = nullptr;              // the track element in the loaded document
  void* cloneOf = nullptr;          // added in Easypants as a copy of this loaded track (devices, routing, mixer; clips cleared)
  // runtime meters (engine writes, UI reads)
  std::atomic<float> peakL{0}, peakR{0};
};
using TrackPtr = std::shared_ptr<Track>;

struct Locator { double time = 0; std::string name; };

struct LiveSet {
  bool nativeProject = false, usesPlugins = false;
  std::string path, creator, schema;
  double tempo = 120;
  int sigNum = 4, sigDen = 4;
  std::vector<TrackPtr> tracks;     // audio, midi and group tracks, in arrangement order
  std::vector<TrackPtr> returns;
  TrackPtr master;
  std::vector<bool> sendsPre;       // per return: pre-fader sends
  std::vector<Locator> locators;
  bool locatorsChanged = false;    // written on save (a time edit moved them)
  bool loopOn = false;
  double loopStart = 0, loopLength = 16;
  double songEnd = 0;               // last clip end (beats)
  std::vector<std::string> warnings;
  std::map<int64_t, ParamPtr> byAutomationId;
  // the loaded XML document (kept so Save As patches it and preserves everything else)
  std::shared_ptr<void> doc;
  std::vector<void*> loadedDevices, loadedClips, loadedTracks;

  TrackPtr findTrack(int id) const;
  std::vector<Param*> allParams();
  // After editing saved values offline (a spec, a comparison variant): every parameter's
  // `live` (what the engine plays) = its saved Manual `value`, in nested devices and rack
  // chains too. Automation still wins: the engine overwrites automated values while playing.
  // Not for a Set the UI is playing (the UI writes `live` directly).
  void syncLiveToSaved();
};

std::string fourcc(uint32_t v);
std::string deviceClassName(const std::string& cls);   // "Eq8" -> "EQ Eight", racks -> "Audio Effect Rack"
double ampToDb(double a);
double dbToAmp(double db);

}  // namespace tgp
