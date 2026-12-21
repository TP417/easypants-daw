#include "wisdom/store.h"
#include <CommonCrypto/CommonDigest.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <algorithm>

namespace tgp::wisdom {
namespace {
constexpr int identity=0x45505731; // EPW1
const char* schema=R"SQL(
PRAGMA application_id=0x45505731;
PRAGMA user_version=1;
CREATE TABLE meta(key TEXT PRIMARY KEY,value TEXT NOT NULL);
INSERT INTO meta VALUES('checkpoint','0'),('reflections','0'),('legacy','0');
CREATE TABLE projects(id TEXT PRIMARY KEY, lineage TEXT NOT NULL, genre TEXT NOT NULL DEFAULT '',
 voice TEXT NOT NULL DEFAULT '',room TEXT NOT NULL DEFAULT '',brief TEXT NOT NULL DEFAULT '',finished INTEGER DEFAULT 0);
CREATE TABLE receipts(id TEXT PRIMARY KEY);
CREATE TABLE evidence(
 seq INTEGER PRIMARY KEY AUTOINCREMENT, eid TEXT NOT NULL UNIQUE, target TEXT NOT NULL DEFAULT '',
 project TEXT NOT NULL, lineage TEXT NOT NULL, room TEXT NOT NULL, genre TEXT NOT NULL, voice TEXT NOT NULL,
 role TEXT NOT NULL, part TEXT NOT NULL, track TEXT NOT NULL DEFAULT '', source TEXT NOT NULL, kind TEXT NOT NULL,
 topic TEXT NOT NULL, direction INTEGER NOT NULL DEFAULT 0, amount REAL NOT NULL DEFAULT 0,
 vote INTEGER NOT NULL DEFAULT 0, active INTEGER NOT NULL DEFAULT 1, stamp INTEGER NOT NULL,
 scope TEXT NOT NULL DEFAULT '', status TEXT NOT NULL DEFAULT '', lesson TEXT NOT NULL DEFAULT '');
CREATE INDEX by_project ON evidence(project,seq);
CREATE INDEX by_topic ON evidence(room,role,part,genre,voice,topic,seq);
CREATE INDEX by_lesson ON evidence(lesson);
CREATE INDEX by_target ON evidence(target);
CREATE TABLE lessons(id TEXT PRIMARY KEY, signature TEXT NOT NULL UNIQUE, project TEXT NOT NULL,
 room TEXT NOT NULL, genre TEXT NOT NULL, voice TEXT NOT NULL, role TEXT NOT NULL, part TEXT NOT NULL, track TEXT NOT NULL,
 body TEXT NOT NULL, status TEXT NOT NULL, source TEXT NOT NULL, topic TEXT NOT NULL, direction INTEGER NOT NULL,
 pin INTEGER NOT NULL DEFAULT 0, support INTEGER NOT NULL DEFAULT 1, against INTEGER NOT NULL DEFAULT 0,
 conflict INTEGER NOT NULL DEFAULT 0, reinforced INTEGER NOT NULL, modified INTEGER NOT NULL);
CREATE INDEX by_room ON lessons(room,project,genre,voice);
CREATE TABLE revisions(seq INTEGER PRIMARY KEY, lesson TEXT NOT NULL REFERENCES lessons(id) ON DELETE CASCADE,
 reason TEXT NOT NULL, snapshot TEXT NOT NULL, stamp INTEGER NOT NULL);
CREATE TABLE summaries(project TEXT PRIMARY KEY, worked INTEGER, rejected INTEGER, unresolved INTEGER, updated INTEGER);
CREATE TABLE totals(project TEXT NOT NULL, kind TEXT NOT NULL, n INTEGER NOT NULL,
 PRIMARY KEY(project,kind));
CREATE VIRTUAL TABLE search USING fts5(words, item UNINDEXED, kind UNINDEXED, tokenize='unicode61');
)SQL";

void check(int rc) {
  if(rc!=SQLITE_OK) throw std::runtime_error(rc==SQLITE_BUSY || rc==SQLITE_LOCKED ?
    "Wisdom is busy. Try again." : rc==SQLITE_FULL ? "No free space for Wisdom." :
    rc==SQLITE_CANTOPEN ? "Cannot open the local Wisdom profile." : "Wisdom database operation failed.");
}
constexpr const char* definition="SELECT type,name,tbl_name,sql FROM sqlite_master WHERE name NOT LIKE 'sqlite_%' ORDER BY type,name";
}

