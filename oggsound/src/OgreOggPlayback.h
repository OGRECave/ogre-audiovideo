// Internal OpenAL playback operations shared by static and streaming sounds.
#pragma once

#include "OgreOggSoundPrereqs.h"
#include <memory>

namespace OgreOggSound
{
    class SoftwareMixer;

    class Playback
    {
    public:
        Playback();
        ~Playback();
        bool enableEffects();
        void effects(ALuint source, float cutoff, float send);

        void upload(ALuint buffer, ALenum format, const void* data, ALsizei bytes, ALsizei rate,
                    std::vector<unsigned char>* vorbis = nullptr);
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

    private:
        std::unique_ptr<SoftwareMixer> mMixer;
    };
}
