// OgreOggSound software effects. All communication with the device goes
// through ordinary OpenAL buffers. The audio thread never calls game code.
#include "OgreOggSoftwareMixer.h"
#include "stb_vorbis.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <vector>

namespace OgreOggSound
{
namespace
{
    constexpr int Rate = 48000;
    constexpr int Block = 1024;
    constexpr int Depth = 2;
    constexpr int Ramp = Rate / 100;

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

    // OpenAL applies the source gain, distance and listener gain to direct
    // audio. The shared return gets listener gain once, from its own source.
    float sendGain(ALuint source, int channels)
    {
        float gain = property(source, AL_GAIN);
        const float rolloff = property(source, AL_ROLLOFF_FACTOR);
        const ALenum model = alGetInteger(AL_DISTANCE_MODEL);
        if (channels == 1 && rolloff && model != AL_NONE)
        {
            float p[3], listener[3] = {};
            alGetSourcefv(source, AL_POSITION, p);
            if (!integer(source, AL_SOURCE_RELATIVE))
                alGetListenerfv(AL_POSITION, listener);
            for (int i = 0; i < 3; ++i) p[i] -= listener[i];
            float d = std::sqrt(p[0]*p[0] + p[1]*p[1] + p[2]*p[2]);
            const float ref = property(source, AL_REFERENCE_DISTANCE);
            const float limit = property(source, AL_MAX_DISTANCE);
            if (model == AL_INVERSE_DISTANCE_CLAMPED || model == AL_LINEAR_DISTANCE_CLAMPED ||
                model == AL_EXPONENT_DISTANCE_CLAMPED)
                d = std::max(ref, std::min(limit, d));
            if (model == AL_INVERSE_DISTANCE || model == AL_INVERSE_DISTANCE_CLAMPED)
            {
                const float denom = ref + rolloff * (d - ref);
                if (denom > 0) gain *= ref / denom;
            }
            else if (model == AL_LINEAR_DISTANCE || model == AL_LINEAR_DISTANCE_CLAMPED)
            {
                if (limit != ref) gain *= 1.f - rolloff * (std::min(d, limit) - ref) / (limit - ref);
            }
            else if (ref > 0 && d > 0)
                gain *= std::pow(d / ref, -rolloff);
        }
        return std::min(property(source, AL_MAX_GAIN), std::max(property(source, AL_MIN_GAIN), gain));
    }

    // Keep one copy per input buffer in the original sample format. OpenAL
    // 1.1 cannot read back PCM, and several voices can share the same clip.
    struct PCM
    {
        std::vector<unsigned char> data;
        int rate, channels, width;
        bool compressed = false;

        // A long dry track should not require a second full decoded copy.
        // Expand on first use, on the thread requesting the effect.
        bool decode()
        {
            if (!compressed) return true;
            short* output = nullptr;
            int ch = 0, hz = 0;
            const int n = stb_vorbis_decode_memory(data.data(), int(data.size()), &ch, &hz, &output);
            std::unique_ptr<short, decltype(&std::free)> samples(output, std::free);
            if (n <= 0 || ch != channels || hz != rate) return false;
            data.resize(size_t(n) * channels * sizeof(short));
            std::memcpy(data.data(), output, data.size());
            compressed = false;
            return true;
        }

        size_t frames() const { return data.size() / (channels * width); }
        float sample(size_t i) const
        {
            if (width == 1) return (int(data[i]) - 128) / 128.f;
            if (width == 2)
            {
                short s;
                std::memcpy(&s, &data[i * 2], 2);
                return s / 32768.f;
            }
            float s;
            std::memcpy(&s, &data[i * 4], 4);
            return s;
        }
    };

    // Only the worker and the caller priming playback touch these queues.
    struct Output
    {
        ALuint source = 0;
        ALuint buffers[Depth] = {};
        int queued = 0;
        int next = 0;
        int lengths[Depth] = {};

        int pending() const
        {
            int frames = 0;
            const int remaining = queued - integer(source, AL_BUFFERS_PROCESSED);
            for (int i = 1; i <= remaining; ++i)
                frames += lengths[(next + Depth - i) % Depth];
            return frames;
        }

