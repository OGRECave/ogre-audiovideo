#include "OgreOggPlayback.h"

namespace OgreOggSound
{
namespace
{
    ALint integer(ALuint source, ALenum param)
    {
        ALint value = 0;
        alGetSourcei(source, param, &value);
        return value;
    }

    float property(ALuint source, ALenum param)
    {
        float value = 0;
        alGetSourcef(source, param, &value);
        return value;
    }
}

Playback::Playback() = default;
Playback::~Playback() = default;

void Playback::upload(ALuint id, ALenum format, const void* data, ALsizei bytes, ALsizei rate)
{
    alBufferData(id, format, data, bytes, rate);
}

float Playback::duration(ALuint id)
{
    ALint size, bits, channels, rate;
    alGetBufferi(id, AL_SIZE, &size);
    alGetBufferi(id, AL_CHANNELS, &channels);
    alGetBufferi(id, AL_FREQUENCY, &rate);
#if OGGSOUND_USE_MOJOAL
    // AL_SIZE describes the converted float array, AL_BITS the original PCM.
    bits = 32;
#else
    alGetBufferi(id, AL_BITS, &bits);
#endif
    return float(size) / (channels * (bits / 8) * rate);
}

void Playback::destroy(ALuint id)
{
    alDeleteBuffers(1, &id);
}

void Playback::play(ALsizei count, const ALuint* sources)
{
    alSourcePlayv(count, sources);
}

void Playback::clear(ALuint source)
{
    alSourceStop(source);
    alSourcei(source, AL_BUFFER, 0);
    alSourceRewind(source);
}

void Playback::stop(ALuint source)
{
    alSourceStop(source);
    alSourceRewind(source);
}

void Playback::loop(ALuint source, bool loop)
{
    alSourcei(source, AL_LOOPING, loop);
}

void Playback::queue(ALuint source, ALuint buffer)
{
    alSourceQueueBuffers(source, 1, &buffer);
}

ALint Playback::processed(ALuint source)
{
    return integer(source, AL_BUFFERS_PROCESSED);
}

ALuint Playback::unqueue(ALuint source)
{
    ALuint buffer = 0;
    alSourceUnqueueBuffers(source, 1, &buffer);
    return buffer;
}

float Playback::offset(ALuint source, ALenum unit)
{
    return property(source, unit);
}

void Playback::seek(ALuint source, float seconds)
{
#if OGGSOUND_USE_MOJOAL
    // The SDL2 implementation rounds second offsets down to whole seconds.
    const ALuint id = integer(source, AL_BUFFER);
    if (id)
    {
        ALint rate = 0;
        alGetBufferi(id, AL_FREQUENCY, &rate);
        alSourcef(source, AL_SAMPLE_OFFSET, seconds * rate);
        return;
    }
#endif
    alSourcef(source, AL_SEC_OFFSET, seconds);
}
}
