// Native file dialogs.
#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include "ui/dialogs.h"

namespace tgp {

std::string openFileDialog(const std::string& title, const std::vector<std::string>& exts, const std::string& startDir) {
  NSOpenPanel* p = [NSOpenPanel openPanel];
  p.title = [NSString stringWithUTF8String:title.c_str()];
  p.canChooseFiles = YES;
  p.canChooseDirectories = NO;
  p.allowsMultipleSelection = NO;
  NSMutableArray* types = [NSMutableArray array];
  for (auto& e : exts) {
    UTType* t = [UTType typeWithFilenameExtension:[NSString stringWithUTF8String:e.c_str()]];
    if (t) [types addObject:t];
  }
  if (types.count) p.allowedContentTypes = types;
  if (!startDir.empty()) p.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:startDir.c_str()]];
  if ([p runModal] == NSModalResponseOK) return p.URL.path.UTF8String;
  return {};
}

std::string saveFileDialog(const std::string& title, const std::string& defaultName, const std::string& startDir) {
  NSSavePanel* p = [NSSavePanel savePanel];
  p.title = [NSString stringWithUTF8String:title.c_str()];
  p.nameFieldStringValue = [NSString stringWithUTF8String:defaultName.c_str()];
  if (!startDir.empty()) p.directoryURL = [NSURL fileURLWithPath:[NSString stringWithUTF8String:startDir.c_str()]];
  if ([p runModal] == NSModalResponseOK) return p.URL.path.UTF8String;
  return {};
}

void revealInFinder(const std::string& path) {
  [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:[NSString stringWithUTF8String:path.c_str()]] ]];
}

}  // namespace tgp

namespace tgp {
void alertFailure(const std::string& title,const std::string& problem) {
  auto alert=[NSAlert new];
  alert.alertStyle=NSAlertStyleWarning;
  alert.messageText=@(title.c_str()) ?: @"Easypants";
  alert.informativeText=@(problem.c_str()) ?: @"Check the file and try again.";
  [alert runModal];
}
std::string resourceFile(const char* base,const char* extension) {
  auto path=[NSBundle.mainBundle pathForResource:@(base) ofType:@(extension)];
  return path ? path.UTF8String : "";
}
void rememberDocument(const std::string& path) {
  [[NSDocumentController sharedDocumentController] noteNewRecentDocumentURL:[NSURL fileURLWithPath:@(path.c_str())]];
}
}
