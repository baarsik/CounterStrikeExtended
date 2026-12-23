#include "game_data_receipt.h"

#import <Foundation/Foundation.h>

#include <sys/stat.h>

namespace cse::macos_app {
namespace {

constexpr std::int64_t NanosecondsPerSecond = 1000000000;

NSString* Text(const std::string& value) {
    NSString* text = [NSString stringWithUTF8String:value.c_str()];
    return text ? text : @"";
}

NSString* Path(const std::filesystem::path& path) {
    return [NSFileManager.defaultManager stringWithFileSystemRepresentation:path.c_str() length:path.native().size()];
}

bool IsContainedPath(NSString* path) {
    return path.length > 0 && !path.isAbsolutePath && ![path.pathComponents containsObject:@".."];
}

bool MatchesReceipt(const std::filesystem::path& gameData, NSDictionary* entry) {
    struct stat information{};
    const auto path = gameData / [entry[@"path"] fileSystemRepresentation];
    return lstat(path.c_str(), &information) == 0 && S_ISREG(information.st_mode)
        && static_cast<std::uint64_t>(information.st_size) == [entry[@"size"] unsignedLongLongValue]
        && information.st_mtimespec.tv_sec * NanosecondsPerSecond + information.st_mtimespec.tv_nsec
            == [entry[@"modified"] longLongValue];
}

} // namespace

bool WriteReceipt(const std::filesystem::path& gameData, const Receipt& receipt, std::string& error) {
    @autoreleasepool {
        NSMutableArray* files = [NSMutableArray arrayWithCapacity:receipt.files.size()];
        for (const ReceiptFile& file : receipt.files) {
            [files addObject:@{
                @"path" : Text(file.path),
                @"size" : @(file.size),
                @"modified" : @(file.modifiedNanoseconds),
                @"sha256" : Text(file.sha256),
            }];
        }
        NSDictionary* document = @{
            @"schema" : @(ReceiptSchema),
            @"source" : Text(receipt.sourcePath),
            @"sourceType" : Text(receipt.sourceType),
            @"steamBuildId" : Text(receipt.buildId),
            @"importedAt" : Text(receipt.importedAt),
            @"appVersion" : Text(receipt.appVersion),
            @"files" : files,
        };
        NSError* problem = nil;
        NSData* data = [NSJSONSerialization dataWithJSONObject:document options:NSJSONWritingSortedKeys error:&problem];
        if (!data || ![data writeToFile:Path(gameData / ReceiptName) options:NSDataWritingAtomic error:&problem]) {
            error = problem.localizedDescription.UTF8String;
            return false;
        }
        return true;
    }
}

GameDataState CheckGameData(const std::filesystem::path& gameData) {
    @autoreleasepool {
        NSData* data = [NSData dataWithContentsOfFile:Path(gameData / ReceiptName)];
        id document = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        if (![document isKindOfClass:NSDictionary.class] || ![document[@"schema"] isKindOfClass:NSNumber.class]
            || [document[@"schema"] intValue] != ReceiptSchema || ![document[@"files"] isKindOfClass:NSArray.class]
            || [document[@"files"] count] == 0) {
            return GameDataState::Missing;
        }
        for (id entry in document[@"files"]) {
            if (![entry isKindOfClass:NSDictionary.class] || ![entry[@"path"] isKindOfClass:NSString.class]
                || ![entry[@"size"] isKindOfClass:NSNumber.class]
                || ![entry[@"modified"] isKindOfClass:NSNumber.class] || !IsContainedPath(entry[@"path"])) {
                return GameDataState::Missing;
            }
        }
        for (NSDictionary* entry in document[@"files"]) {
            if (!MatchesReceipt(gameData, entry)) {
                return GameDataState::Damaged;
            }
        }
        return GameDataState::Valid;
    }
}

} // namespace cse::macos_app
