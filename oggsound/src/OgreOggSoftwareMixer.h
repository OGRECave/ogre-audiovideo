// Software effects mixer used by Playback when native OpenAL cannot filter or
// reverb. All communication with the device goes through ordinary OpenAL buffers.
#pragma once

#include "OgreOggSoundPrereqs.h"
#include <memory>

namespace OgreOggSound
{
    class SoftwareMixer
    {
    public:
        SoftwareMixer();
        ~SoftwareMixer();

        bool start();
        void upload(ALuint id, ALenum format, const void* data, ALsizei bytes, ALsizei rate,
                    std::vector<unsigned char>* vorbis);
        void destroy(ALuint id);
        void effects(ALuint source, float cutoff, float send);
        void play(ALsizei count, const ALuint* sources);
        void clear(ALuint source);
        void stop(ALuint source);
        void loop(ALuint source, bool loop);
        void queue(ALuint source, ALuint buffer);
        ALint processed(ALuint source);
        ALuint unqueue(ALuint source);
        float offset(ALuint source, ALenum unit);
        bool seek(ALuint source, float seconds);

    private:
        struct Impl;
        std::unique_ptr<Impl> mImpl;
    };
}
