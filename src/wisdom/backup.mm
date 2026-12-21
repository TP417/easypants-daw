#include "wisdom/store.h"
#include <CommonCrypto/CommonKeyDerivation.h>
#include <CommonCrypto/CommonCryptoError.h>
#include <Security/Security.h>
#include <array>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>

extern "C" int32_t ep_wisdom_crypt(int32_t,const uint8_t*,int32_t,const uint8_t*,int32_t,
                                   const uint8_t*,uint8_t*,int32_t);
namespace tgp::wisdom {
namespace {
constexpr size_t limit=128*1024*1024;
constexpr uint8_t format[]={'E','P','W','I','S','D','O','M',1,0};
constexpr size_t saltBytes=16,headerBytes=sizeof(format)+saltBytes,overhead=28;
struct Key {
  std::array<uint8_t,32> bytes{};
  ~Key(){memset_s(bytes.data(),bytes.size(),0,bytes.size());}
};
class Keychain final : public SecretStore {
  NSMutableDictionary* query(NSString* id) {
    return [@{(__bridge NSString*)kSecClass:(__bridge NSString*)kSecClassGenericPassword,
      (__bridge NSString*)kSecAttrService:@"com.easypants.wisdom.automatic",
      (__bridge NSString*)kSecAttrAccount:id} mutableCopy];
  }
 public:
  void save(NSString* name,NSString* secret) override {
    auto q=query(name);
    q[(__bridge NSString*)kSecAttrLabel]=@"Easypants automatic Wisdom backup";
    q[(__bridge NSString*)kSecValueData]=[secret dataUsingEncoding:NSUTF8StringEncoding];
    q[(__bridge NSString*)kSecAttrAccessible]=(__bridge NSString*)kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly;
    require(SecItemAdd((__bridge CFDictionaryRef)q,nullptr)==errSecSuccess,
            "Keychain could not save the backup secret. Automatic backups are off.");
  }
  NSString* read(NSString* name) override {
    auto q=query(name);
    q[(__bridge NSString*)kSecReturnData]=@YES;
    // A scheduled backup must never present a hidden authentication dialog.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    q[(__bridge NSString*)kSecUseAuthenticationUI]=(__bridge NSString*)kSecUseAuthenticationUIFail;
#pragma clang diagnostic pop
    CFTypeRef raw=nullptr;
    auto result=SecItemCopyMatching((__bridge CFDictionaryRef)q,&raw);
    NSData* data=CFBridgingRelease(raw);
    require(result==errSecSuccess && data.length,"Keychain is unavailable. Set up automatic backups again.");
    return [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
  }
  void remove(NSString* name) override {
    if(name.length) SecItemDelete((__bridge CFDictionaryRef)query(name));
  }
};

struct Staging {
  fs::path path;
  explicit Staging(const fs::path& dir):path(dir/(".stage-"+std::string(uid().UTF8String))){}
  ~Staging() {std::error_code ignored;fs::remove(path,ignored);}
};
NSData* readFile(const fs::path& path) {
  struct stat st{};
  require(!lstat(path.c_str(),&st) && S_ISREG(st.st_mode) && st.st_size>0 &&
    st.st_size<=off_t(limit+headerBytes+overhead),"Select a readable Wisdom backup up to 128 MiB.");
  NSData* data=[NSData dataWithContentsOfFile:ns(path.string())];
  require(data && data.length==NSUInteger(st.st_size),"Could not read all of the backup.");
  return data;
}
void putFile(const fs::path& path,NSData* bytes) {
  require(bytes && !path.filename().empty(),"Choose an unused filename.");
  Staging tmp(path.parent_path());
  int fd=open(tmp.path.c_str(),O_CREAT|O_EXCL|O_WRONLY|O_CLOEXEC|O_NOFOLLOW,0600);
  require(fd>=0,"Cannot write to this destination. Check folder permissions and space.");
  auto* src=(const uint8_t*)bytes.bytes;
  size_t left=bytes.length;
  while(left) {
    auto n=write(fd,src,left);
    if(n<0 && errno==EINTR) continue;
    if(n<=0) break;
    src+=n;left-=n;
  }
  bool ok=!left && !fsync(fd);
  int closed=close(fd);
  require(ok && !closed && !renamex_np(tmp.path.c_str(),path.c_str(),RENAME_EXCL),
          "Could not finish writing. Choose a new filename and check available space.");
}
NSData* crypt(NSData* data,NSString* password,bool opening) {
  NSData* secret=[password.precomposedStringWithCanonicalMapping dataUsingEncoding:NSUTF8StringEncoding];
  require(password.length>=12 && secret.length<=1024,"Use a recovery phrase of at least 12 characters and keep it safe.");
  std::array<uint8_t,headerBytes> header{};
  memcpy(header.data(),format,sizeof(format));
  auto input=(const uint8_t*)data.bytes;
  size_t size=data.length;
  if(opening) {
    require(size>headerBytes+overhead && memcmp(input,format,sizeof(format))==0,"Unrecognised Wisdom archive version.");
    memcpy(header.data(),input,headerBytes);
    input+=headerBytes;size-=headerBytes;
  } else {
    require(size<=limit,"This Wisdom profile exceeds the backup limit.");
    require(SecRandomCopyBytes(kSecRandomDefault,saltBytes,header.data()+sizeof(format))==errSecSuccess,
            "Cannot create a new backup salt.");
  }
  Key key;
  require(CCKeyDerivationPBKDF(kCCPBKDF2,(const char*)secret.bytes,secret.length,header.data()+sizeof(format),saltBytes,
            kCCPRFHmacAlgSHA256,600000,key.bytes.data(),key.bytes.size())==kCCSuccess,"Backup key derivation failed.");
  auto skip=opening?0:headerBytes;
  size_t payloadSize=opening?size-overhead:size+overhead;
  NSMutableData* output=[NSMutableData dataWithLength:payloadSize+skip];
  auto dst=(uint8_t*)output.mutableBytes;
  if(skip) memcpy(dst,header.data(),headerBytes);
  auto length=ep_wisdom_crypt(opening,input,int32_t(size),header.data(),int32_t(headerBytes),key.bytes.data(),
                             dst+skip,int32_t(payloadSize));
  require(length==int32_t(payloadSize),opening?"Wrong recovery phrase or damaged backup. Current Wisdom is unchanged.":"Backup encryption failed.");
  return output;
}
NSString* dateLabel() {
  NSDateFormatter* f=[NSDateFormatter new];
  f.locale=[NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];f.timeZone=[NSTimeZone timeZoneForSecondsFromGMT:0];
  f.dateFormat=@"yyyyMMdd-HHmmss";
  return [f stringFromDate:NSDate.date];
}
fs::path versioned(const fs::path& folder,NSString* prefix) {
  auto name=[NSString stringWithFormat:@"%@-%@-%@.epwisdom",prefix,dateLabel(),[uid() substringToIndex:8]];
  return folder/name.UTF8String;
}
NSDictionary* readConfig(const fs::path& file) {
  NSDictionary* c=[NSDictionary dictionaryWithContentsOfFile:ns(file.string())];
  if(!asText(c[@"key"]).length || !asText(c[@"path"]).length || ![c[@"last"] isKindOfClass:NSNumber.class]) return nil;
  return c;
}
void putConfig(const fs::path& file,NSDictionary* config) {
  require([config writeToFile:ns(file.string()) atomically:YES],"Could not save automatic backup settings.");
}
}

SecretStore& keychain() {static Keychain chain;return chain;}
void Store::backup(const fs::path& path,NSString* secret) {
  require(path.extension()==".epwisdom","Choose a .epwisdom filename.");
  Staging snapshot(directory);
  db.copyTo(snapshot.path);
  auto encoded=crypt(readFile(snapshot.path),secret,false);
  putFile(path,encoded);
  require([readFile(path) isEqualToData:encoded],"Could not verify the written backup.");
}

void Store::autoBackup() {
  auto path=directory/"Automatic.plist";
  auto config=readConfig(path);
  if(!config || [generation() isEqual:config[@"generation"]] || NSDate.date.timeIntervalSince1970-[config[@"last"] doubleValue]<86400) return;
  auto secret=secrets->read(config[@"key"]);
  backup(versioned(asText(config[@"path"]).UTF8String,@"Wisdom"),secret);
  NSMutableDictionary* next=[config mutableCopy];next[@"last"]=@(NSDate.date.timeIntervalSince1970);
  next[@"generation"]=generation();
  putConfig(path,next);modified=false;
}

NSDictionary* Store::archive(NSDictionary* cmd) {
  NSString* op=cmd[@"op"];
  auto secret=asText(cmd[@"secret"]);
  fs::path path=asText(cmd[@"path"]).UTF8String;
  auto configPath=directory/"Automatic.plist";
  auto config=readConfig(configPath);
  if([op isEqual:@"stopAutomatic"]) {
    fs::remove(configPath);
    secrets->remove(config[@"key"]);
    return @{@"ok":@YES};
  }
  if([op isEqual:@"backupNow"]) {
    require(config,"Select an automatic backup folder first.");
    auto dest=versioned(asText(config[@"path"]).UTF8String,@"Wisdom");
    backup(dest,secrets->read(config[@"key"]));
    NSMutableDictionary* next=[config mutableCopy];next[@"last"]=@(NSDate.date.timeIntervalSince1970);
    next[@"generation"]=generation();
    putConfig(configPath,next);
    modified=false;
    return @{@"ok":@YES,@"file":ns(dest.string())};
  }
  require(path.is_absolute(),"Choose a local file or folder.");
  if([op isEqual:@"automatic"]) {
    require(fs::is_directory(path),"Choose a folder for automatic backups.");
    auto dest=versioned(path,@"Wisdom");
    auto key=uid();
    secrets->save(key,secret);
    try {
      backup(dest,secrets->read(key));
      putConfig(configPath,@{@"key":key,@"path":ns(path.string()),@"last":@(NSDate.date.timeIntervalSince1970),@"generation":generation()});
    } catch(...) {secrets->remove(key);throw;}
    secrets->remove(config[@"key"]);
    modified=false;
    return @{@"ok":@YES,@"file":ns(dest.string())};
  }
  if([op isEqual:@"backup"]) {
    backup(path,secret);
    return @{@"ok":@YES,@"file":ns(path.string())};
  }
  if([op isEqual:@"export"]) {
    require(fs::is_directory(path),"Choose a folder for the readable profile.");
    auto rows=db.rows("SELECT id,body,project,room,genre,voice,role,part,track,status,source,pin,support,against,conflict,reinforced FROM lessons ORDER BY pin DESC,modified DESC");
    auto info=@{@"format":@"Easypants readable profile",@"version":@1,@"exportedAt":@((long long)NSDate.date.timeIntervalSince1970),@"lessons":rows};
    auto bytes=[NSJSONSerialization dataWithJSONObject:info options:NSJSONWritingPrettyPrinted | NSJSONWritingSortedKeys error:nil];
    NSMutableString* md=[NSMutableString stringWithString:@"# Easypants · Private producer profile\n\nUnencrypted. Review before sharing. Project and track identifiers are local aliases.\n"];
    for(NSDictionary* row in rows) {
      NSMutableArray* tags=[NSMutableArray arrayWithObject:row[@"status"]];
      if([row[@"pin"] boolValue]) [tags addObject:@"pinned"];
      if([row[@"conflict"] boolValue]) [tags addObject:@"conflicting feedback"];
      if([row[@"project"] length]) [tags addObject:@"project only"];
      if([row[@"room"] length]) [tags addObject:@"isolated"];
      if([row[@"track"] length]) [tags addObject:@"track only"];
      for(NSString* k in @[@"genre",@"voice",@"role",@"part"]) if([row[k] length]) [tags addObject:row[k]];
      [md appendFormat:@"\n## %@\n\n    %@\n\n%@ supporting · %@ conflicting\n",[tags componentsJoinedByString:@" · "],row[@"body"],row[@"support"],row[@"against"]];
    }
    auto dir=path/("Easypants profile "+std::string(dateLabel().UTF8String)+"-"+std::string([uid() substringToIndex:6].UTF8String));
    require(fs::create_directory(dir),"Cannot create profile folder.");
    secureFolder(dir);
    putFile(dir/"Wisdom.json",bytes);
    putFile(dir/"Profile.md",[md dataUsingEncoding:NSUTF8StringEncoding]);
    return @{@"ok":@YES,@"file":ns(dir.string())};
  }
  require([op isEqual:@"restore"] || [op isEqual:@"previewRestore"],"Unknown backup action.");
  auto bytes=readFile(path);
  auto hash=digest(bytes);
  auto plaintext=crypt(bytes,secret,true);
  Staging staged(directory);
  putFile(staged.path,plaintext);
  DB incoming;
  incoming.open(staged.path,true);
  incoming.validate();
  NSDictionary* preview=@{@"ok":@YES,@"snapshot":hash,@"lessons":incoming.scalar("SELECT count(*) FROM lessons"),
    @"pinned":incoming.scalar("SELECT count(*) FROM lessons WHERE pin"),@"evidence":incoming.scalar("SELECT count(*) FROM evidence"),
    @"current":db.scalar("SELECT count(*) FROM lessons"),@"latest":incoming.scalar("SELECT coalesce(max(modified),0) FROM lessons")};
  if([op isEqual:@"previewRestore"]) return preview;
  require([hash isEqual:cmd[@"snapshot"]],"Preview this backup again. Its contents have changed.");
  incoming.close();
  auto rollback=directory/"Before Restore";
  secureFolder(rollback);
  auto previous=versioned(rollback,@"Before-Restore");
  backup(previous,secret);
  if(beforeReplace) beforeReplace();
  db.close();
  if(renamex_np(staged.path.c_str(),file.c_str(),RENAME_SWAP)) {
    db.open(file);
    throw std::runtime_error("Could not switch profiles. Current Wisdom is unchanged.");
  }
  try {db.open(file);db.validate();}
  catch(...) {
    db.close();
    require(!renamex_np(staged.path.c_str(),file.c_str(),RENAME_SWAP),
            "Could not reopen the profile. Recover the encrypted copy in Before Restore.");
    db.open(file);throw;
  }
  modified=true;
  return @{@"ok":@YES,@"previous":ns(previous.string()),@"lessons":preview[@"lessons"]};
}
} // namespace tgp::wisdom