NSString* digest(NSData* data) {
  unsigned char h[CC_SHA256_DIGEST_LENGTH];
  CC_SHA256(data.bytes,CC_LONG(data.length),h);
  char out[65]{};
  for(unsigned i=0;i<sizeof h;++i) snprintf(out+2*i,3,"%02x",h[i]);
  return @(out);
}
NSString* token(NSString* text) {return digest([text dataUsingEncoding:NSUTF8StringEncoding]);}
void secureFolder(const fs::path& dir) {
  std::error_code ec;
  fs::create_directories(dir,ec);
  struct stat st{};
  require(!ec && !lstat(dir.c_str(),&st) && S_ISDIR(st.st_mode) && st.st_uid==getuid() &&
    !chmod(dir.c_str(),0700),"Cannot make a private Wisdom folder.");
}

void DB::open(const fs::path& path,bool readOnly) {
  close();
  bool memory=path==":memory:";
  if(!memory && !readOnly) {
    int fd=::open(path.c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
    struct stat st{};
    bool safe=fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && st.st_uid==getuid() &&
              st.st_nlink==1 && fchmod(fd,0600)==0;
    if(fd>=0) ::close(fd);
    require(safe,"Wisdom needs a private, local database file.");
  }
  int mode=readOnly?SQLITE_OPEN_READONLY:SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE;
  try {
    // /var and /tmp on macOS are symlinks. Resolve the trusted parent while
    // retaining SQLite's no-follow protection for the actual database file.
    auto target=memory?path:fs::canonical(path.parent_path())/path.filename();
    check(sqlite3_open_v2(target.c_str(),&handle,mode|SQLITE_OPEN_NOFOLLOW|SQLITE_OPEN_FULLMUTEX,nullptr));
    sqlite3_busy_timeout(handle,1500);
    sqlite3_limit(handle,SQLITE_LIMIT_LENGTH,4*1024*1024);
    sqlite3_db_config(handle,SQLITE_DBCONFIG_DEFENSIVE,1,nullptr);
    exec("PRAGMA trusted_schema=OFF; PRAGMA foreign_keys=ON; PRAGMA temp_store=MEMORY;");
    if(!readOnly) exec("PRAGMA journal_mode=DELETE; PRAGMA synchronous=FULL; PRAGMA secure_delete=ON;");
  } catch(...) {close();throw;}
}
void DB::close() { if(handle) sqlite3_close_v2(handle); handle=nullptr; }
void DB::exec(const char* sql) {check(sqlite3_exec(handle,sql,nullptr,nullptr,nullptr));}
NSArray<NSDictionary*>* DB::rows(const char* sql,NSArray* args) {
  sqlite3_stmt* raw=nullptr;
  check(sqlite3_prepare_v2(handle,sql,-1,&raw,nullptr));
  std::unique_ptr<sqlite3_stmt,decltype(&sqlite3_finalize)> stmt(raw,sqlite3_finalize);
  require(sqlite3_bind_parameter_count(raw)==int(args.count),"Invalid Wisdom operation.");
  int index=0;
  for(id arg in args) {
    ++index;
    if([arg isKindOfClass:NSString.class])
      check(sqlite3_bind_text(raw,index,[(NSString*)arg UTF8String],-1,SQLITE_TRANSIENT));
    else if([arg isKindOfClass:NSNumber.class]) {
      if(strchr("fd",[(NSNumber*)arg objCType][0])) check(sqlite3_bind_double(raw,index,[arg doubleValue]));
      else check(sqlite3_bind_int64(raw,index,[arg longLongValue]));
    } else throw std::runtime_error("Invalid Wisdom value.");
  }
  NSMutableArray* result=[NSMutableArray array];
  int code;
  while((code=sqlite3_step(raw))==SQLITE_ROW) {
    NSMutableDictionary* row=[NSMutableDictionary dictionary];
    for(int j=0;j<sqlite3_column_count(raw);++j) {
      NSString* key=@(sqlite3_column_name(raw,j));
      switch(sqlite3_column_type(raw,j)) {
        case SQLITE_INTEGER:row[key]=@(sqlite3_column_int64(raw,j));break;
        case SQLITE_FLOAT:row[key]=@(sqlite3_column_double(raw,j));break;
        case SQLITE_TEXT: {
          const char* data=(const char*)sqlite3_column_text(raw,j);
          NSString* value=data?@(data):nil;
          require(value && [value lengthOfBytesUsingEncoding:NSUTF8StringEncoding]==NSUInteger(sqlite3_column_bytes(raw,j)),
                  "Unreadable Wisdom text.");
          row[key]=value;break;
        }
        case SQLITE_NULL:row[key]=@"";break;
        default:throw std::runtime_error("Unsupported Wisdom data.");
      }
    }
    [result addObject:row];
  }
  if(code!=SQLITE_DONE) check(code);
  return result;
}
id DB::scalar(const char* sql,NSArray* args) {return rows(sql,args).firstObject.allValues.firstObject;}
void DB::initialize() {
  Transaction tx(*this);
  if([scalar("PRAGMA user_version") intValue]==0) {
    require([scalar("SELECT count(*) FROM sqlite_master") intValue]==0,"Unrecognised Wisdom database.");
    exec(schema);
    run("INSERT INTO meta VALUES('profile',?)",@[uid()]);
  }
  require([scalar("PRAGMA user_version") intValue]==1 && [scalar("PRAGMA application_id") intValue]==identity,
          "This Wisdom profile requires a different version of Easypants.");
  tx.commit();
}
void DB::validate() {
  DB reference;
  reference.open(":memory:");reference.initialize();
  require([scalar("PRAGMA user_version") intValue]==1 && [scalar("PRAGMA application_id") intValue]==identity &&
          [rows(definition) isEqual:reference.rows(definition)],"Unrecognised or newer Wisdom schema.");
  require([scalar("PRAGMA integrity_check(1)") isEqual:@"ok"] && rows("PRAGMA foreign_key_check").count==0 &&
          [scalar("SELECT count(*) FROM meta WHERE key IN ('profile','legacy','checkpoint','reflections')") intValue]==4 &&
          ![scalar("SELECT count(*) FROM lessons WHERE length(body)>240 OR status NOT IN ('confirmed','tentative','review')") intValue],
          "The backup contains invalid Wisdom data.");
  rows("SELECT words FROM search WHERE search MATCH 'easypants' LIMIT 1");
}
void DB::copyTo(const fs::path& path) {
  DB destination;
  destination.open(path);
  auto* backup=sqlite3_backup_init(destination.handle,"main",handle,"main");
  require(backup,"Could not start a Wisdom snapshot.");
  int rc=sqlite3_backup_step(backup,-1);
  int finished=sqlite3_backup_finish(backup);
  require(rc==SQLITE_DONE && finished==SQLITE_OK,"Wisdom snapshot failed.");
  destination.validate();
}
Store::~Store() { db.close();if(lock>=0) ::close(lock); }
void Store::changed() {
  db.run("INSERT OR REPLACE INTO meta(key,value) VALUES('change',?)",@[uid()]);
  modified=true;
}
NSString* Store::generation() {
  return db.scalar("SELECT value FROM meta WHERE key='change'")?:db.scalar("SELECT value FROM meta WHERE key='profile'");
}
void Store::start() {
  if(db.handle) return;
  try {
    secureFolder(directory);
    if(lock<0) {
      int fd=::open((directory/".lock").c_str(),O_RDWR|O_CREAT|O_NOFOLLOW|O_CLOEXEC,0600);
      if(fd<0 || flock(fd,LOCK_EX|LOCK_NB)) {
        if(fd>=0) ::close(fd);
        throw std::runtime_error("Wisdom is already open. Connect to the running Easypants session.");
      }
      lock=fd;
      for(auto& f:fs::directory_iterator(directory)) {
        auto name=f.path().filename().string();
        if(name.starts_with(".stage-") && name.size()==43 && fs::is_regular_file(f.symlink_status()))
          fs::remove(f.path());
      }
    }
    db.open(file);
    db.initialize();
    importLegacy();
  } catch(...) {db.close();throw;}
}
} // namespace tgp::wisdom
