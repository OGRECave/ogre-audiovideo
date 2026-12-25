// Internal OpenAL playback operations shared by static and streaming sounds.
#pragma once

#include "OgreOggSoundPrereqs.h"

namespace OgreOggSound
{
    class Playback
    {
    public:
        Playback();
        ~Playback();
        void upload(ALuint buffer, ALenum format, const void* data, ALsizei bytes, ALsizei rate);
        void destroy(ALuint buffer);
        float duration(ALuint buffer);
        void queue(ALuint source, ALuint buffer);
        ALint processed(ALuint source);
        ALuint unqueue(ALuint source);
        void clear(ALuint source);

        void play(ALsizei count, const ALuint* sources);
        void play(ALuint source) { play(1, &source); }
        void stop(ALuint source);
        void loop(ALuint source, bool loop);
        void seek(ALuint source, float seconds);
        float offset(ALuint source, ALenum unit);
    };
}
