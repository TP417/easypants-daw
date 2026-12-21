// Job scratch: every temporary file an Easypants job writes goes in its own folder,
// <data>/scratch/<job>/, which the job owns
// and deletes when it ends: on success, on error and on cancellation (SIGINT, SIGTERM,
// SIGHUP). A job that is killed outright (SIGKILL, a crash) leaves its folder behind; the
// next job removes folders whose owning process has gone. Only folders carrying the owner
// marker are ever removed: nothing else in scratch, and nothing outside it.
//
// Files a job writes next to a deliverable while it is being made (a Set before it is
// verified and renamed into place) can be registered with own(): they are deleted with
// the job unless released.
//
// Storage is shared by every process, so the bounds are
// kept under one lock, <data>/.scratch.lock (flock, held only for moments). It sits beside
// scratch rather than in it, so scratch itself holds nothing but job folders. A job says
// how much it is about to write with reserve(folder, bytes): the reservation is recorded in
// the folder itself (.easypants-reserved, "reserved <bytes>"), and until the folder is
// removed it counts as the larger of what was reserved and what it holds. Removing or
// sweeping the folder ends the reservation with it.
//
// Saved Sets must never reference a file in scratch or a system temporary folder
// (isTemporaryPath; the delivery check refuses them).
#pragma once
#include <string>
#include <vector>

namespace tgp {

class ScratchJob {
 public:
  explicit ScratchJob(const std::string& purpose);
  ~ScratchJob();                                 // cleanup(); says on stderr if anything was left
  ScratchJob(const ScratchJob&) = delete;
  ScratchJob& operator=(const ScratchJob&) = delete;

  bool ok() const { return !dir_.empty(); }
  const std::string& dir() const { return dir_; }
  std::string path(const std::string& name) const;   // dir()/name
  void own(const std::string& path);                 // delete this file too when the job ends
  void release(const std::string& path);             // ...unless it was delivered
  void keep() { keep_ = true; }                      // leave everything in place (diagnosis on request)
  unsigned long long bytes() const;                  // what the folder holds now
  // Removes the folder and owned files now (unless kept). True when nothing is left on disk;
  // otherwise `err` says what remains and why. A failed removal keeps the folder's marker,
  // so calling again (the destructor does) or the next sweep once this process has gone
  // tries again. Once it has succeeded, later calls do nothing.
  bool cleanup(std::string& err);

  static std::string root();                         // <data>/scratch
  static std::string lockPath();                     // <data>/.scratch.lock
  // A lease: a scratch folder that outlives the process that made it, until it expires
  // (`seconds` from now) or is released - listening files waiting for a verdict. Its marker
  // says "lease <unix expiry>"; the sweep removes it once expired, and so does the next
  // reserve() by anyone.
  static std::string createLease(const std::string& purpose, double seconds, std::string& err);
  // Removes a lease folder. True when nothing is left at `dir` (also when it was already
  // gone); false, with `err` saying what remains, when removal failed or `dir` is not a
  // lease (anything else is left alone).
  static bool releaseLease(const std::string& dir, std::string& err);
  static bool releaseLease(const std::string& dir);
  // Storage bounds for anything written to scratch: total scratch at most capBytes(), and
  // at least floorBytes() left free on the volume once every outstanding reservation is
  // written. capBytes: 2 GiB (TGP_SCRATCH_CAP_GB, fractions allowed, or TGP_SCRATCH_CAP_MB
  // in MiB, which wins), floorBytes: 20 GiB (TGP_FREE_FLOOR_GB).
  //
  // reserve(folder, bytes): `folder` is a job's dir() or a lease (or a path inside one) that
  // is about to grow by `bytes`. Atomic across processes: under the lock it sweeps folders of
  // dead jobs and expired leases, counts every folder as max(reserved, held), and records
  // the reservation in `folder` only if both bounds still hold. Refused (false, `why`) when
  // a bound would be broken, or when `folder` is not a live job or lease in scratch (an
  // expired lease is refused, not refilled).
  static bool reserve(const std::string& folder, unsigned long long bytes, std::string& why);
  // The older form, kept for callers not yet moved over: checks the same bounds under the
  // lock, counting everyone's reservations, but records nothing, so two callers of this form
  // can still both pass. It sweeps dead jobs but leaves expired leases to the folder form and
  // the regular sweep, since the caller may be about to write into one.
  static bool reserve(unsigned long long bytes, std::string& why);
  static unsigned long long capBytes();
  static unsigned long long floorBytes();
  static unsigned long long totalBytes();            // what scratch holds now
  static unsigned long long countedBytes();          // what the cap sees: held, or reserved where larger
  // Removes owned folders of processes that no longer exist and expired leases. Returns how
  // many were removed completely; `freedBytes` gets what actually went, and `failures` one
  // line for each folder that could not be removed (it stays, and is tried again next time).
  static int sweepAbandoned(unsigned long long* freedBytes = nullptr, std::vector<std::string>* failures = nullptr);
  struct Entry {
    std::string name;
    unsigned long long bytes = 0, reserved = 0;
    int pid = 0;
    bool owned = false, alive = false;
    double leaseUntil = 0;
  };
  static std::vector<Entry> list();

 private:
  std::string dir_;
  std::vector<std::string> owned_;
  bool keep_ = false, cleaned_ = false;
  int slot_ = -1;
};

// True for paths inside scratch or a system temporary folder (/tmp, /private/tmp,
// /var/folders, $TMPDIR): never a place for media a saved Set refers to.
bool isTemporaryPath(const std::string& path);

}  // namespace tgp
