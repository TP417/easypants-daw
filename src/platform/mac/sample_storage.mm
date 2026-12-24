// Long clips are file-backed once the shared decoded/playback RAM budget
// fills. Storage is reserved on the worker, never in processBlock. Unlink
// immediately so a crash or an abandoned private session leaves no PCM file.
#import <Foundation/Foundation.h>
#include "io/audio_file.h"
#include <atomic>
#include <fcntl.h>
#include <stdexcept>
#include <sys/mman.h>
#include <unistd.h>

namespace tgp {
size_t physicalMemory() {
  static const size_t ram = NSProcessInfo.processInfo.physicalMemory;
  return ram;
}
namespace {
std::atomic<size_t> resident{0};
struct alignas(16) Header {size_t bytes; bool mapped;};
}
void* allocateSamples(size_t bytes) {
  if(bytes>PTRDIFF_MAX-sizeof(Header)) throw std::bad_array_new_length();
  const auto size=bytes+sizeof(Header);
  const auto budget=physicalMemory()/4;
  if(resident.fetch_add(size)+size<=budget) {
    if(auto p=std::malloc(size)) return new(p) Header{size,false}+1;
  }
  resident.fetch_sub(size);
  std::string path=std::string(NSTemporaryDirectory().fileSystemRepresentation)+"/Easypants-XXXXXX";
  struct Temp {int fd; ~Temp(){if(fd>=0) close(fd);}} f{mkstemp(path.data())};
  if(f.fd<0 || unlink(path.c_str())) throw std::runtime_error("Cannot create private audio storage");
  fstore_t store{};
  store.fst_flags=F_ALLOCATEALL;
  store.fst_posmode=F_PEOFPOSMODE;
  store.fst_length=off_t(size);
  if(fcntl(f.fd,F_PREALLOCATE,&store)<0 || ftruncate(f.fd,off_t(size)))
    throw std::runtime_error("Insufficient disk space for audio playback cache");
  auto p=mmap(nullptr,size,PROT_READ|PROT_WRITE,MAP_SHARED,f.fd,0);
  if(p==MAP_FAILED) throw std::runtime_error("Cannot map audio playback cache");
  madvise(p,size,MADV_SEQUENTIAL);
  return new(p) Header{size,true}+1;
}
void freeSamples(void* p) noexcept {
  if(!p) return;
  auto h=static_cast<Header*>(p)-1;
  if(h->mapped) munmap(h,h->bytes);
  else {resident.fetch_sub(h->bytes);std::free(h);}
}
}
