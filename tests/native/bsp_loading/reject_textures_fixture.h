#pragma once

#include "filesystem.h"
#include "host.h"

static std::string damagedWad;
static std::string removedFile;
static bool keptByGame; // another folder has the WAD too

const char* TEX_GetDamagedWad() {
    return damagedWad.c_str();
}

void FS_RemoveFile(const char* path, const char* pathId) {
    assert(std::strcmp(pathId, "GAMEDOWNLOAD") == 0);
    removedFile = path;
}

qboolean FS_FileExists(const char* path) {
    return keptByGame || removedFile != path;
}

[[noreturn]] void Host_Error(const char*, ...) {
    throw std::runtime_error("menu");
}

#include "reject_textures.inc"

// Returns the message that the menu shows.
static std::string RejectTextures(cactive_t state, netadrtype_t server, bool demo) {
    cls.state = state;
    cls.netchan.remote_address.type = server;
    cls.demoplayback = demo;
    removedFile.clear();
    bool menu = false;
    try {
        Mod_RejectTextures();
    } catch (const std::runtime_error&) {
        menu = true;
    }
    assert(menu);
    return disconnectReason;
}

// Only a server can send a damaged WAD again, so only then is it removed.
static void UnusableWadsReturnToMenu() {
    const std::string removed = "test.wad is damaged. The file was removed. Connect again to download it.";
    const std::string kept = "test.wad is damaged. Replace or delete the file and try again.";
    damagedWad = "test.wad";
    for (const cactive_t state : {ca_connected, ca_uninitialized, ca_active}) {
        assert(RejectTextures(state, NA_IP, false) == removed && removedFile == "test.wad");
    }
    // Starting a map disconnects first, and a level change keeps the connection to the own server.
    assert(RejectTextures(ca_disconnected, NA_IP, false) == kept && removedFile.empty());
    assert(RejectTextures(ca_disconnected, NA_UNUSED, false) == kept && removedFile.empty());
    assert(RejectTextures(ca_active, NA_LOOPBACK, false) == kept && removedFile.empty());
    assert(RejectTextures(ca_connected, NA_UNUSED, true) == kept && removedFile.empty());
    keptByGame = true;
    assert(RejectTextures(ca_connected, NA_IP, false) == kept);
    keptByGame = false;
    damagedWad.clear();
    assert(RejectTextures(ca_connected, NA_IP, false) == "test.wad is damaged." && removedFile.empty());
    cls = {};
}
