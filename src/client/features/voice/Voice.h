#pragma once
#include <cstdint>
#include <string>

namespace coop {

bool VoiceIsSpeaking(uint8_t playerId);  // a voice frame of this player was played in the last moment
bool VoiceIsTransmitting();              // the local microphone is being sent

// The microphone for the settings' page: it listens while this is called, in a session or not, and sends nothing by that.
struct VoiceMeter {
    bool listening = false;  // the microphone is open
    float level = -90.0f;    // how loud it is now after the noise suppression, dB: what the voice activation goes by
};
VoiceMeter MeterVoice();

// Another player's voice as we hear it, kept by its nickname in coop.ini ([voice] volumes = Nick:70,Other:150 and
// [voice] muted = Nick2,Nick3): its own volume, 0-200 % over the general one (100 when none was set), and whether it is
// muted. Its volume is kept while it is muted.
constexpr int kVoiceVolumeMax = 200;
int VoiceVolumeOf(const std::string& nick);
bool VoiceMutedOf(const std::string& nick);
void SetVoiceVolumeOf(const std::string& nick, int percent);
void SetVoiceMutedOf(const std::string& nick, bool muted);

}  // namespace coop
