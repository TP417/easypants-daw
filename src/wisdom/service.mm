#include "wisdom/store.h"
#include <dispatch/dispatch.h>

namespace tgp::wisdom {
struct Service::Worker : std::enable_shared_from_this<Worker> {
  Store store;
  dispatch_queue_t queue=dispatch_queue_create("com.easypants.wisdom",DISPATCH_QUEUE_SERIAL);
  uint64_t generation=0;
  Worker(std::string path,std::string old):store(path,old){}
  void reflect() {
    ++generation;
    try {store.start();store.reflect();store.autoBackup();}
    catch(const std::exception& e) {store.lastError=@(e.what());}
    // A change made shortly after a backup can become due while the app is
    // idle. Don't lose it across a restart, and never wake private sessions.
    std::error_code ec;
    if(fs::is_regular_file(store.directory/"Automatic.plist",ec)) schedule(3600);
  }
  void schedule(int64_t seconds) {
    uint64_t ticket=++generation;
    std::weak_ptr<Worker> weak=shared_from_this();
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,seconds*NSEC_PER_SEC),queue,^{
      @autoreleasepool {
        if(auto self=weak.lock(); self && ticket==self->generation) self->reflect();
      }
    });
  }
  void quietPeriod() {schedule(2);}
};
Service::Service()=default;
Service::~Service() {close();}
void Service::configure(const std::string& directory,const std::string& legacyFile) {
  close();
  if(directory.empty()) return;
  worker_=std::make_shared<Worker>(directory,legacyFile);
  if(!private_) milestone(); // Includes unfinished work from the previous run.
}
bool Service::enabled() const {return worker_ && !private_;}
bool Service::isPrivate() const {return private_;}
void Service::setPrivate(bool value) {
  if(private_==value) return;
  private_=value;
  auto w=worker_;
  if(!w) return;
  if(value) dispatch_sync(w->queue,^{++w->generation;w->store.db.close();});
  else milestone();
}
void Service::observe(Context c,Event e) {
  if(!enabled()) return;
  auto w=worker_;
  dispatch_async(w->queue,^{
    @autoreleasepool {
      try {
        w->store.start();
        Transaction tx(w->store.db);
        w->store.observe(c,e);
        tx.commit();
        w->quietPeriod();
      } catch(const std::exception& ex) {w->store.lastError=@(ex.what());}
    }
  });
}
void Service::milestone() {
  if(!enabled()) return;
  auto w=worker_;
  dispatch_async(w->queue,^{@autoreleasepool { w->reflect(); }});
}
void Service::copyProjectContext(Context parent,Context copy) {
  if(!enabled() || parent.project.empty() || copy.project.empty() || parent.project==copy.project ||
     parent.lineage!=copy.lineage) return;
  auto w=worker_;
  dispatch_async(w->queue,^{
    @autoreleasepool {
      try {
        w->store.start();
        auto& db=w->store.db;
        Transaction tx(db);
        // Preserve the family even if the parent has no preferences yet.
        // A reopened external document presents its content ID. The first
        // local mapping remembers the lineage through subsequent Save As.
        db.run("INSERT OR IGNORE INTO projects(id,lineage) VALUES(?,?)",@[ns(parent.project),ns(parent.lineage)]);
        bool added=sqlite3_changes(db.handle);
        db.run("INSERT OR IGNORE INTO projects(id,lineage,genre,voice,room,brief) "
          "SELECT ?,lineage,genre,voice,room,brief FROM projects WHERE id=?",
          @[ns(copy.project),ns(parent.project)]);
        if(added || sqlite3_changes(db.handle)) w->store.changed();
        tx.commit();
      } catch(const std::exception& e) {w->store.lastError=@(e.what());}
    }
  });
}
void Service::close() {
  auto w=std::move(worker_);
  if(w) dispatch_sync(w->queue,^{
    // The evidence rows are already durable. Do not wait for model work or
    // filesystem destinations on quit. The checkpoint resumes on next launch.
    ++w->generation;
    w->store.db.close();
  });
}
NSDictionary* Service::request(const Context& c,NSDictionary* cmd) {
  if(![cmd isKindOfClass:NSDictionary.class]) return @{@"error":@"Invalid Wisdom request."};
  if(!enabled()) {
    if([cmd[@"op"] isEqual:@"recall"] || [cmd[@"op"] isEqual:@"list"])
      return @{@"private":@(private_),@"available":@(worker_!=nullptr),@"lessons":@[],@"profile":@"",@"prompt":@"",@"brief":@"",
        @"levelBias":@(levelDirection(asText(cmd[@"question"]),ns(c.role))),@"current":@YES,
        @"holdLevel":@(protectLevel(asText(cmd[@"question"]),ns(c.role)))};
    return @{@"error":private_?@"Wisdom is off for this private session.":@"Wisdom is unavailable."};
  }
  auto w=worker_;
  __block NSDictionary* answer=nil;
  Context context=c;
  dispatch_sync(w->queue,^{
    @autoreleasepool {
      try {
        w->store.start();
        answer=w->store.request(context,cmd);
        if(w->store.modified && [answer[@"ok"] boolValue]) w->quietPeriod();
      } catch(const std::exception& ex) {answer=@{@"error":@(ex.what())};}
    }
  });
  return answer?:@{@"error":@"Wisdom did not respond."};
}
} // namespace tgp::wisdom
