#include "common.h"
#include "client.h"
#include "voice.h"
#include "soundlib.h"

voice_state_t voice;
CVAR_DEFINE_AUTO(voice_loopback, "0", 0, "local voice loopback");

void CL_AddVoiceToDatagram(void) {}
void Voice_RegisterCvars(void) {}
qboolean Voice_Init(const char *name, int quality, qboolean preinit)
{
    (void)name;
    (void)quality;
    (void)preinit;
    return false;
}
void Voice_Idle(double time) { (void)time; }
qboolean Voice_IsRecording(void) { return false; }
void Voice_RecordStop(void) {}
void Voice_RecordStart(void) {}
void Voice_Disconnect(void) {}
void Voice_AddIncomingData(int ent, const byte *data, uint size, uint frames)
{
    (void)ent;
    (void)data;
    (void)size;
    (void)frames;
}
void Voice_StopChannel(int ent) { (void)ent; }
void Voice_LoopbackAck(void) {}
voice_audio_info_t Voice_GetAudioInfo(void) { return (voice_audio_info_t){0}; }

#ifndef LAKESHARK_XASH_MP3
qboolean Sound_LoadMPG(const char *name, const byte *buffer, fs_offset_t size)
{
    (void)name;
    (void)buffer;
    (void)size;
    return false;
}
#endif
