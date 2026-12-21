#pragma once
#import <Foundation/Foundation.h>
#include "wisdom/service.h"
#include <sqlite3.h>
#include <filesystem>
#include <stdexcept>
#include <functional>

namespace tgp::wisdom {
namespace fs=std::filesystem;
inline NSString* ns(const std::string& s) { return @(s.c_str()) ?: @""; }
inline NSString* uid() {return NSUUID.UUID.UUIDString.lowercaseString;}
inline NSString* asText(id x) {return [x isKindOfClass:NSString.class]?x:@"";}
inline void require(bool ok,const char* reason) {if(!ok) throw std::runtime_error(reason);}

struct DB {
  sqlite3* handle=nullptr;
  DB()=default;
  DB(const DB&)=delete;
  DB& operator=(const DB&)=delete;
  ~DB() { close(); }
  void open(const fs::path& path,bool readOnly=false);
  void close();
  void exec(const char* sql);
  NSArray<NSDictionary*>* rows(const char* sql,NSArray* args=@[]);
  id scalar(const char* sql,NSArray* args=@[]);
  void run(const char* sql,NSArray* args=@[]) { (void)rows(sql,args); }
  void initialize();
  void validate();
  void copyTo(const fs::path& path);
};
struct Transaction {
  DB& db;
  bool done=false;
  explicit Transaction(DB& d):db(d) {db.exec("BEGIN IMMEDIATE");}
  void commit(){db.exec("COMMIT");done=true;}
  ~Transaction(){if(!done && db.handle) sqlite3_exec(db.handle,"ROLLBACK",nullptr,nullptr,nullptr);}
};
struct SecretStore {
  virtual ~SecretStore()=default;
  virtual void save(NSString* key,NSString* secret)=0;
  virtual NSString* read(NSString* key)=0;
  virtual void remove(NSString* key)=0;
};
SecretStore& keychain();
struct Store {
  fs::path directory,file,legacy;
  DB db;
  NSString* lastError=nil;
  bool modified=false;
  int lock=-1;
  SecretStore* secrets=&keychain();
  std::function<void()> beforeReplace;
  ~Store();
  explicit Store(fs::path dir,fs::path old):directory(std::move(dir)),file(directory/"Wisdom.sqlite3"),legacy(std::move(old)){}
  void start();
  void importLegacy();
  void changed();
  NSString* generation();
  void observe(const Context& c,const Event& e);
  bool reflect(bool finish=false,NSString* project=@"",NSString* receipt=@"",NSString* lineage=@"");
  NSDictionary* request(const Context& c,NSDictionary* cmd);
  NSDictionary* preferences(const Context& c);
  NSDictionary* recall(const Context& c,NSString* question);
  NSDictionary* teach(const Context& c,NSDictionary* cmd);
  void revise(NSDictionary* lesson,NSString* reason);
  void reindex(NSString* lesson);
  void infer(NSDictionary* scope);
  void summarize(NSString* project);
  NSDictionary* archive(NSDictionary* cmd);
  void autoBackup();
  void backup(const fs::path& path,NSString* secret);
};
void secureFolder(const fs::path& directory);
NSString* digest(NSData* data);
NSString* token(NSString* text);
NSString* checkedNote(id value);
int levelDirection(NSString* instruction,NSString* role);
bool protectLevel(NSString* instruction,NSString* role);
} // namespace tgp::wisdom