        void init(ALuint id)
        {
            source = id;
            alGenBuffers(Depth, buffers);
        }

        void release()
        {
            if (!source) return;
            alSourceStop(source);
            alSourcei(source, AL_BUFFER, 0);
            alDeleteBuffers(Depth, buffers);
            *this = Output();
        }

        void reclaim()
        {
            int done = integer(source, AL_BUFFERS_PROCESSED);
            while (done-- > 0)
            {
                ALuint id;
                alSourceUnqueueBuffers(source, 1, &id);
                --queued;
            }
        }

        void push(ALenum format, const float* samples, int frames, int channels)
        {
            const ALuint id = buffers[next];
            lengths[next] = frames;
            alBufferData(id, format, samples, frames * channels * sizeof(float), Rate);
            alSourceQueueBuffers(source, 1, &id);
            next = (next + 1) % Depth;
            ++queued;
        }
    };

    float coefficient(float hz)
    {
        if (hz <= 0.f || hz >= Rate / 2) return 1.f;
        const float s = std::sin(3.14159265f * hz / Rate);
        return 2.f * s * (std::sqrt(1.f + s * s) - s);
    }

    struct Voice
    {
        Output output;
        ALuint clip = 0;
        std::deque<ALuint> stream;
        bool looping = false;
        double frame = 0; // next input frame relative to the first original buffer
        float alpha = 1, target = 1, wet = 0, send = 0, history[2] = {};
        int ramp = 0;

        void step()
        {
            if (!ramp) return;
            alpha += (target - alpha) / ramp;
            wet += (send - wet) / ramp;
            --ramp;
        }
    };

    // A single feedback delay network outlives individual sources. Keep a
    // short input history so a newly started voice can contribute to the
    // return even when the previous two output blocks are already queued.
    struct Reverb
    {
        Output output;
        static constexpr int Ring = Block * 8;
        float input[Ring] = {};
        int head = 0, tail = 0;
        struct Line
        {
            float data[2600] = {};
            int cursor = 0, length;
            float feedback, damped = 0;
        } line[4];
        const float damping = coefficient(4500);

        Reverb()
        {
            const float seconds[] = {0.0297f, 0.0371f, 0.0411f, 0.0533f};
            for (int k = 0; k < 4; ++k)
            {
                line[k].length = int(Rate * seconds[k]) | 1;
                line[k].feedback = std::pow(0.001f, seconds[k] / 1.1f);
            }
        }

        void add(int block, int frame, float sample)
        {
            if (std::abs(sample) < 1e-10f) return;
            input[(head + Ring + (block - output.queued) * Block + frame) % Ring] += sample;
            tail = Rate * 2;
        }

        void render(float* stereo)
        {
            for (int i = 0; i < Block; ++i)
            {
                float v[4], sum = 0;
                for (int k = 0; k < 4; ++k)
                {
                    auto& l = line[k];
                    // At least Depth blocks of pre-delay for late arrivals.
                    const int delay = Depth * Block + l.length - line[0].length;
                    v[k] = l.data[l.cursor] + 0.5f * input[(head + Ring - delay) % Ring];
                    sum += v[k];
                }
                stereo[2*i]   = 0.5f * (v[0] + v[1] - v[2] - v[3]);
                stereo[2*i+1] = 0.5f * (v[0] - v[1] + v[2] - v[3]);
                for (int k = 0; k < 4; ++k)
                {
                    auto& l = line[k];
                    l.damped += damping * (0.5f * sum - v[k] - l.damped);
                    l.data[l.cursor] = l.feedback * l.damped;
                    if (++l.cursor == l.length) l.cursor = 0;
                }
                input[(head + Ring / 2) % Ring] = 0;
                head = (head + 1) % Ring;
            }
            tail -= Block;
        }
    };
}

struct SoftwareMixer::Impl
{
    std::mutex mutex;
    std::condition_variable wake;
    std::map<ALuint, PCM> pcm;
    std::map<ALuint, Voice> voices;
    ALenum mono = alGetEnumValue("AL_FORMAT_MONO_FLOAT32");
    ALenum stereo = alGetEnumValue("AL_FORMAT_STEREO_FLOAT32");
    Reverb reverb;
    bool exiting = false;
    std::thread worker;

