// Save As .als: patches the document that was loaded, so everything Easypants does not model
// is written back exactly as Live wrote it.
//
// Written: every parameter value (mixer, device and rack parameters, on/off, solo), each
// hosted plugin's current state (AU ClassInfo / VST3 processor+controller streams), clip
// moves, clip gain, and removed devices/clips/tracks. Added in Easypants and written: Audio
// Unit devices (on tracks, not inside racks; their parameter list is left for Live to
// rebuild) and audio/MIDI clips that are copies of loaded clips, with their own start, end
// and content range, and for prints their own audio file. Easypants v2 adds: new MIDI tracks
// (a copy of a MIDI track in the Set, emptied, with fresh ids), new arrangement MIDI clips
// and rewritten notes (NoteIds kept, release velocity and probability as in the model),
// plugin parameters added to a device's ParameterList so they can be automated, and
// automation envelopes for parameters whose automation changed, and copies of loaded native
// devices (not racks) on other tracks, with fresh ids and their own envelopes. Not yet
// written: other native devices added in Easypants. New unwarped audio imports are supported
// in Sets with an audio track to use as a template
// (group tracks are added to the file before loading instead: addGroups).
// Save As never overwrites the Set it was loaded from; Save does, after a backup.
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "model/model.h"

namespace tgp {

struct SaveReport {
  int params = 0, states = 0, removed = 0, clipsMoved = 0, added = 0, notesWritten = 0, envelopes = 0;
  std::vector<std::string> notSaved;
  std::vector<std::string> idsRepaired;   // Ids the Set already repeated (devices, pointees), renumbered so Live loads it
};

using PluginStateFn = std::function<bool(const Device&, std::vector<uint8_t>& a, std::vector<uint8_t>& b)>;

// For exclusive staging, resolve new media references against the final destination.
bool saveSetAs(LiveSet& set, const std::string& path, const PluginStateFn& state, SaveReport& rep, std::string& err,
               const std::string& destination = {});

// Save over the Set's own file. The version on disk is first copied to
// Backup/<name> [YYYY-MM-DD HHMMSS].als next to it (as Live does); `backup` is that copy.
bool saveSet(LiveSet& set, const PluginStateFn& state, SaveReport& rep, std::string& backup, std::string& err);

// A group track to add: `members` are top-level audio/MIDI track names, `color` a Live color
// index (-1 = the first member's).
struct GroupSpec {
  std::string name;
  std::vector<std::string> members;
  int color = -1;
};

// Copies the Set file `in` to `out` with new group tracks, as Live 11 makes them: each group
// takes its first member's place, its members follow it in their order and output to it.
// `in` is never touched; `out` gets an .origin sidecar like Save As.
bool addGroups(const std::string& in, const std::string& out, const std::vector<GroupSpec>& groups, std::string& err);

// Ids in the Set file at `path` that Live 11 refuses or misreads. Refused: two items of one list
// share an Id, whatever their kinds ("Non-unique list ids"). Repeated: a pointee Id used twice
// that nothing points at (Live calls the Set corrupt, "non-unique Pointee IDs", and offers to
// repair it). Ambiguous: the same, but automation points at it. Untidy: a pointee Id not below
// NextPointeeId. Empty when there are none; `err` is set when the file cannot be read. The writer
// repairs what it safely can (repeated device Ids, repeated pointees nothing points at,
// NextPointeeId) and refuses to write a Set with anything but Untidy left.
struct IdProblem {
  enum Severity { Untidy, Repeated, Ambiguous, Refused };
  std::string text;
  Severity severity;
};
std::vector<IdProblem> liveIdProblems(const std::string& path, std::string& err);

}  // namespace tgp
