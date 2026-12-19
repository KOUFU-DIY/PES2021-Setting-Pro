// The computer's default sound devices, as far as a PS5 pad has taken them.
// On a cable a PS5 pad is a sound card as well - a speaker, a headphone socket, a microphone - and Windows makes
// a sound card that is new to it the default for playing and for recording: the game's sound then comes out of
// the pad. This finds that out and gives the sound back to another device.
#pragma once
#include "common.h"

struct SoundDevice {
    std::wstring id;        // what Windows knows it by
    std::wstring name;      // "扬声器 (Realtek(R) Audio)"
};

// Which way the sound goes.
enum SoundFlow { SoundPlay, SoundRecord };

struct SoundTaken {
    bool taken[2] = {};                     // by SoundFlow: the default device is a PS5 pad's
    std::wstring pad[2];                    // ... and this is its name
    std::vector<SoundDevice> others[2];     // the devices in use that are not a pad's: one of them can take over
    bool Any() const { return taken[SoundPlay] || taken[SoundRecord]; }
    bool Same(const SoundTaken& o) const;
};

// Looks at the devices that are in use now. False when Windows does not tell.
bool ReadSoundTaken(SoundTaken& out);
// Makes a device the default one, for everything it can be the default for (what Windows' own sound settings do
// when a device is chosen there). False when that did not work; error: Windows' number for why.
bool SetDefaultSound(const std::wstring& id, unsigned long& error);