    bool start()
    {
        if (!mono || !stereo) return false;
        ALuint source = 0;
        alGetError();
        alGenSources(1, &source);
        if (alGetError() != AL_NO_ERROR) return false;
        reverb.output.init(source);
        if (alGetError() != AL_NO_ERROR) return false;
        try { worker = std::thread(&Impl::run, this); }
        catch (const std::system_error&) { return false; }
        return true;
    }

    ~Impl()
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            exiting = true;
            wake.notify_one();
        }
        if (worker.joinable()) worker.join();
        for (auto& pair : voices) pair.second.output.release();
        ALuint id = reverb.output.source;
        reverb.output.release();
        if (id) alDeleteSources(1, &id);
    }

    // Current position in the original PCM, excluding queued lookahead.
    double position(const Voice& v)
    {
        const auto& out = v.output;
        const auto& p = pcm.at(v.clip ? v.clip : v.stream.front());
        double frame = v.frame - out.pending() * (double(p.rate) / Rate);
        if (v.looping)
        {
            frame = std::fmod(frame, double(p.frames()));
            if (frame < 0) frame += p.frames();
        }
        return std::max(0., frame);
    }

    // Read through original stream boundaries without exposing the short
    // output buffers to the file decoders or advancing their offsets early.
    int render(Voice& v, float* samples, int& channels)
    {
        const PCM* p = nullptr;
        size_t index = 0;
        double frame = v.frame;
        if (v.clip) p = &pcm.at(v.clip);
        else
        {
            while (index < v.stream.size())
            {
                p = &pcm.at(v.stream[index]);
                if (frame < p->frames()) break;
                frame -= p->frames();
                ++index;
            }
            if (index == v.stream.size()) return 0;
        }

        channels = p->channels;
        const double step = double(p->rate) / Rate;
        const float gain = (v.send || v.wet) ? sendGain(v.output.source, channels) / channels : 0;
        int i = 0;
        for (; i < Block; ++i)
        {
            while (frame >= p->frames())
            {
                if (v.looping)
                    v.frame = frame = std::fmod(frame, double(p->frames()));
                else if (v.clip || ++index == v.stream.size()) return i;
                else
                {
                    frame -= p->frames();
                    p = &pcm.at(v.stream[index]);
                }
            }
            const size_t a = size_t(frame);
            const size_t b = std::min(a+1, p->frames()-1);
            const float fraction = float(frame - a);
            v.step();
            float sum = 0;
            for (int c = 0; c < channels; ++c)
            {
                const float x = p->sample(a*channels+c);
                const float value = x + fraction * (p->sample(b*channels+c) - x);
                float& y = v.history[c];
                y = v.alpha == 1.f ? value : y + v.alpha * (value - y);
                samples[i*channels+c] = y;
                sum += y;
            }
            reverb.add(v.output.queued, i, sum * gain * v.wet);
            frame += step;
            v.frame += step;
        }
        return i;
    }

    void fill(Voice& v)
    {
        float samples[Block * 2];
        while (v.output.queued < Depth)
        {
            int channels;
            const int n = render(v, samples, channels);
            if (!n) break;
            v.output.push(channels == 1 ? mono : stereo, samples, n, channels);
        }
    }

    void fillReverb()
    {
        auto& out = reverb.output;
        while (reverb.tail > 0 && out.queued < Depth)
        {
            float samples[Block * 2];
            reverb.render(samples);
            out.push(stereo, samples, Block, 2);
        }
        if (out.queued && integer(out.source, AL_SOURCE_STATE) != AL_PLAYING)
            alSourcePlay(out.source);
    }

    void run()
    {
        using namespace std::chrono;
        std::unique_lock<std::mutex> lock(mutex);
        while (!exiting)
        {
            auto& out = reverb.output;
            out.reclaim();
            bool active = false;
            for (auto& pair : voices)
            {
                auto& v = pair.second;
                if (!v.output.source || integer(pair.first, AL_SOURCE_STATE) == AL_PAUSED) continue;
                v.output.reclaim();
                fill(v);
                if (!v.output.queued) continue;
                active = true;
                if (integer(pair.first, AL_SOURCE_STATE) == AL_STOPPED)
                    alSourcePlay(pair.first); // recover after a scheduler stall
            }
            fillReverb();
            if (active || out.queued) wake.wait_for(lock, milliseconds(5));
            else wake.wait(lock);
        }
    }

    void prepare(ALuint source, Voice& v, bool live)
    {
        if (v.output.source || (v.target == 1 && !v.send)) return;
        const ALuint clip = integer(source, AL_BUFFER);
        if (!clip && v.stream.empty()) return;
        auto found = pcm.find(clip ? clip : v.stream.front());
        if (found == pcm.end() || !found->second.decode()) return;
        const auto state = integer(source, AL_SOURCE_STATE);
        if (state == AL_PLAYING) alSourcePause(source);
        v.frame = property(source, AL_SAMPLE_OFFSET);
        v.clip = clip;
        v.looping = clip && integer(source, AL_LOOPING);
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alSourcei(source, AL_LOOPING, AL_FALSE);
        alSourceRewind(source);
        v.output.init(source);
        v.alpha = live ? 1.f : v.target;
        v.wet = live ? 0.f : v.send;
        v.ramp = live ? Ramp : 0;
        v.history[0] = v.history[1] = 0;
        fill(v);
        if (live && state == AL_PLAYING) alSourcePlay(source);
        if (live && state == AL_PAUSED)
        {
            alSourcePlay(source);
            alSourcePause(source);
        }
    }

    void upload(ALuint id, ALenum format, const void* data, ALsizei bytes, ALsizei rate,
                std::vector<unsigned char>* vorbis)
    {
        if (!data || bytes <= 0 || rate <= 0) return;
        const auto* begin = static_cast<const unsigned char*>(data);
        int channels = (format == AL_FORMAT_MONO8 || format == AL_FORMAT_MONO16 || format == mono) ? 1 : 2;
        int width = (format == AL_FORMAT_MONO8 || format == AL_FORMAT_STEREO8) ? 1 :
            (format == mono || format == stereo) ? 4 : 2;
        if (bytes < channels * width) return;
        PCM clip{{}, rate, channels, width};
        // Keep short one-shots ready to render immediately. For longer Vorbis
        // tracks prefer the smaller representation until effects are requested.
        if (vorbis && bytes / (channels * width) > rate && vorbis->size() < size_t(bytes))
        {
            clip.data.swap(*vorbis);
            clip.compressed = true;
        }
        else clip.data.assign(begin, begin + bytes);
        std::lock_guard<std::mutex> lock(mutex);
        pcm[id] = std::move(clip);
    }

    void destroy(ALuint id)
    {
        std::lock_guard<std::mutex> lock(mutex);
        pcm.erase(id);
    }

    void effects(ALuint source, float cutoff, float send)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto& v = voices[source];
        v.target = coefficient(cutoff);
        v.send = send;
        v.ramp = Ramp;
        const auto state = integer(source, AL_SOURCE_STATE);
        if (state == AL_PLAYING || state == AL_PAUSED)
        {
            reverb.output.reclaim();
            prepare(source, v, true);
            wake.notify_one();
        }
    }

    void play(ALsizei count, const ALuint* sources)
    {
        std::lock_guard<std::mutex> lock(mutex);
        reverb.output.reclaim();
        for (int i = 0; i < count; ++i)
            prepare(sources[i], voices[sources[i]], false);
        alSourcePlayv(count, sources);
        wake.notify_one();
    }

    void clear(ALuint source)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            v.output.release();
            v.clip = 0;
            v.stream.clear();
        }
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alSourceRewind(source);
    }

    void stop(ALuint source)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            if (v.output.source)
            {
                v.output.release();
                if (v.clip)
                {
                    alSourcei(source, AL_BUFFER, v.clip);
                    alSourcei(source, AL_LOOPING, v.looping);
                }
                else
                    for (auto id : v.stream) alSourceQueueBuffers(source, 1, &id);
            }
        }
        alSourceStop(source);
        alSourceRewind(source);
    }

    void loop(ALuint source, bool loop)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            if (v.output.source)
            {
                v.looping = loop;
                return;
            }
        }
        alSourcei(source, AL_LOOPING, loop);
    }

    void queue(ALuint source, ALuint buffer)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            v.stream.push_back(buffer);
            if (v.output.source)
            {
                wake.notify_one();
                return;
            }
        }
        alSourceQueueBuffers(source, 1, &buffer);
    }

    ALint processed(ALuint source)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            if (v.output.source)
            {
                if (v.stream.empty()) return 0;
                double frame = position(v);
                int done = 0;
                for (auto id : v.stream)
                {
                    frame -= pcm.at(id).frames();
                    if (frame < 0) break;
                    ++done;
                }
                return done;
            }
        }
        return integer(source, AL_BUFFERS_PROCESSED);
    }

    ALuint unqueue(ALuint source)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            auto id = v.stream.front();
            v.stream.pop_front();
            if (v.output.source)
            {
                v.frame -= pcm.at(id).frames();
                return id;
            }
        }
        ALuint buffer = 0;
        alSourceUnqueueBuffers(source, 1, &buffer);
        return buffer;
    }

    float offset(ALuint source, ALenum unit)
    {
        {
            std::lock_guard<std::mutex> lock(mutex);
            auto& v = voices[source];
            if (v.output.source)
            {
                if (!v.clip && v.stream.empty()) return 0;
                const auto& p = pcm.at(v.clip ? v.clip : v.stream.front());
                double frame = position(v);
                return unit == AL_SEC_OFFSET ? float(frame / p.rate) : float(frame * p.channels * p.width);
            }
        }
        return property(source, unit);
    }

    bool seek(ALuint source, float seconds)
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto& v = voices[source];
        if (v.output.source && v.clip)
        {
            const auto state = integer(source, AL_SOURCE_STATE);
            v.output.release();
            v.output.init(source);
            v.frame = seconds * pcm.at(v.clip).rate;
            v.history[0] = v.history[1] = 0;
            fill(v);
            if (state == AL_PLAYING || state == AL_PAUSED)
            {
                alSourcePlay(source);
                if (state == AL_PAUSED) alSourcePause(source);
            }
            return true;
        }
        return false;
    }
};

