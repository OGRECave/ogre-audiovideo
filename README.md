# %Ogre Video and Audio Plugins {#mainpage}

This is the API reference for the Ogre Video and Audio plugins; contained within are the 
specifications for each class and the methods on those classes which you can 
refer to when using the library in your code. 

# Building

The audio plugin builds against the bundled [mojoAL](https://github.com/icculus/mojoAL)
OpenAL 1.1 implementation by default, which requires SDL2:

    cmake -B build .
    cmake --build build

Pass `-DOGGSOUND_USE_MOJOAL=OFF` to link against a system OpenAL implementation
instead. mojoAL does not support EFX or multichannel (4/5.1/6.1/7.1) buffer
formats.

Standalone Ogg Vorbis playback is decoded with the bundled
[stb_vorbis](https://github.com/nothings/stb). stb_vorbis has no streaming IO
callbacks, so streamed `.ogg` sounds keep the compressed file in memory. The
Theora video plugin still uses libogg/libvorbis for audio multiplexed into
video files.

## Licensing

The default audio build is entirely permissively licensed: OgreOggSound is
BSD-3-Clause, the bundled [mojoAL](https://github.com/icculus/mojoAL) OpenAL
implementation is zlib, stb_vorbis is public domain/MIT, and SDL2 is zlib.
This allows static linking into closed-source applications without LGPL
obligations.

Building with `-DOGGSOUND_USE_MOJOAL=OFF` links against OpenAL Soft instead,
which is LGPL-2.1-or-later and must be redistributed according to its license.

# OggSound 

The %OgreOggSound library is designed to provide a simple, quick and easy method
of adding audio to an OGRE based application. Its primarily a wrapper around the 
OpenAL audio library, but its design focus is seamless integration with OGRE 
based applications. 

It hides all the mundane setup and updating procedures needed by OpenAL, and 
condenses the functionality down to a clean and simple OGRE-fied interface.

## Features

* .ogg file format support
* uncompressed .wav file support
* In memory and streaming support
	* Load whole sound into memory
	* Stream sound from a file
* Optional multithreaded streaming
* Multichannel audio support
* Full 2D/3D audio support
	* spatialized sound support using mono sound files
	* 2D/multichannel support 
* Full control over 3D parameters
	* All 3D properties exposed for customisation
	* Global attenuation model configurable
	* Global sound speed configurable
	* Global doppler effect configurable
* Playback seeking 
* Cue points - Set 'jump-to' points within sounds
* Configurable loop points
	* By default a sound would loop from start to end, however a user can customise this by offsetting the start point of the loop per sound.
* Temporary sounds
	* Allows creation and automatic destruction of single-play/infrequent sounds.
* Source management
	* Sources are pooled 
	* Sources are automatically re-used when a sound requests to play
	* Sounds are re-activated if temporarily stopped.
* OGRE integration support
	* Sound objects are derived from MovableObject
	* can be attached directly into scene graph via SceneNodes
	* Automatically updates transformations
* Audio capturing support to WAV file.
* XRAM hardware buffer support 
	* Currently experimental
* EFX effect support
	* Support for attaching EFX filters/effects to sounds if hardware supported
	* Support for EAX room reverb presets
* Volume control
* Pitch control
* Loop control
* Fully Documented

# Theora Video Plugin

The Theora Video plugin allows referencing theora streams as @ref External-Texture-Sources.

## Features

* Integrates into Ogre3D as a FrameListener
* Supports loading videos from material files
* optional yuv->rgb conversion via shader
  

## Synchronized playback

Load the static OGG or WAV sounds first. Use the same sample rate and aligned
loop boundaries for layered music. For example, with the Python bindings

```python
layers = [manager.createSound(name, name + ".ogg", False, True, False, scene, True)
          for name in ("theme", "percussion")]
for sound in layers:
    sound.disable3D(True)
    sound.setSourceProtected(True)
layers[1].setVolume(0.0)
if manager.playTogether(layers):
    layers[1].setVolume(0.5)
```

`playTogether` submits all sources in one OpenAL call. It returns false for
empty groups, duplicates, streams, unloaded or already playing sounds and
groups that exceed the available free and stopped sources. It never queues
individual layers or interrupts another playing sound. A protected sound
keeps its source while playing or paused. Stopping makes it reusable.

## Per-sound filtering and reverb

After a successful `manager.init(...)`, enable effects once before loading sounds.
The same calls work from C++ and Python.

```python
effects = manager.enableSourceEffects()
sound = manager.createSound("rain", "rain.ogg", False, True, False, scene, True)
if effects:
    sound.setLowPassCutoff(3000.0)
    sound.setReverbSend(0.2)
sound.play()
```

The cutoff is in Hz and the send is a linear gain from 0 to 1. Both default
to zero, which bypasses the filter and leaves the sound dry. You can change
either during playback. Each sound retains its settings when a source is
reassigned. The getters return the requested values. Invalid values are
ignored. If enablement returns false, playback continues without effects.

* With bundled mojoAL, OgreOggSound runs a one-pole filter per affected
  source and one shared stereo reverb. A worker feeds ordinary OpenAL
  buffers at 48 kHz. Dry voices keep their native playback path. The
  reverb uses a separate source outside the requested voice pool.
  Live changes ramp over 10 ms after up to two queued blocks (about 43 ms).
  Cutoffs at or above 24 kHz bypass the filter.
* OpenAL cannot read back uploaded samples. Enabling software effects
  after creating sounds returns false. When enabled, OgreOggSound keeps
  one input copy per shared buffer and the current decoder chunks for
  streams. Longer static Vorbis tracks keep the compressed input when
  smaller and expand it on first use of an effect.
* System OpenAL builds detect OpenAL Soft EFX headers by default
  (`-DOGGSOUND_USE_MOJOAL=OFF -DUSE_EFX=AUTO`). Use `-DUSE_EFX=0` to opt out.
  Enabling effects requires a working low-pass filter, reverb, a free slot
  and at least one auxiliary send. It takes over the direct filter and send
  0 on each source. Keep custom routing on other sends. EFX approximates the
  cutoff with high-frequency gain using a 5 kHz reference. The driver
  determines the transition and reverb sound.
