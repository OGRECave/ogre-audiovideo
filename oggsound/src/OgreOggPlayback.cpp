// Playback facade. Native builds use OpenAL queues directly; the bundled
// backend enables a software mixer when source effects are requested.
#include "OgreOggPlayback.h"
#include "OgreOggSoftwareMixer.h"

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

bool Playback::enableEffects()
{
    if (mMixer) return true;
    std::unique_ptr<SoftwareMixer> mixer(new SoftwareMixer);
    if (!mixer->start()) return false;
    mMixer = std::move(mixer);
    return true;
}

void Playback::upload(ALuint id, ALenum format, const void* data, ALsizei bytes, ALsizei rate,
                      std::vector<unsigned char>* vorbis)
{
    alBufferData(id, format, data, bytes, rate);
    if (mMixer)
        mMixer->upload(id, format, data, bytes, rate, vorbis);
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
    if (mMixer)
        mMixer->destroy(id);
    alDeleteBuffers(1, &id);
}

void Playback::effects(ALuint source, float cutoff, float send)
{
    if (mMixer) mMixer->effects(source, cutoff, send);
}

void Playback::play(ALsizei count, const ALuint* sources)
{
    if (mMixer) return mMixer->play(count, sources);
    alSourcePlayv(count, sources);
}

void Playback::clear(ALuint source)
{
    if (mMixer) return mMixer->clear(source);
    alSourceStop(source);
    alSourcei(source, AL_BUFFER, 0);
    alSourceRewind(source);
}

void Playback::stop(ALuint source)
{
    if (mMixer) return mMixer->stop(source);
    alSourceStop(source);
    alSourceRewind(source);
}

void Playback::loop(ALuint source, bool loop)
{
    if (mMixer) return mMixer->loop(source, loop);
    alSourcei(source, AL_LOOPING, loop);
}

void Playback::queue(ALuint source, ALuint buffer)
{
    if (mMixer) return mMixer->queue(source, buffer);
    alSourceQueueBuffers(source, 1, &buffer);
}

ALint Playback::processed(ALuint source)
{
    return mMixer ? mMixer->processed(source) : integer(source, AL_BUFFERS_PROCESSED);
}

ALuint Playback::unqueue(ALuint source)
{
    if (mMixer) return mMixer->unqueue(source);
    ALuint buffer = 0;
    alSourceUnqueueBuffers(source, 1, &buffer);
    return buffer;
}

float Playback::offset(ALuint source, ALenum unit)
{
    return mMixer ? mMixer->offset(source, unit) : property(source, unit);
}

void Playback::seek(ALuint source, float seconds)
{
    if (mMixer && mMixer->seek(source, seconds)) return;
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