SoftwareMixer::SoftwareMixer() : mImpl(new Impl) {}
SoftwareMixer::~SoftwareMixer() = default;

bool SoftwareMixer::start() { return mImpl->start(); }
void SoftwareMixer::upload(ALuint id, ALenum format, const void* data, ALsizei bytes, ALsizei rate,
                           std::vector<unsigned char>* vorbis)
{
    mImpl->upload(id, format, data, bytes, rate, vorbis);
}
void SoftwareMixer::destroy(ALuint id) { mImpl->destroy(id); }
void SoftwareMixer::effects(ALuint source, float cutoff, float send) { mImpl->effects(source, cutoff, send); }
void SoftwareMixer::play(ALsizei count, const ALuint* sources) { mImpl->play(count, sources); }
void SoftwareMixer::clear(ALuint source) { mImpl->clear(source); }
void SoftwareMixer::stop(ALuint source) { mImpl->stop(source); }
void SoftwareMixer::loop(ALuint source, bool loop) { mImpl->loop(source, loop); }
void SoftwareMixer::queue(ALuint source, ALuint buffer) { mImpl->queue(source, buffer); }
ALint SoftwareMixer::processed(ALuint source) { return mImpl->processed(source); }
ALuint SoftwareMixer::unqueue(ALuint source) { return mImpl->unqueue(source); }
float SoftwareMixer::offset(ALuint source, ALenum unit) { return mImpl->offset(source, unit); }
bool SoftwareMixer::seek(ALuint source, float seconds) { return mImpl->seek(source, seconds); }
}
